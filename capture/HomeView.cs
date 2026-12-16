using System.Text.Json;
using Logic;

// What the home star viewer (viewer/home.html) shows of a player's home star beside the replay: the
// player's resources and level as the game's HUD reads them, each hex as explored, scannable or not, the buildings with
// their construction and scan timers, the planets, moons and buildings with the shipments on them, and the hydrogen
// left in each asteroid field. The pilot writes its own while it is in the account's home star
// (engine/observe/views) and a rebuild of a home star visit writes it once at the visit's end (Rebuild.cs).
//
// The document is {"live", "updated", "source", "status", "home", "nextScan", "replay"}: whether a client is in the star
// now, when it was written (Unix milliseconds), what wrote it, recent lines of the pilot's log, this state, the next
// scan of the account's scan plan when the writer has one, and the replay recorder's JSON
// (ReplayRecorder.Json), whose clock "home.t" shares.
internal static class HomeView
{
    // A sector as the client draws it (ClientSector.RefreshFillColor): hidden, hidden with an idle scanner next to it
    // that could reveal it (LogicSector.CanBeUnlocked, a lighter outline), or explored.
    private const int Hidden = 0, Scannable = 1, Explored = 2;

    // levers: which of the scan counter's levers is in use, such as {speedUp}, for the viewer's labels; null for none.
    public static string Document(bool live, long updatedMs, string source, IEnumerable<string> status, LogicSolarSystem system, LogicHumanPlayer player,
        ReplayRecorder replay, long starId, object nextScan = null, object levers = null)
    {
        string head = JsonSerializer.Serialize(new { live, updated = updatedMs, source, status = status?.ToList() ?? new List<string>(), home = State(system, player, replay.Now), nextScan,
            levers });
        return $"{head.Substring(0, head.Length - 1)},\"replay\":{replay.Json(starId)}}}";
    }

    public static object State(LogicSolarSystem system, LogicHumanPlayer player, double seconds)
    {
        long owner = system.OwnerPlayerId;
        long viewer = player?.Id ?? owner;
        List<LogicSpaceBuilding> buildings = system.HexGrid.Sectors.Where(sector => sector != null)
            .SelectMany(sector => sector.SortedBuildings.Values).ToList();
        return new
        {
            t = seconds,
            counter = HomeStar.Counter(system),
            player = player == null ? null : Player(player),
            // [q, r, hex number, state, what the sector is]
            sectors = system.HexGrid.Sectors.Where(sector => sector != null).Select(sector => new object[]
            {
                sector.q, sector.r, HomeStar.Number(sector.q, sector.r),
                sector.IsVisibleByPlayer(owner) ? Explored : sector.CanBeUnlocked(system, owner) ? Scannable : Hidden,
                HomeStar.SectorType(sector),
            }).ToList(),
            buildings = buildings.Select(building => Building(system, building, viewer)).ToList(),
            // The Blue Star anomaly's position, which the replay's static objects leave out: it is a plain game object
            // (LogicSolarSystem.BSAnomaly), placed when its sector is revealed (LogicSector.SpawnBSAnomaly).
            anomaly = system.BSAnomaly == null ? null : new[] { system.BSAnomaly.GetPosition().x, system.BSAnomaly.GetPosition().y },
            planets = system.SortedStaticObjects.Values.OfType<LogicPlanet>().Select(planet =>
            {
                LogicSector at = system.HexGrid.GetClosestCell(planet.GetPosition());
                return new { id = planet.ObjectID, name = planet.getPlanetData().Name, level = planet.UpgradeLevel + 1, owned = planet.OwnerPlayerId != 0, hex = HomeStar.Number(at.q, at.r),
                    shipments = Shipments(system, planet, viewer) };
            }).ToList(),
            // A moon goes round its planet (LogicOrbitComponent): its angle in whole degrees moves 359 a period, and it
            // sits at the centre plus the radius at that angle, anticlockwise.
            moons = system.SortedStaticObjects.Values.OfType<LogicMoon>().Select(moon =>
            {
                LogicOrbitComponent orbit = moon.GetOrbitComponent();
                return new
                {
                    id = moon.ObjectID, x = moon.GetPosition().x, y = moon.GetPosition().y, size = moon.MoonSize, planet = moon.m_orbitingPlanetId,
                    centre = new[] { orbit.OrbitCenter.x, orbit.OrbitCenter.y }, radius = orbit.OrbitRadius, angle = orbit.RotationAngle, period = orbit.PeriodInSeconds,
                    shipments = Shipments(system, moon, viewer),
                };
            }).ToList(),
            // [id, whole hydrogen left for the player], which sets an asteroid field's look (ClientAsteroidField).
            asteroids = system.SortedStaticObjects.Values.OfType<LogicAsteroidField>()
                .Select(field => new[] { field.ObjectID, field.client_HydroQuantityRemainingIntegerForPlayer(viewer) }).ToList(),
            // The player's Miners: what each is doing, in words (DescribeMiner), and its program's hexes.
            miners = system.SortedShips.Values.Where(ship => ship.OwnerPlayerId == viewer && ship.GetLogicComponent<LogicMiningComponent>() != null)
                .Select(miner => new
                {
                    id = miner.ObjectID, text = DescribeMiner(system, miner), program = ProgramHexes(miner), busy = MinerBusy(miner),
                    hydrogen = new[] { miner.GetLogicComponent<LogicMiningComponent>().CarriedHydrogenFP3 / LogicEconomyManager.FuelFPUnit,
                        miner.GetLogicComponent<LogicMiningComponent>().GetTotalHydroCapacityFP3() / LogicEconomyManager.FuelFPUnit },
                }).ToList(),
            // The player's ships that carry shipments: [id, slots used, slots in all, shipments aboard], as the client
            // stacks them in a transport's cargo bay (TransportShipmentIcon.RecreateShipmentIcons).
            cargo = system.SortedShips.Values.Where(ship => ship.OwnerPlayerId == viewer).Select(ship =>
            {
                ship.GetTradeJobCapacity(out int used, out int total);
                return new[] { ship.ObjectID, used, total, ship.m_lstCarriedJobs.Count(job => job.Artifact == null) };
            }).Where(row => row[2] > 0).ToList(),
            // Each artifact aboard one of the player's ships, which the client stacks after the shipments in its module
            // type's colour (Main.ModuleColorsByType), flashing once boosted: [ship id, module type, slots, boosted,
            // strategic (StrategicArtifact)].
            artifacts = system.SortedShips.Values.Where(ship => ship.OwnerPlayerId == viewer)
                .SelectMany(ship => ship.m_lstCarriedJobs.Where(job => job.IsArtifactButNotRelic())
                    .Select(job => new[] { ship.ObjectID, (int)job.Artifact.ModuleType, job.GetSlotsUsed(), job.HasEverBeenAppliedArtifactBoost ? 1 : 0,
                        StrategicArtifact.Is(job) ? 1 : 0 })).ToList(),
            strategic = Strategic(system, viewer),
            // The player's Shipment Drones: [id, hydrogen aboard, seconds of life left] (LogicShipmentDroneAIHandler).
            drones = system.SortedShips.Values.Where(ship => ship.OwnerPlayerId == viewer && ship.AIHandler is LogicShipmentDroneAIHandler)
                .Select(ship => new[] { ship.ObjectID, ((LogicShipmentDroneAIHandler)ship.AIHandler).m_hydroOnBoard, ship.m_droneLifetimeTicks / LogicTime.TicksPerSecond })
                .ToList(),
        };
    }

    // A Miner as a player would read it: where it is, what it is doing (mining a hex, on its way to one or to a planet,
    // or waiting for orders), the hydrogen aboard against its hold, and its program (LogicMiningComponent).
    // Where the strategic artifact is (StrategicArtifact): aboard a ship, parked on a holder, or missing; the object it is
    // on, that object's hex, and whether it is a ship docked at the research station, which would take it.
    private static object Strategic(LogicSolarSystem system, long viewer)
    {
        StrategicArtifact.Place place = StrategicArtifact.Find(system, viewer);
        LogicGameObject on = (LogicGameObject)place.Ship ?? place.Holder ?? place.Station;
        LogicSector cell = on == null ? null : system.HexGrid.GetClosestCell(on.GetPosition());
        return new
        {
            where = place.Ship != null ? "ship" : place.Holder != null ? "holder" : place.Station != null ? "station" : "missing",
            id = on?.ObjectID,
            hex = cell == null ? (int?)null : HomeStar.Number(cell.q, cell.r),
            atResearchStation = place.Station != null || StrategicArtifact.AtResearchStation(system, place.Ship),
        };
    }

    public static string DescribeMiner(LogicSolarSystem system, LogicCapitalShip miner)
    {
        LogicMiningComponent mining = miner.GetLogicComponent<LogicMiningComponent>();
        LogicWaypointTravelComponent travel = miner.GetWaypointTravelComponent();
        LogicSector at = system.HexGrid.GetClosestCell(miner.GetPosition());
        string Hex(LogicSector sector) => sector == null ? "?" : $"hex {HomeStar.Number(sector.q, sector.r)}";
        LogicStaticObject target = mining.m_lastAsteroidFieldId >= 0 ? system.GetStaticObjectByObjectId(mining.m_lastAsteroidFieldId) : null;
        string doing = mining.IsMining ? $"mining {Hex(mining.m_miningSector ?? at)}"
            : MinerBusy(miner)
                ? target != null ? $"on its way to an asteroid in {Hex(system.HexGrid.GetClosestCell(target.GetPosition()))}" : "on its way to unload at a planet"
            : "waiting for orders";
        List<int> program = ProgramHexes(miner);
        return $"Miner {miner.ShipUpgradeLevel + 1} in {Hex(at)}: {doing}, {mining.CarriedHydrogenFP3 / LogicEconomyManager.FuelFPUnit} of "
            + $"{mining.GetTotalHydroCapacityFP3() / LogicEconomyManager.FuelFPUnit} hydrogen aboard"
            + (program.Count > 0 ? $"; program hexes {string.Join(", ", program)}" : "");
    }

    // Mining, or on its way somewhere, so still working through its program.
    public static bool MinerBusy(LogicCapitalShip miner)
    {
        LogicWaypointTravelComponent travel = miner.GetWaypointTravelComponent();
        return miner.GetLogicComponent<LogicMiningComponent>().IsMining || travel != null && (travel.IsTravelling() || travel.IsPreparingToDepart());
    }

    private static List<int> ProgramHexes(LogicCapitalShip miner)
    {
        List<int> sectors = miner.GetLogicComponent<LogicMiningComponent>()?.AllowedMiningSectors;
        List<int> hexes = new List<int>();
        for (int i = 0; sectors != null && i + 1 < sectors.Count; i += 2)
        {
            hexes.Add(HomeStar.Number(sectors[i], sectors[i + 1]));
        }
        return hexes;
    }

    // The HUD's numbers: the level and the share of it done (PlayerIndicator.UpdateForLocalPlayer), credits and hydrogen
    // against their storage (CreditsDisplayPanel, FuelDisplayPanel), crystals (PremiumCurrencyPanel) and ship slots
    // (FleetDisplayPanel).
    private static object Player(LogicHumanPlayer player)
    {
        int level = player.XPManager.GetLevel();
        int from = LogicXPManager.GetXPForLevel(level), to = LogicXPManager.GetXPForLevel(level + 1);
        LogicEconomyManager economy = player.EconomyManager;
        return new
        {
            name = player.Name,
            level = level + 1,
            xp = to > from ? Math.Round((player.XPManager.XP - from) / (double)(to - from), 4) : 1.0,
            credits = economy.StoredBC,
            creditCap = economy.MaxBCStorage,
            hydrogen = economy.StoredFuelInt,
            hydrogenCap = economy.MaxFuelStorageInt,
            // The hourly income (LogicEconomyManager.DoHourlyDrop: each planet's income, adjusted for the corporation's
            // level, each up to its storage) and the seconds to its next payment, for the metrics backfill's estimate of
            // credits and hydrogen while nobody is logged in.
            creditsPerHour = LogicAlliance.ModifyPassiveIncomeAmount(economy.TotalBCChangePerHr, player.AllianceLevel),
            hydrogenPerHour = LogicAlliance.ModifyPassiveIncomeAmount(economy.TotalFuelChangePerHr, player.AllianceLevel),
            nextIncomeSeconds = economy.Client_GetSecondsRemainingForHourlyDrop(),
            crystals = player.PremiumCurrency,
            ships = economy.ShipSlotsUsed,
            shipSlots = economy.MaxFleetSlots,
        };
    }

    // A building's level, whether it is at work, and its timers as the client fills its bar
// (ClientSpaceBuilding.UpdateConstructOrUpgradeFillbar):
    // construction [seconds left, seconds in all, the level it finishes at], and a scan [hex, seconds left, seconds in
    // all]. A building that is the next level of its kind (SeparateBuildingPerLevel, such as a scanner) is built at that
    // level less one and gains it when done. A warp lane hub's lane is [the hub it is linked to, seconds left, seconds in
    // all], the first two -1 for none: the client counts it linked, with that time left, while m_activationTicksRemaining
    // is 0 or more (ClientSpaceBuilding.GetSelectionAreaDescription); once it runs out the hub keeps its link but shows
    // not linked.
    private static object Building(LogicSolarSystem system, LogicSpaceBuilding building, long viewer)
    {
        LogicSpaceBuildingData data = building.Data as LogicSpaceBuildingData;
        LogicSector at = system.HexGrid.GetClosestCell(building.GetPosition());
        LogicSectorScannerComponent scanner = building.GetLogicComponent<LogicSectorScannerComponent>();
        LogicWarpLaneComponent lane = building.GetLogicComponent<LogicWarpLaneComponent>();
        int level = building.UpgradeLevel;
        int scanSeconds = data == null || level < 0 || level >= data.SectorUnlockTime.Count ? 3600 : data.SectorUnlockTime[level];
        return new
        {
            id = building.ObjectID,
            name = data?.Name,
            level = level + 1,
            hex = HomeStar.Number(at.q, at.r),
            construction = building.IsUnderConstruction()
                ? new[] { building.GetRemainingConstructionOrUpgradeTimeInSeconds(), building.GetTotalTimeToConstructOrUpgradeToNextLevel(), level + 2 }
                : null,
            scan = scanner != null && scanner.m_ticksRemainingForScout >= 0
                ? new[] { HomeStar.Number(scanner.m_sectorQ, scanner.m_sectorR), scanner.m_ticksRemainingForScout / LogicTime.TicksPerSecond, scanSeconds }
                : null,
            // Scanning or researching, when the client shows the model's working indicator (ClientSpaceBuilding.IsBuildingWorking).
            working = scanner?.m_ticksRemainingForScout > 0 || building.GetLogicComponent<LogicResearchComponent>()?.GetItemUnderResearch() != null,
            shipments = Shipments(system, building, viewer),
            research = Research(building),
            lane = lane == null ? null
                : new[] { lane.m_linkedObjectId, lane.m_activationTicksRemaining >= 0 ? lane.m_activationTicksRemaining / LogicTime.CONST_TicksPerSecond : -1,
                    LogicDataTables.Instance.Globals.WarpLaneActivationTimeHrs * 3600 },
        };
    }

    // A research station's slots and one row per artifact in them (LogicResearchComponent): [state, seconds left, Red
    // Star level, module type, credit reward, research time in seconds], the state 0 queued, 1 under research, 2 ready
    // to collect, the module type a LogicModuleData.ModuleSlotType name. A queued artifact's clock starts only when its
    // research does (OnItemResearched), so its time left is its whole research time.
    private static object Research(LogicSpaceBuilding building)
    {
        LogicResearchComponent research = building.GetLogicComponent<LogicResearchComponent>();
        if (research == null)
        {
            return null;
        }
        List<object[]> items = research.m_lstResearchItems.Where(item => item.Artifact != null).Select(item =>
        {
            LogicArtifactDescription artifact = item.Artifact.Artifact;
            int state = item.readyToCollect ? 2 : item.isUnderResearch ? 1 : 0;
            int secondsLeft = state == 2 ? 0 : state == 1 ? Math.Max(item.ticksLeft, 0) / LogicTime.CONST_TicksPerSecond : artifact?.TimeToResearchInSec ?? 0;
            return new object[] { state, secondsLeft, (artifact?.ModuleRSLevel_ZeroBased ?? -1) + 1, artifact?.ModuleType.ToString(), artifact?.CreditResearchReward ?? 0, artifact?.TimeToResearchInSec ?? 0 };
        }).ToList();
        return new { slots = research.m_lstResearchItems.Count, items };
    }

    // The shipments a planet, moon or building shows on its ring (ShipmentsInfoRing.UpdateShipmentIcons), as [how many,
    // the most it holds, 1 when one is a paid crystal shipment, 1 when it cannot make more now], or null when it shows no
    // ring: only the viewing player's own, while they make shipments. A shipment counts when the viewer may pick it up
    // (UnityUtils.DisplayJobForCurrentPlayer) and it carries credits, or is a paid crystal shipment, and no artifact.
    private static int[] Shipments(LogicSolarSystem system, LogicStaticObject holder, long viewer)
    {
        if (!holder.m_jobRefreshEnabled || holder.OwnerPlayerId != viewer)
        {
            return null;
        }
        int most = system.IsRedStar() ? 4 : holder.GetMaxShipments();
        if (most <= 0)
        {
            return null;
        }
        long picker = system.PlayerHasAccess(viewer) ? viewer : system.GetFirstPlayerWithAccess();
        int count = 0;
        bool crystal = false;
        foreach (LogicTransportItem job in holder.m_lstTradeJobs)
        {
            if ((job.RestrictPickupToPlayerId != 0 && job.RestrictPickupToPlayerId != picker) || job.Artifact != null)
            {
                continue;
            }
            if (job.ShipmentReward > 0 && job.ShipmentResourceType == 0)
            {
                count++;
            }
            else if (job.IsPaidCrystalShipment())
            {
                count++;
                crystal = true;
            }
        }
        bool blocked = !holder.CanGenerateShipmentsNow() || !holder.CanGenerateShipmentsBecauseOfArtifacts();
        return new[] { count, most, crystal ? 1 : 0, blocked ? 1 : 0 };
    }
}
