using System.Reflection;
using FlatBuffers;
using Logic;

// A Quantum Star with your Quantum Base, for the simulator: `run ... --star-file <n>-system.fb --quantum-base
// <level>:<weapon>,<weapon>,<weapon>`. The star is one the capture saved, so its layout, corporation gates and Quantum Star
// data are the server's; the game's own rules for a corporation star (LogicSolarSystem.IsCorpStar) then apply as they do
// in play:
// - one Battleship a player: a ship cannot jump in while its owner has one of its kind there
//   (GetDockedObjectForIncomingFleet_CorpStar), and it arrives at its owner's member gate
// - each module fires once until the ship is refreshed at its own gate (LogicModule.ActivatedOnQS, unless QSMultiUse;
//   LogicCommandRefreshQSShip restores hull, shield and modules)
// - modules use their Quantum Star values (EffectRadiusQS, SolitudeDPSBoost_QS, SpawnedShip_QS, QSAlphaShieldPct, ...),
//   and invulnerability does not hold
// The dark section, where bases stand, is kept in a saved star as empty, unseen sectors (DestroyAllObjectsAndHideSector)
// and filled by the server at a flare-up, so what is assumed: the flare-up's dark section has nothing in it but your
// base; your gate is the member gate nearest the dark section; the base stands in the dark sector nearest your gate,
// placed by the Red Star generator's PlaceStaticObject; its weapons sit at its centre; and it is open to anyone's fire
// (VulnerableToPlayer unset), which is the same with one player. The base is the game's LogicCerberusStation with the
// cerberus_stations row DN_Lv<level>, its weapons fitted by GenerateCustomWeapons from the six one-level Quantum Base
// weapons (QBRocketLauncher, QBDartLauncher, QBLaser, QBBattery, QBMassBattery, QBBarrage).
internal static partial class Program
{
    private static readonly MethodInfo PlaceStaticObject = typeof(LogicRedStarSystemGenerator).GetMethod("PlaceStaticObject", BindingFlags.Static | BindingFlags.NonPublic)
        ?? throw new MissingMethodException("LogicRedStarSystemGenerator.PlaceStaticObject");

    // Your base, for the simulator's report, and your gate.
    private static int QuantumBaseId = -1;
    private static int QuantumGateId = -1;

    // A star loaded from a save rebuilds its gate lists from the gates' members (RecreateCachedLists), which give you no
    // gate; this makes yours again (PrepareQuantumStar).
    private static void QuantumStarAfterLoad(LogicSolarSystem system)
    {
        LogicQuantumStarInstanceData quantum = system.QuantumStar;
        if (QuantumGateId >= 0 && quantum?.CachedGatesByObjectID != null && quantum.CachedGatesByObjectID.TryGetValue(QuantumGateId, out LogicQuantumStarIncomingGate gate))
        {
            quantum.CachedGatesByOwnerPlayerID[PlayerId] = gate;
        }
    }

    // A star as the capture saved it (<n>-system.fb: the decompressed LogicSolarSystemSaveData of message 20003), loaded
    // as the client loads one (LogicSolarSystem.LoadFromFB).
    private static LogicSolarSystem LoadStar(string path)
    {
        LogicSolarSystem system = new LogicSolarSystem(1);
        system.LoadFromFB(new ByteBuffer(File.ReadAllBytes(path)));
        return system;
    }

    // What a saved star holds, sector by sector, without any player's name.
    private static void DescribeStar(LogicSolarSystem system)
    {
        LogicQuantumStarInstanceData quantum = system.QuantumStar;
        Console.WriteLine($"star type {system.CustomStarType} (game type {system.GetStarType()}), tick {system.CurrentSubtick}, edge {system.HexGrid?.EdgeSize}, "
            + $"sectors {system.HexGrid?.Sectors.Count(sector => sector != null)} of {system.HexGrid?.Sectors.Count}");
        if (quantum != null)
        {
            Console.WriteLine($"quantum: level {quantum.StarLevel}, gates {quantum.CachedGatesByObjectID?.Count}, in flare-up {quantum.IsInFlareup()}, "
                + $"flare-up in {quantum.TicksRemainingUntilDarkNebulaAreaIsRevealed / TicksPerSecond / 3600.0:0.0} h, ends in {quantum.TicksRemainingUntilDarkNebulaAreaIsConcealed / TicksPerSecond / 3600.0:0.0} h, "
                + $"days per reveal {quantum.NumDaysPerReveal}, bases destroyed {quantum.CerberusBasesDestroyedCounter}");
        }
        foreach (LogicSector sector in system.HexGrid.Sectors.Where(sector => sector != null).OrderBy(sector => sector.q).ThenBy(sector => sector.r))
        {
            int players = sector.SortedShips.Values.Count(ship => ship.OwnerPlayerId != 0);
            int cerberus = sector.SortedShips.Values.Count(ship => ship.OwnerPlayerId == 0);
            Console.WriteLine($"  ({sector.q},{sector.r}) dark {sector.DarkNebulaSector}, data {sector.SectorDataIndex}, seen {(sector.ExploredByPlayers == null ? "no one" : sector.ExploredByPlayers.Contains(0L) ? "everyone" : $"{sector.ExploredByPlayers.Count} players")}, "
                + $"asteroids {sector.SortedAsteroidFields.Count}, planets {sector.SortedPlanetsAndMoons.Count}, buildings {sector.SortedBuildings.Count} [{string.Join(" ", sector.SortedBuildings.Values.Select(b => b.Data?.Name).Distinct())}], "
                + $"bases {sector.SortedCerberusStations.Count}, player ships {players}, Cerberus {cerberus}, spawns {sector.m_lstScheduledSpawns?.Count ?? 0}");
        }
    }

    // Makes the saved Quantum Star ready for your one Battleship: every other ship goes, a member gate becomes yours,
    // the dark section is revealed for a flare-up and your base stands in it. Returns the base's sector, and starts the
    // run at your gate (TrialStart).
    private static List<LogicSector> PrepareQuantumStar(LogicSolarSystem system, Options options)
    {
        LogicQuantumStarInstanceData quantum = system.QuantumStar ?? throw new ArgumentException("the star file is not a Quantum Star");
        string[] parts = options.QuantumBase.Split(':');
        int level = int.Parse(parts[0]);
        LogicCerberusStationData data = LogicDataTables.Instance.GetCerberusStationByName($"DN_Lv{level}")
            ?? throw new ArgumentException($"no Quantum Base of level {level} (cerberus_stations DN_Lv{level})");
        List<LogicModuleData> weapons = (parts.Length > 1 ? parts[1] : "").Split(',', StringSplitOptions.RemoveEmptyEntries)
            .Select(name => LogicDataTables.Instance.GetModuleByName(name) ?? throw new ArgumentException($"no module named {name}"))
            .ToList();
        if (weapons.Count != data.NumCustomWeapons)
        {
            Console.WriteLine($"  a level {level} Quantum Base carries {data.NumCustomWeapons} weapons; {weapons.Count} given");
        }
        if (options.Ships != 1)
        {
            Console.WriteLine($"  {options.Ships} Battleships asked for; a Quantum Star takes one a player");
            options.Ships = 1;
        }
        foreach (LogicCapitalShip other in system.SortedShips.Values.ToList())
        {
            system.RemoveFleet(other, false, false, true);
        }
        LogicHexGridMap grid = system.HexGrid;
        List<LogicSector> dark = grid.Sectors.Where(sector => sector != null && sector.DarkNebulaSector).ToList();
        if (dark.Count == 0)
        {
            throw new ArgumentException("the star has no dark section");
        }
        LogicStaticObject gate = quantum.CachedGatesByObjectID.Keys.Select(system.GetStaticObjectByObjectId).Where(found => found != null)
            .OrderBy(found => dark.Min(sector => LogicVector2.distanceSquared(found.GetPosition(), sector.GetCenterPosition(grid))))
            .ThenBy(found => found.ObjectID)
            .First();
        quantum.CachedGatesByOwnerPlayerID[PlayerId] = quantum.CachedGatesByObjectID[gate.ObjectID];
        QuantumGateId = gate.ObjectID;
        foreach (LogicSector sector in dark)
        {
            sector.ForceVisibleForAllPlayers();
        }
        quantum.TicksRemainingUntilDarkNebulaAreaIsRevealed = 0;
        quantum.TicksRemainingUntilDarkNebulaAreaIsConcealed = LogicDataTables.Instance.Globals.DNExpeditionTime * LogicTime.TicksPerSecond;
        LogicSector arena = dark.OrderBy(sector => LogicVector2.distanceSquared(gate.GetPosition(), sector.GetCenterPosition(grid))).First();
        LogicCerberusStation station = new LogicCerberusStation(data);
        // PlaceStaticObject also adds the base to the star.
        PlaceStaticObject.Invoke(null, new object[] { station, system, system.CreateNewRandom(), LogicDataTables.Instance.Globals.ClosestAllowedDistanceBetweenCerberusBases, arena, 1000 });
        if (weapons.Count > 0)
        {
            station.GenerateCustomWeapons(weapons, weapons.Select(_ => 0).ToList(), weapons.Select(_ => new LogicVector2(0, 0)).ToList());
        }
        QuantumBaseId = station.ObjectID;
        TrialStart = gate;
        LogicSector gateSector = grid.GetSectorAtPosition(gate.GetPosition());
        Console.WriteLine($"your gate: dock {gate.ObjectID} in ({gateSector?.q},{gateSector?.r}); dark section of {dark.Count} sectors revealed for a flare-up");
        Console.WriteLine($"Quantum Base level {level} in ({arena.q},{arena.r}), dock {station.ObjectID}: hull {data.MaxHP}, shield {data.MaxShield}, "
            + $"range {data.AttackRange}, weapons {(weapons.Count > 0 ? string.Join(", ", weapons.Select(weapon => weapon.Name)) : $"none (the table's {data.DPS} a second)")}");
        return new List<LogicSector> { arena };
    }
}
