using System.Reflection;
using System.Text.Json;
using Logic;

// What the replay viewer (capture/replay) draws, sampled from a rebuilt star as it ticks: the hex map and static
// objects once, the ship spawners as they come and go, then a frame every FrameTicks ticks holding each ship and rocket in flight, and an event log of the
// commands that ran and the ships lost. In a Blue Star each frame also holds the collapse as the client's
// BlueStarKillCirle reads it: [kill radius, seconds until the next shrink, how far that shrink moves the radius].
// The harness (harness, run mode) records its simulated Red Star runs with the same recorder: it calls
// Track() every tick for losses, and Module() and Note() for what its scripted player decides. Owners are written as indexes into the players list, because player IDs are
// 64-bit and lose precision as JavaScript numbers.
internal sealed class ReplayRecorder
{
    public const int FrameTicks = 5;

    // Each ship in a frame is [id, x, y, hp, shield, flags, target]; target is the first object its weapon is firing at
    // as the client draws it (ShipFire), or -1. Flag bits: disabled (EMP and similar), Solitude active, stealthed, shield knocked
    // out, invulnerable (IsInvulnerable: a Cerberus ship sharing its sector with its stealth cover ship).
    private const int FlagDisabled = 1, FlagSolitude = 2, FlagStealthed = 4, FlagShieldDown = 8, FlagInvulnerable = 16;

    private LogicSolarSystem system;
    private readonly int startSubtick;
    private readonly long localPlayerId;
    private readonly List<object> players = new List<object>();
    private readonly Dictionary<string, int> ownerIndex = new Dictionary<string, int>();
    private readonly Dictionary<int, object> ships = new Dictionary<int, object>();
    // The ids in ships in the order they were first seen, so a rewind can drop the ones seen after its point.
    private readonly List<int> shipOrder = new List<int>();
    private readonly List<object> frames = new List<object>();
    // Each frame's time, for KeepFramesFrom.
    private readonly List<double> frameTimes = new List<double>();
    private readonly List<object> events = new List<object>();
    private readonly string localName;
    private readonly Dictionary<int, string> labels = new Dictionary<int, string>();
    private readonly Dictionary<int, long> lastDamagers = new Dictionary<int, long>();
    // Each ship's heading as the client turns it (Turn), in degrees anticlockwise from east in the logic's axes.
    private readonly Dictionary<int, float> headings = new Dictionary<int, float>();
    // The rockets in the star last tick, to tell when one goes and how (TrackRockets).
    private readonly Dictionary<int, LogicProjectile> rocketsSeen = new Dictionary<int, LogicProjectile>();
    // Where each rocket flying to a dock will land and the radius it damages there (RocketPath).
    private readonly Dictionary<int, RocketPath> rocketPaths = new Dictionary<int, RocketPath>();

    // A rocket's landing: the area it damages there (its DamageRange at its level, as TrackRockets draws it), or null for
    // a dart or a rocket that disables; and where it lands, its last waypoint's position, as [seconds, x, y] from each
    // moment that changes (a rocket can be sent on to another dock).
    public sealed class RocketPath
    {
        public int? area { get; set; }
        public List<object[]> to { get; set; } = new List<object[]>();

        public RocketPath Copy() => new RocketPath { area = area, to = to.ToList() };
    }
    private static readonly FieldInfo RocketExploded = typeof(LogicProjectile).GetField("m_exploded", BindingFlags.Instance | BindingFlags.NonPublic);

    // Static objects as they were at the start or when they arrived, and the time each was destroyed, if it was.
    private sealed class StaticObject
    {
        public int id { get; init; }
        public string kind { get; init; }
        public string name { get; init; }
        public int x { get; init; }
        public int y { get; init; }
        // A planet's look: its AppearanceModels entry at AppearanceVariation, as ClientPlanet loads it.
        public string model { get; init; }
        // An asteroid field's hydrogen for the local player, in whole units, and whether it is a credit asteroid.
        // In a Red Star the client draws a field as a mining field only while it holds hydrogen for that player;
        // the others are plain rocks to dock at (ClientAsteroidField.UpdateVisuals).
        public int? hydro { get; init; }
        public bool credit { get; init; }
        // Planet hull in the logic's fixed point (MaxHealth * 10000), and whether the client shows its health bar: only
        // in stars whose level spawns Destroyers (ClientPlanet).
        public int? maxHp { get; init; }
        public bool healthBar { get; init; }
        // The planet's PlanetSize; the client draws its image at PlanetSize / 100 of the prefab's size.
        public int? size { get; init; }
        // A Cerberus base (LogicCerberusStation): its hull and shield at full, its level, attack range and weapons.
        public int? baseHp { get; init; }
        public int? baseShield { get; init; }
        public int? level { get; init; }
        public int? range { get; init; }
        public List<string> weapons { get; init; }
        // The player a Quantum Base takes fire from (LogicCerberusStation.VulnerableToPlayer), as an index into players;
        // null when anyone's fire counts.
        public int? vulnerableTo { get; init; }
        // A Quantum Star member gate's linked player, as an index into players, and whether it gives Quantum boosts in a
        // flare-up. The client shows a member gate only while a player is linked to it (ClientSpaceBuilding.UpdateCorpStarGate).
        public int? member { get; init; }
        public bool? boost { get; init; }
        // Null for an object there from the start. A Quantum Star's bases arrive when the server replaces the whole star
        // at a flare-up's start (LogicCommandServerReplaceSystemData).
        public double? appeared { get; init; }
        public double? gone { get; set; }
    }

    private readonly List<StaticObject> statics;

    // A ship spawner (LogicShipSpawner: a Cerberus wave's ships, or a quantum storm, before they arrive), from when it is
    // first seen until it goes: where it is, its spawn area's radius, when it spawns, and each ship to come as
    // [name, model, scale, x, y], which the client previews at its spawn position (ClientShipSpawner).
    private sealed class Spawner
    {
        public int id { get; init; }
        public int x { get; init; }
        public int y { get; init; }
        public int radius { get; init; }
        public double appeared { get; init; }
        public double spawnsAt { get; init; }
        public double? gone { get; set; }
        public List<object[]> ships { get; init; }
    }

    private readonly List<Spawner> spawners = new List<Spawner>();
    private readonly HashSet<int> spawnerIds = new HashSet<int>();
    private readonly HashSet<int> staticIds;

    public ReplayRecorder(LogicSolarSystem system, int startSubtick, long localPlayerId, string localName = null)
    {
        this.system = system;
        this.startSubtick = startSubtick;
        this.localPlayerId = localPlayerId;
        this.localName = localName;
        flareup = FlareupWindow(system);
        statics = system.SortedStaticObjects.Values.Select(item => Describe(item, null)).ToList();
        staticIds = new HashSet<int>(statics.Select(item => item.id));
    }

    private StaticObject Describe(LogicStaticObject item, double? appeared)
    {
        LogicVector2 position = item.GetPosition();
        LogicAsteroidField field = item as LogicAsteroidField;
        LogicCerberusStation station = item as LogicCerberusStation;
        LogicCerberusStationData stationData = station?.Data as LogicCerberusStationData;
        return new StaticObject
        {
            id = item.ObjectID,
            kind = item.GetType().Name.Replace("Logic", ""),
            name = item.Data?.Name,
            x = position.x,
            y = position.y,
            // A base's prefab under CerberusStations/ (cerberus_stations Model), which render.json's "bases" draws, and a
            // building's under spacebuildings/ (spacebuildings PrefabModel, ClientSpaceBuilding.LoadModel), which its
            // "buildings" draws.
            model = PlanetModel(item) ?? stationData?.Model ?? ((item as LogicSpaceBuilding)?.Data as LogicSpaceBuildingData)?.PrefabModel?.ToLowerInvariant(),
            hydro = field?.HydroQuantityRemainingFP3ForPlayer(localPlayerId) / LogicEconomyManager.FuelFPUnit,
            credit = field?.CreditStats != null,
            maxHp = item is LogicPlanet planet && planet.getPlanetData()?.MaxHealth > 0 ? planet.getPlanetData().MaxHealth * 10000 : null,
            healthBar = item is LogicPlanet && LevelHasDestroyers(system),
            size = (item as LogicPlanet)?.PlanetSize,
            baseHp = stationData?.MaxHP,
            baseShield = stationData?.MaxShield,
            level = stationData?.DisplayLevel,
            range = stationData?.AttackRange,
            weapons = station?.m_lstCustomWeaponModules?.Select(module => module.m_data.Name).ToList(),
            vulnerableTo = station?.VulnerableToPlayer is LogicPlayerInfo target ? Owner(target.PlayerID, target.PlayerID == localPlayerId ? "me" : "player") : null,
            member = MemberGate(item) is LogicQuantumStarIncomingGate { Member: LogicPlayerInfo linked } ? Owner(linked.PlayerID, linked.PlayerID == localPlayerId ? "me" : "player") : null,
            boost = MemberGate(item)?.EnableQuantumBoostsDuringFlareup,
            appeared = appeared,
        };
    }

    // Each area shield in force: [ship id, index into the ship's modules, strength left in percent, 1 while knocked
    // out (DisableShieldTicksRemaining)]. The client drains its strength ring by ShieldLifeRemaining over the module's
    // full strength (ModuleAreaShieldEffect); its radius is the module's effect radius in the ship's "radii".
    private List<int[]> AreaShields()
    {
        List<int[]> rows = new List<int[]>();
        if (AreaShieldsField.GetValue(system) is not SortedList<int, LogicModule> shields)
        {
            return rows;
        }
        foreach (LogicModule module in shields.Values)
        {
            if (module.m_owner is not LogicCapitalShip ship)
            {
                continue;
            }
            int index = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => slot.Module).ToList().IndexOf(module) ?? -1;
            int full = module.m_data.GetShieldStrength(module.ZeroBasedUpgradeLevel, system.GetStarType());
            rows.Add(new[] { ship.ObjectID, index, full > 0 ? (int)Math.Round(100.0 * module.ShieldLifeRemaining / full) : 0, module.DisableShieldTicksRemaining > 0 ? 1 : 0 });
        }
        return rows;
    }

    private void TrackHidden()
    {
        foreach (LogicSector sector in system.HexGrid.Sectors.Where(sector => sector != null))
        {
            bool isHidden = !sector.IsVisibleByPlayer(localPlayerId);
            HiddenSpan open = hidden.FirstOrDefault(span => span.to == null && span.q == sector.q && span.r == sector.r);
            if (isHidden && open == null)
            {
                hidden.Add(new HiddenSpan { q = sector.q, r = sector.r, from = Seconds });
            }
            else if (!isHidden && open != null)
            {
                open.to = Seconds;
            }
        }
    }

    private LogicQuantumStarIncomingGate MemberGate(LogicStaticObject item) =>
        system.QuantumStar?.CachedGatesByObjectID != null && system.QuantumStar.CachedGatesByObjectID.TryGetValue(item.ObjectID, out LogicQuantumStarIncomingGate gate) ? gate : null;

    private static bool LevelHasDestroyers(LogicSolarSystem system)
    {
        try
        {
            List<int> destroyers = system.GetSolarSystemGenData()?.DestroyersToSpawn;
            return destroyers != null && system.SolarSystemGenLevel < destroyers.Count && destroyers[system.SolarSystemGenLevel] > 0;
        }
        catch (Exception)
        {
            return false;
        }
    }

    public string Title { get; set; }

    private static double[] FlareupWindow(LogicSolarSystem system)
    {
        LogicQuantumStarInstanceData quantum = system.QuantumStar;
        double ticks = LogicTime.CONST_TicksPerSecond;
        if (quantum == null)
        {
            return null;
        }
        if (quantum.IsInFlareup())
        {
            return new[] { 0, quantum.TicksRemainingUntilDarkNebulaAreaIsConcealed / ticks };
        }
        if (quantum.TicksRemainingUntilDarkNebulaAreaIsRevealed > 0)
        {
            double start = quantum.TicksRemainingUntilDarkNebulaAreaIsRevealed / ticks;
            return new[] { start, start + LogicDataTables.Instance.Globals.DNExpeditionTime };
        }
        return null;
    }

    internal static string PlanetModel(LogicStaticObject item)
    {
        string[] models = (item as LogicPlanet)?.getPlanetData()?.AppearanceModels;
        if (models == null || models.Length == 0)
        {
            return null;
        }
        int variation = ((LogicPlanet)item).AppearanceVariation;
        return models[variation < models.Length ? variation : 0].ToLowerInvariant();
    }

    // A short name shown after the ship's own, such as "1" to tell a player's Battleships apart.
    public void Label(int shipId, string label) => labels[shipId] = label;

    // A destroyed Quantum Star base sends one effect to each member gate whose first eligible artifact it turned Quantum
    // (LogicCerberusStation.DestroyObject, through the star's listener): where the base was and the receiving gate.
    public void QSBaseDestroyed(LogicVector2 basePosition, LogicStaticObject gate)
    {
        events.Add(new { t = Seconds, kind = "qsArtifact", x = basePosition.x, y = basePosition.y, gate = gate.ObjectID });
    }

    private double Seconds => Math.Round((system.CurrentSubtick - startSubtick) / (double)LogicTime.CONST_TicksPerSecond, 2);

    // Cerberus and the Blue Star bot both have owner 0, so the kind is part of the key.
    private int Owner(long playerId, string kind)
    {
        string key = $"{playerId}:{kind}";
        if (ownerIndex.TryGetValue(key, out int index))
        {
            return index;
        }
        string name = kind switch
        {
            "me" when localName != null => localName,
            "cerberus" => "Cerberus",
            "bot" => "Blue Star bot",
            _ => system.m_lstAllPlayersInThisSystem.TryGetValue(playerId, out var info) && !string.IsNullOrEmpty(info.PlayerName) ? info.PlayerName : $"player {playerId}",
        };
        index = players.Count;
        ownerIndex[key] = index;
        players.Add(new { name, kind });
        return index;
    }

    private string Kind(LogicGameObject owned, string dataName)
    {
        if (owned.OwnerPlayerId == 0)
        {
            return dataName == "BlueStarBot" ? "bot" : "cerberus";
        }
        return owned.OwnerPlayerId == localPlayerId ? "me" : "player";
    }

    public void Sample()
    {
        Turn();
        TrackRockets();
        if ((system.CurrentSubtick - startSubtick) % FrameTicks != 0)
        {
            return;
        }
        // What the weapons draw this frame (ShipFire, StationFire).
        List<int[]> fire = new List<int[]>();
        List<int[]> shipRows = new List<int[]>();
        foreach (LogicCapitalShip ship in system.SortedShips.Values)
        {
            LogicCapitalShipData data = ship.GetCapitalShipData();
            if (!ships.ContainsKey(ship.ObjectID))
            {
                shipOrder.Add(ship.ObjectID);
                int level = Math.Max(0, ship.ShipUpgradeLevel);
                ships[ship.ObjectID] = new
                {
                    name = data.Name,
                    level = ship.ShipUpgradeLevel + 1,
                    owner = Owner(ship.OwnerPlayerId, Kind(ship, data.Name)),
                    model = data.Models.Count > 0 ? data.Models[Math.Min(level, data.Models.Count - 1)] : null,
                    scale = data.ModelScale,
                    drone = data.IsDrone,
                    maxHp = ship.MaxHP,
                    maxShield = ShieldMax(ship),
                    range = WeaponRange(ship),
                    modules = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => slot.Module.m_data.Name).ToList(),
                    timers = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => ModuleTimes(slot.Module)).ToList(),
                    // Per module: its effect radius (ClientObject.CreateModuleFX scales its effects to it), the threat circle
                    // it shows while charging and that circle's radius, and whether it draws a line to its target then
                    // (ClientCapitalShip.NotifyModuleInPrep).
                    radii = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => slot.Module.m_data.GetEffectRadius(slot.Module.ZeroBasedUpgradeLevel, system, slot.Module.LightUpgradeLevel)).ToList(),
                    levels = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => slot.Module.ZeroBasedUpgradeLevel + 1).ToList(),
                    threats = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => Threat(slot.Module)).ToList(),
                    lines = ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => DrawsTargetLine(slot.Module.m_data)).ToList(),
                    label = labels.TryGetValue(ship.ObjectID, out string label) ? label : null,
                    // The sector a Bomber fires at; the client marks it and its six neighbours as covered.
                    bound = ship.AIHandler is LogicBomberAIHandler bomber && bomber.GetCenterSectorToFireAt() is LogicSector bound ? new[] { bound.q, bound.r } : null,
                    blast = BlastRadius(ship),
                };
            }
            LogicModule shield = ship.GetInstalledShieldModule();
            int flags = (ship.IsDisabled() ? FlagDisabled : 0) | (ship.client_IsSolitudeActive() ? FlagSolitude : 0) | (ship.IsStealthed() ? FlagStealthed : 0)
                | (shield != null && shield.DisableShieldTicksRemaining > 0 ? FlagShieldDown : 0) | (ship.IsInvulnerable() ? FlagInvulnerable : 0);
            LogicVector2 position = ship.GetPosition();
            // Alpha Shield's strength is a fixed 999999 that damage never lowers (LogicModule.ApplyDamageToShield), so its row
            // carries 0; whether it is in effect is its module's effect timer in the frame's module rows.
            int shieldLeft = shield == null || shield.m_data.IsAlphaShield ? 0 : shield.ShieldLifeRemaining;
            List<int[]> shots = ShipFire(ship);
            fire.AddRange(shots);
            shipRows.Add(new[] { ship.ObjectID, position.x, position.y, ship.CurrentHP, shieldLeft, flags, shots.Count > 0 && shots[0][3] == -1 ? shots[0][1] : -1 }.Concat(Route(ship)).ToArray());
        }
        List<int[]> moduleRows = new List<int[]>();
        foreach (LogicCapitalShip ship in system.SortedShips.Values)
        {
            int index = 0;
            foreach (LogicModule module in ship.ModuleSlots?.Where(slot => slot.Module != null).Select(slot => slot.Module) ?? Enumerable.Empty<LogicModule>())
            {
                if (module.ActivationPrepTicksRemaining > 0 || module.ActiveEffectTimer > 0 || module.ActivateCooldownTimer > 0)
                {
                    int[] row = { ship.ObjectID, index, module.ActivationPrepTicksRemaining, module.ActiveEffectTimer, module.ActivateCooldownTimer };
                    LogicVector2? target = module.ActivationPrepTicksRemaining > 0 && DrawsTargetLine(module.m_data) ? PrepTarget(module) : null;
                    moduleRows.Add(target is LogicVector2 at ? row.Concat(new[] { at.x, at.y }).ToArray() : row);
                }
                index++;
            }
        }
        List<object[]> rockets = new List<object[]>();
        foreach (LogicProjectile rocket in system.SortedProjectiles.Values)
        {
            LogicVector2 position = rocket.GetPosition();
            // Health and its full value as ClientProjectile.UpdateHealthBar takes it: the level's HP, or the health if higher.
            int full = Math.Max(rocket.GetProjectileData()?.GetHP(rocket.m_projectileLevel, system.GetStarType()) ?? 0, rocket.m_health);
            rockets.Add(new object[] { rocket.ObjectID, rocket.GetProjectileData()?.Name, position.x, position.y, Owner(rocket.OwnerPlayerId, rocket.OwnerIsBlueStarBot ? "bot" : Kind(rocket, null)), rocket.m_health, full });
            TrackLanding(rocket);
        }
        foreach (StaticObject item in statics.Where(item => item.gone == null && system.GetStaticObjectByObjectId(item.id) == null))
        {
            item.gone = Seconds;
        }
        foreach (LogicStaticObject item in system.SortedStaticObjects.Values.Where(item => !staticIds.Contains(item.ObjectID)).ToList())
        {
            statics.Add(Describe(item, Seconds));
            staticIds.Add(item.ObjectID);
        }
        foreach (Spawner spawner in spawners.Where(spawner => spawner.gone == null && !system.AllObjects.ContainsKey(spawner.id)))
        {
            spawner.gone = Seconds;
        }
        foreach (LogicShipSpawner spawner in system.AllObjects.Values.OfType<LogicShipSpawner>().Where(found => !spawnerIds.Contains(found.ObjectID)).ToList())
        {
            LogicVector2 at = spawner.GetPosition();
            List<object[]> coming = new List<object[]>();
            for (int i = 0; i < (spawner.ShipsToSpawn?.Count ?? 0); i++)
            {
                LogicCapitalShipData data = spawner.ShipsToSpawn[i];
                LogicVector2 place = i < (spawner.SpawnPositions?.Count ?? 0) ? spawner.SpawnPositions[i] : at;
                coming.Add(new object[] { data.Name, data.Models.Count > 0 ? data.Models[0] : null, data.ModelScale, place.x, place.y });
            }
            spawners.Add(new Spawner
            {
                id = spawner.ObjectID, x = at.x, y = at.y, radius = spawner.m_maxRadius, appeared = Seconds,
                spawnsAt = Math.Round(Seconds + spawner.TicksRemainingForSpawn / (double)LogicTime.CONST_TicksPerSecond, 2), ships = coming,
            });
            spawnerIds.Add(spawner.ObjectID);
        }
        LogicBlueStarMissionStats blueStar = system.BlueStarStats;
        int[] zone = blueStar == null ? null : new[] { blueStar.GetCurrentKillRadius(), blueStar.m_periodTimer / LogicTime.CONST_TicksPerSecond, blueStar.KillRadiusReductionPerPeriod };
        // Damaged planets only; a planet missing here is at full hull.
        List<int[]> planets = system.SortedStaticObjects.Values.OfType<LogicPlanet>()
            .Where(planet => planet.getPlanetData()?.MaxHealth > 0 && planet.m_healthFP < planet.getPlanetData().MaxHealth * 10000)
            .Select(planet => new[] { planet.ObjectID, planet.m_healthFP }).ToList();
        // Cerberus bases: [id, hull, shield, then the ids of what its weapons are firing at, as its fire rows have them].
        List<int[]> bases = new List<int[]>();
        foreach (LogicCerberusStation station in system.SortedStaticObjects.Values.OfType<LogicCerberusStation>())
        {
            List<int[]> shots = StationFire(station);
            fire.AddRange(shots);
            bases.Add(new[] { station.ObjectID, station.m_hp, station.m_shield }.Concat(shots.Select(shot => shot[1]).Distinct()).ToArray());
        }
        List<int[]> shields = AreaShields();
        TrackHidden();
        frameTimes.Add(Seconds);
        frames.Add(new { t = Seconds, ships = shipRows, rockets, zone, planets = planets.Count > 0 ? planets : null, modules = moduleRows.Count > 0 ? moduleRows : null, fire = fire.Count > 0 ? fire : null,
            headings = system.SortedShips.Values.Select(ship => new[] { ship.ObjectID, (int)Math.Round(headings.TryGetValue(ship.ObjectID, out float heading) ? heading : 35f) }).ToList(),
            bases = bases.Count > 0 ? bases : null, shields = shields.Count > 0 ? shields : null });
    }

    // The modules that draw a line to their target while charging (ClientCapitalShip.NotifyModuleInPrep).
    private static bool DrawsTargetLine(LogicModuleData data) => data.IsTeleport || data.IsDispatch() || data.IsLeap || data.IsDestiny;

    // Where a charging module's line goes, as NotifyModuleInPrep finds it: a static target's dock, Leap's move target,
    // else the activation position; none for a Leap without a target or a module with no position.
    private LogicVector2? PrepTarget(LogicModule module)
    {
        LogicGameObject target = system.GetGameObjectById(module.ActivationTargetId);
        if (target == null && (module.m_data.IsLeap || module.ActivationPosition.x == 0 && module.ActivationPosition.y == 0))
        {
            return null;
        }
        LogicVector2 at = module.ActivationPosition;
        if (module.m_data.IsLeap && target != null)
        {
            at = system.GetStaticObjectByObjectId(module.LeapGetStaticObjectMoveTarget())?.GetDockPosition(0) ?? target.GetPosition();
        }
        if (target is LogicStaticObject dock)
        {
            at = dock.GetDockPosition(0);
        }
        return at;
    }

    // The threat circle a module shows while charging, and its radius: Destiny's and Vengeance's (AutoActivateHealth) round
    // the ship at the effect radius, Leap's and Dispatch's at the target at their area's radius; null for any other.
    private object Threat(LogicModule module)
    {
        LogicModuleData data = module.m_data;
        int radius = data.GetEffectRadius(module.ZeroBasedUpgradeLevel, system, module.LightUpgradeLevel);
        if (data.IsTeleport)
        {
            return null;
        }
        if (data.IsDestiny)
        {
            return new { kind = "destiny", radius };
        }
        if (data.IsLeap)
        {
            return new { kind = "leap", radius = data.LeapAOERange };
        }
        if (data.IsDispatch())
        {
            return new { kind = "dispatch", radius = data.WSDispatchAOERange };
        }
        return data.AutoActivateHealth > 0 ? new { kind = "vengeance", radius } : null;
    }

    // A module's full activation prep, effect and cooldown in ticks, the totals ModuleButton2 fills its bar against.
    // The frame rows in "modules" hold what is left of each: [ship id, index into the ship's modules, prep, effect,
    // cooldown], for modules with any of the three running. The cooldown starts at activation, so it runs alongside
    // the prep and the effect.
    private int[] ModuleTimes(LogicModule module)
    {
        int level = module.ZeroBasedUpgradeLevel;
        LogicModuleQuantumStatus quantum = module.GetQuantumData();
        return new[]
        {
            module.m_data.GetSimpleActivationPrepInSeconds(system, level) * LogicTime.TicksPerSecond,
            module.m_data.GetEffectDurationx10(level, system, quantum) * LogicTime.TicksPerSecond / 10,
            module.m_data.GetActivationDelay(level, system, quantum) * LogicTime.TicksPerSecond,
        };
    }

    // A ship's route, appended to its frame row when it has waypoints: the ticks until it departs (-1 once moving),
    // the travel time the client prints on the first leg while it waits (MoveDisplayTimesPaddingInSec plus the rough
    // estimate, as ClientCapitalShip shows it; 0 when not waiting), then the x and y of each point the route passes.
    // A tick of the client's heading for each ship (ClientCapitalShip.Update and Refresh): it aims along the first leg of
    // the ship's route, from where it stands or is docked to the route's next point (RouteSegment.GetTravelAngle, whole
    // degrees); an orbiting ship faces along its orbit at once (CircularRouteIndicator.GetTravelAngle); a ship with no
    // route aims at 35 degrees. It turns toward that at 600 degrees a second (Mathf.MoveTowardsAngle, snapping within
    // half a degree), and a ship first seen starts facing its route, or 35 degrees (SnapToTargetAngle). Call once a tick.
    private void Turn()
    {
        const float turnPerTick = 600f / LogicTime.CONST_TicksPerSecond;
        HashSet<int> present = new HashSet<int>();
        foreach (LogicCapitalShip ship in system.SortedShips.Values)
        {
            present.Add(ship.ObjectID);
            LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
            float target = 35f;
            bool orbit = travel?.m_customMovement != null;
            if (orbit)
            {
                target = 90 + travel.m_customMovement.CurrentAngle / 10000;
            }
            else if (travel != null && travel.m_waypoints.Count > 0)
            {
                LogicVector2 from = ship.GetDockedRootPosition();
                LogicVector2 to = travel.m_waypoints[0].NextPosition;
                target = (int)(Math.Atan2(to.y - from.y, to.x - from.x) * 180 / Math.PI);
            }
            if (!headings.TryGetValue(ship.ObjectID, out float current) || orbit)
            {
                headings[ship.ObjectID] = target;
                continue;
            }
            float delta = ((target - current) % 360 + 540) % 360 - 180;
            headings[ship.ObjectID] = Math.Abs(delta) <= turnPerTick || Math.Abs(delta) < 0.5f ? target : current + Math.Sign(delta) * turnPerTick;
        }
        foreach (int id in headings.Keys.Where(id => !present.Contains(id)).ToList())
        {
            headings.Remove(id);
        }
    }

    private void TrackLanding(LogicProjectile rocket)
    {
        List<LogicWaypoint> waypoints = rocket.GetWaypointTravelComponent()?.m_waypoints;
        LogicProjectileData data = rocket.GetProjectileData();
        if (waypoints == null || waypoints.Count == 0 || data == null || rocket.SingleTargetObjectID != -1)
        {
            return;
        }
        LogicVector2 landing = waypoints[waypoints.Count - 1].FinalPosition;
        if (!rocketPaths.TryGetValue(rocket.ObjectID, out RocketPath path))
        {
            int level = rocket.m_projectileLevel;
            bool disables = level < data.DisableTime?.Count && data.DisableTime[level] > 0;
            path = new RocketPath { area = !disables && level < data.DamageRange?.Count ? data.DamageRange[level] : null };
            rocketPaths[rocket.ObjectID] = path;
        }
        object[] last = path.to.Count > 0 ? path.to[^1] : null;
        if (last == null || (int)last[1] != landing.x || (int)last[2] != landing.y)
        {
            path.to.Add(new object[] { Seconds, landing.x, landing.y });
        }
    }

    // A rocket's end as the client shows it (LogicProjectile.DestroyProjectile): one that lands plays its ImpactFX and,
    // when it deals area damage (not a dart's single target, nor a rocket that disables), the area ring at its
    // DamageRange (OnAreaDamageApplied, GenericAOEIndicator); one shot down plays its DestroyedFX and the ring at its
    // DamageRangeWhenNeutralized when it still deals damage then. A rocket is taken as shot down when its health is
    // gone, or when it is a dart whose target went before it arrived. Each end is an event of kind "rocket": the effect
    // (a Resources path, lower case), where, the ring's radius or null, and the owner. Call once a tick.
    private void TrackRockets()
    {
        HashSet<int> present = new HashSet<int>();
        foreach (LogicProjectile rocket in system.SortedProjectiles.Values)
        {
            present.Add(rocket.ObjectID);
            rocketsSeen[rocket.ObjectID] = rocket;
        }
        foreach (int id in rocketsSeen.Keys.Where(id => !present.Contains(id)).OrderBy(id => id).ToList())
        {
            LogicProjectile rocket = rocketsSeen[id];
            rocketsSeen.Remove(id);
            LogicProjectileData data = rocket.GetProjectileData();
            if (data == null || RocketExploded?.GetValue(rocket) is not true)
            {
                continue;
            }
            int level = rocket.m_projectileLevel;
            bool dartMissed = rocket.SingleTargetObjectID != -1 && system.GetGameObjectById(rocket.SingleTargetObjectID) == null
                && rocket.GetWaypointTravelComponent()?.m_waypoints.Count > 0;
            bool landed = rocket.m_health > 0 && !dartMissed;
            int? area = landed
                ? rocket.SingleTargetObjectID == -1 && !(level < data.DisableTime?.Count && data.DisableTime[level] > 0) && level < data.DamageRange?.Count ? data.DamageRange[level] : null
                : data.GetDamageWhenNeutralized(level, system) > 0 && level < data.DamageRangeWhenNeutralized?.Count && data.DamageRangeWhenNeutralized[level] > 0 ? data.DamageRangeWhenNeutralized[level] : null;
            LogicVector2 position = rocket.GetPosition();
            events.Add(new
            {
                t = Seconds,
                kind = "rocket",
                rocket = id,
                fx = (landed ? data.ImpactFX : data.DestroyedFX)?.ToLowerInvariant(),
                x = position.x,
                y = position.y,
                area,
                owner = Owner(rocket.OwnerPlayerId, rocket.OwnerIsBlueStarBot ? "bot" : Kind(rocket, null)),
            });
        }
    }

    private static IEnumerable<int> Route(LogicCapitalShip ship)
    {
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        if (travel == null || travel.m_waypoints.Count == 0)
        {
            return Array.Empty<int>();
        }
        bool waiting = travel.IsPreparingToDepart();
        List<int> row = new List<int> { waiting ? travel.GetRemainingTicksToDepart() : -1, 0 };
        LogicWaypoint first = travel.m_waypoints[0];
        if (waiting)
        {
            int distance = LogicVector2.distance(ship.GetPosition(), first.NextPosition);
            row[1] = LogicClientGlobals.MoveDisplayTimesPaddingInSec + ship.GetRoughEstimatedTimeToTravelDistanceInSeconds(distance, first.FinalWaypointObjectId);
        }
        row.Add(first.NextPosition.x);
        row.Add(first.NextPosition.y);
        foreach (LogicWaypoint waypoint in travel.m_waypoints)
        {
            if (waypoint.FinalPosition.x != row[^2] || waypoint.FinalPosition.y != row[^1])
            {
                row.Add(waypoint.FinalPosition.x);
                row.Add(waypoint.FinalPosition.y);
            }
        }
        return row;
    }

    // The Resources/Stars prefab the client draws the star with, picked as ClientStar.CreateStar picks it for Red and
    // Blue Stars: a Red Star's appearance by level, any other star's first.
    // The star's prefab under Stars/, as ClientStar.CreateStar picks it: a Red Star's by its level, a home star's by its
    // appearance, or the Globals PlatinumStars entry its PlatinumStarIndex names (ClientSolarSystem.OnStarCreated).
    private static string StarModel(LogicSolarSystem system)
    {
        string[] models = (system.m_star?.Data as LogicStarData)?.AppearanceModels;
        if (models == null || models.Length == 0)
        {
            return null;
        }
        if (system.IsRedStar())
        {
            return models[Math.Clamp(system.SolarSystemGenLevel, 0, models.Length - 1)];
        }
        if (system.IsYellowStar() && models.Length > 1)
        {
            string[] platinum = LogicDataTables.Instance.Globals.PlatinumStars;
            if (system.PlatinumStarIndex >= 0 && platinum != null && system.PlatinumStarIndex < platinum.Length)
            {
                return platinum[system.PlatinumStarIndex];
            }
            int appearance = system.m_star.Appearance;
            return appearance >= 0 && appearance < models.Length ? models[appearance] : models[0];
        }
        return models[0];
    }

    // The damage radius of a ship that blows up when destroyed (a Destroyer), or null.
    private int? BlastRadius(LogicCapitalShip ship)
    {
        List<int> radii = ship.ModuleSlots?.Select(slot => slot.Module)
            .Where(module => module != null && module.m_data.ApplyAOEDamageOnDestroy)
            .Select(module => module.m_data.GetEffectRadius(module.ZeroBasedUpgradeLevel, system, module.LightUpgradeLevel)).ToList();
        return radii == null || radii.Count == 0 ? null : radii.Max();
    }

    // Each frame's fire rows are [shooter, target, ticks, weapon] for what the client draws (ClientCapitalShip.Refresh,
    // ClientCerberusStation.UpdateWeaponEffect): ticks is how long the bullet in flight has before it lands, for a
    // "bullets" weapon, else -1; weapon is a base's weapon index, -1 for a ship's weapon and -2 for a Destroyer's beam to
    // the planet it is docked at.
    // - a Destroyer draws only that beam, while docked and not disabled (UpdateDestroyerWeaponEffect)
    // - "beam" and "chainray" weapons draw a beam to each target (WeaponFxManager.UpdateMultiWeapons); a chain ray linked
    //   to an ally draws one beam to it
    // - "bullets" weapons fire one bullet a target every damage frame, landing a damage frame later
    //   (LogicCombatComponent.ReduceFrameCounterForTarget, OnProjectileFired)
    // - "projectile" weapons draw nothing; their rockets and darts are objects of their own. "pulse" weapons draw their
    //   activation effect at each pulse, which the module timers carry.
    // Targets are the combat component's that are still valid and in range (client_AddAllValidTargets), and nothing is
    // drawn while the shooter is disabled or setting up. The weapon module's own target (LogicModule.m_targetId) is the
    // last one it damaged and outlives the shooting: a disabled ship returns before clearing it, and a ramping laser
    // keeps it through its grace time.
    private static List<int[]> ShipFire(LogicCapitalShip ship)
    {
        List<int[]> rows = new List<int[]>();
        if (ship.IsDisabled() || ship.IsDoingSetup())
        {
            return rows;
        }
        if (ship.Data == LogicDataTables.Instance.GetBaseDestroyer() || ship.Data == LogicDataTables.Instance.GetDarkDestroyer())
        {
            if (ship.DockedObjectID != -1)
            {
                rows.Add(new[] { ship.ObjectID, ship.DockedObjectID, -1, -2 });
            }
            return rows;
        }
        LogicModule weapon = ship.GetWeaponModule(-1);
        if (weapon == null || weapon.m_data.IsProjectileWeapon || weapon.m_data.IsPulse)
        {
            return rows;
        }
        int linked = weapon.m_linkInfo?.OutgoingLinkedWeaponTargetID ?? -1;
        if (linked != -1)
        {
            rows.Add(new[] { ship.ObjectID, linked, -1, -1 });
            return rows;
        }
        AddWeaponFire(rows, ship.ObjectID, weapon, ship.GetLogicComponent<LogicCombatComponent>(), ship.DockedObjectID, -1);
        return rows;
    }

    // A base with fitted weapons targets with each weapon's own combat component; one without fires the table's DPS at
    // a single target (LogicCerberusStation.UpdateCombat).
    private static List<int[]> StationFire(LogicCerberusStation station)
    {
        List<int[]> rows = new List<int[]>();
        if (station.IsDisabled())
        {
            return rows;
        }
        if (station.m_lstCustomWeaponsCombatComponents == null)
        {
            // A base without fitted weapons streams bullets at its one target (ClientCerberusStation.UpdateBullets).
            if (station.TargetId != -1)
            {
                rows.Add(new[] { station.ObjectID, station.TargetId, -1, -1 });
            }
            return rows;
        }
        for (int index = 0; index < station.m_lstCustomWeaponsCombatComponents.Count; index++)
        {
            LogicModule weapon = station.m_lstCustomWeaponModules?[index];
            if (weapon != null && !weapon.m_data.IsProjectileWeapon && !weapon.m_data.IsPulse)
            {
                AddWeaponFire(rows, station.ObjectID, weapon, station.m_lstCustomWeaponsCombatComponents[index], -1, index);
            }
        }
        return rows;
    }

    private static void AddWeaponFire(List<int[]> rows, int shooter, LogicModule weapon, LogicCombatComponent combat, int dockedObjectId, int weaponIndex)
    {
        if (combat == null)
        {
            return;
        }
        List<LogicGameObject> targets = new List<LogicGameObject>();
        combat.client_AddAllValidTargets(targets, dockedObjectId);
        foreach (LogicGameObject target in targets)
        {
            int ticks = -1;
            if (weapon.m_data.derived_ShowLogicSyncedProjectileOnClient)
            {
                int slot = combat.TargetIds?.IndexOf(target.ObjectID) ?? -1;
                int counter = slot >= 0 && combat.FrameCountersPerTarget != null && slot < combat.FrameCountersPerTarget.Count ? combat.FrameCountersPerTarget[slot] : int.MaxValue;
                // The counter reads int.MaxValue from the tick the bullet lands until the next is fired.
                ticks = counter == int.MaxValue ? 0 : counter;
            }
            rows.Add(new[] { shooter, target.ObjectID, ticks, weaponIndex });
        }
    }

    // The longest reach of the ship's weapon modules, as the client's attack range ring shows it; null for none.
    private int? WeaponRange(LogicCapitalShip ship)
    {
        List<int> ranges = ship.ModuleSlots?.Where(slot => slot.SlotType == LogicModuleData.ModuleSlotType.Weapon && slot.Module != null)
            .Select(slot => LogicCombatComponent.GetWeaponRange(slot.Module, system)).Where(range => range > 0).ToList();
        return ranges == null || ranges.Count == 0 ? null : ranges.Max();
    }

    private int ShieldMax(LogicCapitalShip ship)
    {
        LogicModule shield = ship.GetInstalledShieldModule();
        return shield == null || shield.m_data.IsAlphaShield ? 0 : shield.m_data.GetShieldStrength(shield.ZeroBasedUpgradeLevel, system.GetStarType());
    }

    // Called just before the command's tick runs, while the ship and module it names still exist.
    public void Command(LogicCommand command, bool ran)
    {
        int? fleetId = IntField(command, "m_fleetId");
        int? moduleId = IntField(command, "m_moduleId");
        LogicCapitalShip ship = fleetId == null ? null : system.GetCapitalShipByObjectId(fleetId.Value);
        events.Add(new
        {
            t = Seconds,
            kind = "command",
            command = CommandName(command),
            owner = command.m_playerId == 0 ? (int?)null : Owner(command.m_playerId, command.m_playerId == localPlayerId ? "me" : "player"),
            ship = fleetId,
            module = moduleId == null ? null : ship?.FindModule(moduleId.Value)?.m_data.Name,
            ran,
        });
    }

    // LogicCommandActivateModule, LogicSetStaticObjectWaypointCommand and similar, without the Logic and Command parts.
    private static string CommandName(LogicCommand command)
    {
        string name = command.GetType().Name;
        name = name.StartsWith("Logic") ? name.Substring(5) : name;
        name = name.StartsWith("Command") ? name.Substring(7) : name;
        return name.EndsWith("Command") ? name.Substring(0, name.Length - 7) : name;
    }

    // Losses for callers that do not track them themselves: call once a tick. Ships lost on the same tick are listed by
    // id, so a run rewound to a mark (whose table of ships has a different history) lists them as a fresh run does.
    public void Track()
    {
        HashSet<int> seen = new HashSet<int>();
        foreach (LogicCapitalShip ship in system.SortedShips.Values)
        {
            seen.Add(ship.ObjectID);
            lastDamagers[ship.ObjectID] = ship.LastDamagerPlayerId;
        }
        foreach (int id in lastDamagers.Keys.Where(id => !seen.Contains(id)).OrderBy(id => id).ToList())
        {
            Lost(id, lastDamagers[id]);
            lastDamagers.Remove(id);
        }
    }

    public void Module(int shipId, string module)
    {
        events.Add(new { t = Seconds, kind = "command", command = "ActivateModule", owner = Owner(localPlayerId, "me"), ship = shipId, module, ran = true });
    }

    // When the star went supernova (seconds), for the viewer's explosion; null when it did not.
    private double? supernova;
    // Area shields (Phoenix Shield and the like) are the star's internal list of shield modules in force.
    private static readonly FieldInfo AreaShieldsField = typeof(LogicSolarSystem).GetField("m_lstSortedAreaShields", BindingFlags.Instance | BindingFlags.NonPublic)
        ?? throw new MissingFieldException("LogicSolarSystem.m_lstSortedAreaShields");
    // Each stretch a sector was hidden from the local player (not LogicSector.IsVisibleByPlayer): the client fills it
    // and hides what is in it (ClientSector.RefreshFillColor). To is null while it is still hidden.
    public sealed class HiddenSpan
    {
        public int q, r;
        public double from;
        public double? to;
        public HiddenSpan Copy() => (HiddenSpan)MemberwiseClone();
    }
    private List<HiddenSpan> hidden = new List<HiddenSpan>();
    // A Quantum Star's flare-up in seconds of the replay, [start, end], from its Quantum Star data when recording
    // starts; null for any other star, or a Quantum Star with no flare-up due.
    private readonly double[] flareup;

    public void Supernova() => supernova ??= Seconds;

    // What the recorder holds at one point of a run, for Rewind to go back to.
    public sealed class Mark
    {
        public int Frames, Events, Ships, Players, Statics, Spawners;
        public Dictionary<int, double?> SpawnerGone;
        public Dictionary<int, long> LastDamagers;
        public Dictionary<int, float> Headings;
        public Dictionary<int, double?> Gone;
        public double? Supernova;
        public List<HiddenSpan> Hidden;
        public Dictionary<int, RocketPath> RocketPaths;
    }

    public Mark Save() => new Mark
    {
        Frames = frames.Count,
        Events = events.Count,
        Ships = shipOrder.Count,
        Players = players.Count,
        Statics = statics.Count,
        Spawners = spawners.Count,
        SpawnerGone = spawners.ToDictionary(spawner => spawner.id, spawner => spawner.gone),
        LastDamagers = new Dictionary<int, long>(lastDamagers),
        Headings = new Dictionary<int, float>(headings),
        Gone = statics.ToDictionary(item => item.id, item => item.gone),
        Supernova = supernova,
        Hidden = hidden.Select(span => span.Copy()).ToList(),
        RocketPaths = rocketPaths.ToDictionary(pair => pair.Key, pair => pair.Value.Copy()),
    };

    // Goes back to a mark taken earlier in the run, recording from then on from this star: a copy of the run's star
    // loaded from its save at that point. Ships first seen after the mark are forgotten, since the replayed run can
    // give their ids to other ships.
    public void Rewind(LogicSolarSystem reloaded, Mark mark)
    {
        system = reloaded;
        frames.RemoveRange(mark.Frames, frames.Count - mark.Frames);
        frameTimes.RemoveRange(mark.Frames, frameTimes.Count - mark.Frames);
        events.RemoveRange(mark.Events, events.Count - mark.Events);
        foreach (int id in shipOrder.Skip(mark.Ships))
        {
            ships.Remove(id);
        }
        shipOrder.RemoveRange(mark.Ships, shipOrder.Count - mark.Ships);
        players.RemoveRange(mark.Players, players.Count - mark.Players);
        foreach (string key in ownerIndex.Where(pair => pair.Value >= mark.Players).Select(pair => pair.Key).ToList())
        {
            ownerIndex.Remove(key);
        }
        lastDamagers.Clear();
        foreach ((int id, long damager) in mark.LastDamagers)
        {
            lastDamagers[id] = damager;
        }
        foreach (StaticObject item in statics.Skip(mark.Statics))
        {
            staticIds.Remove(item.id);
        }
        statics.RemoveRange(mark.Statics, statics.Count - mark.Statics);
        foreach (Spawner spawner in spawners.Skip(mark.Spawners))
        {
            spawnerIds.Remove(spawner.id);
        }
        spawners.RemoveRange(mark.Spawners, spawners.Count - mark.Spawners);
        foreach (Spawner spawner in spawners)
        {
            spawner.gone = mark.SpawnerGone.TryGetValue(spawner.id, out double? gone) ? gone : null;
        }
        foreach (StaticObject item in statics)
        {
            item.gone = mark.Gone.TryGetValue(item.id, out double? gone) ? gone : null;
        }
        headings.Clear();
        foreach ((int id, float heading) in mark.Headings)
        {
            headings[id] = heading;
        }
        rocketsSeen.Clear();
        rocketPaths.Clear();
        foreach ((int id, RocketPath path) in mark.RocketPaths)
        {
            rocketPaths[id] = path.Copy();
        }
        foreach (LogicProjectile rocket in reloaded.SortedProjectiles.Values)
        {
            rocketsSeen[rocket.ObjectID] = rocket;
        }
        supernova = mark.Supernova;
        hidden = mark.Hidden.Select(span => span.Copy()).ToList();
    }

    // Forgets the frames before a time, keeping the last one, so a recorder left running (a live view of a
    // home star) holds a window of the latest frames. Marks taken before it count frames that are
    // gone, so a recorder that rewinds never calls this.
    public void KeepFramesFrom(double seconds)
    {
        int drop = Math.Min(frameTimes.FindIndex(time => time >= seconds) is int first and >= 0 ? first : frameTimes.Count, frames.Count - 1);
        if (drop > 0)
        {
            frames.RemoveRange(0, drop);
            frameTimes.RemoveRange(0, drop);
        }
    }

    // The replay's clock: seconds since recording started.
    public double Now => Seconds;

    public void Note(int? shipId, string text)
    {
        events.Add(new { t = Seconds, kind = "note", ship = shipId, text });
    }

    public void Lost(int shipId, long lastDamager)
    {
        events.Add(new { t = Seconds, kind = "lost", ship = shipId, by = lastDamager == 0 ? (int?)null : Owner(lastDamager, lastDamager == localPlayerId ? "me" : "player") });
    }

    private static int? IntField(LogicCommand command, string name)
    {
        for (Type type = command.GetType(); type != null && type != typeof(object); type = type.BaseType)
        {
            FieldInfo field = type.GetField(name, BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);
            if (field != null && field.GetValue(command) is int value)
            {
                return value;
            }
        }
        return null;
    }

    // A Red Star sector's planet level, or null; a sector whose first body is a moon has none.
    private static int? PlanetLevel(LogicSector sector)
    {
        if (sector.SortedPlanetsAndMoons.Count == 0)
        {
            return null;
        }
        try
        {
            int level = sector.GetSectorRSPlanetLevel();
            return level > 0 ? level : null;
        }
        catch (Exception)
        {
            return null;
        }
    }

    public void Write(string path, long starId)
    {
        File.WriteAllText(path, Json(starId));
    }

    // The replay as Write saves it, as text.
    public string Json(long starId)
    {
        LogicHexGridMap grid = system.HexGrid;
        object result = new
        {
            star = starId.ToString(),
            title = Title,
            dark = system.IsDarkRedStar,
            starType = system.GetStarType().ToString(),
            level = system.SolarSystemGenLevel,
            starModel = StarModel(system),
            ticksPerSecond = LogicTime.CONST_TicksPerSecond,
            damageFrameTicks = LogicTime.TicksPerDamageFrame,
            frameTicks = FrameTicks,
            edge = grid.EdgeSize,
            // Hydrogen thresholds for the larger mining field sprites (Globals.AsteroidDisplaySizes).
            asteroidSizes = LogicDataTables.Instance.Globals.AsteroidDisplaySizes,
            sectors = grid.Sectors.Where(sector => sector != null).Select(sector =>
            {
                LogicVector2 centre = sector.GetCenterPosition(grid);
                return new { q = sector.q, r = sector.r, x = centre.x, y = centre.y, level = PlanetLevel(sector) };
            }).ToList(),
            statics,
            spawners,
            players,
            ships,
            frames,
            events,
            supernova,
            flareup,
            // [q, r, from, to]: to is null when the sector is still hidden at the end.
            hiddenSectors = hidden.Select(span => new object[] { span.q, span.r, span.from, span.to }).ToList(),
            rocketPaths = rocketPaths.ToDictionary(pair => pair.Key.ToString(), pair => pair.Value),
        };
        return JsonSerializer.Serialize(result);
    }
}
