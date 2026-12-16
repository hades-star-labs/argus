using System.Globalization;
using System.Text.Json;
using Logic;

// When the scripted player fires one module. "When" is the base condition:
//   contact   an enemy is in weapon range
//   enemy     an enemy is anywhere in the ship's sector
//   threat    an enemy is in weapon range and Strategy.Threat* says the moment is worth it
//   engage    an enemy is closing and none has the ship locked yet, or the hull is below HullBelow (for a drone
//             that should be what the enemies pick first)
//   deflect   (Decoy) in a planet fight, the damage its taunt is estimated to keep off the ship
//             (Program.DecoyDeflection) is at least LossAbove of full hull (25% when unset)
//   never     the player never fires it by hand (the game may still fire it, as Vengeance fires Alpha Shield)
// HullBelow and CrowdAtLeast narrow it further. AlsoWithHydra fires it anyway while a Hydra shares the sector and an
// enemy is in range (the Decoy's job against Hydras). AlsoOnWave fires it anyway as a scheduled wave lands within the
// module's radius in the sector the ship is clearing (Program.PendingWaves): Suspend is an aura, so ships that spawn
// inside it are weakened at once. AlsoOnBurst fires it anyway as 3 or more enemies arrive within its radius inside one
// second (a wave landing, the 5 Sentinels a dying Phoenix drops); EMP counts only ships it holds.
internal sealed class ModuleRule
{
    public string When = "contact";
    public double? HullBelow;
    public int? CrowdAtLeast;
    public bool AlsoWithHydra;
    public bool AlsoOnWave;
    public bool AlsoOnBurst;
    // Further conditions, all of which must hold when set:
    //   ShieldBelow    the regenerating shield is below this share of full
    //   CrowdRadius    "weapon" counts enemies within weapon range for CrowdAtLeast and threats; "module" within the
    //                  module's own effect radius (EMP 1,200, Suspend 2,400)
    //   QuietBeyond    no enemy between the module's radius and that radius plus this distance, so nothing outside
    //                  the effect reaches the ship soon (an EMP that silences every attacker lets the shield regenerate);
    //                  for EMP, nor a ship inside the radius that resists it (Program.Holds)
    //   HeavyNear      one of Strategy.ThreatShips is within weapon range
    //   PlanetOnly     only while the ship's step is a planet sector (a target planet or one under a Destroyer)
    // Place, for drones: "home" (the ship's own dock), "forward" (the dock nearest the enemy within the drone's
    // leash: a Repair Drone's on-death heal range, else the ship's weapon range) or "fresh" (the dock within the leash
    // nearest an enemy, in the ship's sector or the next, whose weapons have no target yet and reach that dock: a weapon
    // takes the nearest target when it needs one, so they shoot the drone; with no such dock the drone waits) or "far"
    // (for a Decoy: the dock in the ship's sector within launch range, out of the engaged enemies' reach of the ship and
    // farthest from it, so the guards that walk to it walk away from the ship).
    public double? ShieldBelow;
    public string CrowdRadius = "weapon";
    public int? QuietBeyond;
    public bool HeavyNear;
    public bool PlanetOnly;
    public string Place = "home";
    //   Heavy          replaces Strategy.ThreatShips for this rule's threats and HeavyNear, counted over its reach
    //   NotHeld        the crowd counts only enemies not disabled (by EMP)
    //   HeldAtLeast    at least this many disabled enemies within weapon range
    //   FreeAtMost     at most this many enemies not disabled within the rule's reach
    //   LockedAll      at least one enemy within weapon range, and every one of them has the ship among its targets
    //   LossAbove      the fight is set to cost at least this share of full hull, or some hull that leaves it below
    //                  Strategy.Hurt (Program.ProjectedHullLoss), so a module is kept for a bigger fight otherwise; a
    //                  fight set to cost no hull never fires it, however hurt the ship already is
    public List<string> Heavy;
    public bool NotHeld;
    public int? HeldAtLeast;
    public int? FreeAtMost;
    public bool LockedAll;
    public double? LossAbove;
}

// How one Battleship is played: a strategy file in strategies/, or the run's own flags when there is none.
// Strategies are data so that new ones can be written, varied and compared without changing the harness; every field
// here is a parameter such a search can change. A strategy belongs to a loadout: Loadout is the fit it was made for,
// Requires the modules it cannot be played without.
internal sealed class Strategy
{
    public string Name = "flags";
    public string Description = "";
    public List<(string Name, int Level)> Loadout;
    public List<string> Requires = new List<string>();

    // Fleet level, taken from the first ship's strategy: "all", "first" or "ignore" (see NextStep).
    public string Bombers;
    // Fleet level too: "planets" stops once the target planets are cleared; "star" then keeps sweeping every sector
    // that holds Cerberus until none are left and the server has no spawns still to come.
    public string Clear = "planets";
    // BomberCover: a free, fit ship docks in a Bomber's target sector next to a teammate's Destroyer fight, to draw the
    // Bomber's rockets off the teammate (Program.CoverNeed).
    public bool BomberCover;
    // The support wave (Program.SupportUpdate): Transports and Miners of SupportLevel with these fits, which jump in
    // once the mining sectors and the lower planets are clear and no Destroyer is left, to bring the artifacts home.
    public int Transports;
    public int Miners;
    public int SupportLevel = 6;
    public List<(string Name, int Level)> TransportModules = new List<(string Name, int Level)>();
    public List<(string Name, int Level)> MinerModules = new List<(string Name, int Level)>();

    // Movement and positioning.
    public string Approach = "planet";
    public int ChaseAfterSeconds = 5;
    public int DepartNowTicks = LogicTime.CONST_TicksPerSecond;
    public string Teleport = "chase";
    public bool KeepTeleportForDestroyers;
    // MeetWaves: during a sector fight, get into weapon range of a scheduled wave's spawn point as it lands, to fight
    // it before a Phoenix's area shield is up: by Teleport timed to arrive as it spawns when Teleport is ready, else by
    // flying there in the 20 s before.
    public bool MeetWaves;
    // DodgeRockets: move off a dock that rockets will hit when the ship cannot shoot them down first.
    public bool DodgeRockets;
    // RepairDive: the drone rush. With the hull low, teleport out of reach of a group in the step's sector, or the
    // nearest sector without a Bomber or Destroyer, launch Repair Drone at it and follow the drone in (Program.RepairDive).
    public bool RepairDive;
    // DrawBomberFire: a hunted Bomber is never landed on while loaded; the ship draws its volley from a dock with nothing
    // else in reach, then teleports or flies onto it while the launcher reloads (Program.DrawDock).
    public bool DrawBomberFire;
    // GhostEscape: a Ghost pack in reach while every weapon slot is held on other ships sends the ship by Teleport to a
    // dock out of every other enemy's reach, where its free weapons meet the Ghosts that follow.
    public bool GhostEscape;
    // RepairDiveBelow: the hull share a drone rush starts below; null uses the Repair Drone rule's HullBelow, else Hurt.
    public double? RepairDiveBelow;
    // DecoyPull: at a planet a Destroyer is docked at with a crowd of guards, teleport to the next sector, send the Decoy
    // to the far side of the Destroyer's sector to draw the guards, then go back for the Destroyer (Program.DecoyPull).
    public bool DecoyPull;

    // Recovery between fights: refill a regenerating shield to RecoverShield of full, and repair below Hurt.
    // RecoverRepairDrone launches Repair Drone at the quiet dock while hurt; with nothing to shoot it down there it only
    // heals its expiry amount.
    public bool Recover;
    public bool RecoverRepairDrone = true;
    public double RecoverShield = 0.8;
    public int RecoverSeconds = 60;
    public int QuietDistance = 3000;

    // Destroyers: "stay", "standoff", "skim" or "avoid"; TeleFinish teleports on as the last enemy, a Destroyer, dies.
    public string Destroyer = "stay";
    public bool TeleFinish;
    // DestroyerPass: at a planet a Destroyer is docked at, fly asteroid to asteroid past it inside weapon range and
    // outside its blast, holding in range by Teleport, instead of docking at the planet (Program.DestroyerPass).
    public bool DestroyerPass;

    // Planets: a ship is sent to a planet a Destroyer is docked at only with hull at or above this share.
    public double DefendHullAbove = 0.7;
    // EmpDestroyer fires EMP whenever a Destroyer docked at a planet is within its radius and not already disabled: a
    // planet takes no damage while its Destroyer is disabled (LogicDestroyerComponent.UpdateCountdown).
    public bool EmpDestroyer;

    // Retreat: during a fight, leave for a quiet free dock (by Teleport when ready) once the ship would die within this
    // many seconds at its recent rate of loss; null fights on.
    public double? RetreatSecondsLeft;
    // RetreatByEscape: the time left is judged at the faster of the window's rate and the last 1.5 s, against the
    // escape's own time (Teleport's charge-up when ready, else a flight out of range) plus a margin, when that is longer.
    public bool RetreatByEscape;
    // RetreatStepOut: Teleport charges where the ship stands, so a retreat first gets outside every Destroyer's blast
    // and the attackers' reach: it flies to the nearest such dock within 2,500 and teleports from there, else skims
    // towards a farther one and teleports as soon as it is out of reach (Program.StepOutDock).
    public bool RetreatStepOut;

    // Hull share that counts as hurt, and what makes a moment a threat for "threat" rules.
    public double Hurt = 0.5;
    public int ThreatCrowd = 3;
    public double ThreatHull = 0.5;
    public List<string> ThreatShips = new List<string> { "Colossus", "Phoenix", "Hydra", "Destroyer", "Interceptor" };

    // Module rules by game data name; Default covers any module without one.
    public Dictionary<string, ModuleRule> Modules = new Dictionary<string, ModuleRule>();
    public ModuleRule Default = new ModuleRule();

    // The player's rules: EMP, Alpha Shield and Suspend one at a time where overlapping would waste one, and no drone
    // but the exempt ones while a Hydra has the ship in reach.
    public bool StaggerControl = true;
    public List<string> HydraExempt = new List<string> { "DecoyDrone" };
    public bool HydraExemptTurrets = true;
    // HydraHoldSector widens the Hydra drone rule from a Hydra-family ship targeting the Battleship to one anywhere in
    // its sector: Hydralings spawn as a Hydra dies and each adds AddDPSPerTarget for every drone already out.
    public bool HydraHoldSector;
    // ReserveInHunts: during a Bomber hunt in a sector with no planet, EMP and Suspend fire only once the hull is below
    // Hurt, so they are kept for the planet the hunt clears the way to; a hunt in a planet sector is that planet's fight. Rocket hits make the fight-cost prediction spike in hunts, so the rule
    // goes by hull taken, not by prediction.
    public bool ReserveInHunts;

    public ModuleRule RuleFor(string module) => Modules.TryGetValue(module, out ModuleRule rule) ? rule : Default;

    // Plays (Program.RunPlays): each tick the ship goes to the heaviest play that wants it, while the module rules fire
    // alongside. A play part-way through (the drone rush, the Decoy pull) keeps the ship until a play heavier by
    // TakeoverMargin wants it, which cancels it. Plays of equal weight are tried in the order listed here.
    public static readonly IReadOnlyDictionary<string, double> DefaultPlayWeights = new Dictionary<string, double>
    {
        // Don't die: the ship would take damage it may not live through.
        ["supernovaExit"] = 100,
        ["blastStepOut"] = 100,
        ["retreat"] = 100,
        ["destroyerFinish"] = 100,
        ["dodgeRockets"] = 100,
        ["ghostEscape"] = 100,
        // Save a planet a Destroyer is docked at.
        ["decoyPull"] = 60,
        ["destroyerPriority"] = 60,
        // Heal.
        ["droneRush"] = 40,
        // Tactics.
        ["phoenixChase"] = 30,
        ["meetWaves"] = 30,
        // The step itself: reach its sector, chase, wait to recover.
        ["step"] = 10,
    };
    public Dictionary<string, double> PlayWeights = new Dictionary<string, double>(DefaultPlayWeights);
    public double TakeoverMargin = 10;

    // The behaviour the run's flags give, for runs without a strategy file.
    public static Strategy FromOptions(Options options)
    {
        string control = options.ModulesWhen == "threat" ? "threat" : "contact";
        return new Strategy
        {
            Bombers = options.Bombers,
            Approach = options.Approach,
            ChaseAfterSeconds = options.ChaseAfterSeconds,
            DepartNowTicks = options.DepartNowTicks,
            Teleport = options.Teleport,
            KeepTeleportForDestroyers = options.Destroyer == "avoid",
            Recover = options.Recover,
            Destroyer = options.Destroyer,
            TeleFinish = options.TeleFinish,
            Hurt = options.Hurt,
            ThreatHull = options.Hurt,
            Modules = new Dictionary<string, ModuleRule>
            {
                ["EMP"] = new ModuleRule { When = control },
                ["Suspend"] = new ModuleRule { When = control },
                ["AlphaShield"] = new ModuleRule { When = control },
                ["Barrier"] = new ModuleRule { When = control },
                ["RepairDrone"] = new ModuleRule { When = "enemy", HullBelow = options.Hurt },
                ["DecoyDrone"] = new ModuleRule { When = "enemy", HullBelow = options.Hurt, AlsoWithHydra = true },
                ["PassiveShield"] = new ModuleRule { When = "never" },
            },
        };
    }

    // A strategy file; fields it leaves out keep their defaults above.
    public static Strategy Load(string path)
    {
        using JsonDocument document = JsonDocument.Parse(File.ReadAllText(path), new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip });
        JsonElement root = document.RootElement;
        Strategy strategy = new Strategy { Name = Path.GetFileNameWithoutExtension(path) };
        string Text(JsonElement parent, string name, string fallback) => parent.TryGetProperty(name, out JsonElement value) ? value.GetString() : fallback;
        double Number(JsonElement parent, string name, double fallback) => parent.TryGetProperty(name, out JsonElement value) ? value.GetDouble() : fallback;
        bool Flag(JsonElement parent, string name, bool fallback) => parent.TryGetProperty(name, out JsonElement value) ? value.GetBoolean() : fallback;
        List<(string Name, int Level)> ModuleList(string text) => text?.Split(',', StringSplitOptions.RemoveEmptyEntries)
            .Select(item => item.Split(':')).Select(parts => (parts[0], int.Parse(parts[1], CultureInfo.InvariantCulture))).ToList();
        List<string> Names(JsonElement parent, string name, List<string> fallback) =>
            parent.TryGetProperty(name, out JsonElement value) ? value.EnumerateArray().Select(item => item.GetString()).ToList() : fallback;

        strategy.Description = Text(root, "description", "");
        if (root.TryGetProperty("loadout", out JsonElement loadout))
        {
            strategy.Loadout = loadout.GetProperty("modules").GetString().Split(',', StringSplitOptions.RemoveEmptyEntries)
                .Select(item => item.Split(':')).Select(parts => (parts[0], int.Parse(parts[1], CultureInfo.InvariantCulture))).ToList();
            strategy.Requires = Names(loadout, "requires", strategy.Requires);
        }
        if (root.TryGetProperty("fleet", out JsonElement fleet))
        {
            strategy.Bombers = Text(fleet, "bombers", null);
            strategy.Clear = Text(fleet, "clear", strategy.Clear);
            strategy.BomberCover = Flag(fleet, "bomberCover", strategy.BomberCover);
            strategy.Transports = (int)Number(fleet, "transports", strategy.Transports);
            strategy.Miners = (int)Number(fleet, "miners", strategy.Miners);
            strategy.SupportLevel = (int)Number(fleet, "supportLevel", strategy.SupportLevel);
            strategy.TransportModules = ModuleList(Text(fleet, "transportModules", null)) ?? strategy.TransportModules;
            strategy.MinerModules = ModuleList(Text(fleet, "minerModules", null)) ?? strategy.MinerModules;
        }
        if (root.TryGetProperty("movement", out JsonElement movement))
        {
            strategy.Approach = Text(movement, "approach", strategy.Approach);
            strategy.ChaseAfterSeconds = (int)Number(movement, "chaseAfterSeconds", strategy.ChaseAfterSeconds);
            double depart = Number(movement, "departNowSeconds", strategy.DepartNowTicks / (double)LogicTime.CONST_TicksPerSecond);
            strategy.DepartNowTicks = depart < 0 ? -1 : (int)(depart * LogicTime.CONST_TicksPerSecond);
            strategy.Teleport = Text(movement, "teleport", strategy.Teleport);
            strategy.KeepTeleportForDestroyers = Flag(movement, "keepTeleportForDestroyers", strategy.KeepTeleportForDestroyers);
            strategy.MeetWaves = Flag(movement, "meetWaves", strategy.MeetWaves);
            strategy.DodgeRockets = Flag(movement, "dodgeRockets", strategy.DodgeRockets);
            strategy.RepairDive = Flag(movement, "repairDive", strategy.RepairDive);
            strategy.DrawBomberFire = Flag(movement, "drawBomberFire", strategy.DrawBomberFire);
            strategy.GhostEscape = Flag(movement, "ghostEscape", strategy.GhostEscape);
            strategy.RepairDiveBelow = movement.TryGetProperty("repairDiveBelow", out JsonElement diveBelow) ? diveBelow.GetDouble() : strategy.RepairDiveBelow;
        }
        if (root.TryGetProperty("recover", out JsonElement recover) && recover.ValueKind == JsonValueKind.Object)
        {
            strategy.Recover = true;
            strategy.RecoverShield = Number(recover, "shieldShare", strategy.RecoverShield);
            strategy.RecoverSeconds = (int)Number(recover, "maxSeconds", strategy.RecoverSeconds);
            strategy.QuietDistance = (int)Number(recover, "quietDistance", strategy.QuietDistance);
            strategy.RecoverRepairDrone = Flag(recover, "repairDrone", strategy.RecoverRepairDrone);
        }
        if (root.TryGetProperty("destroyers", out JsonElement destroyers))
        {
            strategy.Destroyer = Text(destroyers, "tactic", strategy.Destroyer);
            strategy.TeleFinish = Flag(destroyers, "teleportFinish", strategy.TeleFinish);
            strategy.DecoyPull = Flag(destroyers, "decoyPull", strategy.DecoyPull);
            strategy.DestroyerPass = Flag(destroyers, "pass", strategy.DestroyerPass);
        }
        if (root.TryGetProperty("threat", out JsonElement threat))
        {
            strategy.ThreatCrowd = (int)Number(threat, "crowd", strategy.ThreatCrowd);
            strategy.ThreatHull = Number(threat, "hullBelow", strategy.ThreatHull);
            strategy.ThreatShips = Names(threat, "ships", strategy.ThreatShips);
        }
        strategy.Hurt = Number(root, "hurt", strategy.Hurt);
        if (root.TryGetProperty("planets", out JsonElement planets))
        {
            strategy.DefendHullAbove = Number(planets, "defendHullAbove", strategy.DefendHullAbove);
            strategy.EmpDestroyer = Flag(planets, "empDestroyer", strategy.EmpDestroyer);
        }
        if (root.TryGetProperty("retreat", out JsonElement retreat) && retreat.ValueKind == JsonValueKind.Object)
        {
            strategy.RetreatSecondsLeft = Number(retreat, "secondsLeft", 8);
            strategy.RetreatByEscape = Flag(retreat, "byEscape", false);
            strategy.RetreatStepOut = Flag(retreat, "stepOut", false);
        }
        if (root.TryGetProperty("rules", out JsonElement rules))
        {
            strategy.StaggerControl = Flag(rules, "staggerControl", strategy.StaggerControl);
            strategy.HydraExempt = Names(rules, "hydraExempt", strategy.HydraExempt);
            strategy.HydraExemptTurrets = Flag(rules, "hydraExemptTurrets", strategy.HydraExemptTurrets);
            strategy.HydraHoldSector = Flag(rules, "hydraHoldSector", strategy.HydraHoldSector);
            strategy.ReserveInHunts = Flag(rules, "reserveInHunts", strategy.ReserveInHunts);
        }
        if (root.TryGetProperty("plays", out JsonElement plays))
        {
            if (plays.TryGetProperty("weights", out JsonElement weights))
            {
                foreach (JsonProperty entry in weights.EnumerateObject())
                {
                    if (!DefaultPlayWeights.ContainsKey(entry.Name))
                    {
                        throw new InvalidDataException($"{path}: no play named {entry.Name}; plays are {string.Join(", ", DefaultPlayWeights.Keys)}");
                    }
                    strategy.PlayWeights[entry.Name] = entry.Value.GetDouble();
                }
            }
            strategy.TakeoverMargin = Number(plays, "takeoverMargin", strategy.TakeoverMargin);
        }
        if (root.TryGetProperty("modules", out JsonElement modules))
        {
            foreach (JsonProperty entry in modules.EnumerateObject())
            {
                JsonElement value = entry.Value;
                ModuleRule rule = new ModuleRule
                {
                    When = Text(value, "when", "contact"),
                    HullBelow = value.TryGetProperty("hullBelow", out JsonElement hull) ? hull.GetDouble() : null,
                    CrowdAtLeast = value.TryGetProperty("crowdAtLeast", out JsonElement crowd) ? crowd.GetInt32() : null,
                    AlsoWithHydra = Flag(value, "alsoWithHydra", false),
                    AlsoOnWave = Flag(value, "alsoOnWave", false),
                    AlsoOnBurst = Flag(value, "alsoOnBurst", false),
                    ShieldBelow = value.TryGetProperty("shieldBelow", out JsonElement shieldBelow) ? shieldBelow.GetDouble() : null,
                    CrowdRadius = Text(value, "crowdRadius", "weapon"),
                    QuietBeyond = value.TryGetProperty("quietBeyond", out JsonElement quiet) ? quiet.GetInt32() : null,
                    HeavyNear = Flag(value, "heavyNear", false),
                    PlanetOnly = Flag(value, "planetOnly", false),
                    Place = Text(value, "place", "home"),
                    Heavy = Names(value, "heavy", null),
                    NotHeld = Flag(value, "notHeld", false),
                    HeldAtLeast = value.TryGetProperty("heldAtLeast", out JsonElement held) ? held.GetInt32() : null,
                    FreeAtMost = value.TryGetProperty("freeAtMost", out JsonElement free) ? free.GetInt32() : null,
                    LockedAll = Flag(value, "lockedAll", false),
                    LossAbove = value.TryGetProperty("lossAbove", out JsonElement loss) ? loss.GetDouble() : null,
                };
                if (entry.Name == "*")
                {
                    strategy.Default = rule;
                }
                else
                {
                    strategy.Modules[entry.Name] = rule;
                }
            }
        }
        return strategy;
    }
}
