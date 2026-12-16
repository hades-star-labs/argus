using System.Globalization;
using System.Reflection;
using System.Text.Json;
using Logic;

// Usage:
//   Harness map <data folder holding csv/> <rs level> <dark: 0|1> <seed>
//   Harness run <data folder> <rs level> <dark: 0|1> <seed> [options]
//   Harness duel <data folder> <rs level> <dark: 0|1> <seed> --guards Name[:count],... [options]
//   Harness export <data folder> <rs level> <dark: 0|1> <first seed> <count>
//   Harness travel <data folder> <rs level> <dark: 0|1> <seed> [options]
//   Harness cross <data folder> <rs level> <dark: 0|1> <seed> --guards Name[:count],... [options]
//   Harness scan <data folder> 0 0 0 --star-file <n>-system.fb   (a saved home star's scans in progress: HomeScan.cs)
// "map" generates one Red or Dark Red Star with the game's own generator and lists it, with the distances from each
// Destroyer dock point at its artifact planets to the other docks. "run" also puts a player Battleship at the entry, flies it to the artifact sectors one by one and lets the game's
// own logic play out every fight, tick by tick; --ships plays several Battleships at once (Pilot, Plan) and --replay
// records the run for the replay viewer (capture/Replay.cs). "duel" empties the star first (no Cerberus ships, no Destroyers or
// other timed spawns), places only the named guards in the nearest top level artifact sector the way the map
// generator does, sends any Destroyer among them to that sector's planet, and fights them there. "export" writes
// `count` generated maps, one JSON object a line, for the fight model's Red and Dark Red Star runs. "travel" empties
// the star, lists how far each sector's docks are from every other sector's main dock, then times real flights and a
// Teleport from the entry. "cross" empties the star and, for every straight line of three sectors with docks at both
// ends, places the guards in the middle sector and flies a Battleship from one end to the other through them.
// See Options for the run options.
internal sealed class NoArtifacts : IArtifactGenerator
{
    public List<LogicArtifactDescription> GetPotentialArtifactsAtRSLevel(int rsLevelOneBased) => new List<LogicArtifactDescription>();
}

// Dark Red Star artifacts with the values the server gave the recorded star (its planets in the capture's
// rebuild): 59 s to load, 40 cargo slots at level 11 and 20 at level 10, a yield bonus of 160 before any Artifact
// Boost. Level 9's slots are taken from level 10's; the recorded star had no level 9 planet. The six module types are
// the client's own generator's (UnityUtils.Tools_CreatePotentialArtifactsForRsLevel).
internal sealed class ServerArtifacts : IArtifactGenerator
{
    public List<LogicArtifactDescription> GetPotentialArtifactsAtRSLevel(int rsLevelOneBased) =>
        Enumerable.Range(0, 6).Select(type => new LogicArtifactDescription
        {
            ModuleType = (LogicModuleData.ModuleSlotType)type,
            BaseBlueprintYield = 10000,
            ModuleRSLevel_ZeroBased = rsLevelOneBased - 1,
            TimeToLoadInSec = 59,
            TransportSlotsUsed = rsLevelOneBased >= 11 ? 40 : 20,
            ArtifactYieldBonus = 160,
        }).ToList();
}

internal sealed class Options
{
    public int BattleshipLevel = 7;
    public List<(string Name, int Level)> Modules = Parse("MassBattery:14,PassiveShield:14,Teleport:14,EMP:14,Suspend:13,Solitude:14,RepairDrone:13,DecoyDrone:7");
    public string Sectors = "top";
    public double Hurt = 0.5;
    public int CapSeconds = 1800;
    // A Red Star explodes when its lifetime runs out (solar_system_gen_data Lifetime, 600 s at every Dark Red Star level),
    // taking every ship still in it but those docked at the stargate. The server starts the countdown; the lab starts it
    // at the star's start. --supernova off runs without it.
    public bool Supernova = true;
    // --support off keeps the strategy's support wave out (its artifacts and safe zone stay, so the map and the
    // Battleships' order are the same).
    public bool Support = true;
    // --fix a,b,...: behaviour changes under trial (Program.Fix), each off unless named.
    public HashSet<string> Fixes = new HashSet<string>();
    public string Bombers = "ignore";
    public int StepCapSeconds = 600;
    public int ChaseAfterSeconds = 5;
    public int BigHit = 1500;
    public string Teleport = "chase";
    public string Destroyer = "stay";
    public bool TeleFinish;
    public int DestroyerAt = 90;
    // "trial": which target sector (index into the targets, or "q,r"), when the Battleship arrives (seconds of star
    // time), and how many Destroyers to send to the sector's planet at DestroyerAt seconds after it arrives.
    public string TrialSector = "0";
    public int ArriveSeconds = 90;
    public int TrialDestroyers;
    // Trial mode: keep the Bombers whose shelling reaches the trial sector (their target sector is it or a neighbour).
    public bool TrialCoveringBombers;
    public List<(string Name, int Level)> Guards = new List<(string, int)>();
    public int TraceSeconds;
    public int StaySeconds;
    public int Ships = 1;
    public string Replay;
    // The simulator's orders file (Sim.cs): set, the run is a simulator run.
    public string Orders;
    // Your base in a Quantum Star (Quantum.cs): "<level>:<weapon>,<weapon>,<weapon>".
    public string QuantumBase;
    // A star the capture saved (<n>-system.fb), in place of a generated one (Quantum.cs).
    public string StarFile;
    // A takeover of a recorded star (Takeover.cs): the capture's pack.json, the moment ("<visit>:<seconds>"), and base
    // weapons to fit ("<base id>:<weapon>,<weapon>,<weapon>;...").
    public string Pack;
    public string Takeover;
    public string BaseWeapons;
    // Your Battleship's modules from the takeover, slot by slot: "<slot>:<module>:<level>,...", "<slot>::0" to empty one.
    public string Loadout;
    // The fit for a Battleship jumped in at the takeover when yours is not in the star then, in Loadout's form.
    public string SpawnLoadout;
    // With Pack: other players' ships refitted at the takeover, "<ship id>=<slot>:<module>:<level>,...;..." (Takeover.cs).
    public string ShipLoadouts;
    // With Pack: a JSON object of other players' names to the names the star gives them instead (Takeover.cs
    // AnonymiseStar), so the replay and any save carry those.
    public string Names;
    // With Pack: other players' own recorded commands go on running after the takeover, to the end of its visit
    // (Takeover.cs DecodeTakeover).
    public bool OthersRecorded;
    // With Pack: the request comes on standard input and the result goes to standard output (Stateless.cs).
    public bool StatelessMode;
    // Ticks after a flight order at which the scripted player presses Depart now (LogicCommandFleetDepartNow), as
    // players do about a second after ordering; -1 waits the game's full departure time.
    public int DepartNowTicks = LogicTime.CONST_TicksPerSecond;
    // A spawn plan from tools/spawn_plan.py: what the server's generator hooks add to a recorded star of this
    // type and level, which the harness's own generation leaves out.
    public string Spawns;
    // "threat": EMP, Suspend, Alpha Shield and Barrier wait for 3 or more enemies within EMP reach, a heavy ship in
    // weapon reach, or a hurt hull, as players save them for a wave; "contact" fires them at the first enemy in range.
    public string ModulesWhen = "contact";
    // Before each new target, refill the shield at a quiet dock and launch Repair Drone if hurt, as players do
    // between fights.
    public bool Recover;
    // "edge": a guards step docks at an asteroid 1,200 to 2,200 from the sector centre instead of on the planet, where
    // the planet's guards sit, reinforcements land and Destroyers head; "planet" docks on the planet.
    public string Approach = "planet";
    // Strategy files (strategies/), one per Battleship; later ships repeat the last. Without them the flags
    // above make one strategy for every ship (Strategy.FromOptions).
    public List<string> StrategyFiles;
    public bool ModulesGiven;
    // One loadout per Battleship, from --modules split at "|"; ships beyond the list repeat the last one.
    public List<List<(string Name, int Level)>> Fleet;

    public static Options FromArgs(string[] args)
    {
        Options options = new Options();
        for (int i = 0; i < args.Length; i += 2)
        {
            string value = args[i + 1];
            switch (args[i])
            {
                case "--bs": options.BattleshipLevel = int.Parse(value); break;
                case "--modules":
                    options.Fleet = value.Split('|').Select(loadout => Parse(loadout)).ToList();
                    options.Modules = options.Fleet[0];
                    options.ModulesGiven = true;
                    break;
                case "--strategies": options.StrategyFiles = value.Split(',', StringSplitOptions.RemoveEmptyEntries).ToList(); break;
                case "--sectors": options.Sectors = value; break;
                case "--hurt": options.Hurt = double.Parse(value, CultureInfo.InvariantCulture); break;
                case "--cap": options.CapSeconds = int.Parse(value); break;
                case "--supernova": options.Supernova = value != "off"; break;
                case "--support": options.Support = value != "off"; break;
                case "--fix": options.Fixes = value.Split(',', StringSplitOptions.RemoveEmptyEntries).ToHashSet(); break;
                case "--bombers": options.Bombers = value; break;
                case "--step-cap": options.StepCapSeconds = int.Parse(value); break;
                case "--chase-after": options.ChaseAfterSeconds = int.Parse(value); break;
                case "--big-hit": options.BigHit = int.Parse(value); break;
                case "--teleport": options.Teleport = value; break;
                case "--destroyer": options.Destroyer = value; break;
                case "--tele-finish": options.TeleFinish = value == "on"; break;
                case "--destroyer-at": options.DestroyerAt = int.Parse(value); break;
                case "--sector": options.TrialSector = value; break;
                case "--arrive": options.ArriveSeconds = int.Parse(value); break;
                case "--destroyers": options.TrialDestroyers = int.Parse(value); break;
                case "--covering-bombers": options.TrialCoveringBombers = value == "on"; break;
                case "--guards": options.Guards = Parse(value, allowBare: true); break;
                case "--trace": options.TraceSeconds = int.Parse(value); break;
                case "--stay": options.StaySeconds = int.Parse(value); break;
                case "--ships": options.Ships = int.Parse(value); break;
                case "--replay": options.Replay = value; break;
                case "--orders": options.Orders = value; break;
                case "--quantum-base": options.QuantumBase = value; break;
                case "--star-file": options.StarFile = value; break;
                case "--pack": options.Pack = value; break;
                case "--takeover": options.Takeover = value; break;
                case "--base-weapons": options.BaseWeapons = value; break;
                case "--loadout": options.Loadout = value; break;
                case "--spawn-loadout": options.SpawnLoadout = value; break;
                case "--ship-loadouts": options.ShipLoadouts = value; break;
                case "--names": options.Names = value; break;
                case "--others-recorded": options.OthersRecorded = value is "1" or "on"; break;
                case "--stateless": options.StatelessMode = value is "1" or "on"; break;
                case "--depart-now": options.DepartNowTicks = value == "off" ? -1 : (int)(double.Parse(value, CultureInfo.InvariantCulture) * LogicTime.CONST_TicksPerSecond); break;
                case "--spawns": options.Spawns = value; break;
                case "--modules-when": options.ModulesWhen = value; break;
                case "--recover": options.Recover = value == "on"; break;
                case "--approach": options.Approach = value; break;
                default: throw new ArgumentException($"unknown option {args[i]}");
            }
        }
        options.Fleet ??= new List<List<(string, int)>> { options.Modules };
        return options;
    }

    private static List<(string, int)> Parse(string list, bool allowBare = false) =>
        list.Split(',', StringSplitOptions.RemoveEmptyEntries)
            .Select(item => item.Split(':'))
            .Select(parts => (parts[0], allowBare && parts.Length == 1 ? 1 : int.Parse(parts[1])))
            .ToList();
}

internal static partial class Program
{
    // The lab's player, or in a takeover of a recorded star the recording's own player (Takeover.cs).
    private static long PlayerId = 1001;
    private const int StandoffMargin = 30;
    private const int DestroyerCloseDistance = 1500;
    private static readonly int TicksPerSecond = LogicTime.CONST_TicksPerSecond;

    private static int Main(string[] args)
    {
        string[] modes = { "map", "run", "duel", "export", "travel", "cross", "trial", "scan" };
        if (args.Length < 5 || !modes.Contains(args[0]))
        {
            Console.Error.WriteLine("usage: Harness map|run|duel|export|travel|cross|scan <data> <rs level> <dark 0|1> <seed> [options]");
            return 2;
        }
        string dataFolder = args[1];
        int level = int.Parse(args[2]);
        bool dark = args[3] == "1";
        int seed = int.Parse(args[4]);

        LogicConfig.initialize(false, dataFolder);
        LogicCallbacks.Instance = new LogicCallbacks();
        LogicDataTables tables = new LogicDataTables();

        if (args[0] == "export")
        {
            int count = int.Parse(args[5]);
            for (int i = 0; i < count; i++)
            {
                Console.WriteLine(ExportMap(Generate(tables, level, dark, seed + i), seed + i));
            }
            return 0;
        }
        Options options = Options.FromArgs(args[5..]);
        if (args[0] == "run" && options.Pack != null && options.StatelessMode)
        {
            // The orders and the replay are the request's and the result's, not files (Stateless.cs).
            StartStateless();
            options.Orders = "-";
            options.Replay = "-";
        }
        if (args[0] == "run" && options.Pack != null)
        {
            LogicSolarSystem taken;
            List<LogicSector> takeoverTargets;
            try
            {
                taken = PrepareTakeover(options, out takeoverTargets);
            }
            catch (ArgumentException error)
            {
                Console.WriteLine($"sim error {error.Message}");
                if (Stateless != null)
                {
                    StatelessError(error.Message);
                }
                return 2;
            }
            return Run(taken, takeoverTargets, options, level, seed);
        }
        if (options.StarFile != null)
        {
            if (args[0] == "scan")
            {
                return Scan(options.StarFile);
            }
            LogicSolarSystem saved = LoadStar(options.StarFile);
            if (args[0] == "map")
            {
                DescribeStar(saved);
                return 0;
            }
            if (args[0] != "run" || options.QuantumBase == null)
            {
                Console.Error.WriteLine("--star-file plays only map, or run with --quantum-base");
                return 2;
            }
            List<LogicSector> baseSector = PrepareQuantumStar(saved, options);
            return Run(saved, baseSector, options, level, seed);
        }
        // Artifacts only with a support wave to carry them: generating them takes random draws, so the same seed gives
        // a different map with them than the exported maps and the earlier lab runs.
        Strategy first = options.StrategyFiles?.Select(Strategy.Load).FirstOrDefault();
        LogicSolarSystem system = Generate(tables, level, dark, seed, artifacts: first != null && first.Transports + first.Miners > 0);
        if (args[0] == "travel")
        {
            return Travel(system, options, seed);
        }
        if (args[0] == "cross")
        {
            return Cross(tables, level, dark, seed, options);
        }
        List<LogicSector> targets = TargetSectors(system, tables, dark, level, options.Sectors);
        if (args[0] == "trial")
        {
            if (options.Spawns != null)
            {
                ApplySpawnPlan(system, tables, dark, level, options.Spawns);
            }
            targets = PrepareTrial(system, targets, options);
            PrintMap(system, tables, dark, level, seed);
            return Run(system, targets, options, level, seed);
        }
        if (args[0] == "duel")
        {
            targets = PrepareDuel(system, targets, options);
        }
        PrintMap(system, tables, dark, level, seed);
        if (args[0] == "map")
        {
            // For each dock point a Destroyer can take at each artifact planet, how far the other docks are.
            foreach (LogicSector sector in targets)
            {
                LogicStaticObject planet = sector.SortedPlanetsAndMoons.Values[0];
                for (byte angle = 0; angle < LogicDataTables.Instance.Globals.MaxDockAngleIndex; angle++)
                {
                    LogicVector2 spot = planet.GetDockPosition(angle);
                    string docks = string.Join(",", Docks(system)
                        .Where(dock => dock != planet)
                        .Select(dock => LogicVector2.distance(dock.GetDockPosition(0), spot))
                        .Where(distance => distance < 4000)
                        .OrderBy(distance => distance));
                    Console.WriteLine($"  dock distances ({sector.q},{sector.r}) angle {angle}: {docks}");
                }
            }
            return 0;
        }
        if (options.Spawns != null)
        {
            ApplySpawnPlan(system, tables, dark, level, options.Spawns);
        }
        return Run(system, targets, options, level, seed);
    }

    // Puts a recorded spawn plan into the generated star the way the server's generator hooks would
    // (LogicRedStarSystemGenerator calls globalSpawnGenerator and dynamicCerbGenerator, which the harness passes as null):
    // the star-wide "random map spawns", and each sector's scheduled spawns by sector type.
    private static void ApplySpawnPlan(LogicSolarSystem system, LogicDataTables tables, bool dark, int level, string path)
    {
        using JsonDocument document = JsonDocument.Parse(File.ReadAllText(path));
        JsonElement root = document.RootElement;
        if (root.GetProperty("dark").GetBoolean() != dark || root.GetProperty("level").GetInt32() != level)
        {
            Console.WriteLine($"  spawn plan {Path.GetFileName(path)} was recorded in another star type or level; used anyway");
        }
        LogicDynamicSpawnInfo Spawn(JsonElement entry)
        {
            JsonElement spread = entry.GetProperty("spread");
            return new LogicDynamicSpawnInfo
            {
                m_tickToSpawn = (int)(entry.GetProperty("seconds").GetDouble() * TicksPerSecond),
                m_shipsToSpawn = entry.GetProperty("ships").EnumerateArray().Select(name => tables.m_lstShipData.FindIndex(ship => ship.Name == name.GetString())).ToList(),
                m_distanceFromSectorCenter = entry.GetProperty("fromCentre").GetInt32(),
                m_minRange = spread[0].GetInt32(),
                m_maxRange = spread[1].GetInt32(),
                m_spawnDelay = (int)entry.GetProperty("delaySeconds").GetDouble(),
            };
        }
        List<LogicDynamicSpawnInfo> star = root.GetProperty("randomMapSpawns").EnumerateArray().Select(Spawn).ToList();
        system.RedStarStats.m_lstRandomMapSpawns = star.Count > 0 ? star : null;
        int sectors = 0;
        JsonElement bySector = root.GetProperty("sectorSpawns");
        foreach (LogicSector sector in system.HexGrid.Sectors.Where(sector => sector != null))
        {
            string name = SectorData(tables, dark, sector)?.Name;
            if (name != null && bySector.TryGetProperty(name, out JsonElement spawns))
            {
                sector.m_lstScheduledSpawns = spawns.EnumerateArray().Select(Spawn).ToList();
                sectors++;
            }
        }
        Console.WriteLine($"  spawn plan {Path.GetFileName(path)}: {star.Count} star-wide spawns, scheduled spawns in {sectors} sectors");
    }

    private static LogicSolarSystem Generate(LogicDataTables tables, int level, bool dark, int seed, bool artifacts = false)
    {
        LogicSolarSystemGenData genData = dark ? tables.GetDarkRedStarGenData() : tables.GetRegularRedStarGenData();
        LogicSolarSystem system = new LogicSolarSystem(1);
        List<LogicRSParticipant> players = new List<LogicRSParticipant> { new LogicRSParticipant(PlayerId, 2001, false, 0) };
        LogicRedStarSystemGenerator.DoGenerate(seed, system, genData, level, players, 0, artifacts ? new ServerArtifacts() : new NoArtifacts(), null, null, false, 0, dark);
        // The server shows a Red Star whole: every sector of a recorded Dark Red Star is seen by everyone when it loads.
        // A move order into a sector its player cannot see is refused (TID_CMD_CANT_SEND_SHIP_OUTSIDE_FOW).
        system.HexGrid.ForceEverythingVisible();
        return system;
    }

    // One generated map: the entry sector, and every sector with a planet or a ship, with its planet level (-1 for
    // none), its sector data index (Destroyers go for the highest) and the names of its Cerberus ships.
    private static string ExportMap(LogicSolarSystem system, int seed)
    {
        LogicStaticObject entry = EntryDock(system, system.IsDarkRedStar);
        LogicSector entrySector = system.HexGrid.GetSectorAtPosition(entry.GetPosition());
        var sectors = system.HexGrid.Sectors
            .Where(sector => sector != null && (sector.SortedShips.Count > 0 || sector.SortedPlanetsAndMoons.Count > 0))
            .Select(sector => new
            {
                q = sector.q,
                r = sector.r,
                level = sector.GetSectorRSPlanetLevel(),
                index = sector.SectorDataIndex,
                ships = sector.SortedShips.Values.Where(ship => !ship.IsPlayerShip()).Select(ShipName).ToList(),
            })
            .ToList();
        return JsonSerializer.Serialize(new { seed, edge = system.HexGrid.EdgeSize, entry = new[] { entrySector.q, entrySector.r }, sectors });
    }

    private static LogicRedStarSectorData SectorData(LogicDataTables tables, bool dark, LogicSector sector)
    {
        List<LogicRedStarSectorData> rows = dark ? tables.m_lstDarkRedStarSectors : tables.m_lstRegularRedStarSectors;
        return rows.FirstOrDefault(row => row.DataIndex == sector.SectorDataIndex);
    }

    private static string ShipName(LogicCapitalShip ship) => ship.GetCapitalShipData().Name;

    private static string Clock(int tick)
    {
        int seconds = tick / TicksPerSecond;
        return $"{seconds / 60}:{seconds % 60:00}";
    }

    private static void PrintMap(LogicSolarSystem system, LogicDataTables tables, bool dark, int level, int seed)
    {
        Console.WriteLine($"{(dark ? "DRS" : "RS")}{level} seed {seed}: {system.HexGrid.Sectors.Count} sectors, edge {system.HexGrid.EdgeSize}");
        foreach (LogicSector sector in system.HexGrid.Sectors)
        {
            if (sector == null)
            {
                continue;
            }
            List<string> ships = sector.SortedShips.Values.Select(ShipName).ToList();
            int planets = sector.SortedPlanetsAndMoons.Values.Count;
            if (ships.Count == 0 && planets == 0)
            {
                continue;
            }
            string name = SectorData(tables, dark, sector)?.Name ?? "-";
            Console.WriteLine($"  sector ({sector.q},{sector.r}) {name}: planets {planets}, ships [{string.Join(", ", ships)}]");
        }
    }

    private static MethodInfo Internal(string name) =>
        typeof(LogicCapitalShip).GetMethod(name, BindingFlags.Instance | BindingFlags.NonPublic)
        ?? throw new MissingMethodException($"LogicCapitalShip.{name}");

    private static LogicCapitalShip AddBattleship(LogicSolarSystem system, LogicStaticObject dock, Options options, byte angle = 0, bool quiet = false,
        List<(string Name, int Level)> loadout = null, string tag = "")
    {
        LogicCapitalShip ship = new LogicCapitalShip(LogicDataTables.Instance.GetBattleship(), addComponents: true);
        ship.OwnerPlayerId = PlayerId;
        system.AddShip(ship, duringLoad: false, dock, angle);
        ship.UpgradeToLevel(options.BattleshipLevel - 1);

        // ReplaceModule (the only way to swap the weapon the hull ships with) and OnModulesChanged are internal.
        MethodInfo replaceModule = Internal("ReplaceModule");
        MethodInfo onModulesChanged = Internal("OnModulesChanged");
        foreach ((string name, int level) in loadout ?? options.Modules)
        {
            LogicModuleData data = LogicDataTables.Instance.GetModuleByName(name) ?? throw new ArgumentException($"no module named {name}");
            int zeroBased = Math.Min(level, data.NumLevels) - 1;
            LogicModule module;
            if (data.SlotType == LogicModuleData.ModuleSlotType.Weapon)
            {
                module = (LogicModule)replaceModule.Invoke(ship, new object[] { data, zeroBased, 0, -1, -1 });
            }
            else
            {
                int slot = ship.GetModuleInstallSlot(data.DataIndex);
                module = slot == -1 ? null : ship.AddModule(data, zeroBased, slot);
            }
            if (!quiet)
            {
                Console.WriteLine(module == null ? $"  {tag}could not fit {name} {level}" : $"  {tag}fitted {name} {module.ZeroBasedUpgradeLevel + 1}");
            }
            onModulesChanged.Invoke(ship, null);
        }
        return ship;
    }

    private static LogicStaticObject EntryDock(LogicSolarSystem system, bool dark)
    {
        if (dark)
        {
            return system.GetStaticObjectByObjectId(system.RedStarStats.DRSEntryObjectId);
        }
        foreach (LogicSector sector in system.HexGrid.Sectors)
        {
            LogicSpaceBuilding gate = sector.SortedBuildings.Values.FirstOrDefault(b => b.OwnerPlayerId == PlayerId);
            if (gate != null)
            {
                return gate;
            }
        }
        return null;
    }

    private static List<LogicCapitalShip> Hostiles(LogicSolarSystem system, LogicCapitalShip ship, LogicSector sector) =>
        sector == null
            ? new List<LogicCapitalShip>()
            : sector.SortedShips.Values.Where(other => !other.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, other)).ToList();

    private static List<LogicSector> TargetSectors(LogicSolarSystem system, LogicDataTables tables, bool dark, int level, string which)
    {
        string topSuffix = $"_Lv{level}";
        return system.HexGrid.Sectors
            .Where(sector => sector != null && sector.SortedPlanetsAndMoons.Count > 0)
            .Where(sector =>
            {
                LogicRedStarSectorData data = SectorData(tables, dark, sector);
                // The Dark Red Star sector table has no IsArtifactPlanetSector column, so the row name is the marker.
                if (data == null || !(data.IsArtifactPlanetSector || data.Name.Contains("ArtifactPlanet", StringComparison.Ordinal)))
                {
                    return false;
                }
                return which == "all" || data.Name.EndsWith(topSuffix, StringComparison.Ordinal);
            })
            .ToList();
    }

    // One thing the Battleship is sent to do. "guards": dock at the sector's planet and kill every hostile in the
    // sector. "hunt": run down one ship (a covering Bomber) wherever it goes. "recover": wait at a quiet dock. "cover":
    // dock in a Bomber's target sector to draw its rockets off a teammate (CoverNeed). "exit": wait at the stargate for
    // the supernova.
    private sealed class Step
    {
        public string Kind = "guards";
        public LogicSector Sector;
        // "hunt": the quarry; "cover": the Bomber drawn.
        public int ShipId = -1;
        // "cover": the teammate's sector kept clear.
        public LogicSector Covered;
        public string Label = "";
        // "recover": where to wait; null when the ship is already somewhere quiet.
        public LogicStaticObject Dock;
        // The hostiles in the sector when the step started: its guards, which must all die, roamers among them.
        public HashSet<int> Guards = new HashSet<int>();
        // The ship is already teleporting into the sector, so starting the step flies nowhere.
        public bool Teleported;
    }

    private static List<LogicCapitalShip> CoveringBombers(LogicSolarSystem system, LogicSector target) =>
        system.SortedShips.Values
            .Where(other => other.AIHandler is { IsCerberusBomber: true })
            .Where(bomber =>
            {
                LogicVector2 bound = bomber.AIHandler.GetBoundSectorCoords();
                LogicSector home = system.HexGrid.GetSector(bound.x, bound.y);
                return home != null && home.DistanceFrom(target) <= 1;
            })
            .ToList();

    // The static object in the hostile's sector that docks closest to it. A player cannot order a Battleship into
    // empty space, so chasing means docking at an asteroid field, planet or building near the quarry.
    private static LogicStaticObject ChaseDock(LogicSolarSystem system, LogicCapitalShip ship, LogicCapitalShip quarry)
    {
        LogicSector sector = quarry.m_sector;
        if (sector == null)
        {
            return null;
        }
        IEnumerable<LogicStaticObject> docks = sector.SortedAsteroidFields.Values.Cast<LogicStaticObject>()
            .Concat(sector.SortedPlanetsAndMoons.Values)
            .Concat(sector.SortedBuildings.Values);
        return docks
            .Where(dock => dock.ObjectID != ship.DockedObjectID)
            .OrderBy(dock => LogicVector2.distanceSquared(dock.GetDockPosition(0), quarry.GetPosition()))
            .FirstOrDefault();
    }

    // Where to dock to bring the quarry into weapon range. A ship orbiting the sector centre (a Storm) comes round
    // again, so the dock nearest its orbit is where to wait. A ship already flying to a dock is met there: a Bomber
    // re-plans only once it has stopped, and always picks the dock farthest from the player's ships, so following it
    // to where it is now only sends it off again.
    private static LogicStaticObject PursuitDock(LogicSolarSystem system, LogicCapitalShip ship, LogicCapitalShip quarry)
    {
        LogicSector sector = quarry.m_sector;
        int orbit = quarry.GetCapitalShipData().RadialMoveRadius;
        // With --fix followStorm the ship follows a ship on a circle (LogicTravelComponentCustomMovement: a set number of
        // degrees a second round a fixed centre) dock to dock along its path: the dock nearest where it will be once the
        // ship has flown there.
        if (Fix("followStorm") && sector != null && quarry.GetWaypointTravelComponent().m_customMovement is LogicWaypointTravelComponent.LogicTravelComponentCustomMovement circle)
        {
            LogicVector2 from = ship.GetPosition();
            LogicVector2 Ahead(LogicStaticObject dock)
            {
                int seconds = ship.GetRoughEstimatedTimeToTravelDistanceInSeconds(LogicVector2.distance(from, dock.GetDockPosition(0)), dock.ObjectID);
                int degrees = (int)((circle.CurrentAngle / 10000L + (long)circle.RadialSpeed * seconds) % 360);
                return circle.Center + LogicMath.VectorFromPolarCoords(degrees, circle.Radius);
            }
            return sector.SortedAsteroidFields.Values.Cast<LogicStaticObject>()
                .Concat(sector.SortedPlanetsAndMoons.Values)
                .Concat(sector.SortedBuildings.Values)
                .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), Ahead(dock)))
                .FirstOrDefault();
        }
        if (sector != null && orbit > 0)
        {
            LogicVector2 centre = sector.GetCenterPosition(system.HexGrid);
            return sector.SortedAsteroidFields.Values.Cast<LogicStaticObject>()
                .Concat(sector.SortedPlanetsAndMoons.Values)
                .Concat(sector.SortedBuildings.Values)
                .OrderBy(dock => Math.Abs(LogicVector2.distance(dock.GetDockPosition(0), centre) - orbit))
                .FirstOrDefault();
        }
        List<LogicWaypoint> route = quarry.GetWaypointTravelComponent().m_waypoints;
        if (route.Count > 0)
        {
            LogicStaticObject heading = system.GetStaticObjectByObjectId(route[0].FinalWaypointObjectId);
            if (heading != null)
            {
                return heading;
            }
        }
        return ChaseDock(system, ship, quarry);
    }

    // Where a Destroyer will sit: the dock it is flying to, or where it is.
    private static LogicVector2 DestroyerSpot(LogicCapitalShip destroyer)
    {
        List<LogicWaypoint> route = destroyer.GetWaypointTravelComponent().m_waypoints;
        return route.Count > 0 ? route[route.Count - 1].FinalPosition : destroyer.GetPosition();
    }

    // Whether the straight flight from `from` to `to` passes a Destroyer, and with --fix retreatSafe the rest of a flying
    // one's way (DestroyerSpot), by more than its blast and `margin`. The ship's weapons fire on whatever comes into range
    // on the way, so a nearly dead Destroyer passed close dies at the ship's side.
    private static bool FlightClearOfBlast(LogicSolarSystem system, LogicCapitalShip destroyer, LogicVector2 from, LogicVector2 to, int margin)
    {
        int reach = BlastRadius(system, destroyer) + margin;
        LogicVector2 at = destroyer.GetPosition();
        LogicVector2 spot = destroyer.DockedObjectID == -1 ? DestroyerSpot(destroyer) : at;
        int length = Math.Max(1, LogicVector2.distance(from, to));
        for (int travelled = 0; travelled <= length; travelled += 100)
        {
            LogicVector2 point = new LogicVector2(from.x + (int)((long)(to.x - from.x) * travelled / length), from.y + (int)((long)(to.y - from.y) * travelled / length));
            if (LogicVector2.distance(point, at) <= reach || LogicVector2.distance(point, spot) <= reach)
            {
                return false;
            }
        }
        return true;
    }

    // Whether a spot is clear of a Destroyer's blast by more than `margin`. With --fix retreatSafe a Destroyer still
    // flying is taken anywhere on its way to where it is going (DestroyerSpot), as it may die at any point of it.
    private static bool ClearOfBlast(LogicSolarSystem system, LogicCapitalShip destroyer, LogicVector2 spot, int margin)
    {
        int blast = BlastRadius(system, destroyer);
        LogicVector2 from = destroyer.GetPosition();
        if (!Fix("retreatSafe") || destroyer.DockedObjectID != -1)
        {
            return LogicVector2.distance(from, spot) > blast + margin;
        }
        LogicVector2 to = DestroyerSpot(destroyer);
        double dx = to.x - from.x, dy = to.y - from.y;
        double length = dx * dx + dy * dy;
        double along = length <= 0 ? 0 : Math.Clamp(((spot.x - from.x) * dx + (spot.y - from.y) * dy) / length, 0, 1);
        double nearX = from.x + along * dx, nearY = from.y + along * dy;
        return Math.Sqrt((spot.x - nearX) * (spot.x - nearX) + (spot.y - nearY) * (spot.y - nearY)) > blast + margin;
    }

    // The damage of a ship's death blast (a module with ApplyAOEDamageOnDestroy), or 0.
    private static int BlastDamage(LogicSolarSystem system, LogicCapitalShip ship) =>
        ship.ModuleSlots?.Select(slot => slot.Module)
            .Where(module => module != null && module.m_data.ApplyAOEDamageOnDestroy)
            .Select(module => module.m_data.GetAOEDamage(module.ZeroBasedUpgradeLevel, system))
            .DefaultIfEmpty(0).Max() ?? 0;

    // The radius of a ship's death blast (a module with ApplyAOEDamageOnDestroy), or 0.
    private static int BlastRadius(LogicSolarSystem system, LogicCapitalShip ship) =>
        ship.ModuleSlots?.Select(slot => slot.Module)
            .Where(module => module != null && module.m_data.ApplyAOEDamageOnDestroy)
            .Select(module => module.m_data.GetEffectRadius(module.ZeroBasedUpgradeLevel, system, module.LightUpgradeLevel))
            .DefaultIfEmpty(0).Max() ?? 0;

    private static IEnumerable<LogicStaticObject> Docks(LogicSolarSystem system) =>
        system.SortedStaticObjects.Values.Where(dock => dock is not LogicStar && system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) != null);

    // Docks in the sector holding the spot: skim passes and the retreat before them stay in the fight's sector.
    private static IEnumerable<LogicStaticObject> SectorDocks(LogicSolarSystem system, LogicVector2 spot)
    {
        LogicSector sector = system.HexGrid.GetSectorAtPosition(spot);
        return Docks(system).Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) == sector);
    }

    // A dock inside weapon range of the spot but outside the blast, as near the middle of that band as possible.
    private static LogicStaticObject StandoffDock(LogicSolarSystem system, LogicVector2 spot, int blast, int range, Func<LogicVector2, bool> clear = null) =>
        Docks(system)
            .Where(dock => clear == null || clear(dock.GetDockPosition(0)))
            .Select(dock => (dock, distance: LogicVector2.distance(dock.GetDockPosition(0), spot)))
            .Where(pair => pair.distance > blast + StandoffMargin && pair.distance <= range - StandoffMargin)
            .OrderBy(pair => Math.Abs(pair.distance - (blast + range) / 2))
            .Select(pair => pair.dock)
            .FirstOrDefault();

    // A dock whose straight flight from `from` passes the spot inside weapon range but never inside the blast,
    // with the longest stretch of that flight in range.
    private static LogicStaticObject SkimDock(LogicSolarSystem system, LogicVector2 from, LogicVector2 spot, int blast, int range, Func<LogicVector2, bool> clear = null)
    {
        LogicStaticObject best = null;
        double bestChord = 0;
        foreach (LogicStaticObject dock in SectorDocks(system, spot).Where(dock => clear == null || clear(dock.GetDockPosition(0))))
        {
            LogicVector2 to = dock.GetDockPosition(0);
            double dx = to.x - from.x, dy = to.y - from.y;
            double length = Math.Sqrt(dx * dx + dy * dy);
            if (length < 1)
            {
                continue;
            }
            double along = ((spot.x - from.x) * dx + (spot.y - from.y) * dy) / length;
            double closestAlong = Math.Clamp(along, 0, length);
            double cx = from.x + dx * closestAlong / length - spot.x, cy = from.y + dy * closestAlong / length - spot.y;
            double closest = Math.Sqrt(cx * cx + cy * cy);
            double endDistance = LogicVector2.distance(to, spot);
            if (closest <= blast + StandoffMargin || closest > range - StandoffMargin || endDistance <= blast + StandoffMargin)
            {
                continue;
            }
            double half = Math.Sqrt((double)range * range - closest * closest);
            double chord = Math.Min(length, along + half) - Math.Max(0, along - half);
            if (chord > bestChord)
            {
                bestChord = chord;
                best = dock;
            }
        }
        return best;
    }

    // The nearest dock out of weapon range of the spot that a skim pass can start from.
    private static LogicStaticObject RetreatDock(LogicSolarSystem system, LogicCapitalShip ship, LogicVector2 spot, int blast, int range) =>
        SectorDocks(system, spot)
            .Where(dock => LogicVector2.distance(dock.GetDockPosition(0), spot) > range + StandoffMargin)
            .OrderBy(dock => LogicVector2.distanceSquared(dock.GetDockPosition(0), ship.GetPosition()))
            .Take(12)
            .FirstOrDefault(dock => SkimDock(system, dock.GetDockPosition(0), spot, blast, range) != null);

    // Somewhere in the sector to fly to when its planet is gone: next to its nearest hostile, else nearest its centre.
    private static LogicStaticObject DockInSector(LogicSolarSystem system, LogicCapitalShip ship, LogicSector sector)
    {
        LogicCapitalShip quarry = Hostiles(system, ship, sector).OrderBy(h => LogicVector2.distanceSquared(ship.GetPosition(), h.GetPosition())).FirstOrDefault();
        if (quarry != null)
        {
            return ChaseDock(system, ship, quarry);
        }
        return CentreDock(system, sector);
    }

    private static LogicStaticObject CentreDock(LogicSolarSystem system, LogicSector sector)
    {
        LogicVector2 centre = sector.GetCenterPosition(system.HexGrid);
        return sector.SortedAsteroidFields.Values.Cast<LogicStaticObject>()
            .Concat(sector.SortedPlanetsAndMoons.Values)
            .Concat(sector.SortedBuildings.Values)
            .OrderBy(dock => LogicVector2.distanceSquared(dock.GetDockPosition(0), centre))
            .FirstOrDefault();
    }

    // Destroyers named in --guards for a duel. They are not placed with the others: like the game's own, they spawn at
    // the star at options.DestroyerAt seconds (SpawnCerberusDestroyer) and fly to the arena planet.
    private static readonly List<LogicCapitalShipData> DuelDestroyers = new List<LogicCapitalShipData>();
    private static LogicStaticObject DuelPlanet;
    // The ShipAIHandler value that LogicAIHandler.CreateShipAIHandler turns into a LogicDestroyerAIHandler.
    private const int DestroyerAIHandlerType = 6;

    private static void SpawnDuelDestroyers(LogicSolarSystem system)
    {
        // AIHandler.SetForceDestination is internal; the game uses it to send a Destroyer to one planet.
        MethodInfo forceDestination = typeof(LogicAIHandler).GetMethod("SetForceDestination", BindingFlags.Instance | BindingFlags.NonPublic)
            ?? throw new MissingMethodException("LogicAIHandler.SetForceDestination");
        LogicSector star = system.HexGrid.GetSectorAtPosition(LogicVector2.Zero);
        LogicRandom rng = system.CreateNewRandom();
        foreach (LogicCapitalShipData data in DuelDestroyers)
        {
            LogicCapitalShip destroyer = new LogicCapitalShip(data, addComponents: true);
            destroyer.OwnerPlayerId = 0L;
            destroyer.SetDockedObjectID(-1);
            destroyer.SetPosition(star.GetRandomPositionInSector(LogicVector2.Zero, system.HexGrid, rng, 200));
            system.AddShip(destroyer, duringLoad: false, null, 0);
            forceDestination.Invoke(destroyer.AIHandler, new object[] { DuelPlanet.ObjectID });
            destroyer.AIHandler.PickNextDestination();
        }
        DuelDestroyers.Clear();
    }

    // Empties the star of Cerberus ships and timed spawns, then places options.Guards in the artifact sector nearest
    // the entry with the generator's own placement. Returns that sector as the only target.
    private static List<LogicSector> PrepareDuel(LogicSolarSystem system, List<LogicSector> candidates, Options options)
    {
        EmptyStar(system);
        LogicStaticObject entry = system.GetStaticObjectByObjectId(system.RedStarStats.DRSEntryObjectId);
        LogicVector2 from = entry?.GetPosition() ?? new LogicVector2(0, 0);
        LogicSector arena = candidates.OrderBy(sector => LogicVector2.distanceSquared(from, sector.GetCenterPosition(system.HexGrid))).First();
        LogicStaticObject planet = arena.SortedPlanetsAndMoons.Values[0];
        LogicRandom rng = system.CreateNewRandom();
        DuelPlanet = planet;
        foreach ((string name, int count) in options.Guards)
        {
            LogicCapitalShipData data = LogicDataTables.Instance.GetShipByName(name) ?? throw new ArgumentException($"no ship named {name}");
            if (data.ShipAIHandler == DestroyerAIHandlerType)
            {
                DuelDestroyers.AddRange(Enumerable.Repeat(data, count));
                continue;
            }
            HashSet<int> before = system.SortedShips.Values.Select(other => other.ObjectID).ToHashSet();
            if (data.RadialMoveRadius > 0)
            {
                LogicCerberusGroupData.PlaceStorms(count, data, arena, rng, system, null);
            }
            else
            {
                LogicCerberusGroupData.PlaceShips(count, data, arena, rng, system, null, null, false);
            }
        }
        return new List<LogicSector> { arena };
    }

    // Where Run starts its Battleships instead of the entry gate ("trial").
    private static LogicStaticObject TrialStart;

    // One target sector on its own, for quick trials of how a strategy fights it: the sector keeps its own guards and
    // its scheduled reinforcements; every other Cerberus ship, every other sector's scheduled spawns, the star-wide
    // spawns and the Destroyers go. The star then ticks with no player until ArriveSeconds, so reinforcements land
    // when they would on a ship arriving then, and the Battleship starts at the dock nearest the sector in a
    // neighbouring sector. TrialDestroyers Destroyers fly to the sector's planet DestroyerAt seconds after it arrives.
    // Bombers in neighbouring sectors, roaming spawns and other players are left out.
    private static List<LogicSector> PrepareTrial(LogicSolarSystem system, List<LogicSector> candidates, Options options)
    {
        string[] parts = options.TrialSector.Split(',');
        LogicSector arena = parts.Length == 2
            ? system.HexGrid.GetSector(int.Parse(parts[0]), int.Parse(parts[1]))
            : candidates.ElementAtOrDefault(int.Parse(options.TrialSector));
        if (arena == null)
        {
            throw new ArgumentException($"no target sector {options.TrialSector}: the star has {candidates.Count}");
        }
        List<LogicCapitalShip> covering = options.TrialCoveringBombers ? CoveringBombers(system, arena) : new List<LogicCapitalShip>();
        foreach (LogicCapitalShip other in system.SortedShips.Values.Where(other => !other.IsPlayerShip() && other.m_sector != arena && !covering.Contains(other)).ToList())
        {
            system.RemoveFleet(other, false, false, true);
        }
        FieldInfo destroyers = typeof(LogicRedStarMissionStats).GetField("m_totalDestroyersToSpawn", BindingFlags.Instance | BindingFlags.NonPublic)
            ?? throw new MissingFieldException("LogicRedStarMissionStats.m_totalDestroyersToSpawn");
        destroyers.SetValue(system.RedStarStats, 0);
        system.RedStarStats.m_lstRandomMapSpawns = null;
        foreach (LogicSector sector in system.HexGrid.Sectors.Where(sector => sector != null && sector != arena))
        {
            sector.m_lstScheduledSpawns?.Clear();
        }
        DuelPlanet = arena.SortedPlanetsAndMoons.Values.FirstOrDefault();
        LogicCapitalShipData destroyer = LogicDataTables.Instance.GetCerberusDestroyer(system);
        if (DuelPlanet != null && destroyer != null)
        {
            DuelDestroyers.AddRange(Enumerable.Repeat(destroyer, options.TrialDestroyers));
        }
        for (int tick = 0; tick < options.ArriveSeconds * TicksPerSecond; tick++)
        {
            system.Tick();
        }
        LogicVector2 centre = arena.GetCenterPosition(system.HexGrid);
        TrialStart = Docks(system)
            .Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at && LogicSector.HexDistance(at, arena) == 1)
            .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), centre))
            .FirstOrDefault();
        Console.WriteLine($"trial: sector ({arena.q},{arena.r}) alone, arriving at {options.ArriveSeconds} s, {options.TrialDestroyers} Destroyer(s) at {options.DestroyerAt} s after arrival, guards [{string.Join(", ", arena.SortedShips.Values.Where(other => !other.IsPlayerShip()).Select(ShipName))}]{(covering.Count > 0 ? $", {covering.Count(b => b.m_sector != arena)} covering Bomber(s) next door" : "")}");
        return new List<LogicSector> { arena };
    }

    // No Cerberus ships, Destroyers or timed spawns.
    private static void EmptyStar(LogicSolarSystem system)
    {
        foreach (LogicCapitalShip other in system.SortedShips.Values.Where(other => !other.IsPlayerShip()).ToList())
        {
            system.RemoveFleet(other, false, false, true);
        }
        FieldInfo destroyers = typeof(LogicRedStarMissionStats).GetField("m_totalDestroyersToSpawn", BindingFlags.Instance | BindingFlags.NonPublic)
            ?? throw new MissingFieldException("LogicRedStarMissionStats.m_totalDestroyersToSpawn");
        destroyers.SetValue(system.RedStarStats, 0);
        system.RedStarStats.m_lstRandomMapSpawns = null;
    }

    private static IEnumerable<LogicStaticObject> SectorObjects(LogicSector sector) =>
        sector.SortedAsteroidFields.Values.Cast<LogicStaticObject>()
            .Concat(sector.SortedPlanetsAndMoons.Values)
            .Concat(sector.SortedBuildings.Values);

    // Where a Battleship sits in a sector: at its planet, else at the dock nearest the centre.
    private static LogicStaticObject HomeDock(LogicSolarSystem system, LogicSector sector) =>
        sector.SortedPlanetsAndMoons.Values.FirstOrDefault() ?? CentreDock(system, sector);

    private static int TotalHealth(LogicCapitalShip ship) => ship.CurrentHP + Shield(ship);

    // Lists, for every pair of sectors with docks, how far the nearest dock of one is from the main dock of the
    // other (Teleport checks its range against the target's position), then times one flight of 1, 2 and 3 hexes
    // from the entry and one Teleport, all in an emptied star.
    private static int Travel(LogicSolarSystem system, Options options, int seed)
    {
        EmptyStar(system);
        List<LogicSector> withDocks = system.HexGrid.Sectors.Where(sector => sector != null && SectorObjects(sector).Any()).ToList();
        foreach (LogicSector from in withDocks)
        {
            LogicVector2 spot = HomeDock(system, from).GetDockPosition(0);
            foreach (LogicSector to in withDocks.Where(to => to != from))
            {
                int nearest = SectorObjects(to).Min(dock => LogicVector2.distance(spot, dock.GetPosition()));
                int home = LogicVector2.distance(spot, HomeDock(system, to).GetPosition());
                Console.WriteLine($"pair seed {seed} ({from.q},{from.r}) ({to.q},{to.r}) hexes {LogicSector.HexDistance(from, to)} nearest {nearest} home {home}");
            }
        }

        LogicStaticObject entry = EntryDock(system, system.IsDarkRedStar);
        LogicCapitalShip ship = AddBattleship(system, entry, options);
        int tick = 0;
        foreach (int hexes in new[] { 1, 2, 3 })
        {
            LogicSector here = system.HexGrid.GetSectorAtPosition(ship.GetPosition());
            LogicSector there = withDocks.FirstOrDefault(sector => LogicSector.HexDistance(here, sector) == hexes);
            if (there == null)
            {
                continue;
            }
            LogicStaticObject dock = HomeDock(system, there);
            int distance = LogicVector2.distance(ship.GetPosition(), dock.GetDockPosition(0));
            LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
            travel.AddWaypoint(dock, 0);
            int start = tick, departed = -1;
            while (ship.DockedObjectID != dock.ObjectID && tick - start < 600 * TicksPerSecond)
            {
                system.Tick();
                tick++;
                if (departed < 0 && !travel.IsPreparingToDepart())
                {
                    departed = tick;
                }
            }
            Console.WriteLine($"flight seed {seed} hexes {hexes} distance {distance}: departs after {(departed - start) / (double)TicksPerSecond:0.00} s, docked after {(tick - start) / (double)TicksPerSecond:0.00} s, distance / speed {distance / (double)ship.GetCurrentMaxSpeed(dock.ObjectID):0.00} s");
        }
        LogicModule teleport = ship.GetTeleportModule();
        LogicSector at = system.HexGrid.GetSectorAtPosition(ship.GetPosition());
        LogicStaticObject jump = withDocks.Where(sector => LogicSector.HexDistance(at, sector) == 2)
            .Select(sector => HomeDock(system, sector))
            .FirstOrDefault(dock => teleport != null && dock.ObjectID != ship.DockedObjectID && TryTeleport(system, ship, dock, tick));
        if (jump != null)
        {
            int start = tick;
            while (ship.DockedObjectID != jump.ObjectID && tick - start < 60 * TicksPerSecond)
            {
                system.Tick();
                tick++;
            }
            Console.WriteLine($"teleport seed {seed}: docked after {(tick - start) / (double)TicksPerSecond:0.00} s, cooldown left {teleport.ActivateCooldownTimer / (double)TicksPerSecond:0.00} s");
        }
        return 0;
    }

    // A Battleship docked next to the guards' sector for `seconds`: the time and size of every hit it takes.
    private static void Stay(LogicSolarSystem system, LogicCapitalShip ship, LogicSector guarded, int count, int seed, int seconds)
    {
        // Bombers only fire at players on this list, as in a started Red Star.
        if (!system.PlayersWithAccess.Contains(PlayerId))
        {
            system.PlayersWithAccess[system.PlayersWithAccess.IndexOf(0L)] = PlayerId;
        }
        int last = TotalHealth(ship);
        List<string> hits = new List<string>();
        HashSet<int> rockets = new HashSet<int>();
        for (int tick = 1; tick <= seconds * TicksPerSecond && system.GetCapitalShipByObjectId(ship.ObjectID) != null; tick++)
        {
            system.Tick();
            foreach (LogicProjectile rocket in system.SortedProjectiles.Values)
            {
                rockets.Add(rocket.ObjectID);
            }
            int total = TotalHealth(ship);
            if (total < last)
            {
                hits.Add($"{tick / (double)TicksPerSecond:0.0}s:{last - total}");
            }
            last = total;
        }
        Console.WriteLine($"stay seed {seed} next to ({guarded.q},{guarded.r}) guards {count}: {rockets.Count} rockets fired, {hits.Count} hits [{string.Join(" ", hits)}]");
    }

    // For every straight line of three sectors whose ends have docks and whose middle has asteroid fields, a fresh
    // star with only options.Guards, placed in the middle sector by the generator's own placement, and a Battleship
    // flying from the main dock at one end to the main dock at the other. Activated modules stay unused. Logs the
    // damage taken on the way (shield and hull, before any regeneration), the time spent in the middle sector, and the
    // damage taken in the 30 seconds after docking. With options.StaySeconds the Battleship instead stays docked at
    // the first end for that long, and the rockets fired at it and every hit it takes are logged.
    private static int Cross(LogicDataTables tables, int level, bool dark, int seed, Options options)
    {
        LogicSolarSystem layout = Generate(tables, level, dark, seed);
        foreach (LogicSector middle in layout.HexGrid.Sectors.Where(sector => sector != null && sector.SortedAsteroidFields.Count > 0).ToList())
        {
            for (int d = 0; d < 3; d++)
            {
                LogicVector2 step = LogicHexGridMap.AdjacentCellIndices[d];
                LogicSector a = layout.HexGrid.GetSector(middle.q - step.x, middle.r - step.y);
                LogicSector c = layout.HexGrid.GetSector(middle.q + step.x, middle.r + step.y);
                if (a == null || c == null || !SectorObjects(a).Any() || !SectorObjects(c).Any())
                {
                    continue;
                }
                LogicSolarSystem system = Generate(tables, level, dark, seed);
                EmptyStar(system);
                LogicSector from = system.HexGrid.GetSector(a.q, a.r), through = system.HexGrid.GetSector(middle.q, middle.r), to = system.HexGrid.GetSector(c.q, c.r);
                LogicRandom rng = system.CreateNewRandom();
                int count = 0;
                foreach ((string name, int n) in options.Guards)
                {
                    LogicCapitalShipData data = LogicDataTables.Instance.GetShipByName(name) ?? throw new ArgumentException($"no ship named {name}");
                    LogicCerberusGroupData.PlaceShips(n, data, through, rng, system, null, null, false);
                    count += n;
                }
                LogicCapitalShip ship = AddBattleship(system, HomeDock(system, from), options);
                if (options.StaySeconds > 0)
                {
                    Stay(system, ship, through, count, seed, options.StaySeconds);
                    continue;
                }
                LogicStaticObject dock = HomeDock(system, to);
                int distance = LogicVector2.distance(ship.GetPosition(), dock.GetDockPosition(0));
                ship.GetWaypointTravelComponent().AddWaypoint(dock, 0);
                int tick = 0, inside = 0, arrived = -1, last = TotalHealth(ship);
                long onTheWay = 0, after = 0;
                while (system.GetCapitalShipByObjectId(ship.ObjectID) != null && tick < 300 * TicksPerSecond && (arrived < 0 || tick - arrived < 30 * TicksPerSecond))
                {
                    system.Tick();
                    tick++;
                    if (system.GetCapitalShipByObjectId(ship.ObjectID) == null)
                    {
                        break;
                    }
                    int total = TotalHealth(ship);
                    if (total < last)
                    {
                        if (arrived < 0)
                        {
                            onTheWay += last - total;
                        }
                        else
                        {
                            after += last - total;
                        }
                    }
                    last = total;
                    if (ship.m_sector == through)
                    {
                        inside++;
                    }
                    if (arrived < 0 && ship.DockedObjectID == dock.ObjectID)
                    {
                        arrived = tick;
                    }
                }
                int left = Hostiles(system, ship, through).Count;
                Console.WriteLine($"cross seed {seed} ({from.q},{from.r})>({through.q},{through.r})>({to.q},{to.r}) distance {distance} guards {count}: " +
                    $"damage on the way {onTheWay}, after docking {after}, {inside / (double)TicksPerSecond:0.0} s in the middle, " +
                    $"{(arrived < 0 ? "never docked" : $"docked after {arrived / (double)TicksPerSecond:0.0} s")}, guards left {left}");
            }
        }
        return 0;
    }

    // One player Battleship and the step it is on. All pilots share one tick loop, so several Battleships work the
    // star at the same time, each in its own sector.
    private sealed class Pilot
    {
        public LogicCapitalShip Ship;
        public int ShipId;
        public Strategy Strategy;
        // Flown by the simulator's orders (Sim.cs) rather than the scripted player, since TakenOverTick.
        public bool Manual;
        public int TakenOverTick = -1;
        public List<(string Name, int Level)> Loadout;
        // Put in front of every log line for this ship: empty for a lone Battleship, "BS2: " in a fleet.
        public string Tag = "";
        public LogicSector Current;
        public readonly Queue<Step> Steps = new Queue<Step>();
        public Step Step;
        public int StepStart;
        public int HullAtStart;
        public LogicStaticObject Planet;
        public int LastInRangeTick;
        public int LastChaseTick;
        public bool Reached;
        // The step's fight cost was logged at first contact.
        public bool CostLogged;
        // Strategy.RepairDive: 0 none, 1 teleporting clear of the Hydra, 2 drone launched and followed in; since when,
        // and the dock by the Hydra the drone is sent to.
        public int DiveStage;
        public int DiveTick;
        public int DiveRetryTick = -1;
        public LogicStaticObject DiveTarget;
        public int DiveFocusId = -1;
        public LogicSector DiveSector;
        // Set once the ship has started for the stargate ahead of the supernova: it stays committed to it.
        public bool LeavingForSupernova;
        public string DiveBlockedReason;
        // Strategy.DecoyPull: 0 none, 1 teleporting to the next sector, 2 Decoy sent, waiting for the guards to follow it;
        // since when.
        public int PullStage;
        public int PullTick;
        // A retreat's refuge, teleported to once the ship has stepped out of reach (Strategy.RetreatStepOut).
        public LogicStaticObject PendingRefuge;
        // The Bomber pounce: volleys let go by while guards sat by the Bomber, and when the last was counted.
        public int PounceWaits;
        public int PounceWaitTick = -1;
        // Why the travel teleport last declined a flight worth one (TravelTeleport), so each reason is logged once.
        public string TravelDeclined;
        // Where the ship was on the last tick, to tell a Teleport landing.
        public LogicVector2? LastPosition;
        // The tick an EMP fired instead of a retreat stops holding (empBeforeRetreat): the module's own timers start a tick later.
        public int EmpHoldUntil = -1;
        // The Bomber's sector the ship is holding in for the guards to come (baitGuards), and since when.
        public LogicSector BaitSector;
        public int BaitStartTick;
        // The last tick a move was refused for passing a primed Destroyer (primedBlast), so the refusal logs once a while.
        public int PrimedHoldLogTick = -1;
        public bool Skim;
        // Hull plus shield over the last IntakeWindowSeconds, for the damage the ship is taking now.
        public readonly Queue<(int Tick, int Total)> Intake = new Queue<(int, int)>();
        public bool TeleFinished;
        public readonly Queue<(int Tick, int Hp)> DestroyerHp = new Queue<(int, int)>();
        public int LastTotal;
        public int PreparingSince = -1;
        public bool JustRecovered;
        // The Destroyer "avoid" is watching, with its recent HP to judge how soon it dies.
        public int ThreatId = -1;
        public readonly Queue<(int Tick, int Hp)> ThreatHp = new Queue<(int, int)>();
        public readonly HashSet<int> SeenHostiles = new HashSet<int>();
        // Sectors the pilot's current route crosses ahead of it, cleared once it is docked with no route left.
        public readonly HashSet<LogicSector> RouteSectors = new HashSet<LogicSector>();
        // Hostiles that appeared in the ship's sector over the last BurstWindowTicks, once it had been there
        // ArrivalSettleTicks: spawns (waves, ships a dying Phoenix or Hydra drops) and ships flying in.
        public readonly Queue<(int Tick, int Id)> Arrivals = new Queue<(int, int)>();
        public LogicSector ArrivalSector;
        public int ArrivalSectorSince;
        // Occupied sectors the current route could not avoid when it was planned (GoFree); only a sector outside
        // this set makes the pilot re-route.
        public HashSet<LogicSector> RouteAccepted = new HashSet<LogicSector>();
        // Hull plus shield over the last few seconds, to judge how soon the ship would die (Strategy.RetreatSecondsLeft).
        public readonly Queue<(int Tick, int Total)> Health = new Queue<(int, int)>();
        public readonly Dictionary<int, string> HostileNames = new Dictionary<int, string>();
        // Enemies that had the ship within their reach (weapon range, or blast radius for a Destroyer) at the last
        // tick it was alive, logged when it is lost.
        public List<string> InReach = new List<string>();
    }

    // The work the pilots share: target sectors nobody has taken yet, and the Bombers already being hunted.
    private sealed class Plan
    {
        public List<Pilot> Pilots;
        public List<LogicSector> Remaining;
        public string Bombers;
        public readonly HashSet<int> Hunted = new HashSet<int>();
        public LogicStaticObject Entry;
        public int Cleared;
        public int BombersKilled;
        // Strategy.Clear "star": sweep the rest of the star once the targets are done. StartCerberus holds the Cerberus
        // ships present when the run began; StartClearedTick is when the last of them died (-1 until then).
        public bool ClearStar;
        // The star's target sectors, as chosen at the start.
        public HashSet<LogicSector> TargetSectors = new HashSet<LogicSector>();
        public HashSet<int> StartCerberus = new HashSet<int>();
        public int StartClearedTick = -1;
        // The stargate, when the star will explode: finished pilots dock there, and every pilot leaves for it in time.
        public LogicStaticObject Stargate;
        // When the plan's work was done (-1 until then), and when the star exploded (-1 until then).
        public int DoneTick = -1;
        public int ExplodedTick = -1;
        // The support wave: the sectors that must be clear before it jumps in (the mining sectors and the lower
        // planets), its ships once in, which artifact (by job id) each Transport has claimed, and the tally.
        public HashSet<LogicSector> SafeZone = new HashSet<LogicSector>();
        public List<Support> Supports = new List<Support>();
        public bool WaveIn;
        public Dictionary<int, Support> Claims = new Dictionary<int, Support>();
        public int HomeTop, HomeTopBoosted, Burned, ExtendedSeconds, Boosts;
    }

    // A Transport or Miner the lab flies for the player (SupportUpdate).
    private sealed class Support
    {
        public LogicCapitalShip Ship;
        public bool Transport;
        public string Tag;
        public string State = "start";
        public LogicStaticObject Going;
        // Moving away from a roamer, or from where one is about to spawn (SupportEvade).
        public bool Evading;
    }

    // Set by --replay: records the run for the replay viewer (capture/viewer).
    private static ReplayRecorder Replay;

    // The behaviour changes under trial that this run turns on (--fix).
    private static HashSet<string> Fixes = new HashSet<string>();
    private static bool Fix(string name) => Fixes.Contains(name);

    // The run's plan, which the routing helpers read to keep pilots out of each other's sectors.
    private static Plan ActivePlan;

    private static void Log(int tick, string indent, Pilot pilot, string text) => Console.WriteLine($"{Clock(tick)}{indent}{pilot.Tag}{text}");

    private static bool Alive(LogicSolarSystem system, Pilot pilot) => system.GetCapitalShipByObjectId(pilot.ShipId) != null;

    // MaxBattleshipsPerPlayer from the star's generator data, indexed by level the way DoGenerate indexes it.
    private static int BattleshipLimit(LogicSolarSystem system, int level)
    {
        LogicSolarSystemGenData genData = system.IsDarkRedStar ? LogicDataTables.Instance.GetDarkRedStarGenData() : LogicDataTables.Instance.GetRegularRedStarGenData();
        return level >= 0 && level < genData.MaxBattleshipsPerPlayer.Count ? genData.MaxBattleshipsPerPlayer[level] : 1;
    }

    private static int Run(LogicSolarSystem system, List<LogicSector> targets, Options options, int level, int seed)
    {
        // A started Red Star lists its players here; Bombers only fire at players on this list.
        if (system.IsRedStar() && !system.PlayersWithAccess.Contains(PlayerId))
        {
            int free = system.PlayersWithAccess.IndexOf(0L);
            system.PlayersWithAccess[free] = PlayerId;
        }
        LogicStaticObject entry = TrialStart ?? EntryDock(system, system.IsDarkRedStar);
        if (entry == null)
        {
            Console.Error.WriteLine("no entry gate found");
            return 1;
        }
        List<Strategy> strategies = options.StrategyFiles?.Select(Strategy.Load).ToList() ?? new List<Strategy> { Strategy.FromOptions(options) };
        int limit = BattleshipLimit(system, level);
        int count = Math.Clamp(options.Ships, 1, Math.Max(1, limit));
        if (count != options.Ships)
        {
            Console.WriteLine($"  {options.Ships} Battleships asked for; this star allows {limit} a player");
        }
        List<Pilot> pilots = new List<Pilot>();
        if (TakeoverRun)
        {
            pilots.Add(TakeoverPilot(system, strategies[0]));
            count = 0;
        }
        for (int i = 0; i < count; i++)
        {
            Strategy strategy = strategies[Math.Min(i, strategies.Count - 1)];
            // --modules wins; otherwise the fit the strategy was made for, else the default fit.
            List<(string Name, int Level)> loadout = options.ModulesGiven || strategy.Loadout == null ? options.Fleet[Math.Min(i, options.Fleet.Count - 1)] : strategy.Loadout;
            bool sameAsFirst = i > 0 && pilots[0].Loadout.SequenceEqual(loadout);
            LogicCapitalShip added = AddBattleship(system, entry, options, (byte)i, quiet: sameAsFirst, loadout, count > 1 ? $"BS{i + 1}: " : "");
            List<string> missing = strategy.Requires.Where(module => loadout.All(fitted => fitted.Name != module)).ToList();
            if (missing.Count > 0)
            {
                Console.WriteLine($"  {(count > 1 ? $"BS{i + 1}: " : "")}strategy {strategy.Name} needs {string.Join(", ", missing)}, which this fit lacks");
            }
            pilots.Add(new Pilot { Ship = added, ShipId = added.ObjectID, Tag = count > 1 ? $"BS{i + 1}: " : "", Current = added.m_sector, Strategy = strategy, Loadout = loadout });
        }
        count = pilots.Count;
        // A takeover resumed after your Battleship was lost has none until Refresh at gate brings one.
        LogicCapitalShip lead = pilots[0].Ship;
        LogicModule weapon = lead?.GetWeaponModule(-1);
        int weaponRange = weapon == null ? 0 : LogicCombatComponent.GetWeaponRange(weapon, system);
        if (lead != null)
        {
            Console.WriteLine($"Battleship {lead.ShipUpgradeLevel + 1}{(count > 1 ? $" x{count}" : "")}: hull {lead.CurrentHP}/{lead.MaxHP}, shield {Shield(lead)}, weapon {weapon.m_data.Name} range {weaponRange}");
        }

        Plan plan = new Plan { Pilots = pilots, Remaining = new List<LogicSector>(targets), Entry = entry, Bombers = strategies[0].Bombers ?? options.Bombers, ClearStar = strategies[0].Clear == "star" };
        plan.StartCerberus.UnionWith(Cerberus(system).Select(ship => ship.ObjectID));
        plan.TargetSectors.UnionWith(targets);
        Strategy lead0 = strategies[0];
        if (lead0.Transports + lead0.Miners > 0 && system.IsRedStar())
        {
            // The mining sectors and the lower artifact planets, next to the entry: the support wave jumps in once they are
            // clear and no Destroyer is left. They come after the big planets and the Destroyers (NextStep).
            plan.SafeZone.UnionWith(system.HexGrid.Sectors.Where(sector => sector != null && !targets.Contains(sector)
                && SectorData(LogicDataTables.Instance, system.IsDarkRedStar, sector) is LogicRedStarSectorData data
                && (data.Name.Contains("Mine_Risk2", StringComparison.Ordinal) || data.Name.Contains("ArtifactPlanet", StringComparison.Ordinal))));
            plan.TargetSectors.UnionWith(plan.SafeZone);
            Console.WriteLine($"support wave: {lead0.Transports} Transports, {lead0.Miners} Miners, after {string.Join(" ", plan.SafeZone.Select(s => $"({s.q},{s.r})"))} are clear and no Destroyer is left");
        }
        ActivePlan = plan;
        Fixes = options.Fixes;
        List<int> lifetimes = system.IsRedStar() ? system.GetSolarSystemGenData()?.Lifetime : null;
        int lifetime = lifetimes != null && system.SolarSystemGenLevel < lifetimes.Count ? lifetimes[system.SolarSystemGenLevel] : 0;
        if (options.Supernova && system.IsRedStar() && system.m_star != null && lifetime > 0)
        {
            system.m_star.SetSupernova(lifetime);
            plan.Stargate = system.SortedStaticObjects.Values.FirstOrDefault(item => item.Data == LogicDataTables.Instance.GetStargate());
            // A ship docked at the stargate jumps home at the supernova only with a home system to go to
            // (LogicCapitalShip.AttemptToJumpToHomeSystemAutomaticallyDuringSupernova).
            foreach (Pilot pilot in pilots)
            {
                pilot.Ship.HomeSystemID = 1;
            }
            Console.WriteLine($"the star explodes at {Clock(lifetime * TicksPerSecond)}; the stargate is dock {plan.Stargate?.ObjectID.ToString() ?? "missing"}");
        }
        List<int> startPlanets = system.SortedStaticObjects.Values.OfType<LogicPlanet>().Select(planet => planet.ObjectID).ToList();
        List<int> targetPlanets = targets.SelectMany(sector => sector.SortedPlanetsAndMoons.Values.OfType<LogicPlanet>()).Select(planet => planet.ObjectID).ToList();
        TopArtifactsAtStart = targets.SelectMany(sector => sector.SortedPlanetsAndMoons.Values).Sum(planet => MyArtifacts(planet).Count());
        Console.WriteLine($"targets ({options.Sectors}{(plan.ClearStar ? ", then the whole star" : "")}): {string.Join(" ", plan.Remaining.Select(s => $"({s.q},{s.r})"))}, bombers {plan.Bombers}, strategies {string.Join(", ", pilots.Select(p => p.Strategy.Name).Distinct())}");

        if (options.Replay != null)
        {
            Replay = new ReplayRecorder(system, system.CurrentSubtick, PlayerId, "You")
            {
                Title = TakeoverRun
                    ? $"Quantum Star: taken over at {options.Takeover}"
                    : options.QuantumBase != null
                    ? $"Quantum Star, your base level {options.QuantumBase.Split(':')[0]}: recorded star in a flare-up, one Battleship {options.BattleshipLevel}"
                    : $"{(system.IsDarkRedStar ? "Dark Red Star" : "Red Star")} {level}, seed {seed}: {count} Battleship{(count > 1 ? "s" : "")} {options.BattleshipLevel}, strategy {string.Join(" + ", pilots.Select(p => p.Strategy.Name).Distinct())}, Bombers {plan.Bombers}",
            };
            for (int i = 0; i < count && count > 1; i++)
            {
                Replay.Label(pilots[i].ShipId, $"{i + 1}");
            }
        }

        if (options.Orders != null)
        {
            SimStart(system, pilots, options);
        }
        int tick = Stateless?.From ?? 0;
        int capTicks = options.CapSeconds * TicksPerSecond;
        // The planets standing and the Cerberus ships left just before the supernova, which removes them all.
        HashSet<int> standing = null;
        int cerberusLeft = 0;
        foreach (Pilot pilot in pilots.Where(pilot => !pilot.Manual))
        {
            NextStep(system, plan, pilot, options, tick);
        }
        Replay?.Sample();
        bool supportWave = options.Support && strategies[0].Transports + strategies[0].Miners > 0;
        // A simulator run waits at the end for a rewind (Sim.cs), and plays on from the save it rewinds to.
        for (;;)
        {
        // A simulator run goes on whatever the work left and whoever is lost, as the star does, to the supernova or its cap.
        while ((pilots.Any(pilot => pilot.Step != null) || (plan.Remaining.Count > 0 || plan.ClearStar && StarBusy(system)) && pilots.Any(pilot => Alive(system, pilot)) || options.Orders != null) && tick < capTicks
            && (plan.ExplodedTick < 0 || tick - plan.ExplodedTick <= AfterSupernovaSeconds * TicksPerSecond))
        {
            if (options.Orders != null && Stateless == null)
            {
                PollSimInput();
                if (SimRewindTick >= 0 && !SimRewind(ref system, ref tick, ref standing, ref cerberusLeft, plan, pilots, options))
                {
                    return 0;
                }
                SimKeepSave(system, plan, pilots, supportWave, tick, standing, cerberusLeft);
            }
            if (DuelDestroyers.Count > 0 && tick >= options.DestroyerAt * TicksPerSecond)
            {
                SpawnDuelDestroyers(system);
                Console.WriteLine($"{Clock(tick)}   Destroyer spawned at the star");
            }
            if (plan.Stargate != null && plan.ExplodedTick < 0)
            {
                standing = system.SortedStaticObjects.Values.OfType<LogicPlanet>().Select(planet => planet.ObjectID).ToHashSet();
                cerberusLeft = Cerberus(system).Count();
            }
            if (TakeoverRun)
            {
                TakeoverTick(system);
            }
            system.Tick();
            tick++;
            if (TakeoverRun)
            {
                TakeoverAfterTick(system, pilots);
            }
            Replay?.Track();
            Replay?.Sample();
            if (plan.Stargate != null && plan.ExplodedTick < 0 && (system.m_star == null || system.m_star.GetTicksUntilStarExplosion() < 0))
            {
                plan.ExplodedTick = tick;
                int jumped = pilots.Count(pilot => system.GetCapitalShipByObjectId(pilot.ShipId) != null);
                Console.WriteLine($"{Clock(tick)} the star goes supernova: {jumped} Battleship(s) jump out from the stargate, {pilots.Count(pilot => pilot.Step != null && system.GetCapitalShipByObjectId(pilot.ShipId) == null)} lost to it");
                Replay?.Note(null, "The star goes supernova");
                Replay?.Supernova();
            }
            if (plan.DoneTick < 0 && plan.ExplodedTick < 0 && plan.Remaining.Count == 0 && !(plan.ClearStar && StarBusy(system))
                && pilots.All(pilot => !Alive(system, pilot) || pilot.Steps.Count == 0 && (pilot.Step == null || pilot.Step.Kind is "exit" or "recover" or "cover")))
            {
                plan.DoneTick = tick;
                if (plan.Stargate != null)
                {
                    Console.WriteLine($"{Clock(tick)} the work is done; the ships wait at the stargate for the supernova");
                }
            }
            if (options.Orders != null)
            {
                SimTick(system, plan, pilots, options, tick, seed);
            }
            foreach (Pilot pilot in pilots.Where(pilot => pilot.Step != null))
            {
                Update(system, plan, pilot, options, tick, weaponRange);
            }
            SupportUpdate(system, plan, strategies[0], entry, options, tick);
            // A pilot with nowhere free to go asks again each second.
            if (tick % TicksPerSecond == 0)
            {
                if (plan.ClearStar && plan.StartClearedTick < 0 && plan.ExplodedTick < 0 && plan.StartCerberus.All(id => system.GetCapitalShipByObjectId(id) == null))
                {
                    plan.StartClearedTick = tick;
                    Console.WriteLine($"{Clock(tick)} every Cerberus ship present at the start is destroyed");
                    Replay?.Note(null, "Every Cerberus ship present at the start is destroyed");
                }
                foreach (Pilot pilot in pilots.Where(pilot => pilot.Step == null && !pilot.Manual && Alive(system, pilot)))
                {
                    NextStep(system, plan, pilot, options, tick);
                }
            }
        }
        foreach (Pilot pilot in pilots.Where(pilot => pilot.Step != null))
        {
            FinishStep(system, plan, pilot, tick, "out of time");
        }

        bool anyAlive = pilots.Any(pilot => Alive(system, pilot));
        bool allDone = plan.Remaining.Count == 0 && pilots.All(pilot => pilot.Steps.Count == 0 || !Alive(system, pilot)) && !(plan.ClearStar && StarBusy(system));
        string outcome = !anyAlive ? "destroyed" : allDone && tick < capTicks && (plan.Stargate == null || plan.DoneTick >= 0) ? "done" : "out of time";
        int endTick = plan.DoneTick >= 0 && plan.Stargate != null ? plan.DoneTick : tick;
        string hull = string.Join(", ", pilots.Select(pilot => Alive(system, pilot) ? $"{pilot.Ship.CurrentHP}/{pilot.Ship.MaxHP}" : "0"));
        Func<int, bool> planetLost = id => plan.ExplodedTick >= 0 && standing != null ? !standing.Contains(id) : system.GetStaticObjectByObjectId(id) == null;
        int planetsLost = startPlanets.Count(planetLost);
        int targetPlanetsLost = targetPlanets.Count(planetLost);
        Console.WriteLine($"result: {outcome} at {Clock(endTick)}, cleared {plan.Cleared} sectors, killed {plan.BombersKilled} Bombers, hull {hull}, planets lost {planetsLost}, target planets lost {targetPlanetsLost}");
        if (strategies[0].Transports + strategies[0].Miners > 0)
        {
            Console.WriteLine($"artifacts: {plan.HomeTop} level {level} brought home ({plan.HomeTopBoosted} boosted) of {TopArtifactsAtStart}, {plan.Boosts} boosts, "
                + $"{plan.Burned} lower artifacts spent on the Red Star Extender for {plan.ExtendedSeconds} s, support ships lost {plan.Supports.Count(s => s.State == "lost")} of {plan.Supports.Count}"
                + (plan.WaveIn ? "" : ", the wave never jumped in"));
        }
        if (plan.ClearStar)
        {
            Console.WriteLine($"start cleared: {(plan.StartClearedTick < 0 ? "no" : Clock(plan.StartClearedTick))}, Cerberus left {(plan.ExplodedTick >= 0 ? cerberusLeft : Cerberus(system).Count())}");
        }
        if (Stateless != null)
        {
            StatelessFinish(system, pilots, tick, "ended");
        }
        if (Replay != null)
        {
            Replay.Note(null, $"Result: {outcome} at {Clock(endTick)}, cleared {plan.Cleared} sectors, killed {plan.BombersKilled} Bombers");
            Replay.Write(options.Replay, seed);
            Console.WriteLine($"replay written to {options.Replay}");
        }
        if (options.Orders == null || !WaitAtEnd(tick) || !SimRewind(ref system, ref tick, ref standing, ref cerberusLeft, plan, pilots, options))
        {
            return 0;
        }
        }
    }

    // A Destroyer docked at an undamaged planet destroys it 180 s later (measured in the lab; the client fills a bar
    // over its DestroyerThreat for the same time).
    private const int PlanetFallSeconds = 180;

    // Seconds until the planet a docked Destroyer is destroying falls: the game's own countdown, the planet's health
    // over the Destroyer's damage per tick (LogicDestroyerComponent.UpdateCountdown). The planet takes no damage while
    // the Destroyer is disabled, and keeps the damage an earlier Destroyer did. The countdown is set on the first
    // tick docked; PlanetFallSeconds stands in before that.
    private static int PlanetSecondsLeft(LogicCapitalShip destroyer)
    {
        int ticks = destroyer.GetLogicComponent<LogicDestroyerComponent>()?.TicksRemainingForDestruction ?? -1;
        return ticks >= 0 ? ticks / TicksPerSecond : PlanetFallSeconds;
    }

    // Leaves a fight the ship is losing: once its hull is below the strategy's Hurt share and hull plus shield,
    // falling at its rate over the last RetreatWindowSeconds, would run out within secondsLeft, the ship goes to the
    // quietest free dock nearby (by Teleport when ready) and waits there to recover. A burst of damage on a healthy
    // ship is not a lost fight. Its sector or quarry goes back to the plan for whoever is fit to take it.
    private const int RetreatWindowSeconds = 5;
    // Strategy.RetreatByEscape: the recent rate's window, a flight out of the attackers' reach (Depart now, then about
    // 1,250 at the Battleship's 250 a second), and the margin on top of either escape.
    private const int RecentRateTicks = 30;
    private const double EscapeFlightSeconds = 6;
    private const double EscapeMarginSeconds = 2;

    // The damage a second the enemies now shooting the ship deal it with their weapons (WeaponDps; rockets are the
    // rocket dodge's).
    private static double ShootingDps(LogicSolarSystem system, LogicCapitalShip ship) =>
        system.SortedShips.Values.Where(h => !h.IsPlayerShip() && h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true && !HarmlessStorm(ship, h))
            .Sum(h => WeaponDps(system, h));

    // A fight at a dock set to cost EscapeKeepShare of the hull or more, everyone there engaging: Teleport is kept for the
    // escape rather than spent getting into it.
    private const double EscapeKeepShare = 0.5;

    // The fight is the one in `sector` when given (a planet's edge dock can lie in the next sector), else in the dock's.
    private static bool HeavyFightAt(LogicSolarSystem system, LogicCapitalShip ship, LogicStaticObject dock, LogicSector sector = null) =>
        ProjectedHullLoss(system, ship, Hostiles(system, ship, sector ?? system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))), from: dock.GetDockPosition(0), allEngage: true)
            >= EscapeKeepShare * ship.CurrentHP;

    // Seconds to get away: Teleport's charge-up when it is ready, else a flight out of reach.
    private static double EscapeSeconds(LogicSolarSystem system, LogicCapitalShip ship)
    {
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        return teleport != null && teleport.CanBeActivated(ref error, ref param)
            ? teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel)
            : EscapeFlightSeconds;
    }

    // Seconds the ship has left at the rate its hull plus shield fell over the retreat window; infinite when not falling.
    private static double SecondsToLive(Pilot pilot, int tick)
    {
        int total = pilot.Ship.CurrentHP + Shield(pilot.Ship);
        if (pilot.Health.Count == 0)
        {
            return double.MaxValue;
        }
        (int fromTick, int fromTotal) = pilot.Health.Peek();
        double rate = tick > fromTick ? (fromTotal - total) / ((tick - fromTick) / (double)TicksPerSecond) : 0;
        return rate > 0 ? total / rate : double.MaxValue;
    }

    private static bool Retreat(LogicSolarSystem system, Plan plan, Pilot pilot, Options options, int tick, double secondsLeft)
    {
        LogicCapitalShip ship = pilot.Ship;
        int total = ship.CurrentHP + Shield(ship);
        (int fromTick, int fromTotal) = pilot.Health.Peek();
        double rate = tick > fromTick ? (fromTotal - total) / ((tick - fromTick) / (double)TicksPerSecond) : 0;
        if (pilot.Strategy.RetreatByEscape)
        {
            (int recentTick, int recentTotal) = pilot.Health.First(entry => tick - entry.Tick <= RecentRateTicks);
            if (tick > recentTick)
            {
                rate = Math.Max(rate, (recentTotal - total) / ((tick - recentTick) / (double)TicksPerSecond));
            }
            LogicModule teleport = ship.GetTeleportModule();
            string error = null, param = null;
            double escape = teleport != null && teleport.CanBeActivated(ref error, ref param)
                ? teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel)
                : EscapeFlightSeconds;
            secondsLeft = Math.Max(secondsLeft, escape + EscapeMarginSeconds);
        }
        // Hull is used before retreating (Hurt), except when the ship would not outlive its own escape, or the escape
        // itself would cost ChargeShare of what is left.
        bool imminent = rate > 0 && total / rate <= EscapeSeconds(system, ship) + EscapeMarginSeconds;
        bool escapeCostly = ChargeCost(system, ship, withRockets: false) >= ChargeShare * total;
        // With --fix retreatSafe a costly escape alone does not send a ship that is winning away: one whose fight in its
        // sector is set to cost under WinningShare of its hull (ProjectedHullLoss), and that would outlive its escape.
        if (escapeCostly && Fix("retreatSafe") && !imminent && ship.m_sector != null
            && ProjectedHullLoss(system, ship, Hostiles(system, ship, ship.m_sector).Where(h => !HarmlessStorm(ship, h)).ToList(), Quarry(ship)) < WinningShare * ship.CurrentHP)
        {
            escapeCostly = false;
        }
        if (!escapeCostly && (rate <= 0 || total / rate > secondsLeft || ship.CurrentHP >= pilot.Strategy.Hurt * ship.MaxHP && !imminent))
        {
            return false;
        }
        // With --fix empBeforeRetreat a ship at or above Hurt that would retreat while it outlives its escape fires EMP
        // first when EMP holds most of the fire on it (EmpHoldsShare of it, from EmpHoldsShips ships or more), and stays
        // while an EMP of its own still holds that share: held ships deal no damage, and the ship goes on firing at them.
        if (Fix("empBeforeRetreat") && ship.CurrentHP >= pilot.Strategy.Hurt * ship.MaxHP && !imminent
            && ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(module => module != null && module.m_data.IsEMP) is LogicModule emp)
        {
            int empRadius = emp.m_data.GetEffectRadius(emp.ZeroBasedUpgradeLevel, system, emp.LightUpgradeLevel);
            List<LogicCapitalShip> shooters = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true
                && !HarmlessStorm(ship, h)).ToList();
            double fire = shooters.Sum(h => WeaponDps(system, h));
            List<LogicCapitalShip> holdable = shooters.Where(h => Holds(h) && LogicVector2.distance(h.GetPosition(), ship.GetPosition()) <= empRadius).ToList();
            double holdFire = holdable.Sum(h => WeaponDps(system, h));
            string empError = null, empParam = null;
            // An EMP is on from when it fires until its hold is over: on the tick it fires the ships it holds do not show
            // as disabled yet, and its cooldown has started.
            int effectTicks = emp.m_data.GetEffectDurationx10(emp.ZeroBasedUpgradeLevel, system, emp.GetQuantumData()) * TicksPerSecond / 10;
            bool empOn = emp.ActiveEffectTimer > 0 || tick <= pilot.EmpHoldUntil;
            bool justFired = tick - (pilot.EmpHoldUntil - effectTicks) <= TicksPerSecond;
            // The stand also has to live through the rockets that get past weapon slots kept on the held ships (a weapon keeps
            // a target while it stays valid): those in flight and a volley from each Bomber covering the sector due within
            // the hold (VolleyThrough), staying at or above Hurt.
            bool volleyOk = ship.CurrentHP + Shield(ship) - VolleyThrough(system, ship, effectTicks) >= pilot.Strategy.Hurt * ship.MaxHP;
            if (volleyOk && empOn && (fire <= 0 || justFired || shooters.Where(h => h.IsDisabled()).Sum(h => WeaponDps(system, h)) >= EmpHoldsShare * fire))
            {
                return false;
            }
            if (volleyOk && fire > 0 && holdable.Count >= EmpHoldsShips && holdFire >= EmpHoldsShare * fire && emp.CanBeActivated(ref empError, ref empParam))
            {
                emp.StartModuleActivation(null);
                pilot.EmpHoldUntil = tick + effectTicks;
                Log(tick, "   ", pilot, $"activate EMP, hull {ship.CurrentHP}/{ship.MaxHP}: it holds {holdable.Count} of the {shooters.Count} ships firing, so the ship stays rather than retreat");
                Replay?.Module(ship.ObjectID, emp.m_data.Name);
                return false;
            }
        }
        LogicStaticObject refuge = (Fix("retreatSafe") ? Haven(system, plan, pilot) : null)
            ?? QuietDock(system, ship, pilot.Strategy.QuietDistance, sector => !Occupied(system, plan, pilot, sector));
        if (refuge == null)
        {
            return false;
        }
        Step step = pilot.Step;
        Log(tick, "   ", pilot, $"retreat: hull {ship.CurrentHP}/{ship.MaxHP}, shield {Shield(ship)}, losing {rate:0} a second, the escape would cost {ChargeCost(system, ship, withRockets: false)}");
        Replay?.Note(pilot.ShipId, "Retreat before the ship is lost");
        FinishStep(system, plan, pilot, tick, "retreated");
        if (step.Kind == "guards" && !plan.Remaining.Contains(step.Sector))
        {
            plan.Remaining.Add(step.Sector);
        }
        if (step.Kind == "guards" && (plan.TargetSectors.Contains(step.Sector) || step.Label.StartsWith("planet under a Destroyer", StringComparison.Ordinal)))
        {
            Relieve(system, plan, pilot, step.Sector, options, tick);
        }
        pilot.Health.Clear();
        ClearOrders(ship);
        // Teleport charges where the ship stands, so it first flies to the nearest dock just outside every Destroyer's
        // blast and the attackers' reach, where there is one, and teleports from there.
        // With --fix retreatSafe a ship with Teleport ready teleports from where it stands when the charge-up there would
        // cost less than ChargeShare of its hull and shield, rockets landing included: a step-out flight first is only
        // more time under fire.
        LogicModule escapeTeleport = ship.GetTeleportModule();
        string escapeError = null, escapeParam = null;
        bool teleportNow = Fix("retreatSafe") && escapeTeleport != null && escapeTeleport.CanBeActivated(ref escapeError, ref escapeParam)
            && ChargeCost(system, ship, withRockets: true) < ChargeShare * (ship.CurrentHP + Shield(ship));
        LogicStaticObject stepOut = pilot.Strategy.RetreatStepOut && !teleportNow ? StepOutDock(system, ship) : null;
        if (stepOut != null)
        {
            // A dock out of reach within StepOutThreshold is flown to and teleported from; beyond that the ship skims
            // towards it and teleports as soon as it is out of reach on the way.
            pilot.Skim = LogicVector2.distance(stepOut.GetDockPosition(0), ship.GetPosition()) > StepOutThreshold;
            Log(tick, "   ", pilot, pilot.Skim ? "skim out of reach, then teleport" : $"step out of reach to teleport from dock {stepOut.ObjectID}");
            StartStep(system, pilot, new Step { Kind = "recover", Sector = system.HexGrid.GetSectorAtPosition(stepOut.GetDockPosition(0)), Dock = stepOut, Label = "recover after a retreat" }, tick);
            pilot.PendingRefuge = refuge;
            return true;
        }
        bool jumped = TryTeleport(system, ship, refuge, tick, pilot.Tag);
        StartStep(system, pilot, new Step { Kind = "recover", Sector = system.HexGrid.GetSectorAtPosition(refuge.GetDockPosition(0)), Dock = jumped ? null : refuge, Label = "recover after a retreat" }, tick);
        return true;
    }

    // A pilot is free to defend, or to take over a planet another pilot left, when idle, sweeping, waiting to recover,
    // or still on its way to a planet or a Bomber it has not reached: ships switch planets to save one. Not while
    // recovering from a retreat (it has just left a fight it was losing), nor on its way to defend another planet. It is
    // fit to when its hull is at or above its strategy's DefendHullAbove.
    private static bool FreeToDefend(Pilot pilot) => !pilot.Manual && (pilot.Step == null || pilot.Step.Kind is "exit" or "cover" or "escort"
        || pilot.Step.Kind == "recover" && pilot.Step.Label != "recover after a retreat"
        || pilot.Step.Label.StartsWith("sector ", StringComparison.Ordinal)
        || pilot.Step.Kind is "guards" or "hunt" && !pilot.Reached && pilot.Ship.m_sector != pilot.Step.Sector
            && !pilot.Step.Label.StartsWith("planet under a Destroyer", StringComparison.Ordinal));

    // Tag team against Bombers (Strategy.BomberCover): a teammate fighting in a planet sector with a Destroyer in it or
    // heading for it, under a Bomber whose target sector is next door, is shelled by it. A Bomber fires at the player's
    // nearest ship in its target sector, and only with none there at the nearest in the six round it
    // (LogicBomberAIHandler.GetTargetForPlayer), so a second ship docked in that target sector draws every rocket off
    // the teammate. The dock is out of reach of the target sector's other enemies; the Bomber's reach is the point.
    private static Step CoverNeed(LogicSolarSystem system, Plan plan, Pilot pilot)
    {
        foreach (Pilot mate in plan.Pilots.Where(other => other != pilot && Alive(system, other) && other.Step?.Kind == "guards" && other.Ship.m_sector == other.Step.Sector))
        {
            LogicSector fight = mate.Step.Sector;
            if (!DestroyerFor(system, fight))
            {
                continue;
            }
            foreach (LogicCapitalShip bomber in CoveringBombers(system, fight))
            {
                LogicVector2 bound = bomber.AIHandler.GetBoundSectorCoords();
                LogicSector target = system.HexGrid.GetSector(bound.x, bound.y);
                if (target == null || target == fight || Occupied(system, plan, pilot, target)
                    || plan.Pilots.Any(other => other != pilot && other.Step?.Kind == "cover" && other.Step.ShipId == bomber.ObjectID))
                {
                    continue;
                }
                List<LogicCapitalShip> enemies = Hostiles(system, pilot.Ship, target).Where(h => h.AIHandler is not { IsCerberusBomber: true }).ToList();
                LogicStaticObject dock = SectorDocks(system, target.GetCenterPosition(system.HexGrid))
                    .Where(candidate => enemies.All(h => LogicVector2.distance(candidate.GetDockPosition(0), h.GetPosition()) > Reach(system, h) + StepOutMargin))
                    .OrderBy(candidate => LogicVector2.distance(candidate.GetDockPosition(0), pilot.Ship.GetPosition()))
                    .FirstOrDefault();
                if (dock != null)
                {
                    return new Step { Kind = "cover", Sector = target, Dock = dock, ShipId = bomber.ObjectID, Covered = fight,
                        Label = $"draw the rockets of the Bomber covering ({fight.q},{fight.r}) off {mate.Tag.TrimEnd(' ', ':')}, from ({target.q},{target.r})" };
                }
            }
        }
        return null;
    }

    // Whether a Destroyer is in the sector or heading for it.
    private static bool DestroyerFor(LogicSolarSystem system, LogicSector sector) =>
        system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler && (h.m_sector == sector || system.HexGrid.GetSectorAtPosition(DestroyerSpot(h)) == sector));

    // A cover step lasts while its Bomber lives and a teammate still fights a Destroyer in the sector it keeps clear.
    private static bool CoverStillNeeded(LogicSolarSystem system, Plan plan, Pilot pilot, Step step) =>
        system.GetCapitalShipByObjectId(step.ShipId) != null && DestroyerFor(system, step.Covered)
        && plan.Pilots.Any(other => other != pilot && Alive(system, other) && other.Step?.Kind == "guards" && other.Step.Sector == step.Covered);

    // Gives a pilot's work it has not started back to the plan, so it can switch to another planet: the step it is on
    // when it has not reached it, and its queued steps (target planets back to the plan, Bombers back to be hunted).
    private static void ReleaseSteps(Plan plan, Pilot pilot)
    {
        IEnumerable<Step> unstarted = pilot.Steps.ToList();
        if (pilot.Step != null && pilot.Step.Kind is "guards" or "hunt" && !pilot.Reached)
        {
            unstarted = unstarted.Prepend(pilot.Step);
        }
        foreach (Step step in unstarted)
        {
            if (step.Kind == "guards" && plan.TargetSectors.Contains(step.Sector) && !plan.Remaining.Contains(step.Sector))
            {
                plan.Remaining.Add(step.Sector);
            }
            if (step.Kind == "hunt")
            {
                plan.Hunted.Remove(step.ShipId);
            }
        }
        pilot.Steps.Clear();
    }

    // Tag team: when a pilot retreats from a planet, the fit pilot free to take it that gets there soonest takes it over
    // at once, rather than when its own work runs out.
    private static void Relieve(LogicSolarSystem system, Plan plan, Pilot leaving, LogicSector sector, Options options, int tick)
    {
        Pilot relief = plan.Pilots.Where(other => other != leaving && Alive(system, other) && FreeToDefend(other) && FitToDefend(other))
            .OrderBy(other => SecondsToReach(system, other, sector, int.MaxValue))
            .FirstOrDefault();
        if (relief == null || SecondsToReach(system, relief, sector, int.MaxValue) == int.MaxValue)
        {
            return;
        }
        ReleaseSteps(plan, relief);
        plan.Remaining.Remove(sector);
        relief.Steps.Enqueue(new Step { Kind = "guards", Sector = sector, Label = $"guards ({sector.q},{sector.r}) [{string.Join(", ", Hostiles(system, relief.Ship, sector).Select(ShipName))}]" });
        string ending = $"switched to relieve {leaving.Tag.TrimEnd(' ', ':')} at ({sector.q},{sector.r})";
        if (relief.Step == null)
        {
            Log(tick, "   ", relief, ending);
            NextStep(system, plan, relief, options, tick);
            return;
        }
        EndStep(system, plan, relief, options, tick, ending);
    }

    private static bool FitToDefend(Pilot pilot) => pilot.Ship.CurrentHP >= pilot.Strategy.DefendHullAbove * pilot.Ship.MaxHP;

    // Where a pilot defending a sector docks: the sector's edge dock, else any dock in it.
    private static LogicStaticObject DefenceDock(LogicSolarSystem system, Pilot pilot, LogicSector sector) =>
        EdgeDock(system, pilot.Ship, sector) ?? SectorDocks(system, sector.GetCenterPosition(system.HexGrid)).FirstOrDefault();

    // Seconds a defender needs at the planet to kill the docked Destroyer: its hull and shield at the ship's damage
    // per target. The guards round it come on top, so this is the least the defence needs before the planet falls.
    private static int KillSeconds(LogicSolarSystem system, LogicCapitalShip ship, LogicCapitalShip destroyer) =>
        (int)Math.Ceiling((destroyer.CurrentHP + Shield(destroyer)) / Math.Max(1.0, PerTargetDps(system, ship)));

    // Seconds for a pilot to reach a sector it is defending: the free route's flight time, or Teleport's wind-up when
    // Teleport is ready and the flight would not beat the deadline (the countdown less KillSeconds). The defence step
    // travels the same way.
    private static int SecondsToReach(LogicSolarSystem system, Pilot pilot, LogicSector sector, int secondsLeft)
    {
        LogicStaticObject dock = DefenceDock(system, pilot, sector);
        if (dock == null)
        {
            return int.MaxValue;
        }
        int flight = FlightSeconds(system, pilot, dock);
        LogicModule teleport = pilot.Ship.GetTeleportModule();
        string error = null, param = null;
        if (flight >= secondsLeft && teleport != null && teleport.CanBeActivated(ref error, ref param) && LogicCommandActivateModule.ValidateTarget(dock, teleport, pilot.Ship, ref error))
        {
            return teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
        }
        return flight;
    }

    // The sector of a planet a Destroyer is docked at that this pilot should defend now: of the free pilots fit to
    // defend, the one that arrives first, and only if it arrives before the planet falls. A planet no fit pilot can
    // reach in time waits for one to recover, and is written off when none can.
    private static LogicSector ThreatenedPlanetSector(LogicSolarSystem system, Plan plan, Pilot pilot, int tick)
    {
        if (!FitToDefend(pilot))
        {
            return null;
        }
        foreach (LogicCapitalShip destroyer in system.SortedShips.Values
            .Where(h => h.AIHandler is LogicDestroyerAIHandler && h.DockedObjectID != -1 && system.GetStaticObjectByObjectId(h.DockedObjectID) is LogicPlanet)
            .OrderBy(h => h.m_sector == null ? int.MaxValue : LogicSector.HexDistance(pilot.Current, h.m_sector)))
        {
            LogicSector sector = destroyer.m_sector;
            if (sector == null || plan.Pilots.Any(other => other != pilot && Alive(system, other) && other.Step?.Sector == sector) || Occupied(system, plan, pilot, sector))
            {
                continue;
            }
            int left = PlanetSecondsLeft(destroyer) - KillSeconds(system, pilot.Ship, destroyer);
            // With --fix defenceReady a pilot refilling its shield goes on refilling while the countdown leaves time to
            // finish and still get there with DefenceSpareSeconds to spare: it would take the fight half ready.
            bool Refilling(Pilot other) => Fix("defenceReady") && other.Step?.Kind == "recover" && other.Step.Label != "recover after a retreat"
                && NeedsRecovery(system, other.Ship, other.Strategy)
                && left - SecondsToReach(system, other, sector, left) - RefillSeconds(system, other.Ship) > DefenceSpareSeconds;
            Pilot best = plan.Pilots.Where(other => Alive(system, other) && FreeToDefend(other) && FitToDefend(other) && !Refilling(other))
                .OrderBy(other => SecondsToReach(system, other, sector, left)).FirstOrDefault();
            if (best == pilot && SecondsToReach(system, pilot, sector, left) < left)
            {
                return sector;
            }
        }
        return null;
    }

    // The sectors another pilot is in or working that the straight flight from one point to another passes through,
    // leaving out the sector the flight starts in.
    private static HashSet<LogicSector> OccupiedOnWay(LogicSolarSystem system, Plan plan, Pilot pilot, LogicVector2 from, LogicVector2 to)
    {
        HashSet<LogicSector> found = new HashSet<LogicSector>();
        if (plan == null)
        {
            return found;
        }
        LogicSector start = system.HexGrid.GetSectorAtPosition(from);
        int length = LogicVector2.distance(from, to);
        for (int travelled = 0; travelled <= length; travelled += 200)
        {
            LogicVector2 point = new LogicVector2(from.x + (int)((long)(to.x - from.x) * travelled / Math.Max(1, length)), from.y + (int)((long)(to.y - from.y) * travelled / Math.Max(1, length)));
            LogicSector sector = system.HexGrid.GetSectorAtPosition(point);
            if (sector != null && sector != start && Occupied(system, plan, pilot, sector))
            {
                found.Add(sector);
            }
        }
        return found;
    }

    // Solitude holds only for a Battleship alone in its sector, so a pilot never flies through a sector another pilot
    // is in or working. Straight there when the way is free; otherwise dock to dock through free sectors, found by a
    // breadth-first search over the hex grid, each stop picked so the legs either side stay out of occupied sectors
    // where any dock allows it. Null when no free way exists, so the pilot waits and tries again. Accepted holds the
    // occupied sectors the route still clips.
    private static List<LogicStaticObject> PlanRoute(LogicSolarSystem system, Plan plan, Pilot pilot, LogicStaticObject destination, HashSet<LogicSector> accepted)
    {
        LogicVector2 from = pilot.Ship.GetPosition();
        LogicVector2 to = destination.GetDockPosition(0);
        if (OccupiedOnWay(system, plan, pilot, from, to).Count == 0)
        {
            return new List<LogicStaticObject> { destination };
        }
        LogicSector start = system.HexGrid.GetSectorAtPosition(from);
        LogicSector goal = system.HexGrid.GetSectorAtPosition(to);
        if (start == null || goal == null || Occupied(system, plan, pilot, goal))
        {
            return null;
        }
        Dictionary<LogicSector, LogicSector> previous = new Dictionary<LogicSector, LogicSector> { [start] = null };
        Queue<LogicSector> queue = new Queue<LogicSector>();
        queue.Enqueue(start);
        while (queue.Count > 0 && !previous.ContainsKey(goal))
        {
            LogicSector sector = queue.Dequeue();
            foreach (LogicVector2 offset in LogicHexGridMap.AdjacentCellIndices)
            {
                LogicSector next = system.HexGrid.GetSector(sector.q + offset.x, sector.r + offset.y);
                if (next != null && !previous.ContainsKey(next) && !Occupied(system, plan, pilot, next))
                {
                    previous[next] = sector;
                    queue.Enqueue(next);
                }
            }
        }
        if (!previous.ContainsKey(goal))
        {
            return null;
        }
        List<LogicSector> path = new List<LogicSector>();
        for (LogicSector at = previous[goal]; at != null && at != start; at = previous[at])
        {
            path.Insert(0, at);
        }
        List<LogicStaticObject> stops = new List<LogicStaticObject>();
        LogicVector2 here = from;
        for (int i = 0; i < path.Count; i++)
        {
            LogicVector2 centre = path[i].GetCenterPosition(system.HexGrid);
            LogicVector2 onward = i + 1 < path.Count ? path[i + 1].GetCenterPosition(system.HexGrid) : to;
            LogicStaticObject stop = SectorDocks(system, centre)
                .OrderBy(dock => OccupiedOnWay(system, plan, pilot, here, dock.GetDockPosition(0)).Count + OccupiedOnWay(system, plan, pilot, dock.GetDockPosition(0), onward).Count)
                .ThenBy(dock => LogicVector2.distance(dock.GetDockPosition(0), centre))
                .FirstOrDefault();
            if (stop == null)
            {
                continue;
            }
            accepted?.UnionWith(OccupiedOnWay(system, plan, pilot, here, stop.GetDockPosition(0)));
            stops.Add(stop);
            here = stop.GetDockPosition(0);
        }
        accepted?.UnionWith(OccupiedOnWay(system, plan, pilot, here, to));
        stops.Add(destination);
        return stops;
    }

    private static void GoFree(LogicSolarSystem system, Pilot pilot, LogicStaticObject destination)
    {
        // The game refuses a move order while Teleport or another module that stops the ship charges
        // (LogicSetStaticObjectWaypointCommand).
        if (pilot.Ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) != null)
        {
            return;
        }
        pilot.RouteAccepted.Clear();
        List<LogicStaticObject> stops = PlanRoute(system, ActivePlan, pilot, destination, pilot.RouteAccepted);
        if (stops == null)
        {
            return;
        }
        // With --fix primedBlast no move ends at, or flies past, a primed Destroyer's blast (PrimedOnWay): the ship's
        // weapons fire on whatever comes into range, and would kill it there before Teleport could take the ship clear.
        if (Fix("primedBlast") && PrimedOnWay(system, pilot.Ship, stops) is LogicCapitalShip primed)
        {
            // With --fix primedFinish a primed Destroyer at a dock is finished from outside its blast instead (FinishDock),
            // so it stops barring the way.
            LogicStaticObject finish = Fix("primedFinish") && primed.DockedObjectID != -1 ? FinishDock(system, pilot.Ship, primed) : null;
            List<LogicStaticObject> finishStops = finish == null ? null : PlanRoute(system, ActivePlan, pilot, finish, pilot.RouteAccepted);
            bool logDue = pilot.PrimedHoldLogTick < 0 || system.CurrentSubtick - pilot.PrimedHoldLogTick >= 5 * TicksPerSecond;
            if (finishStops == null || PrimedOnWay(system, pilot.Ship, finishStops) != null)
            {
                if (logDue)
                {
                    Console.WriteLine($"{Clock(system.CurrentSubtick)}   {pilot.Tag}no move to dock {destination.ObjectID}: the way passes the blast of a Destroyer at {primed.CurrentHP} HP the ship's fire would kill before Teleport could get it clear");
                    pilot.PrimedHoldLogTick = system.CurrentSubtick;
                }
                return;
            }
            if (logDue)
            {
                Console.WriteLine($"{Clock(system.CurrentSubtick)}   {pilot.Tag}finish the Destroyer at {primed.CurrentHP} HP from outside its blast: dock {finish.ObjectID}, {LogicVector2.distance(finish.GetDockPosition(0), primed.GetPosition())} from it, before dock {destination.ObjectID}");
                pilot.PrimedHoldLogTick = system.CurrentSubtick;
            }
            stops = finishStops;
        }
        foreach (LogicStaticObject stop in stops)
        {
            pilot.Ship.GetWaypointTravelComponent().AddWaypoint(stop, 0);
        }
        pilot.RouteSectors.Clear();
        LogicVector2 here = pilot.Ship.GetPosition();
        foreach (LogicStaticObject stop in stops)
        {
            LogicVector2 there = stop.GetDockPosition(0);
            int length = LogicVector2.distance(here, there);
            for (int travelled = 0; travelled <= length; travelled += 200)
            {
                LogicVector2 point = new LogicVector2(here.x + (int)((long)(there.x - here.x) * travelled / Math.Max(1, length)), here.y + (int)((long)(there.y - here.y) * travelled / Math.Max(1, length)));
                if (system.HexGrid.GetSectorAtPosition(point) is LogicSector crossed && crossed != pilot.Ship.m_sector)
                {
                    pilot.RouteSectors.Add(crossed);
                }
            }
            here = there;
        }
        if (stops.Count > 1)
        {
            Console.WriteLine($"{Clock(system.CurrentSubtick)}   {pilot.Tag}route round busy sectors via {string.Join(" ", stops.Take(stops.Count - 1).Select(stop => system.HexGrid.GetSectorAtPosition(stop.GetDockPosition(0))).Select(sector => $"({sector.q},{sector.r})"))}{(pilot.RouteAccepted.Count > 0 ? $", still clipping {string.Join(" ", pilot.RouteAccepted.Select(sector => $"({sector.q},{sector.r})"))}" : "")}");
        }
    }

    // Clears a ship's orders the way a player's commands can: a departure still counting down is cancelled
    // (LogicCommandFleetCancelDepart); in flight, the legs queued after the one under way are cancelled one by one
    // (LogicCancelWaypointsCommand cancels the last while more than one is left) and the leg under way is finished,
    // as no command redirects a ship in flight (LogicSetStaticObjectWaypointCommand adds after the route's end).
    private static void ClearOrders(LogicCapitalShip ship)
    {
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        if (travel.IsPreparingToDepart())
        {
            travel.CancelDeparture();
            return;
        }
        while (travel.m_waypoints.Count > 1)
        {
            travel.m_waypoints.RemoveAt(travel.m_waypoints.Count - 1);
        }
    }

    // Seconds to fly a free route to the dock: the rough flight time along its legs plus the second before Depart
    // now; int.MaxValue when there is no free way.
    private static int FlightSeconds(LogicSolarSystem system, Pilot pilot, LogicStaticObject destination)
    {
        List<LogicStaticObject> stops = PlanRoute(system, ActivePlan, pilot, destination, null);
        if (stops == null)
        {
            return int.MaxValue;
        }
        int length = 0;
        LogicVector2 here = pilot.Ship.GetPosition();
        foreach (LogicStaticObject stop in stops)
        {
            length += LogicVector2.distance(here, stop.GetDockPosition(0));
            here = stop.GetDockPosition(0);
        }
        return 1 + pilot.Ship.GetRoughEstimatedTimeToTravelDistanceInSeconds(length, destination.ObjectID);
    }

    // Ghost packs, Interceptors and Storms roam the star and come to the player's ships. One that arrives in a sector
    // after the step started is passing through: the sector counts as cleared without it, and it is fought when it
    // comes into range rather than chased. Those in the sector at the start are its guards and must die.
    private static bool Roams(LogicCapitalShip ship) => ship.AIHandler is LogicGhostAIHandler or LogicInterceptorAIHandler or LogicStormAIHandler;

    // A sector holding sector guards (Sentinels, Guardians, Colossi, the Hydra family: ShipAIHandler 4). At each AI
    // update, every 8 to 20 s, a guard flies to the dock a player ship in its sector is docked at or flying to
    // (LogicAIHandlerGuardSector.GetBestGuardDestination), so a dock there is out of their reach only until then.
    private static bool Guarded(LogicSolarSystem system, LogicSector sector) =>
        sector != null && Cerberus(system).Any(h => h.m_sector == sector && h.AIHandler is LogicAIHandlerGuardSector);

    private static bool Passing(Step step, LogicCapitalShip hostile) => Roams(hostile) && !step.Guards.Contains(hostile.ObjectID);

    private static IEnumerable<LogicCapitalShip> Cerberus(LogicSolarSystem system) =>
        system.SortedShips.Values.Where(ship => !ship.IsPlayerShip() && ship.OwnerPlayerId == 0);

    // Cerberus still in the star, or server spawns still to come (entries leave these lists as they fire).
    private static bool StarBusy(LogicSolarSystem system) =>
        Cerberus(system).Any()
        || (system.RedStarStats?.m_lstRandomMapSpawns?.Count ?? 0) > 0
        || system.HexGrid.Sectors.Any(sector => sector != null && (sector.m_lstScheduledSpawns?.Count ?? 0) > 0);

    // Another live pilot is working in the sector or is in it. Solitude only works for a Battleship alone in its
    // sector, so a pilot never takes work there.
    // A sector is busy for a pilot when another pilot is in it, working it, or has a route through it that it has not
    // finished flying (RouteSectors).
    // With --fix rushOccupies, the sector another pilot's drone rush is in counts too (Pilot.DiveSector).
    private static bool Occupied(LogicSolarSystem system, Plan plan, Pilot pilot, LogicSector sector) =>
        plan.Pilots.Any(other => other != pilot && Alive(system, other)
            && (other.Step?.Sector == sector || other.Ship.m_sector == sector || other.RouteSectors.Contains(sector)
                || Fix("rushOccupies") && other.DiveStage > 0 && other.DiveSector == sector));

    // Gives an idle pilot its next step, or leaves pilot.Step null when there is nothing free for it now.
    // --bombers all: every Bomber covering a target sector is hunted, nearest first, before any sector is taken; the
    // pilot that takes a Bomber's sector hunts every Bomber in it.
    // --bombers first: the Bombers covering a sector are hunted just before that sector.
    // Sectors go nearest first, a sector taken by one pilot is never given to another, and no pilot takes work in a
    // sector another pilot occupies.
    private static void NextStep(LogicSolarSystem system, Plan plan, Pilot pilot, Options options, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        // A shield cannot refill under Bomber fire (each rocket restarts its regeneration), so a pilot whose hull is not
        // yet hurt, in a sector a living Bomber shells, goes for its next work, the Bombers first when it hunts them,
        // instead of waiting. A hurt one still recovers, at a quiet dock clear of the Bombers where it can.
        bool shelled = ship.m_sector != null && CoveringBombers(system, ship.m_sector).Count > 0;
        bool pressOn = shelled && plan.Bombers != "ignore" && ship.CurrentHP >= pilot.Strategy.Hurt * ship.MaxHP;
        // Nor does it leave to refill while its Suspend runs, or with the next planet's wave due within
        // WaveRefillSkipSeconds: either would spend the Suspend, or miss the wave, on the trip.
        bool suspendRunning = ship.ModuleSlots.Any(slot => slot.Module != null && slot.Module.m_data.Name == "Suspend" && slot.Module.ActiveEffectTimer > 0);
        Step queued = pilot.Steps.Count > 0 ? pilot.Steps.Peek() : null;
        bool waveDue = queued != null && queued.Kind == "guards" && PendingWaves(system, queued.Sector).Any(w => w.Seconds <= WaveRefillSkipSeconds);
        pressOn = pressOn || suspendRunning || waveDue;
        pressOn = pressOn || Fix("lightFightGo") && ship.CurrentHP >= pilot.Strategy.Hurt * ship.MaxHP && LightWorkAhead(system, plan, pilot);
        if (pilot.Strategy.Recover && !pilot.JustRecovered && !pressOn && NeedsRecovery(system, ship, pilot.Strategy))
        {
            pilot.JustRecovered = true;
            StartStep(system, pilot, new Step { Kind = "recover", Sector = ship.m_sector ?? pilot.Current, Dock = QuietDock(system, ship, pilot.Strategy.QuietDistance, sector => !Occupied(system, plan, pilot, sector)), Label = "refill the shield at a quiet dock" }, tick);
            return;
        }
        pilot.JustRecovered = false;
        while (true)
        {
            QueueWork(system, plan, pilot, tick);
            if (pilot.Steps.Count == 0)
            {
                if (plan.Stargate != null && plan.ExplodedTick < 0)
                {
                    StartStep(system, pilot, new Step { Kind = "exit", Sector = system.HexGrid.GetSectorAtPosition(plan.Stargate.GetDockPosition(0)), Dock = plan.Stargate, Label = "dock at the stargate to jump out at the supernova" }, tick);
                    return;
                }
                pilot.Step = null;
                return;
            }
            Step step = pilot.Steps.Dequeue();
            if (step.Kind == "hunt" && system.GetCapitalShipByObjectId(step.ShipId) == null)
            {
                continue;
            }
            // With --fix bombersBeforeClear a big planet's sector is not cleared while a Bomber that shells it lives: one
            // another pilot is fighting sends the sector back to the plan until it dies; any other is hunted first.
            if (Fix("bombersBeforeClear") && step.Kind == "guards" && plan.TargetSectors.Contains(step.Sector) && !plan.SafeZone.Contains(step.Sector)
                && !step.Label.StartsWith("planet under a Destroyer", StringComparison.Ordinal))
            {
                List<LogicCapitalShip> shelling = CoveringBombers(system, step.Sector);
                if (shelling.Any(bomber => HuntingNow(system, plan, bomber.ObjectID) is Pilot hunter && hunter != pilot))
                {
                    if (!plan.Remaining.Contains(step.Sector))
                    {
                        plan.Remaining.Add(step.Sector);
                    }
                    continue;
                }
                List<LogicCapitalShip> first = shelling.Where(bomber => !pilot.Steps.Any(queued => queued.Kind == "hunt" && queued.ShipId == bomber.ObjectID)
                    && (!plan.Hunted.Contains(bomber.ObjectID) || TakeOverHunt(plan, pilot, bomber.ObjectID))).ToList();
                if (first.Count > 0)
                {
                    List<Step> rest = pilot.Steps.ToList();
                    pilot.Steps.Clear();
                    foreach (LogicCapitalShip bomber in first.OrderBy(b => LogicVector2.distanceSquared(pilot.Ship.GetPosition(), b.GetPosition())))
                    {
                        plan.Hunted.Add(bomber.ObjectID);
                        pilot.Steps.Enqueue(new Step { Kind = "hunt", Sector = bomber.m_sector, ShipId = bomber.ObjectID, Label = $"Bomber covering ({step.Sector.q},{step.Sector.r})" });
                    }
                    pilot.Steps.Enqueue(step);
                    rest.ForEach(pilot.Steps.Enqueue);
                    continue;
                }
            }
            StartStep(system, pilot, step, tick);
            return;
        }
    }

    // The live pilot whose current step hunts this ship, or null.
    private static Pilot HuntingNow(LogicSolarSystem system, Plan plan, int shipId) =>
        plan.Pilots.FirstOrDefault(other => Alive(system, other) && other.Step?.Kind == "hunt" && other.Step.ShipId == shipId);

    // Takes a hunt still waiting in another pilot's queue away from it, for `pilot` to queue; false when no other pilot
    // has it waiting (it is under way, or nobody holds it).
    private static bool TakeOverHunt(Plan plan, Pilot pilot, int shipId)
    {
        Pilot holder = plan.Pilots.FirstOrDefault(other => other != pilot && other.Steps.Any(queued => queued.Kind == "hunt" && queued.ShipId == shipId));
        if (holder == null)
        {
            return false;
        }
        List<Step> kept = holder.Steps.Where(queued => !(queued.Kind == "hunt" && queued.ShipId == shipId)).ToList();
        holder.Steps.Clear();
        kept.ForEach(holder.Steps.Enqueue);
        return true;
    }

    // Queues an idle pilot's next work (NextStep's choice): a planet to defend, a Bomber to draw off a teammate, then by
    // the plan's order. Queues nothing when there is no work free for it now.
    private static void QueueWork(LogicSolarSystem system, Plan plan, Pilot pilot, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicSector threatened = pilot.Steps.Count == 0 ? ThreatenedPlanetSector(system, plan, pilot, tick) : null;
        if (threatened != null)
        {
            plan.Remaining.Remove(threatened);
            // The defender owns the sector now: it leaves every other pilot's queue, as two pilots in one sector
            // block each other's routes (Solitude) and neither gets in.
            foreach (Pilot other in plan.Pilots.Where(other => other != pilot && other.Steps.Any(queued => queued.Sector == threatened)))
            {
                List<Step> kept = other.Steps.Where(queued => queued.Sector != threatened).ToList();
                other.Steps.Clear();
                kept.ForEach(other.Steps.Enqueue);
            }
            LogicStaticObject dock = DefenceDock(system, pilot, threatened);
            LogicCapitalShip destroyer = system.SortedShips.Values.FirstOrDefault(h => h.AIHandler is LogicDestroyerAIHandler && h.m_sector == threatened && h.DockedObjectID != -1);
            int left = destroyer != null ? PlanetSecondsLeft(destroyer) : PlanetFallSeconds;
            int killSeconds = destroyer != null ? KillSeconds(system, ship, destroyer) : 0;
            // The ship teleports straight onto the planet only when the planet would fall before Teleport is back
            // (DirectDefenceTeleport); otherwise it flies, and the travel teleport (TravelTeleport) takes it to a landing
            // that leaves Teleport ready on arrival.
            bool teleported = FlightSeconds(system, pilot, dock) >= left - killSeconds && DirectDefenceTeleport(system, ship, left)
                && TryTeleport(system, ship, dock, tick, pilot.Tag);
            pilot.Steps.Enqueue(new Step { Kind = "guards", Sector = threatened, Dock = teleported ? null : dock, Teleported = teleported, Label = $"planet under a Destroyer ({threatened.q},{threatened.r}), {left} s left [{string.Join(", ", Hostiles(system, ship, threatened).Select(ShipName))}]" });
        }
        if (threatened == null && pilot.Steps.Count == 0 && pilot.Strategy.BomberCover && FitToDefend(pilot) && CoverNeed(system, plan, pilot) is Step cover)
        {
            pilot.Steps.Enqueue(cover);
        }
        if (pilot.Steps.Count == 0 && plan.Bombers == "all")
        {
            List<LogicCapitalShip> huntable = plan.Remaining.SelectMany(target => CoveringBombers(system, target)).Distinct()
                .Where(candidate => !plan.Hunted.Contains(candidate.ObjectID) && candidate.m_sector != null && !Occupied(system, plan, pilot, candidate.m_sector))
                .ToList();
            LogicCapitalShip bomber = huntable
                .OrderBy(candidate => LogicSector.HexDistance(pilot.Current, candidate.m_sector))
                .ThenBy(candidate => LogicVector2.distanceSquared(ship.GetPosition(), candidate.GetPosition()))
                .FirstOrDefault();
            foreach (LogicCapitalShip sameSector in huntable.Where(candidate => bomber != null && candidate.m_sector == bomber.m_sector)
                .OrderBy(candidate => candidate == bomber ? 0 : 1))
            {
                plan.Hunted.Add(sameSector.ObjectID);
                pilot.Steps.Enqueue(new Step { Kind = "hunt", Sector = sameSector.m_sector, ShipId = sameSector.ObjectID, Label = $"Bomber in ({sameSector.m_sector.q},{sameSector.m_sector.r})" });
            }
        }
        // With --fix bombersBeforeClear a sector waits while another pilot is fighting a Bomber that shells it.
        LogicSector next = pilot.Steps.Count > 0 ? null : plan.Remaining
            .Where(sector => !Occupied(system, plan, pilot, sector))
            .Where(sector => !Fix("bombersBeforeClear") || !CoveringBombers(system, sector).Any(bomber => HuntingNow(system, plan, bomber.ObjectID) is Pilot hunter && hunter != pilot))
            .OrderBy(sector => LogicSector.HexDistance(pilot.Current, sector))
            .ThenBy(sector => LogicVector2.distanceSquared(ship.GetPosition(), sector.GetCenterPosition(system.HexGrid)))
            .FirstOrDefault();
        if (next != null)
        {
            plan.Remaining.Remove(next);
            if (plan.Bombers == "first")
            {
                // With --fix bombersBeforeClear a covering Bomber still waiting in another pilot's queue is taken over, so
                // every Bomber that shells the sector dies before it is cleared.
                foreach (LogicCapitalShip bomber in CoveringBombers(system, next)
                    .Where(b => !plan.Hunted.Contains(b.ObjectID) || Fix("bombersBeforeClear") && TakeOverHunt(plan, pilot, b.ObjectID))
                    .OrderBy(b => LogicVector2.distanceSquared(ship.GetPosition(), b.GetPosition())))
                {
                    plan.Hunted.Add(bomber.ObjectID);
                    pilot.Steps.Enqueue(new Step { Kind = "hunt", Sector = bomber.m_sector, ShipId = bomber.ObjectID, Label = $"Bomber covering ({next.q},{next.r})" });
                }
            }
            pilot.Steps.Enqueue(new Step { Kind = "guards", Sector = next, Label = $"guards ({next.q},{next.r}) [{string.Join(", ", Hostiles(system, ship, next).Select(ShipName))}]" });
        }
        // With a support wave to bring in, once the big planets are taken: every Bomber still able to shell a big planet's
        // sector (among them any whose hunt was given up for a planet's defence), then every Destroyer left, then the
        // Bombers that can shell the safe zone, then the safe zone's sectors, nearest first. The support wave waits for
        // the safe zone to hold no Cerberus at all (SupportClear), so a sector holding only roamers is cleared too.
        if (pilot.Steps.Count == 0 && plan.SafeZone.Count > 0 && plan.Remaining.Count == 0)
        {
            LogicCapitalShip targetBomber = plan.TargetSectors.Where(sector => !plan.SafeZone.Contains(sector)).SelectMany(sector => CoveringBombers(system, sector)).Distinct()
                .Where(h => !plan.Hunted.Contains(h.ObjectID) && h.m_sector != null && !Occupied(system, plan, pilot, h.m_sector))
                .OrderBy(h => LogicVector2.distanceSquared(ship.GetPosition(), h.GetPosition())).FirstOrDefault();
            LogicCapitalShip destroyer = targetBomber != null ? null : system.SortedShips.Values
                .Where(h => h.AIHandler is LogicDestroyerAIHandler && !plan.Hunted.Contains(h.ObjectID) && h.m_sector != null && !Occupied(system, plan, pilot, h.m_sector))
                .OrderBy(h => LogicVector2.distanceSquared(ship.GetPosition(), h.GetPosition())).FirstOrDefault();
            LogicCapitalShip zoneBomber = targetBomber != null || destroyer != null ? null : plan.SafeZone.SelectMany(sector => CoveringBombers(system, sector)).Distinct()
                .Where(h => !plan.Hunted.Contains(h.ObjectID) && h.m_sector != null && !Occupied(system, plan, pilot, h.m_sector))
                .OrderBy(h => LogicVector2.distanceSquared(ship.GetPosition(), h.GetPosition())).FirstOrDefault();
            LogicCapitalShip quarry = targetBomber ?? destroyer ?? zoneBomber;
            if (quarry != null)
            {
                plan.Hunted.Add(quarry.ObjectID);
                string what = targetBomber != null ? "Bomber covering a target" : destroyer != null ? "Destroyer" : "Bomber covering the safe zone";
                pilot.Steps.Enqueue(new Step { Kind = "hunt", Sector = quarry.m_sector, ShipId = quarry.ObjectID,
                    Label = $"{what} in ({quarry.m_sector.q},{quarry.m_sector.r})" });
            }
            else
            {
                LogicSector zone = plan.SafeZone.Where(sector => !Occupied(system, plan, pilot, sector) && Hostiles(system, ship, sector).Any())
                    .OrderBy(sector => LogicSector.HexDistance(pilot.Current, sector)).FirstOrDefault();
                if (zone != null)
                {
                    pilot.Steps.Enqueue(new Step { Kind = "guards", Sector = zone, Label = $"guards ({zone.q},{zone.r}) [{string.Join(", ", Hostiles(system, ship, zone).Select(ShipName))}]" });
                }
            }
        }
        if (pilot.Steps.Count == 0 && plan.ClearStar && plan.Remaining.Count == 0)
        {
            // The targets are done: sweep the nearest sector still holding Cerberus that no other pilot is in or
            // working, from a dock at its edge.
            LogicSector sweep = system.HexGrid.Sectors
                .Where(sector => sector != null && !Occupied(system, plan, pilot, sector) && Hostiles(system, ship, sector).Any(h => h.OwnerPlayerId == 0 && !Roams(h)))
                .OrderBy(sector => LogicSector.HexDistance(pilot.Current, sector))
                .ThenBy(sector => LogicVector2.distanceSquared(ship.GetPosition(), sector.GetCenterPosition(system.HexGrid)))
                .FirstOrDefault();
            if (sweep != null)
            {
                LogicStaticObject dock = EdgeDock(system, ship, sweep) ?? SectorDocks(system, sweep.GetCenterPosition(system.HexGrid)).FirstOrDefault();
                pilot.Steps.Enqueue(new Step { Kind = "guards", Sector = sweep, Dock = dock, Label = $"sector ({sweep.q},{sweep.r}) [{string.Join(", ", Hostiles(system, ship, sweep).Select(ShipName))}]" });
            }
            else
            {
                // Only roamers left: hunt the nearest one that no other pilot is hunting, outside other pilots' sectors.
                LogicCapitalShip roamer = Cerberus(system)
                    .Where(h => Roams(h) && h.m_sector != null && !plan.Hunted.Contains(h.ObjectID) && !Occupied(system, plan, pilot, h.m_sector))
                    .OrderBy(h => LogicVector2.distanceSquared(ship.GetPosition(), h.GetPosition()))
                    .FirstOrDefault();
                if (roamer != null)
                {
                    plan.Hunted.Add(roamer.ObjectID);
                    pilot.Steps.Enqueue(new Step { Kind = "hunt", Sector = roamer.m_sector, ShipId = roamer.ObjectID, Label = $"{ShipName(roamer)} roaming in ({roamer.m_sector.q},{roamer.m_sector.r})" });
                }
            }
        }
    }

    private static void StartStep(LogicSolarSystem system, Pilot pilot, Step step, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        pilot.Step = step;
        pilot.StepStart = tick;
        step.Guards = Hostiles(system, ship, step.Sector).Select(h => h.ObjectID).ToHashSet();
        pilot.HullAtStart = ship.CurrentHP;
        Log(tick, " ", pilot, $"{step.Kind}: {step.Label}, {LogicSector.HexDistance(pilot.Current, step.Sector)} hexes away");
        Replay?.Note(pilot.ShipId, step.Kind == "hunt" ? $"Hunt the {step.Label}" : step.Kind == "recover" ? "Recover: refill the shield at a quiet dock" : step.Kind == "exit" ? "Dock at the stargate before the supernova" : step.Kind == "cover" ? $"Cover: {step.Label}" : step.Kind == "escort" ? "Escort: protect the support wave" : $"Clear {(step.Label.StartsWith("guards ", StringComparison.Ordinal) ? step.Label.Substring("guards ".Length) : step.Label)}");
        pilot.Planet = step.Kind == "guards" ? step.Sector.SortedPlanetsAndMoons.Values.FirstOrDefault() : null;
        step.Dock ??= step.Kind == "guards" && pilot.Strategy.Approach == "edge" && !step.Teleported ? EdgeDock(system, ship, step.Sector) : null;
        if (!step.Teleported && step.Kind == "guards" && step.Dock != null)
        {
            GoFree(system, pilot, step.Dock);
        }
        else if (!step.Teleported && pilot.Planet != null)
        {
            GoFree(system, pilot, pilot.Planet);
        }
        if (step.Kind is "recover" or "cover" && step.Dock != null && step.Dock.ObjectID != ship.DockedObjectID)
        {
            GoFree(system, pilot, step.Dock);
        }
        pilot.LastInRangeTick = tick;
        pilot.LastChaseTick = -1;
        pilot.Reached = false;
        pilot.CostLogged = false;
        pilot.DiveStage = 0;
        pilot.PullStage = 0;
        pilot.TeleFinished = false;
        pilot.PounceWaits = 0;
        pilot.BaitSector = null;
        pilot.DestroyerHp.Clear();
        pilot.LastTotal = ship.CurrentHP + Shield(ship);
    }

    // Logs how the step ended. A destroyed pilot's unfinished sectors and hunts go back to the plan for the others.
    private static void FinishStep(LogicSolarSystem system, Plan plan, Pilot pilot, int tick, string ending)
    {
        LogicCapitalShip ship = pilot.Ship;
        bool alive = Alive(system, pilot);
        int hull = alive ? ship.CurrentHP : 0;
        Log(tick, "   ", pilot, $"{ending}, {(tick - pilot.StepStart) / TicksPerSecond} s, hull {hull}/{ship.MaxHP} (lost {pilot.HullAtStart - hull})");
        Replay?.Note(pilot.ShipId, $"{char.ToUpperInvariant(ending[0])}{ending[1..]} after {(tick - pilot.StepStart) / TicksPerSecond} s");
        if (pilot.Step.Kind == "hunt" && system.GetCapitalShipByObjectId(pilot.Step.ShipId) != null)
        {
            plan.Hunted.Remove(pilot.Step.ShipId);
        }
        if (!alive)
        {
            foreach (Step unfinished in pilot.Steps.Prepend(pilot.Step))
            {
                if (unfinished.Kind == "guards")
                {
                    plan.Remaining.Add(unfinished.Sector);
                }
                else
                {
                    plan.Hunted.Remove(unfinished.ShipId);
                }
            }
            pilot.Steps.Clear();
        }
        pilot.Current = ship.m_sector ?? pilot.Current;
        pilot.Step = null;
    }

    private static void EndStep(LogicSolarSystem system, Plan plan, Pilot pilot, Options options, int tick, string ending)
    {
        FinishStep(system, plan, pilot, tick, ending);
        if (Alive(system, pilot))
        {
            NextStep(system, plan, pilot, options, tick);
        }
    }

    // One tick of a pilot's step, after the system has ticked: what the scripted player sees and orders.
    private static void Update(LogicSolarSystem system, Plan plan, Pilot pilot, Options options, int tick, int weaponRange)
    {
        LogicCapitalShip ship = pilot.Ship;
        Step step = pilot.Step;
        long rangeSq = (long)weaponRange * weaponRange;
        if (!Alive(system, pilot))
        {
            string reaching = string.Join(", ", pilot.InReach.GroupBy(name => name).OrderByDescending(group => group.Count())
                .Select(group => group.Count() > 1 ? $"{group.Key} x{group.Count()}" : group.Key));
            Log(tick, "   ", pilot, $"in reach at the loss ({step?.Kind ?? "idle"}): {(reaching.Length > 0 ? reaching : "nothing")}");
            FinishStep(system, plan, pilot, tick, "Battleship destroyed");
            return;
        }
        pilot.InReach = system.SortedShips.Values
            .Where(other => !other.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, other))
            .Where(other => LogicVector2.distance(ship.GetPosition(), other.GetPosition())
                <= Math.Max(Reach(system, other), other.AIHandler is LogicDestroyerAIHandler ? BlastRadius(system, other) : 0) + StandoffMargin)
            .Select(ShipName).ToList();
        LogicWaypointTravelComponent departing = ship.GetWaypointTravelComponent();
        Strategy strategy = pilot.Strategy;
        if (strategy.DepartNowTicks >= 0 && departing.IsPreparingToDepart())
        {
            if (pilot.PreparingSince < 0)
            {
                pilot.PreparingSince = tick;
            }
            else if (tick - pilot.PreparingSince >= strategy.DepartNowTicks)
            {
                departing.StartTravel();
                pilot.PreparingSince = -1;
            }
        }
        else
        {
            pilot.PreparingSince = -1;
        }
        if (ship.m_sector != pilot.ArrivalSector)
        {
            pilot.ArrivalSector = ship.m_sector;
            pilot.ArrivalSectorSince = tick;
        }
        foreach (LogicCapitalShip hostile in Hostiles(system, ship, ship.m_sector))
        {
            if (pilot.SeenHostiles.Add(hostile.ObjectID))
            {
                pilot.HostileNames[hostile.ObjectID] = ShipName(hostile);
                if (tick - pilot.ArrivalSectorSince > ArrivalSettleTicks)
                {
                    pilot.Arrivals.Enqueue((tick, hostile.ObjectID));
                }
            }
        }
        while (pilot.Arrivals.Count > 0 && tick - pilot.Arrivals.Peek().Tick > BurstWindowTicks)
        {
            pilot.Arrivals.Dequeue();
        }
        foreach (int id in pilot.SeenHostiles.Where(id => system.GetCapitalShipByObjectId(id) == null).ToList())
        {
            pilot.SeenHostiles.Remove(id);
            Log(tick, "   ", pilot, $"destroyed {pilot.HostileNames[id]}, hull {ship.CurrentHP}/{ship.MaxHP}");
        }
        int total = ship.CurrentHP + Shield(ship);
        if (pilot.LastTotal - total >= options.BigHit)
        {
            Log(tick, "   ", pilot, $"hit for {pilot.LastTotal - total}, hull {ship.CurrentHP}/{ship.MaxHP}, shield {Shield(ship)}");
        }
        pilot.LastTotal = total;

        // With --fix retreatSafe the damage history starts again when a Teleport lands the ship (a jump of over
        // TeleportJumpDistance in one tick): the loss measured before the jump is the fight it has left.
        if (Fix("retreatSafe") && pilot.LastPosition is LogicVector2 before && LogicVector2.distance(before, ship.GetPosition()) > TeleportJumpDistance)
        {
            pilot.Intake.Clear();
            pilot.Health.Clear();
        }
        pilot.LastPosition = ship.GetPosition();
        pilot.Intake.Enqueue((tick, ship.CurrentHP + Shield(ship)));
        while (tick - pilot.Intake.Peek().Tick > IntakeWindowSeconds * TicksPerSecond)
        {
            pilot.Intake.Dequeue();
        }
        bool inRange = UseModules(system, ship, weaponRange, strategy, tick, pilot.Tag);
        if (inRange && !pilot.CostLogged && step.Kind is "guards" or "hunt")
        {
            pilot.CostLogged = true;
            Log(tick, "   ", pilot, $"contact: projected hull loss {ProjectedHullLoss(system, ship, Hostiles(system, ship, ship.m_sector), Quarry(ship))}, shield {Shield(ship)}, hull {ship.CurrentHP}");
        }
        pilot.Health.Enqueue((tick, ship.CurrentHP + Shield(ship)));
        while (pilot.Health.Count > 0 && tick - pilot.Health.Peek().Tick > RetreatWindowSeconds * TicksPerSecond)
        {
            pilot.Health.Dequeue();
        }
        if (inRange)
        {
            pilot.LastInRangeTick = tick;
        }
        if (options.TraceSeconds > 0 && tick % (options.TraceSeconds * TicksPerSecond) == 0)
        {
            LogicSector here = ship.m_sector;
            LogicWaypointTravelComponent t = ship.GetWaypointTravelComponent();
            string near = string.Join(", ", Hostiles(system, ship, step.Sector).Select(h => $"{ShipName(h)}@{LogicVector2.distance(ship.GetPosition(), h.GetPosition())}({h.GetPosition().x},{h.GetPosition().y})"));
            Log(tick, "   ", pilot, $"at ({here?.q},{here?.r}) docked {ship.DockedObjectID} travelling {t.IsTravelling()} prep {t.IsPreparingToDepart()} waypoints {t.m_waypoints.Count} hull {ship.CurrentHP}/{ship.MaxHP} shield {Shield(ship)} [{near}]");
        }

        LogicStaticObject planet = pilot.Planet;
        bool planetGone = planet != null && system.GetStaticObjectByObjectId(planet.ObjectID) == null;
        bool inSector = ship.m_sector == step.Sector;
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        bool idle = !travel.IsTravelling() && !travel.IsPreparingToDepart() && travel.m_waypoints.Count == 0
            && ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) == null;
        if (idle)
        {
            pilot.RouteSectors.Clear();
        }
        if (!pilot.Reached && planet != null && !planetGone && ship.DockedObjectID == planet.ObjectID)
        {
            pilot.Reached = true;
        }
        if (!pilot.Reached && step.Dock != null && ship.DockedObjectID == step.Dock.ObjectID)
        {
            pilot.Reached = true;
        }
        if (!pilot.Reached && inSector && idle && ship.DockedObjectID != -1)
        {
            pilot.Reached = true;
        }
        if (tick % TicksPerSecond == 0 && FreeToDefend(pilot) && ThreatenedPlanetSector(system, plan, pilot, tick) != null)
        {
            ReleaseSteps(plan, pilot);
            EndStep(system, plan, pilot, options, tick, "left to defend a planet");
            return;
        }
        // A pilot sent to the stargate for want of free work takes up work that has come free since: a target a teammate
        // gave back, or the work after the big planets. It stays while the star has RejoinMinSeconds or less to live, as
        // there is no time left for the work and the way back.
        int ticksToSupernova = system.m_star == null ? -1 : system.m_star.GetTicksUntilStarExplosion();
        if (tick % TicksPerSecond == 0 && step.Kind == "exit" && !pilot.LeavingForSupernova && pilot.Steps.Count == 0 && plan.ExplodedTick < 0
            && (ticksToSupernova < 0 || ticksToSupernova > RejoinMinSeconds * TicksPerSecond))
        {
            QueueWork(system, plan, pilot, tick);
            if (pilot.Steps.Count > 0)
            {
                EndStep(system, plan, pilot, options, tick, "back to work");
                return;
            }
        }
        if (tick % TicksPerSecond == 0 && step.Kind == "cover" && !CoverStillNeeded(system, plan, pilot, step))
        {
            EndStep(system, plan, pilot, options, tick, "cover no longer needed");
            return;
        }
        if (tick % TicksPerSecond == 0 && strategy.BomberCover && step.Kind != "cover" && FreeToDefend(pilot) && FitToDefend(pilot) && CoverNeed(system, plan, pilot) != null)
        {
            ReleaseSteps(plan, pilot);
            EndStep(system, plan, pilot, options, tick, "left to draw a Bomber's rockets off a teammate");
            return;
        }
        // A step does not end while a play is part-way through (a drone rush following its drone in): ending it would
        // cancel the play without the takeover rules.
        bool staged = pilot.DiveStage > 0 || pilot.PullStage > 0;
        if (step.Kind == "hunt" && !staged && system.GetCapitalShipByObjectId(step.ShipId) == null)
        {
            if (step.Label.StartsWith("Bomber", StringComparison.Ordinal))
            {
                plan.BombersKilled++;
            }
            EndStep(system, plan, pilot, options, tick, "killed");
            return;
        }
        bool duelDestroyerComing = DuelPlanet != null && (DuelDestroyers.Count > 0
            || system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler && system.HexGrid.GetSectorAtPosition(DestroyerSpot(h)) == step.Sector));
        if (step.Kind == "guards" && !staged && (inSector || pilot.TeleFinished) && pilot.Reached && !duelDestroyerComing && Hostiles(system, ship, step.Sector).All(h => Passing(step, h)))
        {
            plan.Cleared++;
            EndStep(system, plan, pilot, options, tick, planetGone ? "cleared, planet lost" : "cleared");
            return;
        }
        if (pilot.TeleFinished && !inSector && !travel.IsPreparingToDepart() && ship.GetTeleportModule().ActivationPrepTicksRemaining <= 0)
        {
            EndStep(system, plan, pilot, options, tick, "left by Teleport with the sector not cleared");
            return;
        }
        if (step.Kind is not ("recover" or "escort") && tick - pilot.StepStart > options.StepCapSeconds * TicksPerSecond)
        {
            EndStep(system, plan, pilot, options, tick, "gave up");
            return;
        }

        // A Destroyer in, or flying into, the guard sector: the strategy's Destroyer tactic decides where to sit while
        // it is killed, and its TeleFinish starts Teleport for the next target once it will die within the wind-up.
        LogicCapitalShip destroyer = step.Kind == "guards" && inSector
            ? system.SortedShips.Values.FirstOrDefault(h => h.AIHandler is LogicDestroyerAIHandler && system.HexGrid.GetSectorAtPosition(DestroyerSpot(h)) == step.Sector)
            : null;
        // The tactic starts once the Destroyer is about to reach its dock or come into weapon range.
        bool destroyerClose = destroyer != null
            && (LogicVector2.distance(destroyer.GetPosition(), DestroyerSpot(destroyer)) < DestroyerCloseDistance
                || LogicVector2.distance(destroyer.GetPosition(), ship.GetPosition()) < weaponRange + DestroyerCloseDistance);
        bool destroyerTactic = destroyerClose && strategy.Destroyer != "stay" && strategy.Destroyer != "avoid" && !pilot.TeleFinished;
        if (destroyer != null && !pilot.TeleFinished)
        {
            pilot.DestroyerHp.Enqueue((tick, destroyer.CurrentHP));
            while (pilot.DestroyerHp.Count > 0 && tick - pilot.DestroyerHp.Peek().Tick > 2 * TicksPerSecond)
            {
                pilot.DestroyerHp.Dequeue();
            }
        }


        // The plays, in the order Strategy.DefaultPlayWeights lists them; RunPlays gives the ship to one of them.
        bool TryRetreat()
        {
            // With --fix retreatSafe no retreat starts while Teleport is charging: the ship is already leaving, and a
            // retreat would replace that escape with a flight to a step-out dock.
            if (Fix("retreatSafe") && pilot.PendingRefuge == null && ship.GetTeleportModule()?.ActivationPrepTicksRemaining > 0)
            {
                return false;
            }
            if (step.Kind == "recover" && pilot.PendingRefuge != null)
            {
                LogicWaypointTravelComponent stepping = ship.GetWaypointTravelComponent();
                bool arrived = !stepping.IsTravelling() && !stepping.IsPreparingToDepart();
                // Teleport works in flight, so a ship that would not live through the rest of the step-out teleports
                // where it is.
                bool dying = SecondsToLive(pilot, tick) <= EscapeSeconds(system, ship) + EscapeMarginSeconds;
                bool skimmedLong = pilot.Skim && tick - pilot.StepStart > EscapeFlightSeconds * TicksPerSecond;
                if (arrived || dying || skimmedLong || pilot.Skim && OutOfReach(system, ship)(ship.GetPosition()))
                {
                    LogicStaticObject refuge = pilot.PendingRefuge;
                    bool jumped = TryTeleport(system, ship, refuge, tick, pilot.Tag);
                    // Without Teleport a ship still on its way out keeps going; one already there flies on to the refuge.
                    if (jumped || arrived)
                    {
                        pilot.PendingRefuge = null;
                        if (!jumped)
                        {
                            GoFree(system, pilot, refuge);
                        }
                        step.Dock = refuge;
                        step.Sector = system.HexGrid.GetSectorAtPosition(refuge.GetDockPosition(0));
                    }
                }
                return true;
            }
            // A ship refilling its shield retreats when it comes under fire there (a drone rush from the recovery, a quiet
            // dock found by the enemy); a ship recovering after a retreat is already getting away.
            return strategy.RetreatSecondsLeft is double secondsLeft
                && (step.Kind != "recover" || step.Label != "recover after a retreat" && ShootingDps(system, ship) > 0)
                && Retreat(system, plan, pilot, options, tick, secondsLeft);
        }

        bool TryDestroyerFinish()
        {
            if (destroyer != null && !pilot.TeleFinished)
            {
                LogicVector2 spot = DestroyerSpot(destroyer);
                int blast = BlastRadius(system, destroyer);
                LogicModule teleport = ship.GetTeleportModule();
                bool lastEnemy = Hostiles(system, ship, step.Sector).All(h => h == destroyer);
                if (strategy.TeleFinish && lastEnemy && teleport != null && pilot.DestroyerHp.Count > 1)
                {
                    (int fromTick, int fromHp) = pilot.DestroyerHp.Peek();
                    double rate = (fromHp - destroyer.CurrentHP) / ((tick - fromTick) / (double)TicksPerSecond);
                    int prep = teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
                    LogicStaticObject nextPlace = NextPlace(system, pilot.Steps, plan.Remaining, plan.Entry, step.Sector);
                    // The blast lands at the death, after pending Teleports complete that tick, so the Teleport has to
                    // start at least its wind-up before the death: later, the ship is still beside the Destroyer.
                    double untilDeath = rate > 0 ? destroyer.CurrentHP / rate : double.MaxValue;
                    if (untilDeath >= prep && untilDeath <= prep + EscapeLeadSeconds && nextPlace != null && TryTeleport(system, ship, nextPlace, tick, pilot.Tag))
                    {
                        pilot.TeleFinished = true;
                        Log(tick, "   ", pilot, $"Teleport finish: Destroyer at {destroyer.CurrentHP} HP, losing {rate:0} a second, {LogicVector2.distance(ship.GetPosition(), spot)} away");
                        Replay?.Note(pilot.ShipId, $"Teleport finish: the Destroyer dies within Teleport's wind-up");
                    }
                }
                // Destroyers fly to the Battleship and dock beside it, so a dying one near the ship takes it into the
                // blast. With other enemies left, the ship teleports to a dock in the same sector clear of the blast
                // instead of leaving, once the Destroyer will die soon after the wind-up ends.
                else if (strategy.TeleFinish && strategy.Destroyer != "avoid" && teleport != null && pilot.DestroyerHp.Count > 1
                    && LogicVector2.distance(ship.GetPosition(), destroyer.GetPosition()) <= 2 * blast)
                {
                    (int fromTick, int fromHp) = pilot.DestroyerHp.Peek();
                    double rate = (fromHp - destroyer.CurrentHP) / ((tick - fromTick) / (double)TicksPerSecond);
                    int prep = teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
                    double untilDeath = rate > 0 ? destroyer.CurrentHP / rate : double.MaxValue;
                    LogicStaticObject refuge = untilDeath >= prep && untilDeath <= prep + EscapeLeadSeconds ? EscapeDock(system, ship, step.Sector, destroyer, blast) : null;
                    if (refuge != null && TryTeleport(system, ship, refuge, tick, pilot.Tag))
                    {
                        Log(tick, "   ", pilot, $"Teleport clear of the Destroyer's blast: Destroyer at {destroyer.CurrentHP} HP, losing {rate:0} a second, {LogicVector2.distance(ship.GetPosition(), destroyer.GetPosition())} away");
                        Replay?.Note(pilot.ShipId, "Teleport clear of the dying Destroyer's blast");
                    }
                }
                if (options.TraceSeconds > 0 && tick % (options.TraceSeconds * TicksPerSecond) == 0)
                {
                    LogicStaticObject standoff = StandoffDock(system, spot, blast, weaponRange);
                    LogicStaticObject skim = SkimDock(system, ship.GetPosition(), spot, blast, weaponRange);
                    Log(tick, "   ", pilot, $"Destroyer spot {LogicVector2.distance(ship.GetPosition(), spot)} away, Destroyer {LogicVector2.distance(ship.GetPosition(), destroyer.GetPosition())} away, idle {idle}, stand-off dock {(standoff == null ? "none" : LogicVector2.distance(standoff.GetDockPosition(0), spot).ToString())}, skim dock {(skim == null ? "none" : skim.ObjectID.ToString())}");
                }
                if (destroyerTactic && idle)
                {
                    int distance = LogicVector2.distance(ship.GetPosition(), spot);
                    bool safe = ship.DockedObjectID != -1 && distance > blast && distance <= weaponRange;
                    LogicStaticObject dock = null;
                    if (strategy.Destroyer == "standoff" && !safe)
                    {
                        dock = StandoffDock(system, spot, blast, weaponRange);
                    }
                    if (dock == null && (strategy.Destroyer == "skim" || !safe))
                    {
                        dock = SkimDock(system, ship.GetPosition(), spot, blast, weaponRange)
                            ?? RetreatDock(system, ship, spot, blast, weaponRange);
                    }
                    if (dock != null && dock.ObjectID != ship.DockedObjectID)
                    {
                        travel.AddWaypoint(dock, 0);
                        bool standing = LogicVector2.distance(dock.GetDockPosition(0), spot) <= weaponRange;
                        Log(tick, "   ", pilot, $"{(standing ? "stand off" : "skim")} to dock {dock.ObjectID}, {LogicVector2.distance(dock.GetDockPosition(0), spot)} from the Destroyer");
                        Replay?.Note(pilot.ShipId, standing ? "Stand off: dock outside the Destroyer's blast" : "Skim past the Destroyer");
                    }
                }
            }

            return destroyerTactic || pilot.TeleFinished;
        }

        bool TryDodgeRockets()
        {
            // Rockets fly to a fixed point and explode there (LogicProjectile.Tick), so a ship whose weapons cannot take
            // them out first moves to the nearest dock in the sector clear of where they land and of any Destroyer's blast,
            // unless it is already on its way somewhere (stepping out of a blast, say). A weapon keeps its target
            // while it stays valid (LogicCombatComponent), so the ship shoots rockets only with slots not held on a ship.
            if (strategy.DodgeRockets && idle && !travel.IsTravelling() && !travel.IsPreparingToDepart() && travel.m_waypoints.Count == 0
                && (step.Kind == "guards" || step.Kind == "hunt")
                && (pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond))
            {
                List<(LogicVector2 Target, int Damage, int Range)> rockets = IncomingRockets(system, ship);
                if (RocketsGetThrough(system, ship, rockets))
                {
                    // Towards the nearest Bomber where a clear dock allows, so the dodge also closes on the rockets' source.
                    LogicCapitalShip bomber = system.SortedShips.Values.Where(h => h.AIHandler is { IsCerberusBomber: true })
                        .OrderBy(h => LogicVector2.distance(h.GetPosition(), ship.GetPosition())).FirstOrDefault();
                    LogicVector2 toward = bomber?.GetPosition() ?? ship.GetPosition();
                    List<LogicCapitalShip> destroyers = system.SortedShips.Values.Where(h => h.AIHandler is LogicDestroyerAIHandler).ToList();
                    LogicStaticObject clear = SectorDocks(system, ship.GetPosition())
                        .Where(dock => rockets.All(rocket => LogicVector2.distance(dock.GetDockPosition(0), rocket.Target) > rocket.Range + RocketMargin)
                            && destroyers.All(d => LogicVector2.distance(dock.GetDockPosition(0), d.GetPosition()) > BlastRadius(system, d) + StepOutMargin)
                            && (!Fix("primedBlast") || PrimedOnWay(system, ship, new List<LogicStaticObject> { dock }) == null))
                        .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), toward))
                        .FirstOrDefault();
                    if (clear != null && clear.ObjectID != ship.DockedObjectID)
                    {
                        Log(tick, "   ", pilot, $"move off the dock: {rockets.Count} rocket(s) for {rockets.Sum(rocket => rocket.Damage)}, weapons busy, shield {Shield(ship)}");
                        GoFree(system, pilot, clear);
                        pilot.LastChaseTick = tick;
                        return true;
                    }
                }
            }
            return false;
        }

        bool TryGhostEscape()
        {
            // A Ghost pack in reach while every weapon slot is held on another ship gets free shots (a weapon keeps its
            // target while it stays valid), so the ship teleports to the nearest free dock out of every other enemy's
            // reach: the Ghosts follow it (they are faster) and meet weapons with nothing else to shoot.
            if (strategy.GhostEscape && idle && !travel.IsTravelling() && !travel.IsPreparingToDepart() && travel.m_waypoints.Count == 0
                && (step.Kind == "guards" || step.Kind == "hunt")
                && (pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond) && ship.GetTeleportModule() is LogicModule ghostTeleport)
            {
                List<LogicCapitalShip> near = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h)
                    && LogicVector2.distance(h.GetPosition(), ship.GetPosition()) <= Reach(system, h) + StandoffMargin).ToList();
                List<LogicCapitalShip> ghosts = near.Where(h => ShipName(h).Contains("Ghosts", StringComparison.Ordinal)).ToList();
                // A swarm hits as one burst, more than the ship outlives during Teleport's charge-up, so a big one closing in
                // counts before it is in reach: within RoamerCloseSeconds of its approach.
                List<LogicCapitalShip> closing = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && ShipName(h).Contains("Ghosts", StringComparison.Ordinal)
                    && LogicVector2.distance(h.GetPosition(), ship.GetPosition()) <= Reach(system, h) + RoamerCloseSeconds * h.GetCapitalShipData().GetSpeed(system.GetStarType())).ToList();
                if (closing.Count >= GhostSwarm)
                {
                    ghosts = closing;
                }
                List<int> held = ship.GetCombatComponent()?.TargetIds?.Where(id => id >= 0).ToList() ?? new List<int>();
                LogicModule ownWeapon = ship.GetWeaponModule(-1);
                int slots = ownWeapon?.m_data.MaxTargets != null && ownWeapon.ZeroBasedUpgradeLevel < ownWeapon.m_data.MaxTargets.Count ? ownWeapon.m_data.MaxTargets[ownWeapon.ZeroBasedUpgradeLevel] : 1;
                int heldElsewhere = held.Count(id => system.GetCapitalShipByObjectId(id) is LogicCapitalShip target && !ShipName(target).Contains("Ghosts", StringComparison.Ordinal));
                string ghostError = null, ghostParam = null;
                if (ghosts.Count >= GhostPack && heldElsewhere >= slots && ghostTeleport.CanBeActivated(ref ghostError, ref ghostParam) && ship.m_sector != null)
                {
                    List<LogicCapitalShip> others = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h)
                        && !ShipName(h).Contains("Ghosts", StringComparison.Ordinal)).ToList();
                    LogicStaticObject clear = Docks(system)
                        .Select(dock => (Dock: dock, Sector: system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))))
                        .Where(entry => entry.Sector != null && LogicSector.HexDistance(entry.Sector, ship.m_sector) <= 1 && !Occupied(system, plan, pilot, entry.Sector)
                            && entry.Dock.ObjectID != ship.DockedObjectID
                            && others.All(h => LogicVector2.distance(h.GetPosition(), entry.Dock.GetDockPosition(0)) > DirectReach(system, h) + StepOutMargin))
                        .OrderBy(entry => LogicVector2.distance(entry.Dock.GetDockPosition(0), ship.GetPosition()))
                        .Select(entry => entry.Dock)
                        .FirstOrDefault();
                    if (clear != null && TryTeleport(system, ship, clear, tick, pilot.Tag))
                    {
                        Log(tick, "   ", pilot, $"teleport away to fight {ghosts.Count} Ghosts with free weapons, {heldElsewhere} slots held on other ships");
                        pilot.LastChaseTick = tick;
                        return true;
                    }
                }
            }
            return false;
        }

        // A Destroyer docked at a planet in the guard sector comes before the rest of the sector: a docked Destroyer
        // never comes to the ship, and the planet falls when its countdown ends. The ship flies to it whatever else is
        // in range, rather than waiting at the edge for the wave, and holds the fight while it lives, so lighter plays
        // (the drone rush) wait.
        bool TryDestroyerPriority()
        {
            LogicCapitalShip planetKiller = step.Kind == "guards"
                ? system.SortedShips.Values.FirstOrDefault(h => h.AIHandler is LogicDestroyerAIHandler && h.m_sector == step.Sector && h.DockedObjectID != -1
                    && system.GetStaticObjectByObjectId(h.DockedObjectID) is LogicPlanet)
                : null;
            if (planetKiller == null)
            {
                return false;
            }
            // A defence flown because Teleport was not ready teleports once it is, if the rest of the flight would still
            // miss the deadline: the countdown less KillSeconds.
            if (!inSector && step.Dock != null && tick % TicksPerSecond == 0
                && FlightSeconds(system, pilot, step.Dock) >= PlanetSecondsLeft(planetKiller) - KillSeconds(system, ship, planetKiller)
                && DirectDefenceTeleport(system, ship, PlanetSecondsLeft(planetKiller))
                && TryTeleport(system, ship, step.Dock, tick, pilot.Tag))
            {
                Log(tick, "   ", pilot, $"teleport to the planet: flying leaves too little of its {PlanetSecondsLeft(planetKiller)} s to kill the Destroyer");
                return true;
            }
            if (strategy.DestroyerPass && inSector && DestroyerPass(system, pilot, planetKiller, weaponRange, tick, idle))
            {
                return true;
            }
            if (idle && LogicVector2.distanceSquared(ship.GetPosition(), planetKiller.GetPosition()) > rangeSq
                && (pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond))
            {
                LogicStaticObject dock = ChaseDock(system, ship, planetKiller);
                if (dock != null && dock.ObjectID != ship.DockedObjectID)
                {
                    GoFree(system, pilot, dock);
                    if (travel.m_waypoints.Count > 0 || travel.IsPreparingToDepart())
                    {
                        Log(tick, "   ", pilot, $"go for the Destroyer at the planet, {PlanetSecondsLeft(planetKiller)} s left");
                    }
                    pilot.LastChaseTick = tick;
                }
            }
            return true;
        }

        bool TryPhoenixChase()
        {
            // While the ship's Suspend runs, a ship in the guard sector that spawns DeathSpawnShips or more when destroyed
            // (a Dark Phoenix drops 5 Dark Sentinels) is gone after first, so it dies and they spawn inside the Suspend.
            bool suspended = ship.ModuleSlots.Any(slot => slot.Module != null && slot.Module.m_data.Name == "Suspend" && slot.Module.ActiveEffectTimer > 0);
            LogicCapitalShip spawner = suspended && step.Kind == "guards" && idle
                ? Hostiles(system, ship, step.Sector).Where(h => h.GetCapitalShipData().OnDestroySpawnCount >= DeathSpawnShips)
                    .OrderBy(h => LogicVector2.distance(h.GetPosition(), ship.GetPosition())).FirstOrDefault()
                : null;
            if (spawner != null && LogicVector2.distanceSquared(ship.GetPosition(), spawner.GetPosition()) > rangeSq
                && (pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond))
            {
                LogicStaticObject dock = PursuitDock(system, ship, spawner);
                if (dock != null && dock.ObjectID != ship.DockedObjectID)
                {
                    Log(tick, "   ", pilot, $"go for the {ShipName(spawner)} inside the Suspend");
                    GoFree(system, pilot, dock);
                    pilot.LastChaseTick = tick;
                    return true;
                }
            }
            return false;
        }

        bool TryMeetWaves()
        {
            // A scheduled wave about to land in the guard sector is met where it spawns, so it is fought before a Phoenix's
            // area shield is up; only by a ship not yet hurt, as a hurt one jumping onto a fresh wave is lost. With Teleport ready (and not kept for a Destroyer's blast) the ship fights on where it is
            // until the wave is one charge-up away, then teleports to the dock nearest the spawn point; otherwise it flies
            // to the nearest dock that has the spawn point in weapon range.
            (LogicVector2 Point, double Seconds)? landing = strategy.MeetWaves && step.Kind == "guards" && idle && inSector
                && ship.CurrentHP >= strategy.Hurt * ship.MaxHP
                ? PendingWaves(system, step.Sector).Where(w => w.Seconds <= WaveMeetSeconds).OrderBy(w => w.Seconds)
                    .Select(w => ((LogicVector2 Point, double Seconds)?)w).FirstOrDefault()
                : null;
            if (landing is { } wave && LogicVector2.distanceSquared(ship.GetPosition(), wave.Point) > rangeSq
                && (pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond))
            {
                List<LogicStaticObject> inRangeOfSpawn = SectorDocks(system, wave.Point)
                    .Where(d => LogicVector2.distanceSquared(d.GetDockPosition(0), wave.Point) <= rangeSq && d.ObjectID != ship.DockedObjectID)
                    .ToList();
                LogicModule teleport = ship.GetTeleportModule();
                string error = null, param = null;
                bool teleportReady = strategy.Teleport == "chase" && teleport != null && teleport.CanBeActivated(ref error, ref param)
                    && !(strategy.KeepTeleportForDestroyers && DestroyerNear(system, ship));
                if (teleportReady && inRangeOfSpawn.Count > 0)
                {
                    int prep = teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
                    LogicStaticObject onTop = inRangeOfSpawn.OrderBy(d => LogicVector2.distance(d.GetDockPosition(0), wave.Point)).First();
                    if (wave.Seconds <= prep + WaveTeleportMarginSeconds && TryTeleport(system, ship, onTop, tick, pilot.Tag))
                    {
                        Log(tick, "   ", pilot, $"teleport onto the wave landing in {wave.Seconds:0} s");
                        pilot.LastChaseTick = tick;
                        return true;
                    }
                }
                else if (inRangeOfSpawn.Count > 0)
                {
                    LogicStaticObject dock = inRangeOfSpawn.OrderBy(d => LogicVector2.distance(d.GetDockPosition(0), ship.GetPosition())).First();
                    Log(tick, "   ", pilot, $"meet the wave landing in {wave.Seconds:0} s");
                    GoFree(system, pilot, dock);
                    pilot.LastChaseTick = tick;
                    return true;
                }
            }
            return false;
        }

        bool TryStep()
        {
            if (step.Kind == "escort")
            {
                return EscortStep(system, plan, pilot, options, tick, idle, weaponRange);
            }
            if (tick % TicksPerSecond == 0)
            {
                // A hunt's destination is wherever its chase last sent the ship; a step's is its dock or planet.
                LogicStaticObject destination = step.Kind == "hunt"
                    ? (travel.m_waypoints.Count > 0 ? system.GetStaticObjectByObjectId(travel.m_waypoints[^1].FinalWaypointObjectId) : null)
                    : step.Dock ?? (planet != null && !planetGone ? planet : null);
                bool teleporting = ship.GetTeleportModule()?.ActivationPrepTicksRemaining > 0;
                if (!teleporting && TravelTeleport(system, plan, pilot, step, destination, tick))
                {
                    return true;
                }
                // A Teleport clear of a Destroyer's blast, or a route that found no free way, can leave the ship short of
                // its sector with nothing to fly: send it on again. Hunts chase again on their own.
                if (step.Kind != "hunt" && (!pilot.Reached || step.Kind == "guards") && !inSector && idle && !teleporting && destination != null && destination.ObjectID != ship.DockedObjectID)
                {
                    GoFree(system, pilot, destination);
                }
                // Another pilot moved into a sector on a leg still queued of the step's own route: replan the queued legs.
                // The leg in flight is finished, as a player cannot redirect a ship in flight (ClearOrders).
                else if (travel.IsTravelling() && !teleporting && travel.m_waypoints.Count > 1 && destination != null
                    && travel.m_waypoints[^1].FinalWaypointObjectId == destination.ObjectID
                    && Enumerable.Range(1, travel.m_waypoints.Count - 1).Any(leg => OccupiedOnWay(system, ActivePlan, pilot, travel.m_waypoints[leg - 1].FinalPosition, travel.m_waypoints[leg].FinalPosition)
                        .Any(sector => !pilot.RouteAccepted.Contains(sector))))
                {
                    ClearOrders(ship);
                    GoFree(system, pilot, destination);
                }
            }
            if (step.Kind == "recover")
            {
                // With --fix huntInHaven a ship recovering in a sector holding only Storms hunts them: while a weapon slot is
                // free their darts are shot down (HarmlessStorm), so the shield refills all the same. Its recovery picks up
                // again after the hunt (NextStep).
                if (Fix("huntInHaven") && tick % TicksPerSecond == 0 && pilot.PendingRefuge == null && ship.m_sector != null && FreeWeaponSlots(ship) > 0
                    && ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) == null
                    && Hostiles(system, ship, ship.m_sector) is { Count: > 0 } here && here.All(h => h.AIHandler is LogicStormAIHandler)
                    && here.Where(h => !plan.Hunted.Contains(h.ObjectID)).OrderBy(h => LogicVector2.distanceSquared(h.GetPosition(), ship.GetPosition())).FirstOrDefault() is LogicCapitalShip storm)
                {
                    plan.Hunted.Add(storm.ObjectID);
                    List<Step> after = pilot.Steps.ToList();
                    pilot.Steps.Clear();
                    pilot.Steps.Enqueue(new Step { Kind = "hunt", Sector = ship.m_sector, ShipId = storm.ObjectID, Label = $"Storm in the haven ({ship.m_sector.q},{ship.m_sector.r})" });
                    after.ForEach(pilot.Steps.Enqueue);
                    EndStep(system, plan, pilot, options, tick, "hunt the Storms while the shield refills");
                    return true;
                }
                // With --fix lightFightGo a ship with its hull at or above Hurt stops refilling once the work ahead is light
                // (LightWorkAhead).
                if (Fix("lightFightGo") && tick % TicksPerSecond == 0 && step.Label != "recover after a retreat" && ship.CurrentHP >= strategy.Hurt * ship.MaxHP
                    && LightWorkAhead(system, plan, pilot))
                {
                    EndStep(system, plan, pilot, options, tick, "strong enough for the work ahead");
                    return true;
                }
                if (!NeedsRecovery(system, ship, strategy) || tick - pilot.StepStart > strategy.RecoverSeconds * TicksPerSecond)
                {
                    EndStep(system, plan, pilot, options, tick, NeedsRecovery(system, ship, strategy) ? "recovered as far as time allows" : "recovered");
                }
                return true;
            }
            if (step.Kind == "guards" && !pilot.Reached && idle && (planet == null || planetGone))
            {
                LogicStaticObject dock = DockInSector(system, ship, step.Sector);
                if (dock != null && dock.ObjectID != ship.DockedObjectID)
                {
                    travel.AddWaypoint(dock, 0);
                }
            }
            // Chase when nothing is in range and the Battleship has stopped: the quarry for a hunt, otherwise the nearest
            // hostile left in the guard sector once the Battleship has reached it.
            bool waited = tick - pilot.LastInRangeTick > strategy.ChaseAfterSeconds * TicksPerSecond;
            bool chaseReady = pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond;
            if (!inRange && idle && chaseReady && (step.Kind == "hunt" || (pilot.Reached && inSector && waited)))
            {
                LogicCapitalShip quarry = step.Kind == "hunt"
                    ? system.GetCapitalShipByObjectId(step.ShipId)
                    : Hostiles(system, ship, step.Sector).Where(h => !Passing(step, h)).OrderBy(h => LogicVector2.distanceSquared(ship.GetPosition(), h.GetPosition())).FirstOrDefault();
                // With --fix baitGuards, the player's way into a Bomber's sector: docked there, the ship holds while any guard of
                // the sector is still on its way (out of weapon range), as guards fly to the dock of a player ship in their
                // sector at their next update (LogicAIHandlerGuardSector), and fights them as they come; it goes for the Bomber
                // once they are dealt with, after its volley. It holds at most BaitWaitSeconds from docking there.
                if (Fix("baitGuards") && step.Kind == "hunt" && quarry != null && quarry.AIHandler is { IsCerberusBomber: true } && ship.m_sector == quarry.m_sector
                    && ship.DockedObjectID != -1)
                {
                    if (pilot.BaitSector != ship.m_sector)
                    {
                        pilot.BaitSector = ship.m_sector;
                        pilot.BaitStartTick = tick;
                    }
                    int coming = Cerberus(system).Count(h => h.m_sector == ship.m_sector && h.AIHandler is LogicAIHandlerGuardSector
                        && LogicVector2.distanceSquared(h.GetPosition(), ship.GetPosition()) > rangeSq);
                    if (coming > 0 && tick - pilot.BaitStartTick <= BaitWaitSeconds * TicksPerSecond)
                    {
                        pilot.LastChaseTick = tick;
                        return true;
                    }
                }
                // A loaded Bomber is never landed on: the ship first waits where it draws the Bomber's fire with nothing else
                // in reach, so its weapons are free to shoot the rockets down, and goes in only while the launcher will still be
                // reloading when it arrives (ArrivalReloadTicks).
                if (strategy.DrawBomberFire && step.Kind == "hunt" && quarry != null && quarry.AIHandler is { IsCerberusBomber: true }
                    && quarry.GetWeaponModule(-1) is LogicModule launcher && launcher.ActivateCooldownTimer < ArrivalReloadTicks(system, ship))
                {
                    if (Fix("pounce") && Pounce(system, pilot, quarry, launcher, tick))
                    {
                        pilot.LastChaseTick = tick;
                        return true;
                    }
                    // With --fix meetBomber a ship docked where the loaded Bomber fires at it (its target sector or one of the six
                    // round it) with a weapon slot free waits there for the volley and shoots it down; once the Bomber has fired the
                    // chase goes to the dock it is flying to (PursuitDock).
                    LogicSector fireCentre = quarry.AIHandler is LogicBomberAIHandler bomberAi ? bomberAi.GetCenterSectorToFireAt() : quarry.m_sector;
                    if (Fix("meetBomber") && ship.DockedObjectID != -1 && FreeWeaponSlots(ship) > 0 && fireCentre != null && ship.m_sector != null
                        && ship.m_sector.DistanceFrom(fireCentre) <= 1)
                    {
                        pilot.LastChaseTick = tick;
                        return true;
                    }
                    LogicStaticObject draw = DrawDock(system, ship, quarry);
                    if (draw != null && draw.ObjectID != ship.DockedObjectID)
                    {
                        Log(tick, "   ", pilot, $"draw the loaded Bomber's fire from dock {draw.ObjectID}");
                        GoFree(system, pilot, draw);
                        pilot.LastChaseTick = tick;
                    }
                    if (draw != null)
                    {
                        return true;
                    }
                }
                if (quarry != null && LogicVector2.distanceSquared(ship.GetPosition(), quarry.GetPosition()) > rangeSq)
                {
                    LogicStaticObject dock = PursuitDock(system, ship, quarry);
                    if (dock != null && dock.ObjectID != ship.DockedObjectID)
                    {
                        bool keepForEscape = strategy.KeepTeleportForDestroyers && DestroyerNear(system, ship) || Fix("keepTeleportEscape") && HeavyFightAt(system, ship, dock)
                            || ship.GetTeleportModule() is LogicModule chaseTeleport && !TeleportSpare(system, ship, system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)), null, chaseTeleport, 0, false);
                        bool free = !Occupied(system, plan, pilot, system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)));
                        if (free && !(strategy.Teleport == "chase" && !keepForEscape && TryTeleport(system, ship, dock, tick, pilot.Tag)))
                        {
                            GoFree(system, pilot, dock);
                        }
                        pilot.LastChaseTick = tick;
                    }
                }
            }
            return true;
        }

        RunPlays(pilot, tick, new[]
        {
            new Play("supernovaExit", () => SupernovaExit(system, plan, pilot, tick)),
            new Play("blastStepOut", () => strategy.Destroyer == "avoid" && AvoidDestroyers(system, pilot, tick)),
            new Play("retreat", TryRetreat),
            new Play("destroyerFinish", TryDestroyerFinish),
            new Play("dodgeRockets", TryDodgeRockets),
            new Play("ghostEscape", TryGhostEscape),
            new Play("decoyPull", () => (pilot.PullStage > 0 || strategy.DecoyPull && step.Kind == "guards") && DecoyPull(system, plan, pilot, step, tick),
                () => pilot.PullStage > 0, () => pilot.PullStage = 0),
            new Play("destroyerPriority", TryDestroyerPriority),
            new Play("droneRush", () => strategy.RepairDive && (pilot.DiveStage > 0 || step.Kind is "guards" or "hunt" || step.Kind == "recover" && pilot.PendingRefuge == null)
                && RepairDive(system, pilot, step, tick), () => pilot.DiveStage > 0, () => pilot.DiveStage = 0),
            new Play("phoenixChase", TryPhoenixChase),
            new Play("meetWaves", TryMeetWaves),
            new Play("step", TryStep),
        });
    }

    // Seconds of margin the supernova exit keeps over the quicker way to the stargate, and how long the run goes on
    // after the explosion so the replay shows it.
    private const int SupernovaMarginSeconds = 10;
    private const int AfterSupernovaSeconds = 5;

    // Leaves for the stargate in time for the supernova, whatever else is under way: a ship docked at the stargate
    // jumps home when the star explodes, and every other one is lost. It goes once the time left is down to the flight
    // there plus SupernovaMarginSeconds, or at once when its work is done (an exit step). The flight sets the time, not
    // Teleport: other plays spend Teleport, and a sweep can carry the ship out of its range. It goes by Teleport when
    // that is ready and quicker, else flying straight there:
    // everyone ends at the stargate, so the free route round other pilots' sectors does not apply. Docked there, it holds.
    private static bool SupernovaExit(LogicSolarSystem system, Plan plan, Pilot pilot, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        int ticksLeft = plan.Stargate == null || system.m_star == null ? -1 : system.m_star.GetTicksUntilStarExplosion();
        if (ticksLeft < 0)
        {
            return false;
        }
        bool finished = pilot.Step?.Kind == "exit" || pilot.LeavingForSupernova;
        if (ship.DockedObjectID == plan.Stargate.ObjectID)
        {
            return finished || ticksLeft <= SupernovaMarginSeconds * 2 * TicksPerSecond;
        }
        double secondsLeft = ticksLeft / (double)TicksPerSecond;
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        bool teleportCanReach = teleport != null && LogicCommandActivateModule.ValidateTarget(plan.Stargate, teleport, ship, ref error);
        double teleportEta = teleportCanReach
            ? teleport.ActivateCooldownTimer / (double)TicksPerSecond + teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel)
            : double.MaxValue;
        int distance = LogicVector2.distance(ship.GetPosition(), plan.Stargate.GetDockPosition(0));
        double flightEta = 1 + ship.GetRoughEstimatedTimeToTravelDistanceInSeconds(distance, plan.Stargate.ObjectID);
        if (!finished && secondsLeft > flightEta + SupernovaMarginSeconds)
        {
            return false;
        }
        // Only the deadline commits the ship to the stargate; one there only for want of work stays free for work.
        if (secondsLeft <= flightEta + SupernovaMarginSeconds)
        {
            pilot.LeavingForSupernova = true;
        }
        if (ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) != null)
        {
            return true;
        }
        // A ship going early, for want of work, flies: it may be called back to work, and Teleport spent on the way would
        // still be cooling there.
        bool deadline = pilot.LeavingForSupernova;
        if (deadline && teleportCanReach && teleportEta < flightEta && teleport.CanBeActivated(ref error, ref param) && TryTeleport(system, ship, plan.Stargate, tick, pilot.Tag))
        {
            Log(tick, "   ", pilot, $"leave for the stargate by Teleport: the star explodes in {secondsLeft:0} s");
            return true;
        }
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        bool headingThere = travel.m_waypoints.Count > 0 && travel.m_waypoints[^1].FinalWaypointObjectId == plan.Stargate.ObjectID;
        // With --fix exitFreeRoute a ship going early takes the free route round other pilots' sectors (GoFree), as any other
        // move does; only the deadline flies straight there.
        if (!headingThere && !deadline && Fix("exitFreeRoute"))
        {
            if (travel.m_waypoints.Count == 0 && !travel.IsPreparingToDepart())
            {
                GoFree(system, pilot, plan.Stargate);
                if (travel.m_waypoints.Count > 0)
                {
                    Log(tick, "   ", pilot, $"to the stargate to wait for the supernova, {secondsLeft:0} s left");
                }
            }
        }
        else if (!headingThere && (flightEta <= teleportEta || !deadline))
        {
            ClearOrders(ship);
            travel.AddWaypoint(plan.Stargate, 0);
            Log(tick, "   ", pilot, finished
                ? $"to the stargate to wait for the supernova, {secondsLeft:0} s left"
                : $"leave for the stargate: the star explodes in {secondsLeft:0} s, {flightEta:0} s away");
        }
        return true;
    }

    // ---------- the support wave ----------

    private static int TopArtifactsAtStart;
    // ServerArtifacts' load time, and the margin the wave keeps over what the first small planet artifact takes.
    private const int ArtifactLoadSeconds = 59;
    private const int EntryMarginSeconds = 30;
    private static readonly FieldInfo LoadPassedValidation = typeof(LogicLoadJobOnFleetCommand).GetField("m_passedPlayerValidation", BindingFlags.Instance | BindingFlags.NonPublic);
    private const int HoldMarginSeconds = 3;
    private const int DeepMarginSeconds = 3;
    // How close a Transport carrying an unboosted artifact waits to a Miner, inside Artifact Boost's 4,000 range.
    private const int RendezvousDistance = 3000;

    // The player's artifacts on a planet or in a ship's hold.
    private static IEnumerable<LogicTransportItem> MyArtifacts(LogicStaticObject planet) =>
        planet.m_lstTradeJobs.Where(job => job.Artifact != null && job.RestrictPickupToPlayerId == PlayerId);

    private static int ArtifactLevel(LogicTransportItem job) => job.Artifact.ModuleRSLevel_ZeroBased + 1;

    // Runs one of the player's commands the way the server would: the game's own checks, then its execution, so costs
    // such as Artifact Boost's hydrogen and the Red Star Extender's artifact are paid.
    // Runs a command as a player (yours unless owner names another: the simulator flies any player's ship as its owner).
    private static bool RunCommand(LogicSolarSystem system, LogicCommand command, long owner = 0)
    {
        long player = owner != 0 ? owner : PlayerId;
        command.m_playerId = player;
        if (command is LogicLoadJobOnFleetCommand)
        {
            LoadPassedValidation?.SetValue(command, true);
        }
        if (!command.IsValidCommandForSolarSystem(system, player))
        {
            return false;
        }
        Replay?.Command(command, true);
        command.ExecuteForSolarSystem(system);
        return true;
    }

    // Activates a module through the command, on the first target the game accepts.
    private static bool ActivateSupportModule(LogicSolarSystem system, LogicCapitalShip ship, string name, params LogicGameObject[] targets)
    {
        LogicModule module = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(m => m != null && m.m_data.Name == name);
        if (module == null)
        {
            return false;
        }
        string error = null, param = null;
        if (!module.CanBeActivated(ref error, ref param))
        {
            return false;
        }
        foreach (LogicGameObject target in targets.DefaultIfEmpty(null))
        {
            if (RunCommand(system, new LogicCommandActivateModule(ship, module, target)))
            {
                return true;
            }
        }
        return false;
    }

    // A sector is clear for a support ship with no Cerberus ship in it.
    private static bool SupportClear(LogicSolarSystem system, LogicSector sector) =>
        sector != null && !Cerberus(system).Any(h => h.m_sector == sector);

    // Every sector a straight flight crosses is clear, the end too.
    private static bool PathClear(LogicSolarSystem system, LogicVector2 from, LogicVector2 to)
    {
        int length = Math.Max(1, LogicVector2.distance(from, to));
        for (int travelled = 0; travelled <= length; travelled += 200)
        {
            LogicVector2 point = new LogicVector2(from.x + (int)((long)(to.x - from.x) * travelled / length), from.y + (int)((long)(to.y - from.y) * travelled / length));
            if (system.HexGrid.GetSectorAtPosition(point) is LogicSector crossed && !SupportClear(system, crossed))
            {
                return false;
            }
        }
        return SupportClear(system, system.HexGrid.GetSectorAtPosition(to));
    }

    // Sends a support ship straight to a dock when the way is clear; true once it is there or on its way.
    private static bool MoveSupport(LogicSolarSystem system, Support support, LogicStaticObject dock, int tick)
    {
        LogicCapitalShip ship = support.Ship;
        if (ship.DockedObjectID == dock.ObjectID)
        {
            return true;
        }
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        if (support.Going == dock && (travel.IsTravelling() || travel.IsPreparingToDepart() || travel.m_waypoints.Count > 0))
        {
            return true;
        }
        if (ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) != null || !PathClear(system, ship.GetPosition(), dock.GetDockPosition(0)))
        {
            return false;
        }
        ClearOrders(ship);
        travel.AddWaypoint(dock, 0);
        support.Going = dock;
        return true;
    }

    private static LogicSector SectorOf(LogicSolarSystem system, LogicGameObject item) => system.HexGrid.GetSectorAtPosition(item.GetPosition());

    // The support wave: Transports and Miners that jump in at the entry once the mining sectors and the lower planets are
    // clear and no Destroyer is left. Transports first load the lower planets' artifacts and spend them on the Red Star
    // Extender, which adds its seconds to the star's life for each artifact it uses (LogicCommandActivateModule takes
    // it), only with no enemy within ExtendSafeDistance; then each loads one top artifact (40 slots, a Transport 6 with
    // Transport Capacity 13 holds 40), has it boosted, and jumps home from the stargate. Miners mine the richest
    // mining sector and spend the hydrogen on Artifact Boost, on the planets' artifacts and on the Transports'.
    // Support ships fly only over sectors with no Cerberus in them, and leave for the stargate in time for the supernova.
    private static void SupportUpdate(LogicSolarSystem system, Plan plan, Strategy strategy, LogicStaticObject entry, Options options, int tick)
    {
        if (tick % TicksPerSecond != 0 || strategy.Transports + strategy.Miners == 0 || plan.ExplodedTick >= 0 || !options.Support)
        {
            return;
        }
        if (!plan.WaveIn)
        {
            // As late as it can: once the safe zone is clear and the time left is down to what the first artifact takes
            // before the extender adds time (the flight to the farthest small planet, one load and EntryMarginSeconds);
            // each lower artifact then buys the extender's seconds (80 at level 13).
            LogicCapitalShip gauge = plan.Pilots.Select(pilot => system.GetCapitalShipByObjectId(pilot.ShipId)).FirstOrDefault(ship => ship != null);
            double toLower = gauge == null ? 0 : system.SortedStaticObjects.Values.OfType<LogicPlanet>().Where(planet => plan.SafeZone.Contains(SectorOf(system, planet)))
                .Select(planet => (double)gauge.GetRoughEstimatedTimeToTravelDistanceInSeconds(LogicVector2.distance(entry.GetDockPosition(0), planet.GetDockPosition(0)), planet.ObjectID))
                .DefaultIfEmpty(0).Max();
            bool due = (system.m_star?.GetTicksUntilStarExplosion() ?? int.MaxValue) / (double)TicksPerSecond <= toLower + ArtifactLoadSeconds + EntryMarginSeconds;
            if (!plan.SafeZone.All(sector => SupportClear(system, sector)) || !due)
            {
                return;
            }
            for (int i = 0; i < strategy.Transports; i++)
            {
                plan.Supports.Add(new Support { Ship = AddSupport(system, entry, LogicDataTables.Instance.GetTransportShip(), strategy.SupportLevel, strategy.TransportModules), Transport = true, Tag = $"T{i + 1}: " });
            }
            for (int i = 0; i < strategy.Miners; i++)
            {
                plan.Supports.Add(new Support { Ship = AddSupport(system, entry, LogicDataTables.Instance.GetMinerShip(), strategy.SupportLevel, strategy.MinerModules), Transport = false, Tag = $"M{i + 1}: " });
            }
            foreach (Support support in plan.Supports)
            {
                Replay?.Label(support.Ship.ObjectID, support.Tag.TrimEnd(' ', ':'));
            }
            plan.WaveIn = true;
            Console.WriteLine($"{Clock(tick)} the support wave jumps in: {strategy.Transports} Transports, {strategy.Miners} Miners; the star explodes in {system.m_star?.GetTicksUntilStarExplosion() / TicksPerSecond} s");
            Replay?.Note(null, "The support wave jumps in");
            return;
        }
        List<LogicPlanet> planets = system.SortedStaticObjects.Values.OfType<LogicPlanet>().ToList();
        bool waveActive = plan.Supports.Any(s => s.State is not ("lost" or "home"));
        // One Battleship protects the wave while any of it is in the star: the fittest one free to defend, its other work
        // back to the plan. Ships and planets come first, so a planet fight is never broken off for it.
        if (waveActive && !plan.Pilots.Any(pilot => Alive(system, pilot) && pilot.Step?.Kind == "escort"))
        {
            Pilot escort = plan.Pilots.Where(pilot => Alive(system, pilot) && FreeToDefend(pilot) && FitToDefend(pilot)).OrderByDescending(pilot => pilot.Ship.CurrentHP).FirstOrDefault();
            if (escort != null)
            {
                ReleaseSteps(plan, escort);
                escort.Steps.Enqueue(new Step { Kind = "escort", Sector = escort.Ship.m_sector ?? escort.Current, Label = "protect the support wave" });
                if (escort.Step == null)
                {
                    NextStep(system, plan, escort, options, tick);
                }
                else
                {
                    EndStep(system, plan, escort, options, tick, "allocated to protect the support wave");
                }
            }
        }
        List<(LogicVector2 Point, int Radius)> threats = RoamerThreats(system);
        foreach (Support support in plan.Supports)
        {
            if (support.State is "lost" or "home")
            {
                continue;
            }
            LogicCapitalShip ship = system.GetCapitalShipByObjectId(support.Ship.ObjectID);
            if (ship == null)
            {
                Console.WriteLine($"{Clock(tick)}   {support.Tag}lost{(support.Ship.m_lstCarriedJobs.Count > 0 ? $" with {support.Ship.m_lstCarriedJobs.Count} artifact(s)" : "")}");
                support.State = "lost";
                foreach (int job in plan.Claims.Where(pair => pair.Value == support).Select(pair => pair.Key).ToList())
                {
                    plan.Claims.Remove(job);
                }
                continue;
            }
            if (support.Transport)
            {
                Extend(system, plan, support, tick);
            }
            if (SupportLeave(system, plan, support, tick) || SupportEvade(system, plan, support, threats, tick))
            {
                continue;
            }
            if (support.Transport)
            {
                TransportStep(system, plan, support, planets, tick);
            }
            else
            {
                MinerStep(system, plan, support, planets, tick);
            }
        }
    }

    // Roamers that hunt the player's ships come for the 1 HP support ships: where Ghost packs and Interceptors are, and
    // where spawners due within RoamerLeadSeconds will put some.
    private const int RoamerLeadSeconds = 30;
    private const int RoamerCloseSeconds = 3;
    private const int SpawnDangerDistance = 2500;
    // How near a support ship a roamer must come for the escort to go for it.
    private const int EscortReach = 6000;

    // Each threat with the distance it endangers: a roamer's weapon reach plus RoamerCloseSeconds of its approach, and
    // SpawnDangerDistance round a spawn.
    private static List<(LogicVector2 Point, int Radius)> RoamerThreats(LogicSolarSystem system) =>
        Cerberus(system).Where(h => h.AIHandler is LogicGhostAIHandler or LogicInterceptorAIHandler)
            .Select(h => (h.GetPosition(), Reach(system, h) + RoamerCloseSeconds * h.GetCapitalShipData().GetSpeed(system.GetStarType())))
            .Concat(system.AllObjects.Values.OfType<LogicShipSpawner>()
                .Where(spawner => spawner.TicksRemainingForSpawn >= 0 && spawner.TicksRemainingForSpawn <= RoamerLeadSeconds * TicksPerSecond && spawner.ShipsToSpawn != null
                    && spawner.ShipsToSpawn.Any(data => data.Name.Contains("Interceptor", StringComparison.Ordinal) || data.Name.Contains("Ghost", StringComparison.Ordinal)))
                .Select(spawner => (spawner.GetPosition(), SpawnDangerDistance)))
            .ToList();

    // A support ship in a threat's radius (RoamerThreats) moves to the clear dock
    // nearest the escort that lies farther from the threat, and holds there until the threat is gone; its work then
    // resumes (a load in progress goes back to the planet when it leaves).
    private static bool SupportEvade(LogicSolarSystem system, Plan plan, Support support, List<(LogicVector2 Point, int Radius)> threats, int tick)
    {
        LogicCapitalShip ship = support.Ship;
        // Leaving a planet mid-load hands the artifact back (LogicCapitalShip), so a loading Transport stays until a
        // roamer is about to have it in reach.
        bool loading = ship.m_lstCarriedJobs.Any(job => job.LoadingTimerTicks > 0);
        List<LogicVector2> near = threats.Where(threat => LogicVector2.distance(threat.Point, ship.GetPosition()) <= (loading ? threat.Radius / 2 : threat.Radius))
            .Select(threat => threat.Point).ToList();
        if (near.Count == 0)
        {
            if (support.Evading)
            {
                support.Evading = false;
                Console.WriteLine($"{Clock(tick)}   {support.Tag}the roamers are gone, back to work");
            }
            return false;
        }
        LogicVector2 threat = near.OrderBy(point => LogicVector2.distance(point, ship.GetPosition())).First();
        LogicCapitalShip escort = plan.Pilots.FirstOrDefault(pilot => Alive(system, pilot) && pilot.Step?.Kind == "escort")?.Ship;
        LogicVector2 anchor = escort?.GetPosition() ?? ship.GetPosition();
        int now = LogicVector2.distance(threat, ship.GetPosition());
        LogicStaticObject refuge = Docks(system)
            .Where(dock => SupportClear(system, system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)))
                && threats.All(other => LogicVector2.distance(other.Point, dock.GetDockPosition(0)) > Math.Max(now, other.Radius)))
            .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), anchor))
            .FirstOrDefault();
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        if (refuge != null && ship.DockedObjectID != refuge.ObjectID && support.Going != refuge && ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) == null)
        {
            ClearOrders(ship);
            travel.AddWaypoint(refuge, 0);
            support.Going = refuge;
            Console.WriteLine($"{Clock(tick)}   {support.Tag}move away from {(Cerberus(system).Any(h => LogicVector2.distance(h.GetPosition(), threat) < 1) ? "a roamer" : "a roamer spawn")} {now} away, to dock {refuge.ObjectID}{(escort != null ? " by the escort" : "")}");
        }
        support.Evading = true;
        return true;
    }

    // The escort's step: go for the roamer nearest a support ship within EscortReach of one; otherwise wait docked by
    // the Miners (else the Transports), where the wave works. Ends when the wave is home or lost.
    private static bool EscortStep(LogicSolarSystem system, Plan plan, Pilot pilot, Options options, int tick, bool idle, int weaponRange)
    {
        LogicCapitalShip ship = pilot.Ship;
        List<LogicCapitalShip> wave = plan.Supports.Where(s => s.State is not ("lost" or "home")).Select(s => system.GetCapitalShipByObjectId(s.Ship.ObjectID)).Where(s => s != null && !s.PendingJump).ToList();
        if (wave.Count == 0)
        {
            EndStep(system, plan, pilot, options, tick, "the support wave is home");
            return true;
        }
        LogicCapitalShip roamer = Cerberus(system).Where(h => Roams(h) && wave.Any(s => LogicVector2.distance(s.GetPosition(), h.GetPosition()) <= EscortReach))
            .OrderBy(h => wave.Min(s => LogicVector2.distance(s.GetPosition(), h.GetPosition()))).FirstOrDefault();
        bool chaseReady = pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond;
        if (roamer != null)
        {
            string error = null, param = null;
            bool teleportReady = ship.GetTeleportModule() is LogicModule teleport && teleport.CanBeActivated(ref error, ref param);
            if ((idle || teleportReady) && chaseReady && LogicVector2.distance(ship.GetPosition(), roamer.GetPosition()) > weaponRange)
            {
                LogicStaticObject dock = PursuitDock(system, ship, roamer);
                if (dock != null && dock.ObjectID != ship.DockedObjectID && !(pilot.Strategy.Teleport == "chase" && TryTeleport(system, ship, dock, tick, pilot.Tag)) && idle)
                {
                    GoFree(system, pilot, dock);
                }
                Log(tick, "   ", pilot, $"escort: go for the {ShipName(roamer)} near the support wave");
                pilot.LastChaseTick = tick;
            }
            return true;
        }
        List<LogicCapitalShip> miners = plan.Supports.Where(s => !s.Transport && wave.Contains(s.Ship)).Select(s => s.Ship).ToList();
        List<LogicCapitalShip> guarded = miners.Count > 0 ? miners : wave;
        LogicVector2 centre = new LogicVector2((int)guarded.Average(s => (double)s.GetPosition().x), (int)guarded.Average(s => (double)s.GetPosition().y));
        LogicStaticObject post = Docks(system).Where(dock => SupportClear(system, system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))))
            .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), centre)).FirstOrDefault();
        if (post != null && idle && chaseReady && post.ObjectID != ship.DockedObjectID && LogicVector2.distance(ship.GetPosition(), centre) > 2000)
        {
            GoFree(system, pilot, post);
            pilot.LastChaseTick = tick;
        }
        return true;
    }

    private static LogicCapitalShip AddSupport(LogicSolarSystem system, LogicStaticObject dock, LogicCapitalShipData data, int level, List<(string Name, int Level)> modules)
    {
        LogicCapitalShip ship = new LogicCapitalShip(data, addComponents: true);
        ship.OwnerPlayerId = PlayerId;
        system.AddShip(ship, duringLoad: false, dock, 0);
        ship.UpgradeToLevel(level - 1);
        // A ship docked at a Dark Red Star's stargate jumps home at the supernova only with a home system to go to.
        ship.HomeSystemID = 1;
        foreach ((string name, int moduleLevel) in modules)
        {
            LogicModuleData module = LogicDataTables.Instance.GetModuleByName(name) ?? throw new ArgumentException($"no module named {name}");
            int slot = ship.GetModuleInstallSlot(module.DataIndex);
            if (slot != -1)
            {
                ship.AddModule(module, Math.Min(moduleLevel, module.NumLevels) - 1, slot);
            }
        }
        Internal("OnModulesChanged").Invoke(ship, null);
        return ship;
    }

    // Jumps a support ship home once it is docked at the stargate with nothing left to do, and sends it there in time for
    // the supernova: the flight there plus SupernovaMarginSeconds, as the Battleships' supernovaExit. A ship marked
    // PendingJump is out of the fight (LogicCombatComponent) and leaves with the supernova at the latest.
    private static bool SupportLeave(LogicSolarSystem system, Plan plan, Support support, int tick)
    {
        LogicCapitalShip ship = support.Ship;
        if (plan.Stargate == null)
        {
            return false;
        }
        if (ship.DockedObjectID == plan.Stargate.ObjectID && support.State == "leave")
        {
            List<LogicTransportItem> top = ship.m_lstCarriedJobs.Where(job => job.Artifact != null && ArtifactLevel(job) >= TopLevel(plan)).ToList();
            plan.HomeTop += top.Count;
            plan.HomeTopBoosted += top.Count(job => job.HasEverBeenAppliedArtifactBoost);
            ship.PendingJump = true;
            support.State = "home";
            Console.WriteLine($"{Clock(tick)}   {support.Tag}jumps home from the stargate{(top.Count > 0 ? $" with {top.Count} level {TopLevel(plan)} artifact(s), {top.Count(job => job.HasEverBeenAppliedArtifactBoost)} boosted" : "")}");
            Replay?.Note(ship.ObjectID, "Jump home from the stargate");
            return true;
        }
        int ticksLeft = system.m_star?.GetTicksUntilStarExplosion() ?? -1;
        int distance = LogicVector2.distance(ship.GetPosition(), plan.Stargate.GetDockPosition(0));
        double flight = 1 + ship.GetRoughEstimatedTimeToTravelDistanceInSeconds(distance, plan.Stargate.ObjectID);
        // While lower artifacts are still on the planets or in a hold, the extender has time to add, so the wave works on.
        int topLevel = TopLevel(plan);
        bool extenderComing = system.SortedStaticObjects.Values.OfType<LogicPlanet>().Any(planet => MyArtifacts(planet).Any(job => ArtifactLevel(job) < topLevel))
            || plan.Supports.Any(s => s.Transport && s.State is not ("lost" or "home") && s.Ship.m_lstCarriedJobs.Any(job => job.Artifact != null && ArtifactLevel(job) < topLevel));
        bool late = !extenderComing && ticksLeft >= 0 && ticksLeft / (double)TicksPerSecond <= flight + SupernovaMarginSeconds;
        if (support.State != "leave" && !late)
        {
            return false;
        }
        if (support.State != "leave")
        {
            Console.WriteLine($"{Clock(tick)}   {support.Tag}leave for the stargate: the star explodes in {ticksLeft / TicksPerSecond} s");
        }
        support.State = "leave";
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        if (ship.DockedObjectID != plan.Stargate.ObjectID && !(travel.m_waypoints.Count > 0 && travel.m_waypoints[^1].FinalWaypointObjectId == plan.Stargate.ObjectID)
            && ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) == null)
        {
            ClearOrders(ship);
            travel.AddWaypoint(plan.Stargate, 0);
            support.Going = plan.Stargate;
        }
        return true;
    }

    // A lower artifact fully loaded goes into the Red Star Extender at once, whatever the Transport is doing: the
    // extender takes the lowest fully loaded artifact aboard (LogicCapitalShip.GetUniqueCargoForModuleActivation), so it
    // never fires with only top cargo.
    private static void Extend(LogicSolarSystem system, Plan plan, Support support, int tick)
    {
        LogicCapitalShip ship = support.Ship;
        if (!ship.m_lstCarriedJobs.Any(job => job.Artifact != null && ArtifactLevel(job) < TopLevel(plan) && job.LoadingTimerTicks <= 0))
        {
            return;
        }
        int before = system.m_star?.GetTicksUntilStarExplosion() ?? -1;
        if (ActivateSupportModule(system, ship, "RedStarExtender"))
        {
            int added = ((system.m_star?.GetTicksUntilStarExplosion() ?? -1) - before) / TicksPerSecond;
            plan.Burned++;
            plan.ExtendedSeconds += Math.Max(0, added);
            Console.WriteLine($"{Clock(tick)}   {support.Tag}Red Star Extender: a lower artifact spent, the star explodes {added} s later, in {system.m_star?.GetTicksUntilStarExplosion() / TicksPerSecond} s");
        }
    }

    private static int TopLevel(Plan plan) => plan.Pilots[0].Ship.m_solarSystem.SolarSystemGenLevel + 1;

    private static void TransportStep(LogicSolarSystem system, Plan plan, Support support, List<LogicPlanet> planets, int tick)
    {
        LogicCapitalShip ship = support.Ship;
        int top = TopLevel(plan);
        bool loading = ship.m_lstCarriedJobs.Any(job => job.LoadingTimerTicks > 0);
        List<LogicTransportItem> lower = ship.m_lstCarriedJobs.Where(job => job.Artifact != null && ArtifactLevel(job) < top).ToList();
        List<LogicTransportItem> topCargo = ship.m_lstCarriedJobs.Where(job => job.Artifact != null && ArtifactLevel(job) >= top).ToList();
        if (support.State == "start")
        {
            support.State = "lower";
        }
        // Load a planet's artifact, one at a time, when docked there and it fits.
        bool LoadFrom(LogicPlanet planet, Func<LogicTransportItem, bool> wanted)
        {
            if (ship.DockedObjectID != planet.ObjectID || loading)
            {
                return false;
            }
            LogicTransportItem job = MyArtifacts(planet).Where(wanted).Where(j => !plan.Claims.TryGetValue(j.ShipmentUID, out Support owner) || owner == support)
                .OrderByDescending(j => j.HasEverBeenAppliedArtifactBoost).FirstOrDefault();
            if (job == null || !ship.HasTransportCapacity(job.Artifact.TransportSlotsUsed))
            {
                return false;
            }
            LogicLoadJobOnFleetCommand command = new LogicLoadJobOnFleetCommand(ship, planet) { m_jobUids = new List<int> { job.ShipmentUID } };
            if (!RunCommand(system, command))
            {
                return false;
            }
            plan.Claims.Remove(job.ShipmentUID);
            Console.WriteLine($"{Clock(tick)}   {support.Tag}load a level {ArtifactLevel(job)} artifact{(job.HasEverBeenAppliedArtifactBoost ? ", boosted" : "")} at ({SectorOf(system, planet).q},{SectorOf(system, planet).r})");
            return true;
        }
        // A planet with an unclaimed artifact of the player's that fits, in a clear sector, nearest first; claims it.
        LogicPlanet Claim(Func<LogicTransportItem, bool> wanted)
        {
            foreach (LogicPlanet planet in planets.Where(p => SupportClear(system, SectorOf(system, p)))
                .OrderBy(p => LogicVector2.distance(p.GetDockPosition(0), ship.GetPosition())))
            {
                LogicTransportItem job = MyArtifacts(planet).Where(wanted).FirstOrDefault(j => !plan.Claims.ContainsKey(j.ShipmentUID) && ship.HasTransportCapacity(j.Artifact.TransportSlotsUsed));
                if (job != null)
                {
                    plan.Claims[job.ShipmentUID] = support;
                    return planet;
                }
            }
            return null;
        }
        switch (support.State)
        {
            case "lower":
            {
                LogicPlanet at = planets.FirstOrDefault(p => p.ObjectID == ship.DockedObjectID);
                if (at != null && LoadFrom(at, job => ArtifactLevel(job) < top))
                {
                    return;
                }
                if (loading)
                {
                    return;
                }
                bool room = ship.HasTransportCapacity(20);
                LogicPlanet next = room ? (planets.FirstOrDefault(p => plan.Claims.Any(c => c.Value == support && MyArtifacts(p).Any(j => j.ShipmentUID == c.Key))) ?? Claim(job => ArtifactLevel(job) < top)) : null;
                if (next != null)
                {
                    MoveSupport(system, support, next, tick);
                    return;
                }
                support.State = "top";
                return;
            }
            case "top":
            {
                if (topCargo.Count > 0 && !loading)
                {
                    support.State = "boost";
                    return;
                }
                LogicPlanet at = planets.FirstOrDefault(p => p.ObjectID == ship.DockedObjectID);
                if (at != null && LoadFrom(at, job => ArtifactLevel(job) >= top))
                {
                    return;
                }
                if (loading)
                {
                    return;
                }
                LogicPlanet next = planets.FirstOrDefault(p => plan.Claims.Any(c => c.Value == support && MyArtifacts(p).Any(j => j.ShipmentUID == c.Key)))
                    ?? Claim(job => ArtifactLevel(job) >= top);
                if (next != null)
                {
                    MoveSupport(system, support, next, tick);
                }
                else if (topCargo.Count == 0 && !MyArtifacts(planets).Any())
                {
                    support.State = "leave";
                }
                return;
            }
            case "boost":
            {
                if (topCargo.All(job => job.HasEverBeenAppliedArtifactBoost))
                {
                    support.State = "leave";
                    return;
                }
                LogicCapitalShip miner = plan.Supports.Where(s => !s.Transport && s.State is not ("lost" or "home") && system.GetCapitalShipByObjectId(s.Ship.ObjectID) != null)
                    .Select(s => s.Ship).OrderBy(m => LogicVector2.distance(m.GetPosition(), ship.GetPosition())).FirstOrDefault();
                if (miner == null)
                {
                    support.State = "leave";
                    return;
                }
                if (LogicVector2.distance(miner.GetPosition(), ship.GetPosition()) > RendezvousDistance && !ship.GetWaypointTravelComponent().IsTravelling())
                {
                    LogicStaticObject meet = Docks(system).Where(d => LogicVector2.distance(d.GetDockPosition(0), miner.GetPosition()) <= RendezvousDistance)
                        .OrderBy(d => LogicVector2.distance(d.GetDockPosition(0), ship.GetPosition())).FirstOrDefault();
                    if (meet != null)
                    {
                        MoveSupport(system, support, meet, tick);
                    }
                }
                return;
            }
        }
    }

    private static IEnumerable<LogicTransportItem> MyArtifacts(IEnumerable<LogicPlanet> planets) => planets.SelectMany(p => MyArtifacts(p));

    private static void MinerStep(LogicSolarSystem system, Plan plan, Support support, List<LogicPlanet> planets, int tick)
    {
        LogicCapitalShip ship = support.Ship;
        int top = TopLevel(plan);
        LogicMiningComponent mining = ship.GetLogicComponent<LogicMiningComponent>();
        LogicModule boost = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(m => m != null && m.m_data.Name == "ArtifactBoost");
        int cost = boost?.m_data.ActivationHydroOnBoard?[boost.ZeroBasedUpgradeLevel] ?? int.MaxValue;
        // Boost whatever top artifact is in reach and not yet boosted: a Transport's hold first, then a planet's.
        if (boost != null && mining != null && mining.CarriedHydrogenFP3 >= cost * LogicEconomyManager.FuelFPUnit)
        {
            IEnumerable<LogicGameObject> targets = plan.Supports.Where(s => s.Transport && system.GetCapitalShipByObjectId(s.Ship.ObjectID) != null
                    && s.Ship.m_lstCarriedJobs.Any(job => job.Artifact != null && ArtifactLevel(job) >= top && job.LoadingTimerTicks <= 0 && !job.HasEverBeenAppliedArtifactBoost))
                .Select(s => (LogicGameObject)s.Ship)
                .Concat(planets.Where(p => MyArtifacts(p).Any(job => ArtifactLevel(job) >= top && !job.HasEverBeenAppliedArtifactBoost)))
                .OrderBy(target => LogicVector2.distance(target.GetPosition(), ship.GetPosition()));
            foreach (LogicGameObject target in targets)
            {
                if (ActivateSupportModule(system, ship, "ArtifactBoost", target))
                {
                    plan.Boosts++;
                    Console.WriteLine($"{Clock(tick)}   {support.Tag}Artifact Boost on {(target is LogicCapitalShip carrier ? plan.Supports.First(s => s.Ship == carrier).Tag.TrimEnd(' ', ':') + "'s artifact" : $"a planet's artifact at ({SectorOf(system, target).q},{SectorOf(system, target).r})")}, hydrogen left {mining.CarriedHydrogenFP3 / LogicEconomyManager.FuelFPUnit}");
                    break;
                }
            }
        }
        if (support.State == "start")
        {
            support.State = "mine";
        }
        // Mine the richest field of the player's in a clear mining sector; the logic mines a docked field by itself.
        LogicAsteroidField field = system.SortedStaticObjects.Values.OfType<LogicAsteroidField>()
            .Where(f => plan.SafeZone.Contains(SectorOf(system, f)) && f.HydroQuantityRemainingFP3ForPlayer(PlayerId) > 0)
            .OrderByDescending(f => f.HydroQuantityRemainingFP3ForPlayer(PlayerId)).FirstOrDefault();
        LogicAsteroidField docked = system.GetStaticObjectByObjectId(ship.DockedObjectID) as LogicAsteroidField;
        if (field != null && (docked == null || docked.HydroQuantityRemainingFP3ForPlayer(PlayerId) <= 0))
        {
            MoveSupport(system, support, field, tick);
        }
        if (docked != null)
        {
            foreach (string module in new[] { "MassMining", "MiningBoost", "Genesis", "Enrich", "Crunch" })
            {
                if (ActivateSupportModule(system, ship, module, null, docked, ship))
                {
                    Console.WriteLine($"{Clock(tick)}   {support.Tag}{module}, hydrogen {mining?.CarriedHydrogenFP3 / LogicEconomyManager.FuelFPUnit} of {mining?.GetTotalHydroCapacityFP3() / LogicEconomyManager.FuelFPUnit}");
                }
            }
        }
    }

    // A play the pilot can run: what it does when tried (true when it takes the ship this tick, whether it moves it or
    // holds it where it is) and, for a play run over several ticks, whether it is part-way through and how it stops
    // when a heavier play takes over.
    private sealed record Play(string Name, Func<bool> Try, Func<bool> Running = null, Action Cancel = null);

    // Gives the ship to the heaviest play that wants it (Strategy.PlayWeights). A play part-way through goes first,
    // after only the plays heavier than it by TakeoverMargin; the first of those that acts takes over and cancels it.
    // Each play is tried at most once a tick.
    private static void RunPlays(Pilot pilot, int tick, IEnumerable<Play> plays)
    {
        Strategy strategy = pilot.Strategy;
        List<Play> ordered = plays.OrderByDescending(play => strategy.PlayWeights[play.Name]).ToList();
        Play running = ordered.FirstOrDefault(play => play.Running?.Invoke() == true);
        HashSet<string> tried = new HashSet<string>();
        if (running != null)
        {
            double floor = strategy.PlayWeights[running.Name] + strategy.TakeoverMargin;
            foreach (Play challenger in ordered.TakeWhile(play => strategy.PlayWeights[play.Name] > floor))
            {
                tried.Add(challenger.Name);
                if (challenger.Try())
                {
                    Log(tick, "   ", pilot, $"{challenger.Name} takes over from {running.Name}, hull {pilot.Ship.CurrentHP}/{pilot.Ship.MaxHP}");
                    if (running.Running() && challenger != running)
                    {
                        running.Cancel?.Invoke();
                    }
                    return;
                }
            }
            tried.Add(running.Name);
            if (running.Try())
            {
                return;
            }
        }
        foreach (Play play in ordered.Where(play => !tried.Contains(play.Name)))
        {
            if (play.Try())
            {
                return;
            }
        }
    }

    // The player's drone rush (repair dive), from a guards, hunt or recover step: pick a rush sector and a focus there (a
    // Hydra-family ship, else the strongest armed ship); teleport to a dock in that sector out of every enemy's reach,
    // so their weapons drop the Battleship; launch Repair Drone at the dock nearest the focus, so they need a new
    // target and take the nearest, the drone; and follow the drone in, to be within the drone's 1,000 heal range when
    // it is shot down (13,000 at level 13 against 1,375 when it expires). It starts below movement.repairDiveBelow
    // (else the Repair Drone rule's HullBelow, else hurt) with Teleport and Repair Drone ready, and returns true while
    // it drives the ship. While it runs, the ship does not retreat and a docked Destroyer waits; one that cannot
    // launch within DiveSeconds is not tried again for DiveRetrySeconds.
    private const int DiveClearance = 300;
    // The share of hull plus shield the ship may expect to lose while Teleport charges (ChargeCost). A drone rush starts
    // only below it, so the ship lives to follow the drone in; a retreat starts at it, so the ship lives through its own
    // escape.
    private const double ChargeShare = 0.5;

    // Hull plus shield the ship can expect to lose while it gets away: its steady loss over the escape (Teleport's
    // charge-up, which holds it where it stands, else a flight out of reach), and with withRockets the rockets already
    // coming at it that its free weapon slots cannot shoot down, the heaviest first. A retreat leaves rockets out: the
    // rocket dodge moves the ship off their landing point, where a retreat at full hull would only start over.
    private static int ChargeCost(LogicSolarSystem system, LogicCapitalShip ship, bool withRockets) =>
        (int)(IntakeRate(ship) * EscapeSeconds(system, ship))
        + (withRockets ? IncomingRockets(system, ship).OrderByDescending(rocket => rocket.Damage).Skip(FreeWeaponSlots(ship)).Sum(rocket => rocket.Damage) : 0);
    // How fast the group must be able to kill the drone, from where it docks: the drone lives 40 s, and the ship waits
    // out of reach until it is shot down.
    private const int RushKillSeconds = 10;
    // How long after launch the drone may take to appear before the rush counts it gone.
    private static readonly int DroneSpawnTicks = 2 * TicksPerSecond;

    // Ships a drone rush can draw the drone's death from: armed guards but Bombers (their launcher keeps the Battleship
    // targeted) and Destroyers (their death blast). Roamers (Roams) come for the Battleship rather than shoot what
    // docks near them.
    private static List<LogicCapitalShip> RushGroup(LogicSolarSystem system, IEnumerable<LogicCapitalShip> enemies) =>
        enemies.Where(h => h.AIHandler is not LogicDestroyerAIHandler && h.AIHandler is not { IsCerberusBomber: true }
            && !Roams(h) && WeaponDps(system, h) > 0).ToList();

    // The ship a rush launches the drone at: a Hydra-family ship (most HP), else the strongest, nearest first.
    private static LogicCapitalShip RushFocus(LogicSolarSystem system, LogicCapitalShip ship, List<LogicCapitalShip> group) =>
        group.Where(h => ShipName(h).Contains("Hydra", StringComparison.Ordinal)).OrderByDescending(h => h.CurrentHP).FirstOrDefault()
            ?? group.OrderByDescending(h => WeaponDps(system, h)).ThenBy(h => LogicVector2.distance(h.GetPosition(), ship.GetPosition())).FirstOrDefault();

    // Logs why a wanted drone rush could not start, once each time the reason changes.
    private static void DiveBlocked(int tick, Pilot pilot, string reason)
    {
        if (reason == pilot.DiveBlockedReason)
        {
            return;
        }
        pilot.DiveBlockedReason = reason;
        Log(tick, "   ", pilot, $"drone rush wanted, hull {pilot.Ship.CurrentHP}/{pilot.Ship.MaxHP}: {reason}");
    }

    private const int DiveFollowReach = 2500;
    private const int DiveSeconds = 20;
    private const int DiveRetrySeconds = 60;

    private static bool RepairDive(LogicSolarSystem system, Pilot pilot, Step step, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicModule repair = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(module => module != null && module.m_data.Name == "RepairDrone");
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        if (pilot.DiveStage == 0)
        {
            if (pilot.DiveRetryTick >= 0 && tick < pilot.DiveRetryTick)
            {
                return false;
            }
            double hullBelow = pilot.Strategy.RepairDiveBelow ?? pilot.Strategy.RuleFor("RepairDrone").HullBelow ?? pilot.Strategy.Hurt;
            if (repair == null || teleport == null || ship.CurrentHP >= hullBelow * ship.MaxHP
                || !repair.CanBeActivated(ref error, ref param) || !teleport.CanBeActivated(ref error, ref param))
            {
                return false;
            }
            if (tick % TicksPerSecond != 0)
            {
                return false;
            }
            int chargeCost = ChargeCost(system, ship, withRockets: true);
            if (chargeCost > ChargeShare * (ship.CurrentHP + Shield(ship)))
            {
                DiveBlocked(tick, pilot, $"Teleport's charge-up would cost {chargeCost}");
                return false;
            }
            // A Destroyer in or heading for the guard step's sector brings that planet's fight, which outweighs healing.
            if (step.Kind == "guards" && system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler
                && (h.m_sector == step.Sector || system.HexGrid.GetSectorAtPosition(DestroyerSpot(h)) == step.Sector)))
            {
                DiveBlocked(tick, pilot, "a Destroyer is coming for the step's planet");
                return false;
            }
            bool suspending = ship.ModuleSlots.Any(slot => slot.Module != null && slot.Module.m_data.Name == "Suspend" && slot.Module.ActiveEffectTimer > 0);
            LogicCapitalShipData droneData = LogicDataTables.Instance.m_lstShipData[repair.m_data.GetSpawnedShip(system.GetStarType())];
            int droneHp = droneData.HP[Math.Min(repair.ZeroBasedUpgradeLevel, droneData.HP.Count - 1)];
            int launchRange = repair.m_data.GetEffectRadius(repair.ZeroBasedUpgradeLevel, system, repair.LightUpgradeLevel);
            List<LogicCapitalShip> allHostiles = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h)).ToList();
            // The rush sector holds the group the drone goes at: the step's own sector when it qualifies, else the nearest
            // other. The group (RushGroup) must kill the drone within RushKillSeconds from where it docks, counting only
            // weapons that reach that dock and are not held on another of the player's ships (a weapon keeps its target
            // while it stays valid). No sector with a Bomber in it or covering it (its launcher keeps the ship targeted),
            // none with a Destroyer (its death blast reaches the ship following the drone in), and none another pilot is
            // working or rushing, for Solitude.
            string stepReason = null;
            foreach (LogicSector rushSector in system.HexGrid.Sectors.Where(candidate => candidate != null)
                .OrderBy(candidate => candidate == step.Sector ? -1 : candidate.DistanceFrom(ship.m_sector ?? step.Sector)))
            {
                List<LogicCapitalShip> enemies = Hostiles(system, ship, rushSector);
                List<LogicCapitalShip> group = RushGroup(system, enemies);
                bool own = rushSector == step.Sector;
                if (group.Count == 0 || !own && (suspending || RushClosed(system, pilot, rushSector)))
                {
                    continue;
                }
                if (BomberOrDestroyer(system, rushSector))
                {
                    stepReason ??= own ? "a Bomber or Destroyer is in or covering the sector" : null;
                    continue;
                }
                LogicCapitalShip focus = RushFocus(system, ship, group);
                LogicStaticObject droneDock = SectorDocks(system, focus.GetPosition())
                    .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), focus.GetPosition()))
                    .FirstOrDefault();
                if (droneDock == null)
                {
                    continue;
                }
                double killDps = group.Where(h => LogicVector2.distance(h.GetPosition(), droneDock.GetDockPosition(0)) <= Reach(system, h)
                        && h.GetCombatComponent()?.TargetIds?.Any(id => id != ship.ObjectID && system.GetCapitalShipByObjectId(id) is LogicCapitalShip held && held.IsPlayerShip()) != true)
                    .Sum(h => WeaponDps(system, h));
                if (killDps * RushKillSeconds < droneHp)
                {
                    stepReason ??= own ? $"the group there deals {killDps:0} a second to the drone, too little to kill it in {RushKillSeconds} s" : null;
                    continue;
                }
                // The ship parks at any dock out of every enemy's reach, in any sector the rush may use, close enough to
                // the focus to follow the drone in.
                LogicStaticObject park = Docks(system)
                    .Where(dock => LogicVector2.distance(dock.GetDockPosition(0), focus.GetPosition()) <= Reach(system, focus) + DiveFollowReach
                        && LogicVector2.distance(dock.GetDockPosition(0), droneDock.GetDockPosition(0)) <= launchRange)
                    .Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at
                        && (at == rushSector || at == step.Sector || !RushClosed(system, pilot, at)) && !BomberOrDestroyer(system, at))
                    .Where(dock => allHostiles.All(h => LogicVector2.distance(dock.GetDockPosition(0), h.GetPosition()) > DirectReach(system, h) + DiveClearance))
                    .Where(dock => LogicCommandActivateModule.ValidateTarget(dock, teleport, ship, ref error))
                    .Where(dock => TeleportSpare(system, ship, rushSector, null, teleport, 0, false))
                    .Where(dock => !Fix("guardsCome") || system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector parkAt && (parkAt == rushSector || !Guarded(system, parkAt)))
                    .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), droneDock.GetDockPosition(0)))
                    .FirstOrDefault();
                if (park == null)
                {
                    stepReason ??= own ? "no dock near the group out of every enemy's reach" : null;
                    continue;
                }
                if (!TryTeleport(system, ship, park, tick, pilot.Tag))
                {
                    continue;
                }
                LogicSector parkSector = system.HexGrid.GetSectorAtPosition(park.GetDockPosition(0));
                pilot.DiveBlockedReason = null;
                Log(tick, "   ", pilot, $"drone rush: park at dock {park.ObjectID} in ({parkSector.q},{parkSector.r}) out of reach, for the {ShipName(focus)} in ({rushSector.q},{rushSector.r})"
                    + $" dealing {killDps:0} a second to the drone" + (own ? "" : $"; {stepReason ?? "nothing to rush"} in the step's sector") + $", hull {ship.CurrentHP}/{ship.MaxHP}");
                pilot.DiveSector = rushSector;
                pilot.DiveTick = tick;
                pilot.DiveFocusId = focus.ObjectID;
                pilot.DiveStage = 1;
                return true;
            }
            DiveBlocked(tick, pilot, $"{stepReason ?? "nothing to rush"} in the step's sector, and no other sector in Teleport's reach has a group to rush{(suspending ? " (the ship's Suspend is running)" : "")}");
            return false;
        }
        if (pilot.DiveStage == 1)
        {
            LogicCapitalShip target = system.GetCapitalShipByObjectId(pilot.DiveFocusId);
            if (target == null && RushFocus(system, ship, RushGroup(system, Hostiles(system, ship, pilot.DiveSector))) is LogicCapitalShip next)
            {
                Log(tick, "   ", pilot, $"drone rush: the {pilot.HostileNames.GetValueOrDefault(pilot.DiveFocusId, "focus")} is gone, rush the {ShipName(next)} instead");
                pilot.DiveFocusId = next.ObjectID;
                target = next;
            }
            if (tick - pilot.DiveTick > DiveSeconds * TicksPerSecond || target == null)
            {
                pilot.DiveRetryTick = tick + DiveRetrySeconds * TicksPerSecond;
                pilot.DiveStage = 0;
                return false;
            }
            LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
            bool moving = teleport.ActivationPrepTicksRemaining > 0 || travel.IsTravelling() || travel.IsPreparingToDepart();
            bool targeted = system.SortedShips.Values.Any(h => !h.IsPlayerShip() && h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true);
            if (moving || targeted)
            {
                return true;
            }
            LogicStaticObject atTarget = SectorDocks(system, target.GetPosition())
                .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), target.GetPosition()))
                .FirstOrDefault();
            if (atTarget == null || !repair.CanBeActivated(ref error, ref param) || !LogicCommandActivateModule.ValidateTarget(atTarget, repair, ship, ref error))
            {
                pilot.DiveStage = 0;
                return false;
            }
            repair.StartModuleActivation(atTarget);
            Console.WriteLine($"{Clock(tick)}   {pilot.Tag}activate RepairDrone, hull {ship.CurrentHP}/{ship.MaxHP}, drone rush at the {ShipName(target)}");
            Replay?.Module(ship.ObjectID, "RepairDrone");
            GoFree(system, pilot, atTarget);
            pilot.DiveTarget = atTarget;
            pilot.DiveTick = tick;
            pilot.DiveStage = 2;
            return true;
        }
        // Following in: the rush holds the ship until its own drone is gone (shot down or expired), keeping it within
        // the drone's heal range.
        LogicCapitalShip drone = system.SortedShips.Values.FirstOrDefault(h => h.IsPlayerShip() && h.m_launchingShipIDForQuantumModules == ship.ObjectID
            && h.GetCapitalShipData().OnDeathHealRange > 0);
        int life = repair.m_data.GetSpawnLifetimeByStarType(system.GetStarType(), repair.ZeroBasedUpgradeLevel);
        if (drone == null && tick - pilot.DiveTick > DroneSpawnTicks || tick - pilot.DiveTick > (life + 2) * TicksPerSecond)
        {
            pilot.DiveStage = 0;
            return false;
        }
        LogicWaypointTravelComponent following = ship.GetWaypointTravelComponent();
        bool settled = !following.IsTravelling() && !following.IsPreparingToDepart() && following.m_waypoints.Count == 0;
        if (drone != null && settled && LogicVector2.distance(drone.GetPosition(), ship.GetPosition()) > drone.GetCapitalShipData().OnDeathHealRange - HealRangeMargin
            && (pilot.LastChaseTick < 0 || tick - pilot.LastChaseTick > TicksPerSecond))
        {
            LogicStaticObject nearDrone = Docks(system).OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), drone.GetPosition())).FirstOrDefault();
            if (nearDrone != null && nearDrone.ObjectID != ship.DockedObjectID)
            {
                GoFree(system, pilot, nearDrone);
                pilot.LastChaseTick = tick;
            }
        }
        return true;
    }

    // A sector a drone rush may not use for the ship or its drone: another pilot is working it, flying through it, or
    // rushing there.
    private static bool RushClosed(LogicSolarSystem system, Pilot pilot, LogicSector sector) =>
        Occupied(system, ActivePlan, pilot, sector) || ActivePlan.Pilots.Any(other => other != pilot && other.DiveStage > 0 && other.DiveSector == sector);

    // A sector with a Bomber in it or covering it, or a Destroyer in it.
    private static bool BomberOrDestroyer(LogicSolarSystem system, LogicSector sector) =>
        CoveringBombers(system, sector).Count > 0
        || system.SortedShips.Values.Any(h => h.m_sector == sector && (h.AIHandler is { IsCerberusBomber: true } || h.AIHandler is LogicDestroyerAIHandler));

    // The player's Destroyer pass, for a planet a Destroyer is docked at: rather than docking at the planet, inside the
    // death blast and among the guards, the ship flies asteroid to asteroid along lines that pass the Destroyer inside
    // weapon range and outside the blast (SkimDock), and back. While the Destroyer is in that band mid-flight with
    // Teleport ready, Teleport starts: its charge-up stops the ship where it is (LogicModule.StartModuleActivation
    // resets the route) and it fires on, then lands on a dock in the band, else at the pass's end. Rockets fly to a
    // fixed point, so the flight is also the rocket dodge: no hold where rockets the free weapon slots cannot all take
    // will land, and passes and landings go to docks clear of every rocket in flight. Returns false when there is no
    // pass to fly, leaving the ship to the plain chase.
    private static bool DestroyerPass(LogicSolarSystem system, Pilot pilot, LogicCapitalShip destroyer, int weaponRange, int tick, bool idle)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        LogicVector2 spot = destroyer.GetPosition();
        int blast = BlastRadius(system, destroyer);
        LogicModule passTeleport = ship.GetTeleportModule();
        // While the Destroyer has HP to spare at the ship's damage and the hull is good, the pass may go inside the blast
        // for more time in range; the blast step-out times the ship out before the death.
        if (Fix("deeperPass") && passTeleport != null && ship.CurrentHP >= pilot.Strategy.Hurt * ship.MaxHP
            && (destroyer.CurrentHP + Shield(destroyer)) / Math.Max(1.0, PerTargetDps(system, ship))
                > passTeleport.m_data.GetSimpleActivationPrepInSeconds(system, passTeleport.ZeroBasedUpgradeLevel) + EscapeLeadSeconds + DeepMarginSeconds)
        {
            blast = 0;
        }
        int distance = LogicVector2.distance(ship.GetPosition(), spot);
        bool inBand = distance > blast + StandoffMargin && distance <= weaponRange;
        List<(LogicVector2 Target, int Damage, int Range)> landing = HostileRocketLandings(system, ship);
        Func<LogicVector2, bool> clear = place => landing.All(rocket => LogicVector2.distance(place, rocket.Target) > rocket.Range + RocketMargin);
        List<(LogicVector2 Target, int Damage, int Range)> incoming = IncomingRockets(system, ship);
        bool shelled = RocketsGetThrough(system, ship, incoming);
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        // The hold spends Teleport, the ship's escape, so it holds only while it would outlast the fire on it until
        // Teleport is back: its cooldown, which runs from the start of the charge-up (LogicModule.StartModuleActivation),
        // and HoldMarginSeconds.
        // With --fix retreatSafe the fire is the higher of the data's (ShootingDps, which leaves out a Hydra's barrage) and
        // what the ship is losing now (IntakeRate).
        double holdFire = Fix("retreatSafe") ? Math.Max(ShootingDps(system, ship), IntakeRate(ship)) : ShootingDps(system, ship);
        bool affordable = teleport != null && Shield(ship) + ship.CurrentHP > holdFire
            * (teleport.m_data.GetActivationDelay(teleport.ZeroBasedUpgradeLevel, system, teleport.GetQuantumData()) + HoldMarginSeconds);
        if (inBand && !shelled && affordable && travel.IsTravelling() && teleport != null && teleport.CanBeActivated(ref error, ref param))
        {
            LogicStaticObject end = travel.m_waypoints.Count > 0 ? system.GetStaticObjectByObjectId(travel.m_waypoints[^1].FinalWaypointObjectId) : null;
            // With --fix landNearHeld the landing is the band dock with the most EMP-held Cerberus within weapon range, so
            // the ship goes on firing at what the EMP holds.
            LogicStaticObject nearHeld = !Fix("landNearHeld") ? null : Docks(system)
                .Select(dock => (Dock: dock, At: dock.GetDockPosition(0)))
                .Where(pair => clear(pair.At) && LogicVector2.distance(pair.At, spot) is int fromSpot && fromSpot > blast + StandoffMargin && fromSpot <= weaponRange - StandoffMargin)
                .Select(pair => (pair.Dock, Held: Cerberus(system).Count(h => h.IsDisabled() && LogicVector2.distance(h.GetPosition(), pair.At) <= weaponRange)))
                .Where(pair => pair.Held > 0)
                .OrderByDescending(pair => pair.Held)
                .Select(pair => pair.Dock)
                .FirstOrDefault();
            LogicStaticObject land = nearHeld ?? (Fix("safeLanding")
                ? StandoffDock(system, spot, BlastRadius(system, destroyer), weaponRange, place => clear(place) && SafeLanding(system, ship, Docks(system).FirstOrDefault(d => d.GetDockPosition(0).x == place.x && d.GetDockPosition(0).y == place.y), destroyer))
                    ?? (SafeLanding(system, ship, end, destroyer) ? end : null)
                : StandoffDock(system, spot, blast, weaponRange, clear) ?? end);
            if (land != null && TryTeleport(system, ship, land, tick, pilot.Tag))
            {
                Log(tick, "   ", pilot, $"Destroyer pass: hold in range by Teleport, {distance} from the Destroyer, then land at dock {land.ObjectID}");
                pilot.LastChaseTick = tick;
                return true;
            }
        }
        if (!idle || ship.DockedObjectID != -1 && inBand && !shelled)
        {
            return true;
        }
        if (pilot.LastChaseTick >= 0 && tick - pilot.LastChaseTick <= TicksPerSecond)
        {
            return true;
        }
        LogicStaticObject pass = SkimDock(system, ship.GetPosition(), spot, blast, weaponRange, clear)
            ?? StandoffDock(system, spot, blast, weaponRange, clear)
            ?? SkimDock(system, ship.GetPosition(), spot, blast, weaponRange);
        if (pass == null || pass.ObjectID == ship.DockedObjectID)
        {
            return false;
        }
        Log(tick, "   ", pilot, $"Destroyer pass: to dock {pass.ObjectID}, past the Destroyer at the planet, {PlanetSecondsLeft(destroyer)} s left");
        GoFree(system, pilot, pass);
        pilot.LastChaseTick = tick;
        return true;
    }

    // The player's drone into the blast: a hurt ship near a Destroyer about to die sends its Repair Drone to a dock inside
    // the blast and within the drone's heal range of the ship, so the blast shoots the drone down (1,000 HP against
    // 5,000) where its combat heal reaches the ship. Not while a Hydra-family ship has the ship among its targets
    // (each drone adds to its damage).
    private const int DroneBlastSeconds = 8;

    private static void DroneIntoBlast(LogicSolarSystem system, Pilot pilot, LogicCapitalShip destroyer, double untilDeath, int blast, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        double hullBelow = pilot.Strategy.RepairDiveBelow ?? pilot.Strategy.Hurt;
        LogicModule repair = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(module => module != null && module.m_data.Name == "RepairDrone");
        string error = null, param = null;
        if (repair == null || untilDeath > DroneBlastSeconds || ship.CurrentHP >= hullBelow * ship.MaxHP || !repair.CanBeActivated(ref error, ref param)
            || system.SortedShips.Values.Any(h => ShipName(h).Contains("Hydra", StringComparison.Ordinal) && h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true))
        {
            return;
        }
        LogicCapitalShipData drone = LogicDataTables.Instance.m_lstShipData[repair.m_data.GetSpawnedShip(system.GetStarType())];
        int heal = drone.OnDeathHealRange - HealRangeMargin;
        LogicStaticObject dock = Docks(system)
            .Where(d => LogicVector2.distance(d.GetDockPosition(0), destroyer.GetPosition()) <= blast - HealRangeMargin
                && LogicVector2.distance(d.GetDockPosition(0), ship.GetPosition()) <= heal
                && LogicCommandActivateModule.ValidateTarget(d, repair, ship, ref error))
            .OrderBy(d => LogicVector2.distance(d.GetDockPosition(0), ship.GetPosition()))
            .FirstOrDefault();
        if (dock == null)
        {
            return;
        }
        repair.StartModuleActivation(dock);
        Console.WriteLine($"{Clock(tick)}   {pilot.Tag}activate RepairDrone, hull {ship.CurrentHP}/{ship.MaxHP}, into the dying Destroyer's blast ({untilDeath:0} s to go)");
        Replay?.Module(ship.ObjectID, "RepairDrone");
    }

    // A dock a ship can land on without landing in death: out of reach of every enemy but the one it is there for.
    private static bool SafeLanding(LogicSolarSystem system, LogicCapitalShip ship, LogicStaticObject dock, LogicCapitalShip except) =>
        dock != null && system.SortedShips.Values.Where(h => h != except && !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h) && !HarmlessStorm(ship, h))
            .All(h => LogicVector2.distance(h.GetPosition(), dock.GetDockPosition(0)) > DirectReach(system, h) + StepOutMargin);

    // Where every hostile rocket in flight will explode, with its damage and range.
    private static List<(LogicVector2 Target, int Damage, int Range)> HostileRocketLandings(LogicSolarSystem system, LogicCapitalShip ship) =>
        system.SortedProjectiles.Values.Where(rocket => rocket.OwnerPlayerId != ship.OwnerPlayerId && !rocket.IsDisabled())
            .Select(rocket =>
            {
                LogicProjectileData data = rocket.GetProjectileData();
                List<LogicWaypoint> route = rocket.GetWaypointTravelComponent().m_waypoints;
                LogicVector2 target = route.Count > 0 ? route[route.Count - 1].FinalPosition : rocket.GetPosition();
                return (target, data.GetDamage(rocket.m_projectileLevel, system.CustomStarType), data.DamageRange[rocket.m_projectileLevel]);
            })
            .ToList();

    // The player's Decoy pull, for a planet a Destroyer is docked at with a crowd of guards around it: teleport to a dock
    // in a neighbouring sector, clear of the fight; send the Decoy to the dock in the Destroyer's sector farthest from
    // the planet, since guards head for a taunting ship's dock (LogicAIHandlerGuardSector.GetTauntDestination) and their
    // weapons take a taunt first; then, once they have had PullWaitSeconds to follow it, leave the ship to the Destroyer
    // priority, which flies it back to the planet. The Destroyer itself stays docked (LogicDestroyerAIHandler). It
    // starts below RepairDiveBelow (else Hurt) with Teleport and Decoy ready and more than PullCrowd guards besides the
    // Destroyer, and returns true while it drives the ship.
    private const int PullCrowd = 3;
    private const int PullWaitSeconds = 10;

    private static bool DecoyPull(LogicSolarSystem system, Plan plan, Pilot pilot, Step step, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicModule decoy = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(module => module != null && module.m_data.Name == "DecoyDrone");
        LogicModule teleport = ship.GetTeleportModule();
        LogicCapitalShip destroyer = system.SortedShips.Values.FirstOrDefault(h => h.AIHandler is LogicDestroyerAIHandler && h.m_sector == step.Sector
            && h.DockedObjectID != -1 && system.GetStaticObjectByObjectId(h.DockedObjectID) is LogicPlanet);
        string error = null, param = null;
        if (pilot.PullStage == 0)
        {
            double hullBelow = pilot.Strategy.RepairDiveBelow ?? pilot.Strategy.Hurt;
            List<LogicCapitalShip> guards = Hostiles(system, ship, step.Sector).Where(h => h != destroyer).ToList();
            if (destroyer == null || decoy == null || teleport == null || guards.Count <= PullCrowd || ship.CurrentHP >= hullBelow * ship.MaxHP
                || !decoy.CanBeActivated(ref error, ref param) || !teleport.CanBeActivated(ref error, ref param))
            {
                return false;
            }
            List<LogicCapitalShip> enemies = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h)).ToList();
            LogicStaticObject refuge = Docks(system)
                .Select(dock => (Dock: dock, Sector: system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))))
                .Where(entry => entry.Sector != null && LogicSector.HexDistance(entry.Sector, step.Sector) == 1 && !Occupied(system, plan, pilot, entry.Sector)
                    && enemies.All(h => LogicVector2.distance(entry.Dock.GetDockPosition(0), h.GetPosition()) > DirectReach(system, h) + DiveClearance))
                .OrderBy(entry => CoveringBombers(system, entry.Sector).Count)
                .ThenBy(entry => LogicVector2.distance(entry.Dock.GetDockPosition(0), destroyer.GetPosition()))
                .Select(entry => entry.Dock)
                .FirstOrDefault();
            if (refuge == null || !TryTeleport(system, ship, refuge, tick, pilot.Tag))
            {
                return false;
            }
            Log(tick, "   ", pilot, $"decoy pull: teleport to the next sector, {guards.Count} guards round the Destroyer, hull {ship.CurrentHP}/{ship.MaxHP}");
            pilot.PullStage = 1;
            pilot.PullTick = tick;
            return true;
        }
        if (destroyer == null || tick - pilot.PullTick > (PullWaitSeconds + DiveSeconds) * TicksPerSecond)
        {
            pilot.PullStage = 0;
            return false;
        }
        if (pilot.PullStage == 1)
        {
            LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
            if (teleport.ActivationPrepTicksRemaining > 0 || travel.IsTravelling() || travel.IsPreparingToDepart())
            {
                return true;
            }
            int range = decoy.m_data.GetEffectRadius(decoy.ZeroBasedUpgradeLevel, system, decoy.LightUpgradeLevel);
            LogicVector2 planetSpot = destroyer.GetPosition();
            LogicStaticObject far = SectorDocks(system, planetSpot)
                .Where(dock => LogicVector2.distance(dock.GetDockPosition(0), ship.GetPosition()) <= range)
                .OrderByDescending(dock => LogicVector2.distance(dock.GetDockPosition(0), planetSpot))
                .FirstOrDefault();
            if (far == null || !decoy.CanBeActivated(ref error, ref param) || !LogicCommandActivateModule.ValidateTarget(far, decoy, ship, ref error))
            {
                pilot.PullStage = 0;
                return false;
            }
            decoy.StartModuleActivation(far);
            Console.WriteLine($"{Clock(tick)}   {pilot.Tag}activate DecoyDrone, hull {ship.CurrentHP}/{ship.MaxHP}, decoy pull to the far side of the Destroyer's sector");
            Replay?.Module(ship.ObjectID, "DecoyDrone");
            pilot.PullStage = 2;
            pilot.PullTick = tick;
            return true;
        }
        if (tick - pilot.PullTick < PullWaitSeconds * TicksPerSecond)
        {
            return true;
        }
        pilot.PullStage = 0;
        return false;
    }

    // How long before a Destroyer's death "avoid" steps out of its blast.
    private const double AvoidLeadSeconds = 8;

    // A regenerating shield below RecoverShieldShare, or a hurt hull with a Repair Drone the strategy launches while
    // recovering (by a drone rush or at the quiet dock), ready or recharging: a hurt ship waits for it, up to the
    // recovery's RecoverSeconds, rather than taking the next fight without it.
    // Whether the nearest work free for the pilot (a target sector left, or a safe-zone sector still holding Cerberus, in
    // no other pilot's way) is a fight set to cost under LightFightShare of its hull, every hostile there engaging and
    // harmless Storms left out (ProjectedHullLoss). False when there is no such work.
    private static bool LightWorkAhead(LogicSolarSystem system, Plan plan, Pilot pilot)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicSector here = ship.m_sector ?? pilot.Current;
        LogicSector next = plan.Remaining.Concat(plan.SafeZone.Where(sector => Hostiles(system, ship, sector).Count > 0))
            .Where(sector => !Occupied(system, plan, pilot, sector))
            .OrderBy(sector => here == null ? 0 : LogicSector.HexDistance(here, sector))
            .FirstOrDefault();
        if (next == null || system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler && h.m_sector == next))
        {
            return false;
        }
        List<LogicCapitalShip> foes = Hostiles(system, ship, next).Where(h => !HarmlessStorm(ship, h)).ToList();
        return ProjectedHullLoss(system, ship, foes, from: next.GetCenterPosition(system.HexGrid), allEngage: true) < LightFightShare * ship.CurrentHP;
    }

    // Seconds for a regenerating shield to refill from where it is: its regeneration delay, then its strength over
    // TimeToFullyRegen a second (LogicModule's shield tick). 0 for a full shield or none that regenerates.
    private static double RefillSeconds(LogicSolarSystem system, LogicCapitalShip ship)
    {
        LogicModule shield = ship.GetInstalledShieldModule();
        if (shield == null || shield.m_data.IsAlphaShield || shield.m_data.TimeToFullyRegen <= 0)
        {
            return 0;
        }
        int strength = shield.m_data.GetShieldStrength(shield.ZeroBasedUpgradeLevel, system.GetStarType());
        double missing = Math.Max(0, strength - shield.ShieldLifeRemaining);
        return missing <= 0 ? 0 : shield.m_data.GetShieldRegenDelay(system.GetStarType()) + missing * shield.m_data.TimeToFullyRegen / Math.Max(1.0, strength);
    }

    private static bool NeedsRecovery(LogicSolarSystem system, LogicCapitalShip ship, Strategy strategy)
    {
        LogicModule shield = ship.GetInstalledShieldModule();
        bool lowShield = shield != null && !shield.m_data.IsAlphaShield && shield.m_data.GetShieldRegenDelay(0) > 0
            && shield.ShieldLifeRemaining < strategy.RecoverShield * shield.m_data.GetShieldStrength(shield.ZeroBasedUpgradeLevel, system.GetStarType());
        LogicModule repair = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(module => module != null && module.m_data.Name == "RepairDrone");
        string error = null, param = null;
        bool repairReady = repair != null && repair.CanBeActivated(ref error, ref param);
        bool repairComing = repair != null && repair.ActivateCooldownTimer > 0 && (strategy.RepairDive || strategy.RecoverRepairDrone);
        return lowShield || (ship.CurrentHP < strategy.Hurt * ship.MaxHP && (repairReady || repairComing));
    }

    // The dock in this sector or the next that is furthest from any enemy, preferring the nearest one with no enemy
    // within QuietDistance; null when the ship is already docked somewhere that quiet.
    // A shield cannot refill under Bomber fire: each rocket restarts the regeneration delay. A sector is shelled when a
    // living Bomber's target sector is it or one of its six neighbours (LogicBomberAIHandler.GetTargetForPlayer). A
    // dock lies away when the flight to it does not head towards the hostiles within 3,000 (their mean position), so
    // the flight breaks contact instead of crossing the fight. Preference: the nearest quiet dock that is unshelled and
    // away within one hex, then within two, then the nearest quiet dock away within one hex, then any quiet dock within
    // one hex, then the one with most clearance.
    private static LogicStaticObject QuietDock(LogicSolarSystem system, LogicCapitalShip ship, int quietDistance, Func<LogicSector, bool> allowed)
    {
        List<LogicCapitalShip> enemies = system.SortedShips.Values.Where(other => !other.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, other)
            && !HarmlessStorm(ship, other)).ToList();
        int Clearance(LogicVector2 spot) => enemies.Count == 0 ? int.MaxValue : enemies.Min(enemy => LogicVector2.distance(enemy.GetPosition(), spot));
        bool Shelled(LogicSector sector) => sector != null && CoveringBombers(system, sector).Count > 0;
        LogicVector2 position = ship.GetPosition();
        List<LogicCapitalShip> close = enemies.Where(enemy => LogicVector2.distance(enemy.GetPosition(), position) <= 3000).ToList();
        double threatX = close.Count == 0 ? 0 : close.Average(enemy => (double)enemy.GetPosition().x - position.x);
        double threatY = close.Count == 0 ? 0 : close.Average(enemy => (double)enemy.GetPosition().y - position.y);
        bool Away(LogicStaticObject dock) =>
            close.Count == 0 || ((double)dock.GetDockPosition(0).x - position.x) * threatX + ((double)dock.GetDockPosition(0).y - position.y) * threatY <= 0;
        LogicSector here = ship.m_sector;
        if (ship.DockedObjectID != -1 && Clearance(ship.GetPosition()) >= quietDistance && !Shelled(here))
        {
            return null;
        }
        List<(LogicStaticObject Dock, LogicSector Sector, int Hexes, int Clear)> nearby = Docks(system)
            .Select(dock => (Dock: dock, Sector: system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))))
            .Select(pair => (pair.Dock, pair.Sector, Hexes: here == null || pair.Sector == null ? 0 : LogicSector.HexDistance(here, pair.Sector)))
            .Where(entry => entry.Hexes <= 2 && allowed(entry.Sector) && !(Fix("retreatSafe") && SpawnDue(system, entry.Sector)))
            // With --fix retreatSafe a refuge is in no sector with ships due to spawn (SpawnDue), is clear of every Destroyer's blast, and the flight to it heads away from
            // every Destroyer within 3,000: the ship's weapons fire on whatever comes into range on the way, so passing
            // a Destroyer that is nearly dead kills it at the ship's side.
            .Where(entry => !Fix("retreatSafe") || system.SortedShips.Values.Where(h => h.AIHandler is LogicDestroyerAIHandler).All(d => ClearOfBlast(system, d, entry.Dock.GetDockPosition(0), StepOutMargin)
                && (LogicVector2.distance(d.GetPosition(), position) > 3000
                    || ((double)entry.Dock.GetDockPosition(0).x - position.x) * ((double)d.GetPosition().x - position.x) + ((double)entry.Dock.GetDockPosition(0).y - position.y) * ((double)d.GetPosition().y - position.y) <= 0)
                && FlightClearOfBlast(system, d, position, entry.Dock.GetDockPosition(0), StepOutMargin)))
            .Select(entry => (entry.Dock, entry.Sector, entry.Hexes, Clearance(entry.Dock.GetDockPosition(0)))).ToList();
        LogicStaticObject Nearest(IEnumerable<(LogicStaticObject Dock, LogicSector Sector, int Hexes, int Clear)> docks) =>
            docks.Where(entry => entry.Clear >= quietDistance).OrderBy(entry => LogicVector2.distance(entry.Dock.GetDockPosition(0), ship.GetPosition())).Select(entry => entry.Dock).FirstOrDefault();
        List<(LogicStaticObject Dock, LogicSector Sector, int Hexes, int Clear)> unshelled = nearby.Where(entry => !Shelled(entry.Sector) && Away(entry.Dock)).ToList();
        List<(LogicStaticObject Dock, LogicSector Sector, int Hexes, int Clear)> adjacent = nearby.Where(entry => entry.Hexes <= 1).ToList();
        // With --fix quietSector a sector still holding Cerberus that do not roam is passed over first: a guard goes to the
        // dock a player ship in its own sector is docked at or flying to (LogicAIHandlerGuardSector.GetBestGuardDestination),
        // so a dock out of its reach there is quiet only until it arrives.
        // A ship with Teleport ready is not held to two hexes for it: Teleport reaches farther (15,500 at level 14).
        bool Stayers(LogicSector sector) => sector != null && enemies.Any(enemy => enemy.m_sector == sector && !Roams(enemy));
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        bool teleportReady = teleport != null && teleport.CanBeActivated(ref error, ref param);
        // With --fix guardsCome a dock in a sector without guards (Guarded) comes first, shelled or not: rockets can be shot
        // down, guards cannot be kept off. Where Teleport is ready the search is not held to two hexes.
        LogicStaticObject guardFree = null;
        if (Fix("guardsCome"))
        {
            List<(LogicStaticObject Dock, LogicSector Sector, int Hexes, int Clear)> free = nearby.Where(entry => !Guarded(system, entry.Sector)).ToList();
            List<(LogicStaticObject Dock, LogicSector Sector, int Hexes, int Clear)> far = !teleportReady ? new List<(LogicStaticObject, LogicSector, int, int)>() : Docks(system)
                .Select(dock => (Dock: dock, Sector: system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))))
                .Where(pair => pair.Sector != null && allowed(pair.Sector) && !Guarded(system, pair.Sector) && LogicCommandActivateModule.ValidateTarget(pair.Dock, teleport, ship, ref error))
                .Select(pair => (pair.Dock, pair.Sector, Hexes: here == null ? 0 : LogicSector.HexDistance(here, pair.Sector), Clearance(pair.Dock.GetDockPosition(0)))).ToList();
            guardFree = Nearest(free.Where(entry => !Shelled(entry.Sector) && Away(entry.Dock))) ?? Nearest(far.Where(entry => !Shelled(entry.Sector)))
                ?? Nearest(free.Where(entry => Away(entry.Dock))) ?? Nearest(far);
        }
        LogicStaticObject unguarded = !Fix("quietSector") ? null
            : Nearest(unshelled.Where(entry => entry.Hexes <= 1 && !Stayers(entry.Sector))) ?? Nearest(unshelled.Where(entry => !Stayers(entry.Sector)))
                ?? (!teleportReady ? null : Docks(system)
                    .Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at && allowed(at) && !Stayers(at) && !Shelled(at)
                        && Clearance(dock.GetDockPosition(0)) >= quietDistance && LogicCommandActivateModule.ValidateTarget(dock, teleport, ship, ref error))
                    .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), position))
                    .FirstOrDefault());
        return guardFree ?? unguarded
            ?? Nearest(unshelled.Where(entry => entry.Hexes <= 1))
            ?? Nearest(unshelled)
            ?? Nearest(adjacent.Where(entry => Away(entry.Dock)))
            ?? Nearest(adjacent)
            ?? adjacent.OrderByDescending(entry => entry.Clear).Select(entry => entry.Dock).FirstOrDefault();
    }

    // A dock in the sector between 1,200 and 2,200 from its centre, nearest the ship.
    private static LogicStaticObject EdgeDock(LogicSolarSystem system, LogicCapitalShip ship, LogicSector sector)
    {
        LogicVector2 centre = sector.GetCenterPosition(system.HexGrid);
        return SectorDocks(system, centre)
            .Where(dock => dock is not LogicPlanet)
            .Select(dock => (dock, fromCentre: LogicVector2.distance(dock.GetDockPosition(0), centre)))
            .Where(pair => pair.fromCentre >= 1200 && pair.fromCentre <= 2200)
            .OrderBy(pair => LogicVector2.distance(pair.dock.GetDockPosition(0), ship.GetPosition()))
            .Select(pair => pair.dock)
            .FirstOrDefault();
    }

    // Whether the ship's own fire, once a weapon turns on it, would kill the Destroyer before the ship could teleport clear
    // of its blast: its HP and shield at the ship's damage per target, against Teleport's cooldown left and its charge-up.
    private static bool Primed(LogicSolarSystem system, LogicCapitalShip ship, LogicCapitalShip destroyer)
    {
        LogicModule teleport = ship.GetTeleportModule();
        double escape = teleport == null ? double.MaxValue
            : teleport.ActivateCooldownTimer / (double)TicksPerSecond + teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
        return (destroyer.CurrentHP + Shield(destroyer)) / Math.Max(1.0, PerTargetDps(system, ship)) < escape;
    }

    // Where to finish a docked Destroyer from outside its blast: a dock inside weapon range of it beyond the blast
    // (StandoffDock), else one whose flight passes it in that band (SkimDock); never the dock the ship is on.
    private static LogicStaticObject FinishDock(LogicSolarSystem system, LogicCapitalShip ship, LogicCapitalShip destroyer)
    {
        int range = LogicCombatComponent.GetWeaponRange(ship.GetWeaponModule(-1), system);
        int blast = BlastRadius(system, destroyer);
        LogicVector2 spot = destroyer.GetPosition();
        Func<LogicVector2, bool> notHere = place => ship.DockedObjectID == -1 || system.GetStaticObjectByObjectId(ship.DockedObjectID)?.GetDockPosition(0) is not LogicVector2 at || at.x != place.x || at.y != place.y;
        return StandoffDock(system, spot, blast, range, notHere) ?? SkimDock(system, ship.GetPosition(), spot, blast, range, notHere);
    }

    // The first primed Destroyer (Primed) whose blast, with StandoffMargin, a route through these stops ends in or flies
    // through, or null. A route that starts inside a blast is let through when it leads out: stepping out is the escape.
    private static LogicCapitalShip PrimedOnWay(LogicSolarSystem system, LogicCapitalShip ship, List<LogicStaticObject> stops)
    {
        foreach (LogicCapitalShip destroyer in system.SortedShips.Values.Where(h => h.AIHandler is LogicDestroyerAIHandler && Primed(system, ship, h)))
        {
            LogicVector2 here = ship.GetPosition();
            if (!ClearOfBlast(system, destroyer, here, StandoffMargin)
                && LogicVector2.distance(stops[^1].GetDockPosition(0), destroyer.GetPosition()) > LogicVector2.distance(here, destroyer.GetPosition()))
            {
                continue;
            }
            foreach (LogicStaticObject stop in stops)
            {
                LogicVector2 there = stop.GetDockPosition(0);
                if (!ClearOfBlast(system, destroyer, there, StandoffMargin) || !FlightClearOfBlast(system, destroyer, here, there, StandoffMargin))
                {
                    return destroyer;
                }
                here = there;
            }
        }
        return null;
    }

    // A Destroyer within 6,000 of the ship, or heading for its sector: Teleport is then kept for escaping its blast.
    private static bool DestroyerNear(LogicSolarSystem system, LogicCapitalShip ship) =>
        system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler
            && (LogicVector2.distance(h.GetPosition(), ship.GetPosition()) <= 6000 || system.HexGrid.GetSectorAtPosition(DestroyerSpot(h)) == ship.m_sector));

    // "avoid", whatever step the ship is on: watch the nearest Destroyer within twice its blast radius. When it will
    // die between Teleport's wind-up and EscapeLeadSeconds later, Teleport to a dock in the sector clear of the blast;
    // when it is inside the blast with AvoidLeadSeconds or less to live and no Teleport fits, fly to a dock just
    // outside it.
    private static bool AvoidDestroyers(LogicSolarSystem system, Pilot pilot, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicCapitalShip destroyer = system.SortedShips.Values
            .Where(h => h.AIHandler is LogicDestroyerAIHandler && LogicVector2.distance(h.GetPosition(), ship.GetPosition()) <= 2 * BlastRadius(system, h))
            .OrderBy(h => LogicVector2.distance(h.GetPosition(), ship.GetPosition()))
            .FirstOrDefault();
        if (destroyer == null)
        {
            pilot.ThreatId = -1;
            pilot.ThreatHp.Clear();
            return false;
        }
        if (destroyer.ObjectID != pilot.ThreatId)
        {
            pilot.ThreatId = destroyer.ObjectID;
            pilot.ThreatHp.Clear();
        }
        pilot.ThreatHp.Enqueue((tick, destroyer.CurrentHP));
        while (pilot.ThreatHp.Count > 0 && tick - pilot.ThreatHp.Peek().Tick > 2 * TicksPerSecond)
        {
            pilot.ThreatHp.Dequeue();
        }
        if (pilot.ThreatHp.Count < 2)
        {
            return false;
        }
        (int fromTick, int fromHp) = pilot.ThreatHp.Peek();
        double rate = (fromHp - destroyer.CurrentHP) / ((tick - fromTick) / (double)TicksPerSecond);
        double untilDeath = rate > 0 ? destroyer.CurrentHP / rate : double.MaxValue;
        int blast = BlastRadius(system, destroyer);
        int distance = LogicVector2.distance(ship.GetPosition(), destroyer.GetPosition());
        // In weapon range the ship's weapons may turn on it at any moment (a weapon takes the nearest target when it
        // needs one), killing it at the ship's own damage per target: its HP falling slowly so far is no promise.
        // With --fix blastOnFire a Destroyer still flying is timed this way only once the ship's fire is on it (a weapon
        // targets it, or its HP is falling): until then a fresh one is not dying, and a Teleport out leaves it at full HP.
        bool targeted = ship.GetCombatComponent()?.TargetIds?.Contains(destroyer.ObjectID) == true;
        bool unfired = Fix("blastOnFire") && destroyer.DockedObjectID == -1 && rate <= 0 && !targeted;
        if (distance <= Reach(system, ship) && !unfired && (!Fix("targetedDeath") || targeted))
        {
            untilDeath = Math.Min(untilDeath, (destroyer.CurrentHP + Shield(destroyer)) / Math.Max(1.0, PerTargetDps(system, ship)));
        }
        LogicModule teleport = ship.GetTeleportModule();
        int prep = teleport == null ? int.MaxValue : teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        if (Fix("droneBlast"))
        {
            DroneIntoBlast(system, pilot, destroyer, untilDeath, blast, tick);
        }
        // Teleport charges where the ship stands, inside the blast, so the ship flies out to a dock just outside it
        // when one is within StepOutThreshold, and teleports clear only when none is.
        LogicStaticObject outside = AvoidDock(system, ship, destroyer, blast);
        // With --fix movingBlast a Destroyer still flying is never flown out from: a dock outside its blast now is inside
        // it a second later, as the Destroyer keeps coming. The ship teleports clear instead, leaving it almost dead.
        bool moving = Fix("movingBlast") && destroyer.DockedObjectID == -1;
        bool flyOut = !moving && outside != null && LogicVector2.distance(outside.GetDockPosition(0), ship.GetPosition()) <= StepOutThreshold;
        // The Teleport out is timed on the damage the Destroyer is taking now, so it leaves it almost dead; the cautious
        // estimate (the ship's own damage once its weapons are on it) only times the cheaper flight out of the blast.
        double teleportUntilDeath = rate > 0 ? destroyer.CurrentHP / rate : double.MaxValue;
        // A ship that will be outside the blast when the Destroyer dies stays and finishes it: its distance then, less
        // what a Destroyer still flying covers before it dies.
        int closing = destroyer.DockedObjectID == -1 ? destroyer.GetCapitalShipData().GetSpeed(system.GetStarType()) : 0;
        // With --fix blastMargin as well, a Destroyer still flying is timed on the cautious estimate (untilDeath: the
        // ship's own fire on it once in weapon range) and the Teleport starts MovingBlastMarginSeconds sooner. A fresh
        // 10,000 HP Destroyer dies within that window under Mass Battery alone, so the ship teleports as it comes into
        // weapon range.
        // With --fix takePulse a ship strong enough to take the blast of a Destroyer still flying stays and finishes it,
        // as the player does it: what it has left after the fire on it until the Destroyer dies and the blast itself is
        // TakePulseReserve or more.
        if (Fix("takePulse") && moving && ship.CurrentHP + Shield(ship) - ShootingDps(system, ship) * Math.Min(untilDeath, 60) - BlastDamage(system, destroyer) >= TakePulseReserve)
        {
            return false;
        }
        bool cautious = moving && Fix("blastMargin");
        double escapeUntilDeath = cautious ? untilDeath : teleportUntilDeath;
        double spare = cautious ? MovingBlastMarginSeconds : 0;
        bool blastReaches = distance - closing * Math.Min(escapeUntilDeath, 60) <= blast + StandoffMargin;
        if (!flyOut && blastReaches && teleport != null && escapeUntilDeath >= prep && escapeUntilDeath <= prep + spare + EscapeLeadSeconds && ship.m_sector != null)
        {
            // With --fix retreatSafe a ship below Hurt lands in a haven (Haven) rather than among the fight's other enemies:
            // Teleport is back only its cooldown less its charge-up after it lands (15 s at level 14), so the landing has
            // to be one it can live at without an escape.
            LogicStaticObject haven = Fix("retreatSafe") && ship.CurrentHP < pilot.Strategy.Hurt * ship.MaxHP ? Haven(system, ActivePlan, pilot) : null;
            LogicStaticObject refuge = haven ?? EscapeDock(system, ship, ship.m_sector, destroyer, blast);
            if (refuge != null && TryTeleport(system, ship, refuge, tick, pilot.Tag))
            {
                Log(tick, "   ", pilot, $"Teleport clear of the Destroyer's blast: Destroyer at {destroyer.CurrentHP} HP, losing {rate:0} a second, {distance} away");
                Replay?.Note(pilot.ShipId, "Teleport clear of the dying Destroyer's blast");
                // A hurt ship sent to a haven recovers there, as after a retreat: its planet goes back to the plan.
                if (haven != null && pilot.Step != null && pilot.Step.Kind is "guards" or "hunt" && ActivePlan is Plan plan)
                {
                    Step left = pilot.Step;
                    FinishStep(system, plan, pilot, tick, "left for a haven to recover");
                    if (left.Kind == "guards" && plan.TargetSectors.Contains(left.Sector) && !plan.SafeZone.Contains(left.Sector) && !plan.Remaining.Contains(left.Sector))
                    {
                        plan.Remaining.Add(left.Sector);
                    }
                    StartStep(system, pilot, new Step { Kind = "recover", Sector = system.HexGrid.GetSectorAtPosition(haven.GetDockPosition(0)), Label = "recover after a retreat" }, tick);
                }
                return true;
            }
        }
        bool settled = !travel.IsTravelling() && !travel.IsPreparingToDepart() && travel.m_waypoints.Count == 0;
        string blastError = null, blastParam = null;
        if (untilDeath <= AvoidLeadSeconds && distance <= blast + StandoffMargin && settled && teleport?.ActivationPrepTicksRemaining <= 0
            && !(moving && teleport != null && teleport.CanBeActivated(ref blastError, ref blastParam)))
        {
            LogicStaticObject away = outside;
            if (away != null && away.ObjectID != ship.DockedObjectID)
            {
                travel.AddWaypoint(away, 0);
                Log(tick, "   ", pilot, $"step out of the Destroyer's blast to dock {away.ObjectID}, {LogicVector2.distance(away.GetDockPosition(0), destroyer.GetPosition())} from it");
                Replay?.Note(pilot.ShipId, "Step out of the dying Destroyer's blast");
                return true;
            }
        }
        return false;
    }

    // A dock in the ship's sector just outside the Destroyer's blast, nearest the ship: one still within weapon range of
    // it where there is one, so the ship keeps firing while it waits for the blast, else any up to DestroyerCloseDistance
    // beyond the blast.
    private static LogicStaticObject AvoidDock(LogicSolarSystem system, LogicCapitalShip ship, LogicCapitalShip destroyer, int blast)
    {
        int range = LogicCombatComponent.GetWeaponRange(ship.GetWeaponModule(-1), system);
        List<(LogicStaticObject Dock, int Distance)> outside = SectorDocks(system, ship.GetPosition())
            .Select(dock => (Dock: dock, Distance: LogicVector2.distance(dock.GetDockPosition(0), destroyer.GetPosition())))
            .Where(pair => pair.Distance > blast + StandoffMargin && pair.Distance <= blast + DestroyerCloseDistance)
            .OrderBy(pair => LogicVector2.distance(pair.Dock.GetDockPosition(0), ship.GetPosition()))
            .ToList();
        return outside.Where(pair => pair.Distance <= range).Select(pair => pair.Dock).FirstOrDefault()
            ?? outside.Where(pair => pair.Distance > blast + 2 * StandoffMargin).Select(pair => pair.Dock).FirstOrDefault();
    }

    // Seconds before a dying Destroyer's death, beyond Teleport's wind-up, at which an escape Teleport starts.
    private const double EscapeLeadSeconds = 1.5;
    private const double MovingBlastMarginSeconds = 1.5;
    private const int TakePulseReserve = 2000;
    private const double WinningShare = 0.5;
    private const int TeleportJumpDistance = 1000;
    private const double EmpHoldsShare = 0.6;
    private const int DefenceSpareSeconds = 10;
    private const int BaitWaitSeconds = 25;
    private const int VolleySettleSeconds = 3;
    private const double LightFightShare = 0.25;
    private const int EmpHoldsShips = 3;

    // A haven for a ship that has to get away (--fix retreatSafe): a dock within Teleport's reach, while Teleport is ready
    // or charging, in a sector holding no Cerberus but Storms (their darts, 250 HP each, are shot down before they land),
    // no other pilot and no ships due to spawn (SpawnDue), out of every hostile's direct reach (DirectReach) and clear of every Destroyer's blast on its
    // way (ClearOfBlast). Sectors with Storms come first, as the player does it: only Storms, then Storms and Bombers; then
    // an empty one, then one holding only Bombers; within each, one no Bomber fires on first, then the nearest. Null when
    // there is none.
    private static LogicStaticObject Haven(LogicSolarSystem system, Plan plan, Pilot pilot)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        if (teleport == null || plan == null || !(teleport.CanBeActivated(ref error, ref param) || teleport.ActivationPrepTicksRemaining > 0))
        {
            return null;
        }
        List<LogicCapitalShip> hostiles = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h)).ToList();
        List<LogicCapitalShip> destroyers = hostiles.Where(h => h.AIHandler is LogicDestroyerAIHandler).ToList();
        // A sector also holding Bombers will do: with nothing else there, the free weapon slots take a Bomber's rockets
        // (RocketsGetThrough).
        bool Bomber(LogicCapitalShip h) => h.AIHandler is { IsCerberusBomber: true };
        return Docks(system)
            .Select(dock => (Dock: dock, Sector: system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))))
            .Where(entry => entry.Sector != null && entry.Dock.ObjectID != ship.DockedObjectID && !Occupied(system, plan, pilot, entry.Sector)
                && !SpawnDue(system, entry.Sector)
                && !hostiles.Any(h => h.m_sector == entry.Sector && h.AIHandler is not LogicStormAIHandler && !Bomber(h))
                && hostiles.All(h => h.AIHandler is LogicStormAIHandler || Bomber(h) || LogicVector2.distance(h.GetPosition(), entry.Dock.GetDockPosition(0)) > DirectReach(system, h) + StepOutMargin)
                && destroyers.All(d => ClearOfBlast(system, d, entry.Dock.GetDockPosition(0), StepOutMargin))
                && LogicCommandActivateModule.ValidateTarget(entry.Dock, teleport, ship, ref error))
            .OrderBy(entry => hostiles.Any(h => h.m_sector == entry.Sector && h.AIHandler is LogicStormAIHandler) ? 0 : 1)
            .ThenBy(entry => hostiles.Any(h => h.m_sector == entry.Sector && Bomber(h)) ? 1 : 0)
            .ThenBy(entry => CoveringBombers(system, entry.Sector).Count > 0 ? 1 : 0)
            .ThenBy(entry => LogicVector2.distance(entry.Dock.GetDockPosition(0), ship.GetPosition()))
            .Select(entry => entry.Dock)
            .FirstOrDefault();
    }

    // A dock in the sector clear of the Destroyer's blast, nearest the other enemies left so the fight goes on.
    private static LogicStaticObject EscapeDock(LogicSolarSystem system, LogicCapitalShip ship, LogicSector sector, LogicCapitalShip destroyer, int blast)
    {
        List<LogicCapitalShip> others = Hostiles(system, ship, sector).Where(h => h != destroyer).ToList();
        return SectorDocks(system, sector.GetCenterPosition(system.HexGrid))
            .Where(dock => dock.ObjectID != ship.DockedObjectID && ClearOfBlast(system, destroyer, dock.GetDockPosition(0), 2 * StandoffMargin))
            .OrderBy(dock => others.Count == 0 ? LogicVector2.distance(dock.GetDockPosition(0), ship.GetPosition()) : others.Min(h => LogicVector2.distance(dock.GetDockPosition(0), h.GetPosition())))
            .FirstOrDefault();
    }

    // Where the run goes after this sector: the next queued step's sector, else the nearest target left, else the entry.
    private static LogicStaticObject NextPlace(LogicSolarSystem system, Queue<Step> steps, List<LogicSector> remaining, LogicStaticObject entry, LogicSector here)
    {
        LogicSector next = steps.Count > 0 ? steps.Peek().Sector : remaining.OrderBy(sector => LogicSector.HexDistance(here, sector)).FirstOrDefault();
        if (next == null)
        {
            return entry;
        }
        return next.SortedPlanetsAndMoons.Values.FirstOrDefault() ?? CentreDock(system, next);
    }

    // Teleport between steps: a ship flying to its step's destination (a guards or cover dock, or
    // where a hunt's chase sent it) teleports to the dock that leaves the shortest flight on, in the destination's sector
    // or a neighbour, when that saves TravelTeleportGainSeconds or more. The landing is in a sector no other pilot is in
    // or working, with a straight flight on through free sectors, out of every hostile's reach but a hunt's quarry
    // (SafeLanding), within Teleport's reach (its EffectRadius: 15,500 at level 14), and must leave Teleport spare
    // (TeleportSpare).
    private const int TravelTeleportGainSeconds = 10;
    private const int RejoinMinSeconds = 90;

    private static bool TravelTeleport(LogicSolarSystem system, Plan plan, Pilot pilot, Step step, LogicStaticObject destination, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        if (destination == null || step.Kind is not ("guards" or "hunt" or "cover") || pilot.Strategy.Teleport != "chase"
            || pilot.DiveStage > 0 || pilot.PullStage > 0 || pilot.PendingRefuge != null || ship.DockedObjectID == destination.ObjectID)
        {
            return false;
        }
        LogicCapitalShip huntedBomber = step.Kind == "hunt" && system.GetCapitalShipByObjectId(step.ShipId) is LogicCapitalShip hunted
            && hunted.AIHandler is { IsCerberusBomber: true } ? hunted : null;
        // With --fix onTopAfterVolley a hunt whose Bomber has just fired goes onto the Bomber rather than to the dock that
        // draws its fire: the launcher reloads for 20 s.
        if (Fix("onTopAfterVolley") && huntedBomber?.GetWeaponModule(-1) is LogicModule reloading && reloading.ActivateCooldownTimer >= ArrivalReloadTicks(system, ship)
            && PursuitDock(system, ship, huntedBomber) is LogicStaticObject onTop && onTop.ObjectID != ship.DockedObjectID)
        {
            destination = onTop;
        }
        LogicSector goal = system.HexGrid.GetSectorAtPosition(destination.GetDockPosition(0));
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        if (goal == null || ship.m_sector == goal || teleport == null || !teleport.CanBeActivated(ref error, ref param))
        {
            return false;
        }
        int flight = FlightSeconds(system, pilot, destination);
        int prep = teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
        // A flight long enough to be worth a Teleport that is not taken logs why, once for each new reason.
        bool Decline(string reason)
        {
            if ((long)flight >= prep + TravelTeleportGainSeconds && reason != pilot.TravelDeclined)
            {
                pilot.TravelDeclined = reason;
                Log(tick, "   ", pilot, $"no teleport toward the step ({(flight == int.MaxValue ? "no free route" : $"{flight} s flight")}): {reason}");
            }
            return false;
        }
        if (pilot.Strategy.KeepTeleportForDestroyers && DestroyerNear(system, ship))
        {
            return Decline("a Destroyer is near, Teleport kept for its blast");
        }
        LogicCapitalShip quarry = step.Kind == "hunt" ? system.GetCapitalShipByObjectId(step.ShipId) : null;
        // With --fix bomberKeepTeleport, a hunt keeps Teleport while its Bomber is loaded: the chase goes in on top of the
        // Bomber by Teleport once it has fired (ArrivalReloadTicks), and Teleport spent reaching the dock that draws its
        // fire would still be cooling then.
        if (Fix("bomberKeepTeleport") && quarry != null && quarry.AIHandler is { IsCerberusBomber: true } && quarry.GetWeaponModule(-1) is LogicModule launcher
            && launcher.ActivateCooldownTimer < ArrivalReloadTicks(system, ship))
        {
            return false;
        }
        bool hurt = ship.CurrentHP < pilot.Strategy.Hurt * ship.MaxHP;
        // With --fix teleportOnWay any dock may be the landing, not only those in the destination's sector or next to it:
        // when the destination is beyond Teleport's reach the jump goes part of the way, and as the ship flies on the
        // landings near the destination come into reach.
        bool onWay = Fix("teleportOnWay");
        List<LogicStaticObject> around = Docks(system).Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at && (onWay || at.DistanceFrom(goal) <= 1)
            && dock.ObjectID != ship.DockedObjectID).ToList();
        List<LogicStaticObject> free = around.Where(dock => !Occupied(system, plan, pilot, system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)))).ToList();
        List<LogicStaticObject> safe = free.Where(dock => SafeLanding(system, ship, dock, quarry)).ToList();
        List<LogicStaticObject> clearWay = safe.Where(dock => OccupiedOnWay(system, plan, pilot, dock.GetDockPosition(0), destination.GetDockPosition(0)).Count == 0).ToList();
        string invalid = null;
        List<LogicStaticObject> valid = clearWay.Where(dock => { string why = null; bool ok = LogicCommandActivateModule.ValidateTarget(dock, teleport, ship, ref why); invalid ??= ok ? null : why; return ok; }).ToList();
        List<LogicStaticObject> unguarded = valid.Where(dock => !Fix("guardsCome") || system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at
            && (step.Kind == "guards" && at == step.Sector || !Guarded(system, at))).ToList();
        // With --fix bomberSectorDock a hunt with hull at or above Hurt lands straight on its dock in the Bomber's own sector,
        // guards within reach or not: that fight is the plan (DrawDock), and flying there only delays it.
        // With --fix volleyLanding the jump also waits until the weapon slots left free at the dock, by the guards within
        // reach of it there, can take every volley due while the ship lands and settles (VolleyThrough); until then the
        // ship draws the volley from where it is.
        bool volleyClear = !Fix("volleyLanding") || VolleyThrough(system, ship, destination.GetDockPosition(0), goal, (prep + VolleySettleSeconds) * TicksPerSecond, new List<int>()) == 0;
        if (Fix("bomberSectorDock") && huntedBomber != null && !hurt && volleyClear && goal == huntedBomber.m_sector && !Occupied(system, plan, pilot, goal)
            && destination.ObjectID != ship.DockedObjectID && LogicCommandActivateModule.ValidateTarget(destination, teleport, ship, ref error)
            && (long)flight - prep >= TravelTeleportGainSeconds && TeleportSpare(system, ship, goal, null, teleport, 0, hurt))
        {
            if (TryTeleport(system, ship, destination, tick, pilot.Tag))
            {
                pilot.TravelDeclined = null;
                Log(tick, "   ", pilot, $"teleport onto dock {destination.ObjectID} in the Bomber's sector ({goal.q},{goal.r}) instead of a {(flight == int.MaxValue ? "blocked" : $"{flight} s")} flight");
                return true;
            }
        }
        (LogicStaticObject Dock, int On) best = Docks(system)
            .Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at && (onWay || at.DistanceFrom(goal) <= 1) && !Occupied(system, plan, pilot, at)
                && (!Fix("guardsCome") || step.Kind == "guards" && at == step.Sector || !Guarded(system, at))
                && dock.ObjectID != ship.DockedObjectID && SafeLanding(system, ship, dock, quarry)
                && LogicCommandActivateModule.ValidateTarget(dock, teleport, ship, ref error)
                && OccupiedOnWay(system, plan, pilot, dock.GetDockPosition(0), destination.GetDockPosition(0)).Count == 0)
            .Select(dock => (Dock: dock, On: dock.ObjectID == destination.ObjectID ? 0
                : 1 + ship.GetRoughEstimatedTimeToTravelDistanceInSeconds(LogicVector2.distance(dock.GetDockPosition(0), destination.GetDockPosition(0)), destination.ObjectID)))
            .Where(landing => TeleportSpare(system, ship, step.Kind == "guards" ? step.Sector : goal, step.Kind == "guards" ? destination : null, teleport, landing.On, hurt))
            .OrderBy(landing => landing.On)
            .FirstOrDefault();
        if (best.Dock == null)
        {
            return Decline($"of {around.Count} docks round the destination, {free.Count} in free sectors, {safe.Count} of them out of every enemy's reach, "
                + $"{clearWay.Count} of those with a free way on, {valid.Count} of those Teleport accepts{(invalid != null ? $" ({invalid})" : "")}"
                + $"{(Fix("guardsCome") ? $", {unguarded.Count} of those outside guarded sectors" : "")}"
                + $"{(unguarded.Count > 0 ? $", none leaving Teleport spare ({SpareReason(system, ship, step.Kind == "guards" ? step.Sector : goal, step.Kind == "guards" ? destination : null, hurt)})" : "")}");
        }
        if ((long)flight - (prep + best.On) < TravelTeleportGainSeconds)
        {
            return Decline($"the best landing leaves {best.On} s to fly, too little saved");
        }
        if (!TryTeleport(system, ship, best.Dock, tick, pilot.Tag))
        {
            return false;
        }
        pilot.TravelDeclined = null;
        LogicSector landed = system.HexGrid.GetSectorAtPosition(best.Dock.GetDockPosition(0));
        Log(tick, "   ", pilot, $"teleport toward the step: dock {best.Dock.ObjectID} in ({landed.q},{landed.r}), {best.On} s to fly on instead of {(flight == int.MaxValue ? "no free route" : $"{flight} s")}");
        return true;
    }

    // Teleport spent now is back once its cooldown has run, which starts with the charge-up
    // (LogicModule.StartModuleActivation), so its cooldown less its charge-up after it lands. It is spare unless
    // something in the sector the ship is going to work in would want it before then: a Destroyer there or bound there
    // (the Destroyer pass holds in range by Teleport, and a blast is escaped by Teleport), a scheduled wave due there (met
    // by Teleport), a fight there fought from fightDock set to cost EscapeKeepShare of the hull (HeavyFightAt; escaped by
    // Teleport), or a hull below Hurt when the caller counts it. With one of those it is spare only if the ship still has
    // the flight on from the landing to make when Teleport is back, less TeleportSpareMarginSeconds.
    private const int TeleportSpareMarginSeconds = 5;

    // Whether a defender teleports straight onto a planet a Destroyer is docked at: only when the planet falls before
    // Teleport is back, its cooldown running from the start of the charge-up (LogicModule.StartModuleActivation). The
    // Destroyer pass holds in range by Teleport and the escape is by Teleport, and the damage a fight there deals is not
    // known in advance (WeaponDps leaves out a Hydra's barrage and the Destroyers' blasts).
    private static bool DirectDefenceTeleport(LogicSolarSystem system, LogicCapitalShip ship, int planetSecondsLeft)
    {
        LogicModule teleport = ship.GetTeleportModule();
        if (teleport == null)
        {
            return true;
        }
        return planetSecondsLeft <= teleport.m_data.GetActivationDelay(teleport.ZeroBasedUpgradeLevel, system, teleport.GetQuantumData());
    }

    // What in the work sector wants Teleport before it is back (TeleportSpare), for the log.
    private static string SpareReason(LogicSolarSystem system, LogicCapitalShip ship, LogicSector work, LogicStaticObject fightDock, bool hurt)
    {
        List<string> wants = new List<string>();
        if (hurt)
        {
            wants.Add("hull below hurt");
        }
        if (system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler && h.m_sector == work))
        {
            wants.Add("a Destroyer there");
        }
        else if (system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler && system.HexGrid.GetSectorAtPosition(DestroyerSpot(h)) == work))
        {
            wants.Add("a Destroyer bound there");
        }
        if (PendingWaves(system, work).Any())
        {
            wants.Add("a wave due there");
        }
        if (fightDock != null && HeavyFightAt(system, ship, fightDock, work))
        {
            wants.Add("a heavy fight there");
        }
        return wants.Count == 0 ? "nothing found" : string.Join(", ", wants);
    }

    private static bool TeleportSpare(LogicSolarSystem system, LogicCapitalShip ship, LogicSector work, LogicStaticObject fightDock, LogicModule teleport, int secondsOn, bool hurt)
    {
        int cooldown = teleport.m_data.GetActivationDelay(teleport.ZeroBasedUpgradeLevel, system, teleport.GetQuantumData());
        int prep = teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel);
        if (secondsOn + TeleportSpareMarginSeconds >= cooldown - prep)
        {
            return true;
        }
        bool destroyer = system.SortedShips.Values.Any(h => h.AIHandler is LogicDestroyerAIHandler
            && (h.m_sector == work || system.HexGrid.GetSectorAtPosition(DestroyerSpot(h)) == work));
        return !hurt && !destroyer && !PendingWaves(system, work).Any() && !(fightDock != null && HeavyFightAt(system, ship, fightDock, work));
    }

    private static bool TryTeleport(LogicSolarSystem system, LogicCapitalShip ship, LogicStaticObject dock, int tick, string tag = "")
    {
        LogicModule teleport = ship.GetTeleportModule();
        string error = null;
        string param = null;
        if (teleport == null || !teleport.CanBeActivated(ref error, ref param) || !LogicCommandActivateModule.ValidateTarget(dock, teleport, ship, ref error))
        {
            return false;
        }
        teleport.StartModuleActivation(dock);
        Console.WriteLine($"{Clock(tick)}   {tag}activate Teleport, hull {ship.CurrentHP}/{ship.MaxHP}");
        Replay?.Module(ship.ObjectID, teleport.m_data.Name);
        return true;
    }

    private static int Shield(LogicCapitalShip ship) => ship.GetInstalledShieldModule()?.ShieldLifeRemaining ?? 0;

    // Fires the activated modules by the ship's strategy and reports whether any hostile is inside weapon range. Each
    // module fires when its rule holds (Strategy.RuleFor); Teleport is left to the chase (TryTeleport). Two of the
    // player's rules apply on top while the strategy keeps them: while a Hydra-family ship has the ship among its weapon
    // targets, no drone but the exempt ones goes out, because every other drone in its sector adds to the damage it
    // deals the ship (AddDPSPerTarget, counted over the sector up to Globals.GetBarrageMaxAdditionalEnemies in
    // LogicModule.GetDamagePerFrame); and EMP, Alpha Shield and Suspend go one at a time where overlapping would waste
    // one: EMP waits while Alpha Shield or Suspend is up, Alpha Shield while EMP holds the enemies near the ship,
    // Suspend while either is on. They are tried in that order, so EMP finds Suspend on only when a Suspend rule fired
    // first (AlsoOnWave).
    // A module a play part-way through needs for its next stage: the drone rush's Repair Drone, the Decoy pull's Decoy.
    private static bool HeldByPlay(LogicCapitalShip ship, string module)
    {
        Pilot pilot = ActivePlan?.Pilots.FirstOrDefault(other => other.ShipId == ship.ObjectID);
        return pilot != null && (pilot.DiveStage > 0 && module == "RepairDrone" || pilot.PullStage > 0 && module == "DecoyDrone");
    }

    private static bool UseModules(LogicSolarSystem system, LogicCapitalShip ship, int weaponRange, Strategy strategy, int tick, string tag = "")
    {
        LogicVector2 position = ship.GetPosition();
        List<LogicCapitalShip> hostiles = Hostiles(system, ship, ship.m_sector);
        long rangeSq = (long)weaponRange * weaponRange;
        bool inRange = hostiles.Any(h => LogicVector2.distanceSquared(position, h.GetPosition()) <= rangeSq);
        bool hurt = ship.CurrentHP < strategy.Hurt * ship.MaxHP;
        if (hostiles.Count == 0)
        {
            // Recovering players launch Repair Drone out of combat too.
            if (strategy.Recover && strategy.RecoverRepairDrone && hurt)
            {
                LogicModule repair = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(module => module != null && module.m_data.Name == "RepairDrone");
                string error = null, param = null;
                LogicGameObject at = repair == null ? null : ModuleTarget(system, ship, repair, hostiles);
                if (repair != null && at != null && repair.CanBeActivated(ref error, ref param) && LogicCommandActivateModule.ValidateTarget(at, repair, ship, ref error))
                {
                    repair.StartModuleActivation(at);
                    Console.WriteLine($"{Clock(tick)}   {tag}activate RepairDrone, hull {ship.CurrentHP}/{ship.MaxHP}");
                    Replay?.Module(ship.ObjectID, "RepairDrone");
                }
            }
            return false;
        }
        int crowd = hostiles.Count(h => LogicVector2.distance(position, h.GetPosition()) <= weaponRange);
        bool heavy = hostiles.Any(h => strategy.ThreatShips.Any(name => ShipName(h).Contains(name, StringComparison.Ordinal))
            && LogicVector2.distance(position, h.GetPosition()) <= weaponRange + StandoffMargin);
        bool threat = crowd >= strategy.ThreatCrowd || heavy || ship.CurrentHP < strategy.ThreatHull * ship.MaxHP;
        bool hydra = hostiles.Any(h => ShipName(h).Contains("Hydra", StringComparison.Ordinal));
        bool hydraOnShip = hostiles.Any(h => ShipName(h).Contains("Hydra", StringComparison.Ordinal) && h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true);
        // For "engage": an enemy is closing (within its own reach plus EngageMargin) and none has the ship among its
        // weapon targets yet. A weapon keeps its target while it stays valid and picks the nearest when it needs a new
        // one (LogicCombatComponent), so a drone out before the lock is what the enemies pick first.
        bool closing = hostiles.Any(h => LogicVector2.distance(position, h.GetPosition()) <= Reach(system, h) + EngageMargin);
        bool locked = hostiles.Any(h => h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true);
        int? projectedLoss = null;

        // EMP barely holds a Hydra-family ship (Holds), so with one in the fight Suspend is tried before EMP; the one at a
        // time rule then keeps EMP for later.
        bool suspendFirst = strategy.StaggerControl && hydra;
        foreach (LogicModuleSlot slot in ship.ModuleSlots.OrderBy(slot => suspendFirst && slot.Module?.m_data.Name == "Suspend" ? -1 : ControlOrder(slot.Module)))
        {
            LogicModule module = slot.Module;
            if (module == null || slot.SlotType == LogicModuleData.ModuleSlotType.Weapon || module.m_data.IsTeleport)
            {
                continue;
            }
            string name = module.m_data.Name;
            if (HeldByPlay(ship, name))
            {
                continue;
            }
            ModuleRule rule = strategy.RuleFor(name);
            // The crowd counts enemies within weapon range, or with CrowdRadius "module" within the module's own effect
            // radius (Suspend's is twice the weapon range). Firing still waits for an enemy in weapon range.
            int radius = module.m_data.GetEffectRadius(module.ZeroBasedUpgradeLevel, system, module.LightUpgradeLevel);
            int reach = rule.CrowdRadius == "module" && radius > 0 ? radius : weaponRange;
            // EMP leaves out ships it barely holds (Holds): they neither make the crowd nor count as heavy.
            bool emp = module.m_data.IsEMP;
            List<LogicCapitalShip> within = hostiles.Where(h => LogicVector2.distance(position, h.GetPosition()) <= reach && (!emp || Holds(h))).ToList();
            int crowdHere = within.Count(h => !rule.NotHeld || !h.IsDisabled());
            bool inRangeHere = emp ? hostiles.Any(h => Holds(h) && LogicVector2.distance(position, h.GetPosition()) <= weaponRange) : inRange;
            bool heavyHere = rule.Heavy == null && reach == weaponRange && !emp ? heavy
                : within.Any(h => (rule.Heavy ?? strategy.ThreatShips).Any(type => ShipName(h).Contains(type, StringComparison.Ordinal)));
            bool threatHere = crowdHere >= strategy.ThreatCrowd || heavyHere || ship.CurrentHP < strategy.ThreatHull * ship.MaxHP;
            List<LogicCapitalShip> inWeaponRange = hostiles.Where(h => LogicVector2.distance(position, h.GetPosition()) <= weaponRange).ToList();
            int spawned = module.m_data.GetSpawnedShip(system.GetStarType());
            bool exempt = strategy.HydraExempt.Contains(name) || (strategy.HydraExemptTurrets && spawned != -1 && LogicDataTables.Instance.m_lstShipData[spawned].IsTurret);
            if (spawned != -1 && (strategy.HydraHoldSector ? hydra : hydraOnShip) && !exempt)
            {
                continue;
            }
            // With --fix decoyHydra the Decoy does not go out to take damage while a Hydra-family ship has the ship among its
            // weapon targets: that weapon gains damage for every other hostile ship in its sector (AddDPSPerTarget), the
            // Decoy among them, and keeps the ship as its target. The Decoy pull (DecoyPull) is not held.
            if (Fix("decoyHydra") && name == "DecoyDrone" && rule.When == "deflect" && hydraOnShip)
            {
                continue;
            }
            // A drone launched while the ship leaves a fight or waits to recover is left behind, out of reach of its heal.
            if (spawned != -1 && ActivePlan?.Pilots.FirstOrDefault(pilot => pilot.ShipId == ship.ObjectID)?.Step?.Kind == "recover")
            {
                continue;
            }
            // A taunt would pull the Hydra off the Repair Drone a repair dive has sent it (RepairDive).
            if (spawned != -1 && LogicDataTables.Instance.m_lstShipData[spawned].HasTaunt && DiveUnderWay(ship))
            {
                continue;
            }
            if (strategy.StaggerControl)
            {
                bool alphaOn = ship.ModuleSlots.Any(other => other.Module != null && other.Module.m_data.IsAlphaShield && other.Module.ActiveEffectTimer > 0);
                bool empHolds = hostiles.Any(h => h.IsDisabled() && LogicVector2.distance(position, h.GetPosition()) <= weaponRange + StandoffMargin);
                bool suspendOn = ship.ModuleSlots.Any(other => other.Module != null && other.Module.m_data.Name == "Suspend" && other.Module.ActiveEffectTimer > 0);
                if ((module.m_data.IsEMP && (alphaOn || suspendOn)) || (module.m_data.IsAlphaShield && empHolds) || (name == "Suspend" && (empHolds || alphaOn)))
                {
                    continue;
                }
            }
            bool wanted = rule.When switch
            {
                "contact" => inRangeHere,
                "enemy" => true,
                "threat" => inRangeHere && threatHere,
                "engage" => closing && !locked || rule.HullBelow != null && ship.CurrentHP < rule.HullBelow * ship.MaxHP,
                "deflect" => GuardSector(ship) != null && DecoyDeflection(system, ship, module, hostiles, IntakeRate(ship)) >= (rule.LossAbove ?? DeflectShare) * ship.MaxHP,
                _ => false,
            };
            wanted = wanted && (rule.When == "engage" || rule.HullBelow == null || ship.CurrentHP < rule.HullBelow * ship.MaxHP)
                && (rule.CrowdAtLeast == null || crowdHere >= rule.CrowdAtLeast)
                && (rule.ShieldBelow == null || ShieldShare(system, ship) < rule.ShieldBelow)
                && (rule.QuietBeyond == null || !hostiles.Any(h => LogicVector2.distance(position, h.GetPosition()) is int d && d <= Math.Max(radius, weaponRange) + rule.QuietBeyond
                    && (d > Math.Max(radius, weaponRange) || emp && !Holds(h))))
                && (!rule.HeavyNear || heavyHere)
                && (!rule.PlanetOnly || PlanetFight(system, ActivePlan, ship))
                && (rule.HeldAtLeast == null || inWeaponRange.Count(h => h.IsDisabled()) >= rule.HeldAtLeast)
                && (rule.FreeAtMost == null || within.Count(h => !h.IsDisabled()) <= rule.FreeAtMost)
                && (!rule.LockedAll || inWeaponRange.Count > 0 && inWeaponRange.All(h => h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true))
                && (rule.LossAbove == null || (projectedLoss ??= ProjectedHullLoss(system, ship, hostiles, Quarry(ship))) is int loss
                    && (loss >= rule.LossAbove * ship.MaxHP || loss > 0 && ship.CurrentHP - loss < strategy.Hurt * ship.MaxHP));
            if (wanted && strategy.ReserveInHunts && (module.m_data.IsEMP || name == "Suspend") && Quarry(ship) != -1 && GuardSector(ship) == null)
            {
                wanted = ship.CurrentHP < strategy.Hurt * ship.MaxHP;
            }
            // With --fix leavingNoControl, a ship on its way to a guard or cover step in another sector keeps EMP and Suspend
            // from these rules: the fight they would cover is one it is leaving.
            if (wanted && Fix("leavingNoControl") && (module.m_data.IsEMP || name == "Suspend")
                && ActivePlan?.Pilots.FirstOrDefault(other => other.ShipId == ship.ObjectID)?.Step is Step going
                && going.Kind is "guards" or "cover" && going.Sector != ship.m_sector)
            {
                wanted = false;
            }
            wanted = wanted || (rule.AlsoWithHydra && hydra && inRange);
            // A rule that also fires on a wave waits for a wave due in the ship's planet sector within WaveHoldSeconds, so
            // it covers the wave as it lands; a hull below Hurt does not wait.
            if (wanted && (rule.AlsoOnWave || rule.AlsoOnBurst) && ship.CurrentHP >= strategy.Hurt * ship.MaxHP && GuardSector(ship) is LogicSector holding
                && PendingWaves(system, holding).Any(w => w.Seconds > WaveLeadSeconds && w.Seconds <= WaveHoldSeconds))
            {
                wanted = false;
            }
            // With --fix waveHoldNear the same wait applies on any step (a recovery, a hunt) to a wave due in the ship's
            // own sector whose spawn point lies within the module's reach of the ship.
            if (wanted && Fix("waveHoldNear") && (rule.AlsoOnWave || rule.AlsoOnBurst) && ship.CurrentHP >= strategy.Hurt * ship.MaxHP && ship.m_sector != null
                && PendingWaves(system, ship.m_sector).Any(w => w.Seconds > WaveLeadSeconds && w.Seconds <= WaveHoldSeconds
                    && LogicVector2.distance(w.Point, position) <= Math.Max(radius, weaponRange)))
            {
                wanted = false;
            }
            // With --fix burstWorth a Suspend set off by a burst of arrivals (a Hydra's Hydralings, say) has to take off
            // SuspendWorth too (SuspendSaves), as on a wave.
            wanted = wanted || (rule.AlsoOnBurst && Burst(system, ship, Math.Max(radius, weaponRange), emp) >= BurstShips
                && !(Fix("burstWorth") && name == "Suspend" && SuspendSaves(system, ship, module, hostiles) < SuspendWorth));
            // EMP is worth firing only when the ships it would hold, those shooting the ship, would deal EmpWorth over its
            // hold: a lone Storm (darts only) or Ghosts dying anyway are not.
            if (wanted && emp)
            {
                int hold = module.m_data.GetEffectDurationx10(module.ZeroBasedUpgradeLevel, system, default) / 10;
                double kept = hostiles.Where(h => Holds(h) && LogicVector2.distance(h.GetPosition(), position) <= radius
                    && h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true)
                    .Sum(h => WeaponDps(system, h) * Math.Min(hold, (h.CurrentHP + Shield(h)) / Math.Max(1, PerTargetDps(system, ship))));
                wanted = kept >= EmpWorth;
            }
            // With --fix suspendWorth, Suspend fires only when the damage it takes off would reach SuspendWorth: the
            // weapon damage of the hostiles inside its radius that are shooting the ship or have it within their reach,
            // each over the Suspend or until the ship's fire kills it, cut by its damage factor
            // (LogicSolarSystem.CalculateSuspendFactors). A hull below Hurt does not wait.
            if (wanted && Fix("suspendWorth") && name == "Suspend" && ship.CurrentHP >= strategy.Hurt * ship.MaxHP)
            {
                double kept = SuspendSaves(system, ship, module, hostiles);
                if (kept < SuspendWorth)
                {
                    wanted = false;
                }
            }
            wanted = wanted || (rule.AlsoOnWave && GuardSector(ship) is LogicSector guarding && PendingWaves(system, guarding).Any(wave => wave.Seconds <= WaveLeadSeconds
                && LogicVector2.distance(position, wave.Point) <= Math.Max(radius, weaponRange)));
            wanted = wanted || (module.m_data.IsEMP && strategy.EmpDestroyer && hostiles.Any(h => h.AIHandler is LogicDestroyerAIHandler && !h.IsDisabled()
                && h.DockedObjectID != -1 && system.GetStaticObjectByObjectId(h.DockedObjectID) is LogicPlanet && LogicVector2.distance(position, h.GetPosition()) <= radius));
            if (!wanted)
            {
                continue;
            }
            string error = null;
            string param = null;
            if (!module.CanBeActivated(ref error, ref param))
            {
                continue;
            }
            LogicGameObject target = null;
            if (module.NeedsTarget())
            {
                target = ModuleTarget(system, ship, module, hostiles, rule.Place);
                if (target == null)
                {
                    continue;
                }
            }
            if (!LogicCommandActivateModule.ValidateTarget(target, module, ship, ref error))
            {
                continue;
            }
            module.StartModuleActivation(target);
            Console.WriteLine($"{Clock(tick)}   {tag}activate {name}, hull {ship.CurrentHP}/{ship.MaxHP}{(rule.LossAbove != null ? $", projected hull loss {projectedLoss ?? ProjectedHullLoss(system, ship, hostiles, Quarry(ship))}, intake {IntakeRate(ship):0} a second" : "")}{(name == "Suspend" ? $", saves {SuspendSaves(system, ship, module, hostiles):0}" : "")}");
            Replay?.Module(ship.ObjectID, name);
        }
        return inRange;
    }

    private const int EngageMargin = 1200;

    // EMP holds a ship for its duration less the ship's EMPResist share (LogicModule.OnEMPActivated): a Dark Hydra
    // resists 90%, so a 20 s EMP holds it 2 s. A ship counts as held when EMP keeps at least half its duration.
    private const int EmpResistLimit = 50;

    private static bool Holds(LogicCapitalShip ship) => ship.GetCapitalShipData().EMPResist < EmpResistLimit;

    // Damage a second a ship's beam and battery weapons deal, from the game's data: base DPS (a ramping weapon at its
    // first stage, as it starts on a new target) and the extra a Hydra-family weapon adds for every other hostile
    // non-turret ship in its sector, up to the star type's cap (LogicModule.GetDamagePerFrame, counting at least the
    // ship it fights; Globals.GetBarrageMaxAdditionalEnemies: 8, 4 in a White Star, 2 in a Blue Star). Rockets and
    // darts are left to the measured intake: a Bomber rocket hits for 3,200 but 1,000 once neutralised
    // (projectiles DamagePvE and DamageWhenNeutralizedPvE), and lab hits are mostly the smaller. Suspend, Fortify and
    // Amplifier are left out. A disabled ship deals none.
    private static double WeaponDps(LogicSolarSystem system, LogicCapitalShip shooter)
    {
        if (shooter.IsDisabled() || shooter.ModuleSlots == null)
        {
            return 0;
        }
        byte starType = system.CustomStarType;
        int targetsInSector = Math.Max(1, shooter.m_sector?.SortedShips.Values.Count(other => LogicCombatManager.CheckCombatHostility(system, shooter, other) && !other.GetCapitalShipData().IsTurret) ?? 1);
        int additionalTargets = Math.Min(targetsInSector - 1, LogicDataTables.Instance.Globals.GetBarrageMaxAdditionalEnemies(starType));
        double total = 0;
        foreach (LogicModule weapon in shooter.ModuleSlots.Where(slot => slot.SlotType == LogicModuleData.ModuleSlotType.Weapon && slot.Module != null).Select(slot => slot.Module))
        {
            LogicModuleData data = weapon.m_data;
            int level = weapon.ZeroBasedUpgradeLevel;
            total += data.GetBaseDPS(level, starType);
            total += data.GetAdditionalDPSPerTargetInRange(level, starType) * additionalTargets;
        }
        return total;
    }

    // The hull a fight is set to cost. Every Cerberus ship in the sector is fought nearest first, MaxTargets at a time,
    // at the weapon's damage per target with Solitude's bonus while it holds; a hunt ends when its quarry dies, so the
    // ships behind it are left out. The damage taken is the larger of two estimates: each ship whose weapons have this
    // ship among their targets (LogicCombatComponent keeps a target while it stays valid) dealing its WeaponDps until
    // it dies, and the rate the ship has lost hull and shield over the last IntakeWindowSeconds kept up until the last
    // one dies. Guards that have not engaged, and roamers passing through, add fight time but no damage. The data
    // estimate misses what joins a fight later (Hydralings from a dying Hydra, scheduled waves); the measured one
    // misses what has just started firing. The shield takes the first of the damage; its
    // regeneration is left out.
    // With allEngage, every ship counts as shooting from the start and the fight is fought from `from`: the cost of a fight
    // the ship has not started yet, without the measured loss of the one it is in.
    private static int ProjectedHullLoss(LogicSolarSystem system, LogicCapitalShip ship, List<LogicCapitalShip> hostiles, int quarry = -1,
        LogicVector2? from = null, bool allEngage = false)
    {
        LogicModule weapon = ship.GetWeaponModule(-1);
        if (weapon == null || hostiles.Count == 0)
        {
            return 0;
        }
        byte starType = system.CustomStarType;
        int level = weapon.ZeroBasedUpgradeLevel;
        int modifier = 100 + ship.ModuleSlots.Where(slot => slot.Module != null).Sum(slot => slot.Module.GetAdditionalDamageModifierPctFromSolitude(starType));
        double perTarget = (weapon.m_data.DoesRampingUpDamage() ? weapon.m_data.GetMaxRampedDPS(level, starType) : weapon.m_data.GetBaseDPS(level, starType)) * modifier / 100.0;
        if (perTarget <= 0)
        {
            return int.MaxValue;
        }
        int lanes = weapon.m_data.MaxTargets != null && level < weapon.m_data.MaxTargets.Count ? Math.Max(1, weapon.m_data.MaxTargets[level]) : 1;
        double[] free = new double[lanes];
        double damage = 0;
        LogicVector2 position = from ?? ship.GetPosition();
        int engaged = Math.Max(1, Math.Min(lanes, hostiles.Count(h => LogicVector2.distance(position, h.GetPosition()) <= LogicCombatComponent.GetWeaponRange(weapon, system))));
        double pool = 0;
        foreach (LogicCapitalShip hostile in hostiles.OrderBy(h => LogicVector2.distanceSquared(position, h.GetPosition())))
        {
            pool += hostile.CurrentHP + Shield(hostile);
            int lane = Array.IndexOf(free, free.Min());
            free[lane] += (hostile.CurrentHP + Shield(hostile)) / perTarget;
            if (allEngage || hostile.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true)
            {
                damage += WeaponDps(system, hostile) * free[lane];
            }
            if (hostile.ObjectID == quarry)
            {
                break;
            }
        }
        if (!allEngage)
        {
            damage = Math.Max(damage, IntakeRate(ship) * pool / (perTarget * engaged));
        }
        return (int)Math.Max(0, Math.Min(int.MaxValue, damage - Shield(ship)));
    }

    // The regenerating shield's share of full; 1 for a ship without one.
    private static double ShieldShare(LogicSolarSystem system, LogicCapitalShip ship)
    {
        LogicModule shield = ship.GetInstalledShieldModule();
        int full = shield == null || shield.m_data.IsAlphaShield ? 0 : shield.m_data.GetShieldStrength(shield.ZeroBasedUpgradeLevel, system.GetStarType());
        return full <= 0 ? 1 : shield.ShieldLifeRemaining / (double)full;
    }

    private const int IntakeWindowSeconds = 5;

    // Hull plus shield a second the ship has lost over its pilot's last IntakeWindowSeconds; 0 when it gained.
    // Drops of BurstDrop or more in a single tick (a rocket landing, a Destroyer's death blast) are left out: they are
    // one-off hits, and counted as a steady rate they would make every fight look far costlier than it is.
    private const int BurstDrop = 1500;

    private static double IntakeRate(LogicCapitalShip ship)
    {
        Pilot pilot = ActivePlan?.Pilots.FirstOrDefault(other => other.ShipId == ship.ObjectID);
        if (pilot == null || pilot.Intake.Count < 2)
        {
            return 0;
        }
        List<(int Tick, int Total)> points = pilot.Intake.ToList();
        double seconds = (points[^1].Tick - points[0].Tick) / (double)TicksPerSecond;
        if (seconds < 1)
        {
            return 0;
        }
        int lost = 0;
        for (int i = 1; i < points.Count; i++)
        {
            int drop = points[i - 1].Total - points[i].Total;
            if (drop > 0 && drop < BurstDrop)
            {
                lost += drop;
            }
        }
        return lost / seconds;
    }

    // A scheduled wave about to land: a ship spawner with at least WaveShips ships, visible from when its spawn is
    // scheduled until the ships appear (LogicDynamicSpawnInfo, delaySeconds in the spawn plan), at its position, with the
    // seconds left before it spawns.
    private const int WaveShips = 3;
    private const int WaveLeadSeconds = 2;
    private const int WaveMeetSeconds = 20;
    private const double WaveTeleportMarginSeconds = 0.5;
    private const int WaveHoldSeconds = 25;
    private const int WaveRefillSkipSeconds = 30;

    // Whether ships are due to spawn in the sector: a ship spawner there counting down, of any size (LogicShipSpawner).
    private static bool SpawnDue(LogicSolarSystem system, LogicSector sector) =>
        sector != null && system.AllObjects.Values.OfType<LogicShipSpawner>()
            .Any(spawner => spawner.TicksRemainingForSpawn >= 0 && spawner.ShipsToSpawn != null && spawner.ShipsToSpawn.Count > 0
                && system.HexGrid.GetSectorAtPosition(spawner.GetPosition()) == sector);

    private static IEnumerable<(LogicVector2 Point, double Seconds)> PendingWaves(LogicSolarSystem system, LogicSector sector) =>
        system.AllObjects.Values.OfType<LogicShipSpawner>()
            .Where(spawner => spawner.TicksRemainingForSpawn >= 0 && spawner.ShipsToSpawn != null && spawner.ShipsToSpawn.Count >= WaveShips
                && system.HexGrid.GetSectorAtPosition(spawner.GetPosition()) == sector)
            .Select(spawner => (spawner.GetPosition(), spawner.TicksRemainingForSpawn / (double)TicksPerSecond));

    // The planet sector a pilot is fighting in: a guards step, or a hunt in one of the star's target sectors (a
    // target's own Bomber, part of that planet's fight), while the ship is in that sector; null otherwise, as a ship
    // still on its way is not in that fight yet, and as a wave landing in a sector the ship only passes through
    // or hunts in elsewhere is not its fight.
    private static LogicSector GuardSector(LogicCapitalShip ship)
    {
        Step step = ActivePlan?.Pilots.FirstOrDefault(pilot => pilot.ShipId == ship.ObjectID)?.Step;
        return (step?.Kind == "guards" || step?.Kind == "hunt" && ActivePlan.TargetSectors.Contains(step.Sector)) && ship.m_sector == step.Sector ? step.Sector : null;
    }

    private const int RocketMargin = 300;

    // Hostile rockets that will explode within their damage range of the ship: where each lands (its last waypoint),
    // its full damage and its range. A disabled rocket is left out.
    private static List<(LogicVector2 Target, int Damage, int Range)> IncomingRockets(LogicSolarSystem system, LogicCapitalShip ship) =>
        HostileRocketLandings(system, ship).Where(rocket => LogicVector2.distance(rocket.Target, ship.GetPosition()) <= rocket.Range).ToList();

    // Whether the rockets coming at the ship would beat its shield. Without --fix rocketCapacity: more rockets than free
    // weapon slots, and all of them together more than the shield. With it, a free slot (FreeWeaponSlots) shoots one
    // rocket at a time at the weapon's damage per target, from when the rocket comes within weapon range until it lands,
    // and takes the next once it dies; only the rockets left over count, against the shield.
    private static bool RocketsGetThrough(LogicSolarSystem system, LogicCapitalShip ship, List<(LogicVector2 Target, int Damage, int Range)> rockets)
    {
        int free = FreeWeaponSlots(ship);
        if (!Fix("rocketCapacity"))
        {
            return rockets.Count > free && rockets.Sum(rocket => rocket.Damage) > Shield(ship);
        }
        LogicProjectile sample = system.SortedProjectiles.Values.FirstOrDefault(rocket => rocket.OwnerPlayerId != ship.OwnerPlayerId && !rocket.IsDisabled());
        LogicModule weapon = ship.GetWeaponModule(-1);
        if (sample == null || weapon == null || rockets.Count == 0)
        {
            return false;
        }
        LogicProjectileData data = sample.GetProjectileData();
        double speed = Math.Max(1, data.GetBaseMaxSpeed(system));
        double window = LogicCombatComponent.GetWeaponRange(weapon, system) / speed;
        double perRocket = data.GetHP(sample.m_projectileLevel, system.CustomStarType) / Math.Max(1, PerTargetDps(system, ship));
        int shotDown = free * (int)Math.Floor(window / Math.Max(0.05, perRocket));
        return rockets.OrderByDescending(rocket => rocket.Damage).Take(Math.Max(0, rockets.Count - shotDown)).Sum(rocket => rocket.Damage) > Shield(ship);
    }

    // The rocket damage that would reach a ship standing where it is for `ticks`, its weapon slots kept on the hostiles
    // within weapon range: the rockets in flight at it, and a volley (GetNumProjectilesToLaunch rockets) from each Bomber
    // covering its sector whose launcher is due within `ticks`; a free slot takes one rocket at a time from when it comes
    // within weapon range, as in RocketsGetThrough.
    private static int VolleyThrough(LogicSolarSystem system, LogicCapitalShip ship, int ticks) =>
        ship.m_sector == null ? 0 : VolleyThrough(system, ship, ship.GetPosition(), ship.m_sector, ticks, IncomingRockets(system, ship).Select(rocket => rocket.Damage).ToList());

    // The same for a ship standing at `spot` in `sector`, with these rockets already in flight at it.
    private static int VolleyThrough(LogicSolarSystem system, LogicCapitalShip ship, LogicVector2 spot, LogicSector sector, int ticks, List<int> inFlight)
    {
        LogicModule weapon = ship.GetWeaponModule(-1);
        if (weapon == null || sector == null)
        {
            return 0;
        }
        int range = LogicCombatComponent.GetWeaponRange(weapon, system);
        int slots = weapon.m_data.MaxTargets != null && weapon.ZeroBasedUpgradeLevel < weapon.m_data.MaxTargets.Count ? weapon.m_data.MaxTargets[weapon.ZeroBasedUpgradeLevel] : 1;
        int kept = system.SortedShips.Values.Count(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h) && !HarmlessStorm(ship, h)
            && h.AIHandler is not { IsCerberusBomber: true } && LogicVector2.distance(h.GetPosition(), spot) <= range + StandoffMargin);
        int free = Math.Max(0, slots - kept);
        List<int> damages = new List<int>(inFlight);
        LogicProjectileData rocketData = null;
        // A rocket has its launcher's level (LogicBomberAIHandler.FireProjectileAt), which sets its HP.
        int rocketLevel = 0;
        foreach (LogicCapitalShip bomber in CoveringBombers(system, sector))
        {
            if (bomber.GetWeaponModule(-1) is LogicModule launcher && launcher.m_data.Projectile is LogicProjectileData projectile && launcher.ActivateCooldownTimer <= ticks)
            {
                if (rocketData == null)
                {
                    rocketData = projectile;
                    rocketLevel = launcher.ZeroBasedUpgradeLevel;
                }
                int count = Math.Max(1, launcher.m_data.GetNumProjectilesToLaunch(launcher.ZeroBasedUpgradeLevel, -1, lightVersion: false, out _));
                damages.AddRange(Enumerable.Repeat(projectile.GetDamage(launcher.ZeroBasedUpgradeLevel, system.CustomStarType), count));
            }
        }
        if (damages.Count == 0)
        {
            return 0;
        }
        LogicProjectile sample = rocketData == null ? system.SortedProjectiles.Values.FirstOrDefault(rocket => rocket.OwnerPlayerId != ship.OwnerPlayerId) : null;
        LogicProjectileData data = rocketData ?? sample?.GetProjectileData();
        int level = sample?.m_projectileLevel ?? rocketLevel;
        int shotDown = 0;
        if (data != null && free > 0)
        {
            double window = range / Math.Max(1.0, data.GetBaseMaxSpeed(system));
            double perRocket = data.GetHP(level, system.CustomStarType) / Math.Max(1.0, PerTargetDps(system, ship));
            shotDown = free * (int)Math.Floor(window / Math.Max(0.05, perRocket));
        }
        return damages.OrderByDescending(damage => damage).Skip(shotDown).Sum();
    }

    // Weapon slots not held on a ship, free to take a rocket.
    private static int FreeWeaponSlots(LogicCapitalShip ship)
    {
        LogicModule weapon = ship.GetWeaponModule(-1);
        if (weapon == null)
        {
            return 0;
        }
        int slots = weapon.m_data.MaxTargets != null && weapon.ZeroBasedUpgradeLevel < weapon.m_data.MaxTargets.Count ? weapon.m_data.MaxTargets[weapon.ZeroBasedUpgradeLevel] : 1;
        int held = ship.GetCombatComponent()?.TargetIds?.Count(id => id >= 0 && ship.m_solarSystem.GetCapitalShipByObjectId(id) != null) ?? 0;
        return Math.Max(0, slots - held);
    }

    private static bool DiveUnderWay(LogicCapitalShip ship) => ActivePlan?.Pilots.FirstOrDefault(pilot => pilot.ShipId == ship.ObjectID)?.DiveStage > 0;

    // Strategy rule "deflect" without LossAbove: the share of full hull a Decoy must keep off the ship.
    private const double DeflectShare = 0.25;
    private const int DeathSpawnShips = 3;
    private const int StepOutThreshold = 2500;
    private const int GhostPack = 4;
    private const int GhostSwarm = 8;
    private const int FreshSurviveSeconds = 8;
    private const int StepOutMargin = 200;

    // The ship's weapon damage a second against one target, with Solitude's bonus while it holds.
    private static double PerTargetDps(LogicSolarSystem system, LogicCapitalShip ship)
    {
        LogicModule weapon = ship.GetWeaponModule(-1);
        if (weapon == null)
        {
            return 0;
        }
        byte starType = system.CustomStarType;
        int modifier = 100 + ship.ModuleSlots.Where(slot => slot.Module != null).Sum(slot => slot.Module.GetAdditionalDamageModifierPctFromSolitude(starType));
        return weapon.m_data.GetBaseDPS(weapon.ZeroBasedUpgradeLevel, starType) * modifier / 100.0;
    }

    // The engaged enemies a taunt would draw: those in the ship's sector shooting at it, but Destroyers,
    // which keep to planets (LogicDestroyerAIHandler), and Bombers, which keep to their own sector's docks.
    private static List<LogicCapitalShip> Drawable(LogicSolarSystem system, LogicCapitalShip ship, List<LogicCapitalShip> hostiles) =>
        hostiles.Where(h => h.AIHandler is not LogicDestroyerAIHandler && h.AIHandler is not { IsCerberusBomber: true }
            && LogicVector2.distance(h.GetPosition(), ship.GetPosition()) <= Reach(system, h) + StandoffMargin
            && h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true).ToList();

    // Where a Decoy goes to draw guards away: the dock in the ship's sector within the Decoy's launch range that is out
    // of every drawable enemy's reach of the ship, farthest from the ship; null when there is none.
    private static LogicStaticObject FarDock(LogicSolarSystem system, LogicCapitalShip ship, LogicModule decoy, List<LogicCapitalShip> hostiles)
    {
        if (ship.m_sector == null)
        {
            return null;
        }
        int launch = decoy.m_data.GetEffectRadius(decoy.ZeroBasedUpgradeLevel, system, decoy.LightUpgradeLevel);
        int reach = Drawable(system, ship, hostiles).Select(h => Reach(system, h)).DefaultIfEmpty(0).Max();
        return SectorDocks(system, ship.GetPosition())
            .Select(dock => (Dock: dock, Distance: LogicVector2.distance(dock.GetDockPosition(0), ship.GetPosition())))
            .Where(entry => entry.Distance <= launch && entry.Distance > reach + StandoffMargin)
            .OrderByDescending(entry => entry.Distance)
            .Select(entry => entry.Dock)
            .FirstOrDefault();
    }

    // The damage a Decoy sent to the far dock is estimated to keep off the ship. A taunt draws the guards of its sector
    // to its dock (LogicAIHandlerGuardSector.GetTauntDestination) and every weapon in range onto it; each drawn enemy is
    // away for its walk to the Decoy plus the time their fire takes to break the Decoy's hull, at most the Decoy's life,
    // and keeps off its damage a second (WeaponDps) for that time. 0 when there is no far dock.
    // With --fix decoyIntake the drawn fire counts at most the damage the ship is taking now (`intake`, a second): a Decoy
    // takes the damage coming in, or sends ships to a dock (DecoyPull), and nothing the data says the fire could be.
    private static double DecoyDeflection(LogicSolarSystem system, LogicCapitalShip ship, LogicModule decoy, List<LogicCapitalShip> hostiles, double intake = double.MaxValue)
    {
        LogicStaticObject far = FarDock(system, ship, decoy, hostiles);
        List<LogicCapitalShip> drawn = Drawable(system, ship, hostiles);
        if (far == null || drawn.Count == 0)
        {
            return 0;
        }
        int spawned = decoy.m_data.GetSpawnedShip(system.GetStarType());
        LogicCapitalShipData data = spawned >= 0 ? LogicDataTables.Instance.m_lstShipData[spawned] : null;
        double life = data == null ? 0 : decoy.m_data.GetSpawnLifetimeByStarType(system.GetStarType(), decoy.ZeroBasedUpgradeLevel);
        double hull = data?.HP != null && decoy.ZeroBasedUpgradeLevel < data.HP.Count ? data.HP[decoy.ZeroBasedUpgradeLevel] : 0;
        double fire = drawn.Sum(h => WeaponDps(system, h));
        double breakSeconds = fire > 0 ? hull / fire : life;
        int starType = system.GetStarType();
        double scale = Fix("decoyIntake") && fire > 0 ? Math.Min(1, intake / fire) : 1;
        return scale * drawn.Sum(h =>
        {
            double speed = Math.Max(1, h.GetCapitalShipData().GetSpeed(starType));
            double walk = Math.Max(0, LogicVector2.distance(h.GetPosition(), far.GetDockPosition(0)) - Reach(system, h)) / speed;
            return WeaponDps(system, h) * Math.Min(life, walk + breakSeconds);
        });
    }

    // Whether a spot is outside every living Destroyer's blast and the reach of every Cerberus ship that has the
    // ship in its reach now.
    private static Func<LogicVector2, bool> OutOfReach(LogicSolarSystem system, LogicCapitalShip ship)
    {
        LogicVector2 position = ship.GetPosition();
        List<LogicCapitalShip> destroyers = system.SortedShips.Values.Where(h => h.AIHandler is LogicDestroyerAIHandler).ToList();
        List<LogicCapitalShip> attackers = system.SortedShips.Values.Where(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h)
            && !HarmlessStorm(ship, h) && LogicVector2.distance(h.GetPosition(), position) <= Reach(system, h) + StandoffMargin).ToList();
        return spot => destroyers.All(d => ClearOfBlast(system, d, spot, StepOutMargin))
            && attackers.All(h => LogicVector2.distance(h.GetPosition(), spot) > DirectReach(system, h) + StepOutMargin);
    }

    // The nearest dock out of reach (OutOfReach) within two hexes, when the ship is in reach; null when it is not, or
    // there is no such dock.
    private static LogicStaticObject StepOutDock(LogicSolarSystem system, LogicCapitalShip ship)
    {
        Func<LogicVector2, bool> clear = OutOfReach(system, ship);
        if (clear(ship.GetPosition()) || ship.m_sector == null)
        {
            return null;
        }
        return Docks(system)
            .Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at && LogicSector.HexDistance(at, ship.m_sector) <= 2 && clear(dock.GetDockPosition(0))
                && (!Fix("retreatSafe") || system.SortedShips.Values.Where(h => h.AIHandler is LogicDestroyerAIHandler)
                    .All(d => FlightClearOfBlast(system, d, ship.GetPosition(), dock.GetDockPosition(0), StepOutMargin))))
            .OrderBy(dock => LogicVector2.distance(dock.GetDockPosition(0), ship.GetPosition()))
            .FirstOrDefault();
    }

    private static readonly int ArrivalSettleTicks = 2 * TicksPerSecond;
    private static readonly int BurstWindowTicks = TicksPerSecond;
    private const int BurstShips = 3;
    // An arrival counts for a burst only if it would last this long under the ship's fire (a Ghost does not).
    private const int BurstSurviveSeconds = 3;
    private const int EmpWorth = 1500;
    // Suspend's cooldown is 300 s against EMP's 120 s, so its bar is set higher.
    private const int SuspendWorth = 3000;

    // The damage a Suspend fired now would take off the ship (SuspendWorth): see the rule in UseModules. A hostile counts
    // when it has the ship among its weapon targets or is within its reach plus EngageMargin, so a wave landing inside
    // the radius counts before it opens fire.
    private static double SuspendSaves(LogicSolarSystem system, LogicCapitalShip ship, LogicModule suspend, List<LogicCapitalShip> hostiles)
    {
        LogicVector2 position = ship.GetPosition();
        int level = suspend.ZeroBasedUpgradeLevel;
        int radius = suspend.m_data.GetEffectRadius(level, system, suspend.LightUpgradeLevel);
        double seconds = suspend.m_data.GetEffectDurationx10(level, system, suspend.GetQuantumData()) / 10.0;
        double cut = 1 - suspend.m_data.GetDamageAmplifyFactor(level, system.GetStarType()) / 100.0;
        double ownDps = Math.Max(1, PerTargetDps(system, ship));
        return cut * hostiles
            .Where(h => LogicVector2.distance(h.GetPosition(), position) is int distance && distance <= radius
                && (h.GetCombatComponent()?.TargetIds?.Contains(ship.ObjectID) == true || distance <= Reach(system, h) + EngageMargin))
            .Sum(h => WeaponDps(system, h) * Math.Min(seconds, (h.CurrentHP + Shield(h)) / ownDps));
    }

    // Hostiles that arrived within reach over the last second (Pilot.Arrivals); for EMP only those it holds (Holds).
    private static int Burst(LogicSolarSystem system, LogicCapitalShip ship, int reach, bool emp)
    {
        Pilot pilot = ActivePlan?.Pilots.FirstOrDefault(other => other.ShipId == ship.ObjectID);
        double ownDps = PerTargetDps(system, ship);
        return pilot == null ? 0 : pilot.Arrivals
            .Select(arrival => system.GetCapitalShipByObjectId(arrival.Id))
            .Count(h => h != null && LogicVector2.distance(h.GetPosition(), ship.GetPosition()) <= reach && (!emp || Holds(h))
                && h.CurrentHP + Shield(h) >= ownDps * BurstSurviveSeconds);
    }

    // Where to draw a loaded Bomber's fire: a dock it shells (its target sector or a neighbour, as GetTargetForPlayer
    // picks), out of every other hostile's reach so all the ship's weapons are free for the rockets, and at least
    // DrawRocketFlight from the Bomber so the rockets are shot down well short of the ship; nearest the ship. Null when
    // there is none.
    private const int DrawRocketFlight = 2000;

    private static LogicStaticObject DrawDock(LogicSolarSystem system, LogicCapitalShip ship, LogicCapitalShip bomber)
    {
        LogicSector centre = bomber.AIHandler is LogicBomberAIHandler handler ? handler.GetCenterSectorToFireAt() : bomber.m_sector;
        if (centre == null)
        {
            return null;
        }
        List<LogicCapitalShip> others = system.SortedShips.Values.Where(h => h != bomber && !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h)).ToList();
        // With --fix bomberSectorDock, the player's way: the asteroid field in the Bomber's own sector farthest from every
        // other Cerberus, loaded Bomber or not. The weapons take the volley there (RocketsGetThrough), and the hunt goes on
        // to the Bomber from inside its sector.
        if (Fix("bomberSectorDock") && bomber.m_sector != null)
        {
            // With --fix bomberDockDistance the freest asteroid is the one with fewest other Cerberus within their reach of it, so
            // the weapon slots stay free to shoot the Bomber's rockets down (a slot keeps its target while it stays valid),
            // then one at least DrawRocketFlight from the Bomber, so the rockets are shot down well short of the ship.
            bool byFreeSlots = Fix("bomberDockDistance");
            LogicStaticObject freest = bomber.m_sector.SortedAsteroidFields.Values.Cast<LogicStaticObject>()
                .OrderBy(dock => byFreeSlots ? others.Count(h => LogicVector2.distance(h.GetPosition(), dock.GetDockPosition(0)) <= Reach(system, h) + StandoffMargin) : 0)
                .ThenBy(dock => byFreeSlots && LogicVector2.distance(dock.GetDockPosition(0), bomber.GetPosition()) < DrawRocketFlight ? 1 : 0)
                .ThenByDescending(dock => others.Count == 0 ? int.MaxValue : others.Min(h => LogicVector2.distance(h.GetPosition(), dock.GetDockPosition(0))))
                .FirstOrDefault();
            if (freest != null)
            {
                return freest;
            }
        }
        return Docks(system)
            .Where(dock => system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) is LogicSector at && at.DistanceFrom(centre) <= 1
                && LogicVector2.distance(dock.GetDockPosition(0), bomber.GetPosition()) >= DrawRocketFlight
                && others.All(h => LogicVector2.distance(h.GetPosition(), dock.GetDockPosition(0)) > DirectReach(system, h) + StepOutMargin))
            // With --fix guardsCome a dock in a sector without guards (Guarded) is taken first.
            .OrderBy(dock => Fix("guardsCome") && Guarded(system, system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0))) ? 1 : 0)
            // With --fix pounce a dock in the Bomber's own sector is taken first, so its guards leave it for the ship's dock.
            .ThenBy(dock => Fix("pounce") && system.HexGrid.GetSectorAtPosition(dock.GetDockPosition(0)) != bomber.m_sector ? 1 : 0)
            .ThenBy(dock => LogicVector2.distance(dock.GetDockPosition(0), ship.GetPosition()))
            .FirstOrDefault();
    }

    // The player's Bomber pounce (--fix pounce): a ship docked where a loaded Bomber fires at it (its target sector or one of
    // the six round it) starts Teleport onto the Bomber when the launcher is due within the charge-up, at least
    // PounceLeadTicks before the ship lands. The volley flies to the dock the ship leaves (a rocket flies to a fixed point),
    // and the ship lands with nearly the whole 20 s reload left. While guards of the Bomber's sector still sit within reach
    // of the landing, it lets up to PounceWaitVolleys volleys go by first: guards head for the dock of a player ship in
    // their sector (Guarded), away from the Bomber.
    private static readonly int PounceLeadTicks = TicksPerSecond;
    private const int PounceWaitVolleys = 2;
    private const int PounceVolleySeconds = 10;

    private static bool Pounce(LogicSolarSystem system, Pilot pilot, LogicCapitalShip bomber, LogicModule launcher, int tick)
    {
        LogicCapitalShip ship = pilot.Ship;
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        LogicSector centre = bomber.AIHandler is LogicBomberAIHandler handler ? handler.GetCenterSectorToFireAt() : bomber.m_sector;
        if (teleport == null || !teleport.CanBeActivated(ref error, ref param) || ship.DockedObjectID == -1 || centre == null || ship.m_sector == null
            || ship.m_sector.DistanceFrom(centre) > 1)
        {
            return false;
        }
        int prepTicks = teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel) * TicksPerSecond;
        int due = launcher.ActivateCooldownTimer;
        if (due <= 0 || due > prepTicks - PounceLeadTicks)
        {
            return false;
        }
        LogicStaticObject onTop = PursuitDock(system, ship, bomber);
        if (onTop == null || onTop.ObjectID == ship.DockedObjectID || !LogicCommandActivateModule.ValidateTarget(onTop, teleport, ship, ref error))
        {
            return false;
        }
        int staying = Cerberus(system).Count(h => h.m_sector == bomber.m_sector && h.AIHandler is LogicAIHandlerGuardSector
            && !h.GetWaypointTravelComponent().IsTravelling() && LogicVector2.distance(h.GetPosition(), onTop.GetDockPosition(0)) <= Reach(system, h) + StepOutMargin);
        if (staying > 0 && pilot.PounceWaits < PounceWaitVolleys)
        {
            if (tick - pilot.PounceWaitTick > PounceVolleySeconds * TicksPerSecond)
            {
                pilot.PounceWaits++;
                pilot.PounceWaitTick = tick;
                Log(tick, "   ", pilot, $"pounce: let the volley go by, {staying} guard(s) still by the Bomber");
            }
            return false;
        }
        if (!TryTeleport(system, ship, onTop, tick, pilot.Tag))
        {
            return false;
        }
        Log(tick, "   ", pilot, $"pounce: Teleport onto the Bomber at dock {onTop.ObjectID}, its launcher due in {due / (double)TicksPerSecond:0.0} s, {staying} guard(s) by it");
        pilot.PounceWaits = 0;
        return true;
    }

    // Reload ticks a Bomber must have left for the ship to go in on it: Teleport's charge-up when ready, else a flight of
    // FlightReloadSeconds, plus ReloadMarginSeconds to start killing it.
    private const int FlightReloadSeconds = 8;
    private const int ReloadMarginSeconds = 5;

    private static int ArrivalReloadTicks(LogicSolarSystem system, LogicCapitalShip ship)
    {
        LogicModule teleport = ship.GetTeleportModule();
        string error = null, param = null;
        int travel = teleport != null && teleport.CanBeActivated(ref error, ref param)
            ? teleport.m_data.GetSimpleActivationPrepInSeconds(system, teleport.ZeroBasedUpgradeLevel)
            : FlightReloadSeconds;
        return (travel + ReloadMarginSeconds) * TicksPerSecond;
    }

    // The ship a pilot's hunt step is after, or -1.
    private static int Quarry(LogicCapitalShip ship)
    {
        Step step = ActivePlan?.Pilots.FirstOrDefault(pilot => pilot.ShipId == ship.ObjectID)?.Step;
        return step?.Kind == "hunt" ? step.ShipId : -1;
    }

    // Whether the ship's pilot is working a planet sector: a target planet or one under a Destroyer.
    private static bool PlanetFight(LogicSolarSystem system, Plan plan, LogicCapitalShip ship)
    {
        Step step = plan?.Pilots.FirstOrDefault(pilot => pilot.ShipId == ship.ObjectID)?.Step;
        return step != null && step.Kind == "guards" && step.Sector.SortedPlanetsAndMoons.Count > 0;
    }

    // EMP first, then Alpha Shield, then Suspend, then everything else in slot order.
    private static int ControlOrder(LogicModule module) =>
        module == null ? 3 : module.m_data.IsEMP ? 0 : module.m_data.IsAlphaShield ? 1 : module.m_data.Name == "Suspend" ? 2 : 3;

    // With --fix stormsHarmless a Storm is no threat to a ship with a weapon slot free (FreeWeaponSlots): its darts, 250
    // HP each at 250 a second, are shot down before they land. It is one while every slot is held on other ships.
    private static bool HarmlessStorm(LogicCapitalShip ship, LogicCapitalShip hostile) =>
        Fix("stormsHarmless") && hostile.AIHandler is LogicStormAIHandler && FreeWeaponSlots(ship) > 0;

    // The reach that keeps a dock out of a ship's direct fire. With --fix bomberArea a Bomber has none: it fires its
    // rockets at its target sector and the six round it at any distance (LogicBomberAIHandler.UpdateFiring), not within
    // its launcher's range, and its rockets are left to the rocket rules (dodging, shooting them down, Shelled).
    private static int DirectReach(LogicSolarSystem system, LogicCapitalShip ship) =>
        Fix("bomberArea") && ship.AIHandler is { IsCerberusBomber: true } ? 0 : Reach(system, ship);

    // The longest reach of a ship's weapon modules.
    private static int Reach(LogicSolarSystem system, LogicCapitalShip ship) =>
        ship.ModuleSlots?.Where(slot => slot.SlotType == LogicModuleData.ModuleSlotType.Weapon && slot.Module != null)
            .Select(slot => LogicCombatComponent.GetWeaponRange(slot.Module, system)).DefaultIfEmpty(0).Max() ?? 0;

    // Where a drone is launched. "home" is the ship's own dock. "forward" is the dock nearest the enemy within the
    // drone's leash: a Repair Drone heals ships near it while it lives and, destroyed in combat, heals up to
    // OnDeathHealMaxShips ships within OnDeathHealRange by OnDeathHealAmount_Combat, so it goes as far forward as that
    // range allows (with a margin for docking spots) to draw fire and die near the ship; other drones go as far as the
    // ship's weapon range, so the ship can shoot what attacks them.
    private const int HealRangeMargin = 150;

    private static LogicGameObject ModuleTarget(LogicSolarSystem system, LogicCapitalShip ship, LogicModule module, List<LogicCapitalShip> hostiles, string place = "home")
    {
        int spawned = module.m_data.GetSpawnedShip(system.GetStarType());
        if (spawned != -1)
        {
            LogicStaticObject home = ship.DockedObjectID != -1
                ? system.GetStaticObjectByObjectId(ship.DockedObjectID)
                : system.GetClosestStaticObject<LogicStaticObject>(ship.GetPosition(), -2L, -1L);
            LogicCapitalShipData drone = LogicDataTables.Instance.m_lstShipData[spawned];
            // How far forward the drone may go: a drone with an on-death heal (Repair Drone) within that range of the
            // ship, any other within the ship's weapon range, so the ship can shoot what attacks it.
            int leash = drone.OnDeathHealRange > 0 ? drone.OnDeathHealRange - HealRangeMargin
                : LogicCombatComponent.GetWeaponRange(ship.GetWeaponModule(-1), system) - HealRangeMargin;
            if (place == "far")
            {
                return FarDock(system, ship, module, hostiles);
            }
            if (place == "fresh" && leash > 0 && ship.m_sector != null)
            {
                // Only enemies that outlive the drone's flight and kill under the ship's fire: one the ship kills within
                // FreshSurviveSeconds (a Ghost) leaves the drone to expire for its small heal.
                double ownDps = PerTargetDps(system, ship);
                List<LogicCapitalShip> fresh = system.SortedShips.Values
                    .Where(h => !h.IsPlayerShip() && LogicCombatManager.CheckCombatHostility(system, ship, h) && h.m_sector != null
                        && LogicSector.HexDistance(h.m_sector, ship.m_sector) <= 1 && h.GetCombatComponent()?.TargetIds?.Any(id => id >= 0) != true
                        && h.CurrentHP + Shield(h) >= ownDps * FreshSurviveSeconds && WeaponDps(system, h) > 0)
                    .ToList();
                return Docks(system)
                    .Where(dock => LogicVector2.distance(dock.GetDockPosition(0), ship.GetPosition()) <= leash)
                    .Select(dock => (Dock: dock, Gap: fresh.Where(h => LogicVector2.distance(dock.GetDockPosition(0), h.GetPosition()) <= Reach(system, h))
                        .Select(h => LogicVector2.distance(dock.GetDockPosition(0), h.GetPosition())).DefaultIfEmpty(int.MaxValue).Min()))
                    .Where(entry => entry.Gap < int.MaxValue)
                    .OrderBy(entry => entry.Gap)
                    .Select(entry => entry.Dock)
                    .FirstOrDefault();
            }
            if (place != "forward" || leash <= 0 || hostiles.Count == 0)
            {
                return home;
            }
            int NearestEnemy(LogicVector2 spot) => hostiles.Min(h => LogicVector2.distance(h.GetPosition(), spot));
            LogicStaticObject forward = Docks(system)
                .Where(dock => LogicVector2.distance(dock.GetDockPosition(0), ship.GetPosition()) <= leash)
                .OrderBy(dock => NearestEnemy(dock.GetDockPosition(0)))
                .FirstOrDefault();
            return forward != null && (home == null || NearestEnemy(forward.GetDockPosition(0)) < NearestEnemy(home.GetDockPosition(0))) ? forward : home;
        }
        return hostiles.OrderBy(h => LogicVector2.distanceSquared(ship.GetPosition(), h.GetPosition())).FirstOrDefault();
    }
}
