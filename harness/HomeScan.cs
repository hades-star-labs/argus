using Logic;

// `scan <data> 0 0 0 --star-file <n>-system.fb`: what the sector scans in progress in a home star, as the capture saved
// it, will reveal. A sector's type is chosen when its scan finishes (LogicSector.ExpandYellowStarSectorWithLowestAvailableSectorData,
// LogicYellowStarSectorData.GetRandomYellowStarSectorAtLowestUnusedLevel): the first unused row of weight 100 in table
// order, else a weighted roll among the unused rows of the lowest level. The roll, and where the planets, asteroids and
// Cerberus land, come from the star's random counter (LogicSolarSystem.CreateNewRandom), which every random roll in the
// star advances: shipments, asteroid respawns, finished buildings and planets, Cerberus spawns, other scans.
//
// For each scan it prints:
// - what the sector becomes if the scan finished at the save's tick (a crystal speed-up, LogicCommandSpeedUpSectorUnlock,
//   finishes it at its own tick), and after each of the next few rolls, from a fresh copy of the star with the counter
//   advanced that far
// - the rolls the star makes on its own, with no player commands, until the scan finishes by itself, and what it
//   becomes then
// The results hold only while nothing but the rolls listed happens in the star, and for a star the server ticks without a
// break (one caught up after time offline rolls batched events differently, LogicSolarSystem.FastForwardSystem).
// Hexes are numbered as on the home star map (capture/HomeStar.cs).
internal static partial class Program
{
    private const int RollsAhead = 8;

    private static int Scan(string starFile)
    {
        LogicSolarSystem system = LoadHomeStar(starFile);
        LogicDataTables tables = LogicDataTables.Instance;
        Console.WriteLine($"home star at tick {system.CurrentSubtick}, random counter {HomeStar.Counter(system)}");
        foreach (LogicSector sector in system.HexGrid.Sectors.Where(sector => sector != null && sector.SectorDataIndex >= 0).OrderBy(sector => sector.SectorDataIndex))
        {
            string planetLevels = string.Join(", ", sector.SortedPlanetsAndMoons.Values.OfType<LogicPlanet>()
                .Select(planet => $"{planet.getPlanetData().Name} {(planet.OwnerPlayerId != 0 ? $"level {planet.UpgradeLevel + 1}" : "not colonised")}"));
            int cerberusShips = sector.SortedShips.Values.Count(ship => ship.OwnerPlayerId == 0);
            Console.WriteLine($"  explored hex {HomeStar.Number(sector.q, sector.r)} ({sector.q},{sector.r}): {HomeStar.Revealed(system, sector.q, sector.r)}"
                + $"{(planetLevels.Length > 0 ? $"; {planetLevels}" : "")}; Cerberus ships {cerberusShips}, bases {sector.SortedCerberusStations.Count}");
        }
        string unused = string.Join(", ", tables.m_lstYellowStarSectors
            .Where(data => !system.HexGrid.Sectors.Any(sector => sector != null && sector.SectorDataIndex == data.DataIndex))
            .Take(6)
            .Select(data => $"{data.Name} (weight {data.Weight})"));
        Console.WriteLine($"  next unused rows in table order: {unused}");

        foreach (LogicSpaceBuilding building in system.HexGrid.Sectors.Where(sector => sector != null).SelectMany(sector => sector.SortedBuildings.Values)
            .Where(building => building.GetLogicComponent<LogicSectorScannerComponent>() != null))
        {
            LogicSector at = system.HexGrid.GetClosestCell(building.GetPosition());
            int left = building.GetLogicComponent<LogicSectorScannerComponent>().m_ticksRemainingForScout;
            // A building under construction holds the level it will finish at, less one (LogicSpaceBuilding.IsUnderUpgrade).
            string state = building.m_constructionTimer != null
                ? $"under construction, level {building.UpgradeLevel + 2} when done in {building.m_constructionTimer.m_remainingTicks / TicksPerSecond / 3600.0:0.0} h"
                : left >= 0 ? "scanning" : "idle";
            Console.WriteLine($"  {building.Data?.Name} level {(building.m_constructionTimer != null ? building.UpgradeLevel + 2 : building.UpgradeLevel + 1)} in hex {HomeStar.Number(at.q, at.r)}, {state}");
        }
        List<LogicSpaceBuilding> scanners = HomeStar.ScannersScanning(system);
        if (scanners.Count == 0)
        {
            Console.WriteLine("no scan in progress");
            return 0;
        }
        foreach (LogicSpaceBuilding scanner in scanners)
        {
            LogicSectorScannerComponent scan = scanner.GetLogicComponent<LogicSectorScannerComponent>();
            int seconds = scan.m_ticksRemainingForScout / TicksPerSecond;
            LogicSector scannerSector = system.HexGrid.GetClosestCell(scanner.GetPosition());
            Console.WriteLine($"scan of hex {HomeStar.Number(scan.m_sectorQ, scan.m_sectorR)} ({scan.m_sectorQ},{scan.m_sectorR}) by {scanner.Data?.Name} level {scanner.UpgradeLevel + 1} in hex {HomeStar.Number(scannerSector.q, scannerSector.r)}, "
                + $"{seconds} s left at the save; a speed-up now costs {LogicDataTables.Instance.Globals.GetNumPremiumCurrencyForTime(seconds)} crystals");
            for (int rolls = 0; rolls < RollsAhead; rolls++)
            {
                LogicSolarSystem copy = LoadHomeStar(starFile);
                for (int i = 0; i < rolls; i++)
                {
                    copy.CreateNewRandom();
                }
                LogicSpaceBuilding copyScanner = (LogicSpaceBuilding)copy.GetStaticObjectByObjectId(scanner.ObjectID);
                copyScanner.GetLogicComponent<LogicSectorScannerComponent>().FinishSectorReveal();
                string when = rolls == 0 ? "finished now" : $"after {rolls} more roll{(rolls == 1 ? "" : "s")}";
                Console.WriteLine($"  {when,-20} {HomeStar.Revealed(copy, scan.m_sectorQ, scan.m_sectorR)}");
            }
        }

        int ticks = scanners.Max(scanner => scanner.GetLogicComponent<LogicSectorScannerComponent>().m_ticksRemainingForScout) + 2;
        int counter = HomeStar.Counter(system);
        Console.WriteLine("left to finish by itself:");
        for (int tick = 1; tick <= ticks; tick++)
        {
            system.Tick();
            int now = HomeStar.Counter(system);
            if (now != counter)
            {
                Console.WriteLine($"  roll at {tick / (double)TicksPerSecond:0.0} s: counter {counter} -> {now}");
                counter = now;
            }
        }
        foreach (LogicSpaceBuilding scanner in scanners)
        {
            LogicSectorScannerComponent scan = scanner.GetLogicComponent<LogicSectorScannerComponent>();
            Console.WriteLine($"  hex {HomeStar.Number(scan.m_sectorQ, scan.m_sectorR)}: {HomeStar.Revealed(system, scan.m_sectorQ, scan.m_sectorR)}");
        }
        return 0;
    }

    private static LogicSolarSystem LoadHomeStar(string starFile)
    {
        LogicSolarSystem system = LoadStar(starFile);
        system.Listener = new LogicSolarSystemListener();
        return system;
    }
}
