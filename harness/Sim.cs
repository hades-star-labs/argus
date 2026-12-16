using System.Collections.Concurrent;
using System.IO.Compression;
using System.Reflection;
using System.Text.Json;
using FlatBuffers;
using Logic;
using Logic.Utils;

// The simulator: a lab run (`run ... --orders <file>`) that also carries out orders from the simulator viewer
// (capture/viewer/sim.html), in the manner of the game's White Star time machine (LogicTimeMachine): the star is
// rebuilt from the start and each order runs at its tick. The orders file is JSON:
//   { "orders": [ { "id": "o1", "tick": 1800, "ship": 2, "kind": "move", "dock": 76 },
//                 { "id": "o2", "tick": 1810, "ship": 2, "kind": "module", "module": "Teleport", "dock": 80 },
//                 { "id": "o3", "tick": 1900, "ship": 1, "kind": "module", "module": "RemoteRepair", "target": 2 },
//                 { "id": "o4", "tick": 2000, "ship": 3, "kind": "cancel" },
//                 { "id": "o5", "tick": 2400, "ship": 1, "kind": "refresh" } ],
//     "takeovers": [ { "ship": 2, "tick": 1790 } ],
//     "checkpoints": [ 1900 ],
//     "horizon": 6000 }
// A module order names its target as a dock ("dock"), one of your Battleships ("target") or any ship by its object id
// ("targetId", a Cerberus ship for Bond). In a takeover (Takeover.cs) an order can instead fly another player's own
// ship, never a drone or a Cerberus ship: "ship": 0 with "shipId": <object id>. It runs as that ship's owner, so the
// game checks it as that player's command (RunCommand).
// Ships are numbered from 1 as the lab labels them (BS1, BS2, BS3). The scripted player flies each ship until it is
// taken over: at its takeover tick or its first order's tick, whichever comes first. Orders go through the game's own
// checks and execution (RunCommand); one the game refuses at its tick is reported refused and skipped, as the server
// skips it. Lines starting "sim " on standard output report the run to the viewer's server (sim_serve.py), and the
// replay is rewritten at each checkpoint and every SimWriteSeconds, so the viewer shows the star as it is computed.
// A run with a horizon (in ticks) stops there, writes its replay, reports "sim paused <seconds>" and waits on standard
// input for "extend <ticks>" (a later horizon) or "stop"; the star itself never ends but at a supernova, as in play.
// When the star ends the run reports "sim ended <seconds>" and waits the same way.
// "rewind <tick> <orders JSON>" on standard input changes the orders from that tick on; the orders come on the line
// because a file rewritten on the host can reach the container cut short (Docker Desktop's shared folders).
// While every Battleship is flown by orders (or lost), the run keeps a save of the star every SimSaveTicks, the
// game's own save (LogicSolarSystem.SaveToFB), as the server keeps a star for a player re-entering it. A rewind
// loads the latest save before the tick into a new star and plays on from there with the new orders, reporting "sim
// rewound <tick>". The scripted player's own state is in no save, so a rewind to a point where it still flew a ship
// is refused ("sim rewind refused <reason>") and the process ends; the server then starts the run again from 0:00.
internal static partial class Program
{
    private const int SimWriteSeconds = 30;

    private sealed class SimOrder
    {
        public string Id = "";
        public int Tick;
        public int Ship;
        public string Kind = "";
        public int Dock = -1;
        public string Module;
        // A ship target, numbered as Ship is.
        public int Target;
        // In a takeover, another player's ship by its object id, flown as its owner, in place of Ship.
        public int ShipId;
        // Any ship target by its object id, in place of Target.
        public int TargetId;
    }

    private sealed class SimScript
    {
        public readonly List<SimOrder> Orders = new List<SimOrder>();
        // Ship number to the tick its scripted player hands over.
        public readonly Dictionary<int, int> Takeovers = new Dictionary<int, int>();
        public readonly HashSet<int> Checkpoints = new HashSet<int>();
        public int Horizon = -1;
    }

    private static SimScript Sim;

    // LogicCommandRefreshQSShip prices the refresh from the player's account (its jump cost, GetCorpStarJumpCostForShip),
    // which the harness has none of; the hydrogen is the account's, so the command is built without it.
    private static readonly FieldInfo RefreshShipData = typeof(LogicCommandRefreshQSShip).GetField("m_shipDataIdx", BindingFlags.Instance | BindingFlags.NonPublic)
        ?? throw new MissingFieldException("LogicCommandRefreshQSShip.m_shipDataIdx");
    // When the Quantum Base was destroyed, or -1.
    private static int SimBaseDownTick = -1;

    // The orders file: orders by tick, and when the scripted player hands each ship over (its takeover, or its first
    // order, whichever comes first).
    private static SimScript ReadSimScript(string json, Options options)
    {
        SimScript script = new SimScript();
        using (JsonDocument document = JsonDocument.Parse(json))
        {
            JsonElement root = document.RootElement;
            if (root.TryGetProperty("orders", out JsonElement orders))
            {
                foreach (JsonElement entry in orders.EnumerateArray())
                {
                    script.Orders.Add(new SimOrder
                    {
                        Id = entry.GetProperty("id").GetString() ?? "",
                        Tick = Math.Max(1, entry.GetProperty("tick").GetInt32()),
                        Ship = entry.GetProperty("ship").GetInt32(),
                        Kind = entry.GetProperty("kind").GetString() ?? "",
                        Dock = entry.TryGetProperty("dock", out JsonElement dock) && dock.ValueKind == JsonValueKind.Number ? dock.GetInt32() : -1,
                        Module = entry.TryGetProperty("module", out JsonElement module) ? module.GetString() : null,
                        Target = entry.TryGetProperty("target", out JsonElement target) && target.ValueKind == JsonValueKind.Number ? target.GetInt32() : 0,
                        ShipId = entry.TryGetProperty("shipId", out JsonElement shipId) && shipId.ValueKind == JsonValueKind.Number ? shipId.GetInt32() : 0,
                        TargetId = entry.TryGetProperty("targetId", out JsonElement targetId) && targetId.ValueKind == JsonValueKind.Number ? targetId.GetInt32() : 0,
                    });
                }
            }
            if (root.TryGetProperty("takeovers", out JsonElement takeovers))
            {
                foreach (JsonElement entry in takeovers.EnumerateArray())
                {
                    script.Takeovers[entry.GetProperty("ship").GetInt32()] = Math.Max(1, entry.GetProperty("tick").GetInt32());
                }
            }
            if (root.TryGetProperty("horizon", out JsonElement horizon))
            {
                script.Horizon = horizon.GetInt32();
            }
            if (root.TryGetProperty("checkpoints", out JsonElement checkpoints))
            {
                foreach (JsonElement entry in checkpoints.EnumerateArray())
                {
                    script.Checkpoints.Add(entry.GetInt32());
                }
            }
        }
        foreach (SimOrder order in script.Orders)
        {
            script.Takeovers[order.Ship] = Math.Min(script.Takeovers.TryGetValue(order.Ship, out int at) ? at : int.MaxValue, order.Tick);
        }
        TakeoverOrderedShips = script.Orders.Where(order => order.ShipId != 0).Select(order => order.ShipId).ToHashSet();
        // In a Quantum Star, and in a takeover, every ship is flown by orders from the start (SimStart).
        if (options.QuantumBase != null || TakeoverRun)
        {
            script.Takeovers.Clear();
        }
        script.Orders.Sort((a, b) => a.Tick.CompareTo(b.Tick));
        return script;
    }

    // Reads the orders file and reports each Battleship's modules: which need a target, and what kind.
    private static void SimStart(LogicSolarSystem system, List<Pilot> pilots, Options options)
    {
        Sim = ReadSimScript(Stateless?.Json ?? File.ReadAllText(options.Orders), options);
        // The scripted player has no Quantum Star tactics, so there the ship is flown by orders from the start, before the
        // scripted player's first step; a takeover is yours from its moment.
        if (options.QuantumBase != null || TakeoverRun)
        {
            for (int number = 1; number <= pilots.Count; number++)
            {
                pilots[number - 1].Manual = true;
                pilots[number - 1].TakenOverTick = 0;
                Console.WriteLine($"sim takeover {number} {Clock(0)}");
            }
        }
        if (Stateless == null)
        {
            StartSimInput();
        }
        Console.WriteLine($"sim ships {SimShipsJson(system, pilots)}");
    }

    // Each Battleship's number, id and modules for the viewer: which need a target, and what kind.
    // In a takeover, every other player's ship follows with ship 0, as orders can fly any of them (ShipId).
    private static string SimShipsJson(LogicSolarSystem system, List<Pilot> pilots)
    {
        object Entry(int number, int id, LogicCapitalShip ship) => new
        {
            ship = number,
            id,
            modules = (ship?.ModuleSlots ?? new List<LogicModuleSlot>()).Where(slot => slot.Module != null).Select(slot => slot.Module).Select(module => new
            {
                name = module.m_data.Name,
                level = module.ZeroBasedUpgradeLevel + 1,
                activated = module.m_data.ActivationType != LogicModuleData.ModuleActivationType.Passive,
                // What the player picks, as the client asks for it (ModuleButton2.OnModuleButtonClicked): "ship" for
                // Bond and a transport's remote repair, "dock" for every other module that needs a target. Artifact
                // Boost takes a planet or a ship there and is offered as a dock.
                target = !module.NeedsTarget() ? null : module.m_data.PullShips || module.m_data.IsRemoteRepair() ? "ship" : "dock",
                range = module.NeedsTarget() && module.TargetMustBeInRange() ? module.m_data.GetEffectRadius(module.ZeroBasedUpgradeLevel, system, module.LightUpgradeLevel) : 0,
            }).ToList(),
        };
        List<object> ships = pilots.Select((pilot, index) => Entry(index + 1, pilot.ShipId, pilot.Ship)).ToList();
        if (TakeoverRun)
        {
            ships.AddRange(system.SortedShips.Values.Where(OtherPlayersShip).Select(ship => Entry(0, ship.ObjectID, ship)));
        }
        return JsonSerializer.Serialize(ships);
    }

    // Another player's own ship, which a takeover's orders may fly: not a drone, not yours, not Cerberus.
    private static bool OtherPlayersShip(LogicCapitalShip ship) =>
        ship.OwnerPlayerId != 0 && ship.OwnerPlayerId != PlayerId && !ship.GetCapitalShipData().IsDrone && !ship.PendingJump;

    // Before the scripted players act on this tick: hands ships over whose takeover is due, runs the orders due, and
    // writes the replay when a checkpoint or SimWriteSeconds comes round.
    private static void SimTick(LogicSolarSystem system, Plan plan, List<Pilot> pilots, Options options, int tick, int seed)
    {
        foreach ((int number, int at) in Sim.Takeovers)
        {
            if (at != tick || number < 1 || number > pilots.Count)
            {
                continue;
            }
            Pilot pilot = pilots[number - 1];
            if (pilot.Manual || !Alive(system, pilot))
            {
                continue;
            }
            pilot.Manual = true;
            pilot.TakenOverTick = tick;
            ReleaseWork(system, plan, pilot, tick);
            Console.WriteLine($"sim takeover {number} {Clock(tick)}");
            Log(tick, " ", pilot, "taken over by the simulator's orders");
            Replay?.Note(pilot.ShipId, "Taken over: flown by your orders from here");
        }
        foreach (SimOrder order in Sim.Orders.Where(order => order.Tick == tick))
        {
            string refusal;
            try
            {
                refusal = RunOrder(system, pilots, order, options);
            }
            catch (Exception error)
            {
                refusal = $"the order failed: {error.GetType().Name}: {error.Message}";
            }
            Console.WriteLine(refusal == null ? $"sim order {order.Id} ran {Clock(tick)}" : $"sim order {order.Id} refused {Clock(tick)}: {refusal}");
            if (Stateless != null)
            {
                StatelessResults.Add(new { id = order.Id, state = refusal == null ? "ran" : "refused", at = Clock(tick), reason = refusal });
            }
            int? noted = order.ShipId > 0 ? order.ShipId : order.Ship >= 1 && order.Ship <= pilots.Count ? pilots[order.Ship - 1].ShipId : null;
            if (noted != null)
            {
                Replay?.Note(noted, refusal == null ? $"Your order: {OrderText(system, pilots, order)}" : $"Your order refused: {OrderText(system, pilots, order)} ({refusal})");
            }
        }
        if (tick % TicksPerSecond == 0 && Stateless == null)
        {
            Console.WriteLine($"sim clock {tick / TicksPerSecond}");
        }
        if (QuantumBaseId >= 0 && SimBaseDownTick < 0 && system.GetStaticObjectByObjectId(QuantumBaseId) == null)
        {
            SimBaseDownTick = tick;
            Console.WriteLine($"sim base destroyed {Clock(tick)}");
            Replay?.Note(null, "The Quantum Base is destroyed");
        }
        if (Stateless != null)
        {
            StatelessKeep(system, tick);
            if (StatelessStop(tick) is string why)
            {
                StatelessFinish(system, pilots, tick, why);
            }
            return;
        }
        bool horizon = Sim.Horizon > 0 && tick >= Sim.Horizon;
        if (options.Replay != null && Replay != null && (horizon || Sim.Checkpoints.Contains(tick) || tick % (SimWriteSeconds * TicksPerSecond) == 0))
        {
            string partial = options.Replay + ".part";
            Replay.Write(partial, seed);
            File.Move(partial, options.Replay, overwrite: true);
            Console.WriteLine($"sim frames {tick / TicksPerSecond}");
        }
        if (horizon)
        {
            WaitAtHorizon(tick);
        }
    }

    // Lines from the server on standard input, read on a thread of their own so a running star takes a rewind between
    // ticks. "stop", or the input closing while the run waits, ends the process.
    private static readonly BlockingCollection<string> SimInput = new BlockingCollection<string>();
    // The tick a rewind asked for changes from, or -1, and its orders.
    private static int SimRewindTick = -1;
    private static string SimRewindOrders;

    private static void StartSimInput()
    {
        new Thread(() =>
        {
            for (string line = Console.ReadLine(); line != null; line = Console.ReadLine())
            {
                SimInput.Add(line.Trim());
            }
            SimInput.CompleteAdding();
        }) { IsBackground = true }.Start();
    }

    private static void TakeSimInput(string line)
    {
        string[] words = line.Split(' ', 3);
        if (line == "stop")
        {
            Environment.Exit(0);
        }
        if (words.Length == 2 && words[0] == "extend" && int.TryParse(words[1], out int later))
        {
            Sim.Horizon = Math.Max(Sim.Horizon, later);
        }
        if (words.Length == 3 && words[0] == "rewind" && int.TryParse(words[1], out int from))
        {
            SimRewindTick = SimRewindTick < 0 ? from : Math.Min(SimRewindTick, from);
            SimRewindOrders = words[2];
        }
    }

    // Takes what the server has sent without waiting.
    private static void PollSimInput()
    {
        while (SimInput.TryTake(out string line))
        {
            TakeSimInput(line);
        }
    }

    // Waits for a line from the server; false once the input has closed.
    private static bool WaitForSimInput()
    {
        if (!SimInput.TryTake(out string line, Timeout.Infinite))
        {
            return false;
        }
        TakeSimInput(line);
        return true;
    }

    // Waits on standard input for a later horizon, or a rewind.
    private static void WaitAtHorizon(int tick)
    {
        Console.WriteLine($"sim paused {tick / TicksPerSecond}");
        while (Sim.Horizon <= tick && SimRewindTick < 0)
        {
            if (!WaitForSimInput())
            {
                Environment.Exit(0);
            }
        }
        if (SimRewindTick < 0)
        {
            Console.WriteLine($"sim extended {Sim.Horizon / TicksPerSecond}");
        }
    }

    // After the star has ended: waits for a rewind; false when the input closes.
    private static bool WaitAtEnd(int tick)
    {
        Console.WriteLine($"sim ended {tick / TicksPerSecond}");
        while (SimRewindTick < 0)
        {
            if (!WaitForSimInput())
            {
                return false;
            }
        }
        return true;
    }

    // A save every SimSaveTicks, and one as soon as the run can be resumed; those older than SimDenseSeconds are thinned
    // to one every SimSparseTicks.
    private const int SimSaveTicks = 100;
    private const int SimDenseSeconds = 600;
    private const int SimSparseTicks = 1200;

    // The star at the end of one tick, gzipped, with what the run and its replay held then.
    private sealed class SimSave
    {
        public int Tick;
        public int Subtick;
        public byte[] Star;
        public ReplayRecorder.Mark Replay;
        public int DoneTick, ExplodedTick, StartClearedTick, BaseDownTick;
        public HashSet<int> Standing;
        public int CerberusLeft;
    }

    private static readonly List<SimSave> SimSaves = new List<SimSave>();

    // Whether nothing outside the star acts on it: every Battleship flown by orders or lost with no work left, and no
    // support wave (its Transports and Miners are the lab's to fly, SupportUpdate).
    private static bool SimResumable(LogicSolarSystem system, List<Pilot> pilots, bool supportWave) =>
        !supportWave && pilots.All(pilot => pilot.Manual || !Alive(system, pilot) && pilot.Step == null && pilot.Steps.Count == 0);

    private static void SimKeepSave(LogicSolarSystem system, Plan plan, List<Pilot> pilots, bool supportWave, int tick, HashSet<int> standing, int cerberusLeft)
    {
        if (tick % SimSaveTicks != 0 && SimSaves.Count > 0 || SimSaves.Count > 0 && SimSaves[^1].Tick >= tick || !SimResumable(system, pilots, supportWave))
        {
            return;
        }
        FlatBufferBuilder builder = new FlatBufferBuilder(65536);
        system.SaveToFB(builder, includeServerOnlyFields: true);
        FlatBufferHelper.GetArrayFromFB(builder, out byte[] saved);
        using MemoryStream packed = new MemoryStream();
        using (GZipStream zip = new GZipStream(packed, CompressionLevel.Fastest))
        {
            zip.Write(saved);
        }
        SimSaves.Add(new SimSave
        {
            Tick = tick,
            Subtick = system.CurrentSubtick,
            Star = packed.ToArray(),
            Replay = Replay?.Save(),
            DoneTick = plan.DoneTick,
            ExplodedTick = plan.ExplodedTick,
            StartClearedTick = plan.StartClearedTick,
            BaseDownTick = SimBaseDownTick,
            Standing = standing == null ? null : new HashSet<int>(standing),
            CerberusLeft = cerberusLeft,
        });
        SimSaves.RemoveAll(kept => kept.Tick < tick - SimDenseSeconds * TicksPerSecond && kept.Tick % SimSparseTicks != 0);
    }

    // Carries out a pending rewind: the new orders from the orders file, and when the run is already past the rewind's
    // tick, the latest save before it loaded into a new star, the way the game's time machine restores a star
    // (LogicTimeMachine.ReloadInitialState: the subtick is not in the save). False when it is refused.
    private static bool SimRewind(ref LogicSolarSystem system, ref int tick, ref HashSet<int> standing, ref int cerberusLeft, Plan plan, List<Pilot> pilots, Options options)
    {
        int from = SimRewindTick;
        SimRewindTick = -1;
        SimScript script = ReadSimScript(SimRewindOrders, options);
        if (from > tick)
        {
            Sim = script;
            Console.WriteLine($"sim rewound {tick}");
            return true;
        }
        SimSave save = SimSaves.LastOrDefault(kept => kept.Tick < from);
        if (save == null)
        {
            string flown = string.Join(", ", pilots.Where(pilot => !pilot.Manual || pilot.TakenOverTick >= from).Select(pilot => pilot.Tag.TrimEnd(':', ' ')));
            Console.WriteLine($"sim rewind refused the scripted player flies {(flown == "" ? "a ship" : flown)} at {Clock(from)}, and its state is in no save");
            return false;
        }
        using MemoryStream unpacked = new MemoryStream();
        using (GZipStream zip = new GZipStream(new MemoryStream(save.Star), CompressionMode.Decompress))
        {
            zip.CopyTo(unpacked);
        }
        LogicSolarSystem reloaded = new LogicSolarSystem(system.SolarSystemID);
        reloaded.LoadFromFB(new ByteBuffer(unpacked.ToArray()));
        reloaded.m_currentSubtick = save.Subtick;
        QuantumStarAfterLoad(reloaded);
        system = reloaded;
        tick = save.Tick;
        if (TakeoverRun)
        {
            DecodeTakeover(save.Subtick);
        }
        // A Battleship jumped in again after the save is not in it: the one there then flies again.
        if (system.IsCorpStar() && pilots.Count > 0 && system.GetCapitalShipByObjectId(pilots[0].ShipId) == null && YourBattleship(system) is LogicCapitalShip again)
        {
            pilots[0].Ship = again;
            pilots[0].ShipId = again.ObjectID;
            Console.WriteLine($"sim ships {SimShipsJson(system, pilots)}");
        }
        SimSaves.RemoveAll(kept => kept.Tick > save.Tick);
        foreach (Pilot pilot in pilots)
        {
            pilot.Ship = system.GetCapitalShipByObjectId(pilot.ShipId) ?? pilot.Ship;
        }
        plan.DoneTick = save.DoneTick;
        plan.ExplodedTick = save.ExplodedTick;
        plan.StartClearedTick = save.StartClearedTick;
        SimBaseDownTick = save.BaseDownTick;
        standing = save.Standing == null ? null : new HashSet<int>(save.Standing);
        cerberusLeft = save.CerberusLeft;
        if (save.Replay != null)
        {
            Replay?.Rewind(system, save.Replay);
        }
        Sim = script;
        Console.WriteLine($"sim rewound {tick}");
        for (int number = 1; number <= pilots.Count; number++)
        {
            if (pilots[number - 1].Manual && pilots[number - 1].TakenOverTick >= 0 && pilots[number - 1].TakenOverTick <= tick)
            {
                Console.WriteLine($"sim takeover {number} {Clock(pilots[number - 1].TakenOverTick)}");
            }
        }
        if (SimBaseDownTick >= 0)
        {
            Console.WriteLine($"sim base destroyed {Clock(SimBaseDownTick)}");
        }
        return true;
    }

    // A ship leaving the scripted player gives back what it was doing: the step ends, a target sector it was clearing
    // goes back to the plan, and its queued work is shared out again.
    private static void ReleaseWork(LogicSolarSystem system, Plan plan, Pilot pilot, int tick)
    {
        IEnumerable<Step> work = pilot.Step == null ? pilot.Steps : pilot.Steps.Prepend(pilot.Step);
        foreach (Step unfinished in work.ToList())
        {
            if (unfinished.Kind == "guards" && plan.TargetSectors.Contains(unfinished.Sector) && !plan.Remaining.Contains(unfinished.Sector))
            {
                plan.Remaining.Add(unfinished.Sector);
            }
            else if (unfinished.Kind == "hunt")
            {
                plan.Hunted.Remove(unfinished.ShipId);
            }
        }
        if (pilot.Step != null)
        {
            FinishStep(system, plan, pilot, tick, "handed over");
        }
        pilot.Steps.Clear();
        pilot.RouteSectors.Clear();
        pilot.DiveStage = 0;
    }

    // Runs one order through the game's command; the reason the game refuses it, or null when it ran.
    private static string RunOrder(LogicSolarSystem system, List<Pilot> pilots, SimOrder order, Options options)
    {
        LogicCapitalShip ship;
        if (order.ShipId > 0)
        {
            ship = system.GetCapitalShipByObjectId(order.ShipId);
            if (ship == null)
            {
                return order.Kind == "refresh" ? "only your own Battleship jumps in again after a loss" : "the ship is destroyed or has left the star";
            }
            if (!TakeoverRun || !OtherPlayersShip(ship))
            {
                return "only another player's own ship takes orders this way";
            }
        }
        else
        {
            if (order.Ship < 1 || order.Ship > pilots.Count)
            {
                return $"there is no BS{order.Ship}";
            }
            ship = system.GetCapitalShipByObjectId(pilots[order.Ship - 1].ShipId);
            if (ship == null && order.Kind == "refresh" && system.IsCorpStar())
            {
                return JumpInAgain(system, pilots, order.Ship, options);
            }
            if (ship == null)
            {
                return "the ship is destroyed";
            }
        }
        // The order runs as the ship's owner, so the game checks it as that player's command.
        long owner = ship.OwnerPlayerId;
        LogicStaticObject dock = order.Dock < 0 ? null : system.GetStaticObjectByObjectId(order.Dock);
        switch (order.Kind)
        {
            case "move":
            {
                if (dock == null)
                {
                    return $"dock {order.Dock} is gone";
                }
                // The order carries the hydrogen cost the client works out, which the game checks against its own; and it
                // runs only once the server has checked it against the player's account (IsValidCommandForPlayer), which
                // the harness has no account for.
                ship.IsRushActive(system, dock.ObjectID, out int discount);
                int cost = 0;
                LogicSetStaticObjectWaypointCommand.GetFuelCostFP3_FromEndOfRouteToNewWaypoint(ship, dock, 0, ref cost, discount);
                LogicSetStaticObjectWaypointCommand move = new LogicSetStaticObjectWaypointCommand(ship, dock, cost) { m_passedPlayerValidation = true };
                return RunCommand(system, move, owner) ? null : Reason(move.ErrorTID, MoveRefusal(system, ship, dock, cost, move));
            }
            case "depart":
            {
                LogicCommandFleetDepartNow depart = new LogicCommandFleetDepartNow(ship);
                return RunCommand(system, depart, owner) ? null : Reason(depart.ErrorTID, "the game refused: the ship is not waiting to depart");
            }
            case "refresh":
            {
                LogicCommandRefreshQSShip refresh = new LogicCommandRefreshQSShip { ShipId = ship.ObjectID };
                RefreshShipData.SetValue(refresh, ship.Data.DataIndex);
                return RunCommand(system, refresh, owner) ? null : Reason(refresh.ErrorTID, "the game refused the refresh");
            }
            case "cancel":
            {
                LogicCancelWaypointsCommand cancel = new LogicCancelWaypointsCommand(ship);
                return RunCommand(system, cancel, owner) ? null : Reason(cancel.ErrorTID, "the game refused to cancel the route");
            }
            case "module":
            {
                LogicModule module = ship.ModuleSlots.Select(slot => slot.Module).FirstOrDefault(m => m != null && m.m_data.Name == order.Module);
                if (module == null)
                {
                    return $"{order.Module} is not fitted";
                }
                string error = null, param = null;
                if (!module.CanBeActivated(ref error, ref param))
                {
                    return Reason(error, "not ready");
                }
                // The target is the ship the order names, else its dock. Whether it suits the module is the game's call
                // (ValidateTarget), as the server checks the target a client sends.
                LogicGameObject target = null;
                if (module.NeedsTarget())
                {
                    target = order.TargetId > 0 ? system.GetCapitalShipByObjectId(order.TargetId)
                        : order.Target > 0 ? order.Target <= pilots.Count ? system.GetCapitalShipByObjectId(pilots[order.Target - 1].ShipId) : null
                        : dock;
                    string targetError = null;
                    if (!LogicCommandActivateModule.ValidateTarget(target, module, ship, ref targetError))
                    {
                        return Reason(targetError, "the target is not valid");
                    }
                }
                LogicCommandActivateModule activate = new LogicCommandActivateModule(ship, module, target);
                return RunCommand(system, activate, owner) ? null : Reason(activate.ErrorTID, "the game refused the activation");
            }
            default:
                return $"unknown order {order.Kind}";
        }
    }

    // A destroyed Battleship's Refresh at gate jumps a new one in at its owner's gate, as a player jumps another in from
    // home: in play the server adds it there (LogicAddIncomingJumpFleetCommand, GetDockedObjectForIncomingFleet_CorpStar).
    // It has the fit and level the run started with, at full hull, and only one Battleship a player may be in the star.
    private static string JumpInAgain(LogicSolarSystem system, List<Pilot> pilots, int number, Options options)
    {
        Pilot pilot = pilots[number - 1];
        if (TrialStart == null || system.GetStaticObjectByObjectId(TrialStart.ObjectID) == null)
        {
            return "you have no gate to jump a new Battleship in at";
        }
        if (system.SortedShips.Values.Any(found => found.OwnerPlayerId == PlayerId && found.GetCapitalShipData() == LogicDataTables.Instance.GetBattleship() && !found.PendingJump))
        {
            return "you still have a Battleship in the star";
        }
        LogicCapitalShip ship = AddBattleship(system, TrialStart, options, 0, quiet: true, pilot.Loadout);
        pilot.Ship = ship;
        pilot.ShipId = ship.ObjectID;
        pilot.Current = ship.m_sector;
        Console.WriteLine($"sim ships {SimShipsJson(system, pilots)}");
        Replay?.Note(ship.ObjectID, "A new Battleship jumps in at your gate");
        return null;
    }

    // Why the game refused a move it gave no message for, from the checks LogicSetStaticObjectWaypointCommand makes
    // without one (IsValidCommandForSolarSystem, CheckValidity_WaypointIndependent).
    private static readonly FieldInfo MoveCachedCost = typeof(LogicSetStaticObjectWaypointCommand).GetField("m_cachedFuelCostFP3", BindingFlags.Instance | BindingFlags.NonPublic);

    private static string MoveRefusal(LogicSolarSystem system, LogicCapitalShip ship, LogicStaticObject dock, int cost, LogicSetStaticObjectWaypointCommand move)
    {
        LogicWaypointTravelComponent travel = ship.GetWaypointTravelComponent();
        if (ship.PendingJump)
        {
            return "the ship is jumping";
        }
        if (ship.GetModuleInPrep(onlyConsiderModsThatPreventMovement: true) is LogicModule charging)
        {
            return $"{charging.m_data.Name} is charging, and the ship cannot move until it fires";
        }
        if (travel.PulledByObjectId != -1)
        {
            return "the ship is being pulled";
        }
        if (dock.ObjectID == ship.DockedObjectID)
        {
            return "the ship is already docked there";
        }
        if (travel.m_waypoints.Count > 0 && travel.m_waypoints[^1].FinalWaypointObjectId == dock.ObjectID)
        {
            return "the ship is already on its way there";
        }
        if (!travel.HasRoomForMoreWaypoints())
        {
            return "the ship's route is full";
        }
        if (MoveCachedCost?.GetValue(move) is int checkedCost && checkedCost != cost)
        {
            return $"the game priced the move at {checkedCost} hydrogen (thousandths), not {cost}";
        }
        return "the game refused the move";
    }

    // The game's message for a refusal (a TID from the loc strings), else the fallback.
    private static string Reason(string tid, string fallback)
    {
        if (string.IsNullOrEmpty(tid))
        {
            return fallback;
        }
        string text = LogicDataTables.Instance.GetLocString(tid);
        return string.IsNullOrEmpty(text) || text == tid ? tid : text;
    }

    private static string OrderText(LogicSolarSystem system, List<Pilot> pilots, SimOrder order) => order.Kind switch
    {
        "move" => $"move to dock {order.Dock}",
        "cancel" => "cancel the route",
        "refresh" => "refresh at the gate",
        "depart" => "depart now",
        "module" => order.Dock >= 0 ? $"{order.Module} at dock {order.Dock}" : order.TargetId > 0 ? $"{order.Module} on ship {order.TargetId}" : order.Target > 0 ? $"{order.Module} on BS{order.Target}" : order.Module ?? "",
        _ => order.Kind,
    };
}
