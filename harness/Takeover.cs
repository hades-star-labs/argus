using System.Reflection;
using System.IO.Compression;
using System.Text.Json;
using FlatBuffers;
using Logic;

// A takeover of a recorded star, for the simulator: `run ... --pack <folder>/pack.json --takeover <visit>:<seconds>
// [--base-weapons <base id>:<weapon>,<weapon>,<weapon>;...]`, from the capture's `rebuild --pack` (capture/Pack.cs).
// The latest save before the moment is loaded (the subtick is not in a save; LogicTimeMachine.ReloadInitialState sets
// it the same way) and the visit's recorded commands play up to the moment, so the star is the rebuild's own then. The
// run plays as the recording's own player (PlayerId), so the game's ownership checks, your gate and the base set
// against you (LogicCerberusStation.VulnerableToPlayer) are the real ones, and your Battleship is flown by the
// simulator's orders from the start. No recorded command runs after the moment but the server's replacement of the
// whole star at a Quantum Star's flare-up (LogicCommandServerReplaceSystemData), which still arrives at its tick: other
// players' ships stay where they are and do nothing. With --others-recorded, other players' own recorded commands run
// too, to the end of the visit, except for a ship the simulator's orders fly (TakeoverOrderedShips); the server's own
// commands (ships jumping in or out, the supernova) do not. Base weapons given are fitted at the moment, and again to any
// base the replacement brings, at the base's own weapon positions (GenerateCustomWeapons).
// A player ship leaving the star is only flagged by the game's logic (PendingJump): one destroyed in a corporation star
// waits to be sent home (DestroyedPendingJump, LogicCapitalShip's sanctuary branch), and one at a gate waits to jump.
// The server completes the jump, which takes the ship out of the star, so the run does that itself after each tick.
internal static partial class Program
{
    // True in a takeover run.
    private static bool TakeoverRun;
    private static byte[] TakeoverPacked = Array.Empty<byte>();
    private static List<LogicCommandManager.PendingCommand> TakeoverCommands = new List<LogicCommandManager.PendingCommand>();
    private static int TakeoverNext;
    private static bool TakeoverOthersRecorded;
    // The subtick the last flare-up replacement ran at, after which TakeoverAfterTick redoes the takeover's edits.
    private static int TakeoverReplacedAt = -1;
    // Other players' ships the simulator's orders fly (Sim.cs), whose recorded commands no longer run.
    internal static HashSet<int> TakeoverOrderedShips = new HashSet<int>();
    private static readonly Dictionary<int, List<LogicModuleData>> TakeoverBaseWeapons = new Dictionary<int, List<LogicModuleData>>();
    private static int TakeoverShipId = -1;
    private static string TakeoverLoadout;
    // Your Battleship's level, which a new one jumping in after a loss gets.
    private static int TakeoverLevel;
    // Your Battleship was not in the star at the moment, so one jumped in at your gate (the run notes it at its start).
    private static bool TakeoverJumpedIn;
    // Your Battleship was jumping out of the star at the moment (LogicCommandActivateStargate sets PendingJump, and only
    // the server's later command completes the jump); the takeover cancels the jump so the ship can be flown.
    private static bool TakeoverCancelledJump;
    // Other players' ships refitted at the takeover (--ship-loadouts), each known by its owner, kind and place among that
    // owner's ships of the kind, so it is found again after the flare-up's arrival builds every object anew.
    private sealed class ShipRefit
    {
        public long Owner;
        public LogicCapitalShipData Data;
        public int Place;
        public string Loadout;
    }
    private static readonly List<ShipRefit> TakeoverRefits = new List<ShipRefit>();
    // Other players' names to the anonymous names the simulator shows (--names), or null to keep the star's.
    private static Dictionary<string, string> TakeoverNames;
    private static readonly FieldInfo QuantumGates = typeof(LogicQuantumStarInstanceData).GetField("m_lstGates", BindingFlags.Instance | BindingFlags.NonPublic)
        ?? throw new MissingFieldException("LogicQuantumStarInstanceData.m_lstGates");

    private static List<LogicCommandManager.PendingCommand> UnpackCommands(byte[] packed)
    {
        LogicMessageScheduleCommands message = new LogicMessageScheduleCommands();
        using (BinaryReader reader = new BinaryReader(new MemoryStream(packed)))
        {
            message.Unpackage(reader);
        }
        return message.m_lstCommandsToSchedule;
    }

    // The flare-up replacements after the subtick, decoded afresh: a command that has run can carry what it worked out,
    // so a rewind never runs the same object twice.
    private static void DecodeTakeover(int afterSubtick)
    {
        TakeoverCommands = UnpackCommands(TakeoverPacked).Where(pending => pending.subtick > afterSubtick
            && (pending.cmd is LogicCommandServerReplaceSystemData || (TakeoverOthersRecorded && pending.cmd.m_playerId != 0 && pending.cmd.m_playerId != PlayerId))).ToList();
        TakeoverNext = 0;
        TakeoverReplacedAt = -1;
    }

    private static int TakeoverReplacementsLeft => TakeoverCommands.Skip(TakeoverNext).Count(pending => pending.cmd is LogicCommandServerReplaceSystemData);

    // The ship a recorded command flies, read as Replay.cs reads it (m_fleetId), or null for a command with none.
    private static int? CommandFleet(LogicCommand command)
    {
        for (Type type = command.GetType(); type != null && type != typeof(object); type = type.BaseType)
        {
            FieldInfo field = type.GetField("m_fleetId", BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly);
            if (field != null && field.GetValue(command) is int value)
            {
                return value;
            }
        }
        return null;
    }

    // Loads the star at the takeover moment and plays as the recording's player. Returns the star and, for the run's
    // targets, the sector of the base set against you.
    private static LogicSolarSystem PrepareTakeover(Options options, out List<LogicSector> targets)
    {
        string folder = Path.GetDirectoryName(options.Pack) ?? ".";
        using JsonDocument document = JsonDocument.Parse(File.ReadAllText(options.Pack));
        JsonElement root = document.RootElement;
        long starId = root.GetProperty("star").GetInt64();
        string[] at = options.Takeover.Split(':');
        int visitNumber = int.Parse(at[0]);
        double seconds = double.Parse(at[1], System.Globalization.CultureInfo.InvariantCulture);
        JsonElement visit = root.GetProperty("visits").EnumerateArray().FirstOrDefault(entry => entry.GetProperty("number").GetInt32() == visitNumber);
        if (visit.ValueKind != JsonValueKind.Object)
        {
            throw new ArgumentException($"the pack has no visit {visitNumber}");
        }
        int startSubtick = visit.GetProperty("startSubtick").GetInt32();
        int target = startSubtick + (int)Math.Round(seconds * TicksPerSecond);
        if (target > visit.GetProperty("lastCheckpoint").GetInt32())
        {
            throw new ArgumentException($"visit {visitNumber} was not recorded that far");
        }
        TakeoverPacked = File.ReadAllBytes(Path.Combine(folder, visit.GetProperty("commands").GetString() ?? ""));
        TakeoverNames = options.Names == null ? null : JsonSerializer.Deserialize<Dictionary<string, string>>(File.ReadAllText(options.Names));
        // A stateless run going on from a save it wrote earlier (Stateless.cs) has the takeover made already: the star,
        // the bases' weapons and your Battleship's fit are in the save, and the rest in the request's carry.
        bool resumed = Stateless?.Save != null;
        JsonElement save = visit.GetProperty("saves").EnumerateArray().Where(entry => entry.GetProperty("subtick").GetInt32() <= target).Last();
        LogicSolarSystem system;
        if (resumed)
        {
            system = LoadStatelessSave(starId);
        }
        else
        {
            using MemoryStream unpacked = new MemoryStream();
            using (GZipStream zip = new GZipStream(File.OpenRead(Path.Combine(folder, save.GetProperty("file").GetString() ?? "")), CompressionMode.Decompress))
            {
                zip.CopyTo(unpacked);
            }
            system = new LogicSolarSystem(starId);
            system.LoadFromFB(new ByteBuffer(unpacked.ToArray()));
            system.m_currentSubtick = save.GetProperty("subtick").GetInt32();

            // The visit's own commands up to the moment, queued a tick ahead as the server schedules them.
            List<LogicCommandManager.PendingCommand> recorded = UnpackCommands(TakeoverPacked);
            int next = recorded.FindIndex(pending => pending.subtick > system.CurrentSubtick);
            for (next = next < 0 ? recorded.Count : next; system.CurrentSubtick < target;)
            {
                for (; next < recorded.Count && recorded[next].subtick == system.CurrentSubtick + 1; next++)
                {
                    system.CommandManager.ScheduleCommand(recorded[next].cmd, recorded[next].subtick);
                }
                system.Tick();
            }
        }
        PlayerId = root.GetProperty("localPlayer").GetInt64();
        TakeoverOthersRecorded = options.OthersRecorded;
        DecodeTakeover(system.CurrentSubtick);

        AnonymiseStar(system);
        // A stateless run going on from a save has the refits in it already; it needs them only for a flare-up still to
        // come, and a ship missing from the save was rebuilt by one that has come.
        foreach (string entry in (options.ShipLoadouts ?? "").Split(';', StringSplitOptions.RemoveEmptyEntries))
        {
            string[] parts = entry.Split('=', 2);
            LogicCapitalShip other = system.GetCapitalShipByObjectId(int.Parse(parts[0]));
            if (other == null || !OtherPlayersShip(other))
            {
                if (resumed)
                {
                    continue;
                }
                throw new ArgumentException($"ship {parts[0]} is not another player's ship in the star at the takeover");
            }
            TakeoverRefits.Add(new ShipRefit { Owner = other.OwnerPlayerId, Data = other.GetCapitalShipData(), Place = Array.IndexOf(OwnersShips(system, other.OwnerPlayerId, other.GetCapitalShipData()), other), Loadout = parts[1] });
            if (!resumed)
            {
                Refit(other, parts[1]);
            }
        }
        options.Ships = 1;
        foreach (string entry in (options.BaseWeapons ?? "").Split(';', StringSplitOptions.RemoveEmptyEntries))
        {
            string[] parts = entry.Split(':');
            TakeoverBaseWeapons[int.Parse(parts[0])] = parts[1].Split(',', StringSplitOptions.RemoveEmptyEntries)
                .Select(name => LogicDataTables.Instance.GetModuleByName(name) ?? throw new ArgumentException($"no module named {name}")).ToList();
        }
        if (!resumed)
        {
            FitTakeoverBaseWeapons(system);
        }
        LogicQuantumStarInstanceData quantum = system.QuantumStar;
        if (quantum?.CachedGatesByOwnerPlayerID != null && quantum.CachedGatesByOwnerPlayerID.TryGetValue(PlayerId, out LogicQuantumStarIncomingGate gate))
        {
            TrialStart = system.SortedStaticObjects.Values.FirstOrDefault(item => quantum.CachedGatesByObjectID.TryGetValue(item.ObjectID, out LogicQuantumStarIncomingGate found) && found == gate);
        }
        LogicCapitalShip ship = YourBattleship(system);
        if (resumed)
        {
            TakeoverLoadout = Stateless.CarryLoadout;
            TakeoverLevel = options.BattleshipLevel = Stateless.CarryLevel;
            TakeoverShipId = ship == null || ship.DestroyedPendingJump ? -1 : ship.ObjectID;
            TrialStart ??= ship == null ? null : system.GetStaticObjectByObjectId(ship.DockedObjectID);
            TrialStart ??= system.SortedStaticObjects.Values.First();
            QuantumBaseId = system.SortedStaticObjects.Values.OfType<LogicCerberusStation>().FirstOrDefault(station => station.VulnerableToPlayer?.PlayerID == PlayerId)?.ObjectID ?? -1;
            Console.WriteLine($"going on from the save at subtick {system.CurrentSubtick} ({Clock(Stateless.From)} after the takeover); "
                + $"{TakeoverReplacementsLeft} flare-up replacement{(TakeoverReplacementsLeft == 1 ? "" : "s")} still to come; "
                + $"{(TakeoverShipId < 0 ? "no Battleship of yours in the star" : $"your Battleship is {TakeoverShipId}")}");
            TakeoverRun = true;
            targets = new List<LogicSector>();
            return system;
        }
        TakeoverLoadout = options.Loadout ?? (ship == null || ship.DestroyedPendingJump ? options.SpawnLoadout : null);
        if (ship == null || ship.DestroyedPendingJump)
        {
            // Not in the star then (or destroyed): with a fit to give it (the page sends one when you fly it), one jumps in
            // at your gate, as Refresh at gate brings one after a loss; without, the run flies other players' ships alone.
            ship = null;
            if (TakeoverLoadout != null)
            {
                if (TrialStart == null)
                {
                    throw new ArgumentException($"your Battleship is not in the star {seconds:0.#} s into visit {visitNumber}, and you have no gate there");
                }
                ship = AddBattleship(system, TrialStart, options, 0, quiet: true, new List<(string Name, int Level)>());
                TakeoverJumpedIn = true;
                Console.WriteLine($"your Battleship is not in the star then; a new one jumps in at your gate");
            }
            else
            {
                Console.WriteLine("your Battleship is not in the star then, and none jumps in");
            }
        }
        else
        {
            options.BattleshipLevel = ship.ShipUpgradeLevel + 1;
        }
        TakeoverShipId = ship?.ObjectID ?? -1;
        TakeoverLevel = options.BattleshipLevel;
        if (ship != null && TakeoverLoadout != null)
        {
            Refit(ship, TakeoverLoadout);
        }
        if (ship?.PendingJump == true)
        {
            ship.PendingJump = false;
            TakeoverCancelledJump = true;
            Console.WriteLine("your Battleship was jumping out; the takeover cancels the jump");
        }

        TrialStart ??= (ship == null ? null : system.GetStaticObjectByObjectId(ship.DockedObjectID)) ?? system.SortedStaticObjects.Values.First();
        LogicCerberusStation yourBase = system.SortedStaticObjects.Values.OfType<LogicCerberusStation>().FirstOrDefault(station => station.VulnerableToPlayer?.PlayerID == PlayerId);
        QuantumBaseId = yourBase?.ObjectID ?? -1;
        LogicSector baseSector = yourBase == null ? null : system.HexGrid.GetSectorAtPosition(yourBase.GetPosition());
        LogicSector gateSector = system.HexGrid.GetSectorAtPosition(TrialStart.GetPosition());
        Console.WriteLine($"taken over {seconds:0.##} s into visit {visitNumber} (subtick {system.CurrentSubtick}, from the save at {save.GetProperty("seconds").GetInt32()} s); "
            + $"{TakeoverReplacementsLeft} flare-up replacement{(TakeoverReplacementsLeft == 1 ? "" : "s")} still to come");
        Console.WriteLine($"your gate: dock {TrialStart.ObjectID} in ({gateSector?.q},{gateSector?.r}); "
            + $"your base: {(yourBase == null ? "none set against you" : $"dock {yourBase.ObjectID} in ({baseSector?.q},{baseSector?.r}), {yourBase.Data?.Name}")}; "
            + $"{system.SortedStaticObjects.Values.OfType<LogicCerberusStation>().Count()} bases; "
            + $"{system.SortedShips.Values.Count(found => found.OwnerPlayerId != 0 && found.OwnerPlayerId != PlayerId)} other players' ships, "
            + (TakeoverOthersRecorded ? $"following their recorded commands ({TakeoverCommands.Count - TakeoverReplacementsLeft} to the visit's end)" : "idle from here"));
        TakeoverRun = true;
        targets = baseSector == null ? new List<LogicSector>() : new List<LogicSector> { baseSector };
        return system;
    }

    // Other players' names in the star made the simulator's anonymous ones (TakeoverNames; a name missing from the map
    // becomes "Unrecorded player"), and every corporation's name "Corporation", everywhere the star's save holds them:
    // its players, the player each Quantum Base is set against, each member gate's linked player, the Quantum Star's
    // replays (with their descriptions) and the star's log. Other players' own names for their ships are cleared, and so
    // are the names given to the star and its objects (the star's generated name, and any a player chose), which could
    // tie it to its corporation. A save a stateless run gives out then carries none of them. Your own name stays. Player,
    // corporation and home star ids stay too: so the saves stay private. It runs
    // when the star loads, after each flare-up's arrival (which brings the server's names back) and before each save
    // (Stateless.cs); not every tick, as walking the star's log takes far longer than the tick itself.
    private static void AnonymiseStar(LogicSolarSystem system)
    {
        if (TakeoverNames == null)
        {
            return;
        }
        void Rename(LogicPlayerInfo info)
        {
            if (info == null)
            {
                return;
            }
            if (info.PlayerID != PlayerId && !TakeoverNames.ContainsValue(info.PlayerName))
            {
                info.PlayerName = TakeoverNames.TryGetValue(info.PlayerName, out string shown) ? shown : "Unrecorded player";
            }
            info.AllianceName = string.IsNullOrEmpty(info.AllianceName) ? string.Empty : "Corporation";
        }
        foreach (LogicPlayerInfo info in system.m_lstAllPlayersInThisSystem.Values)
        {
            Rename(info);
        }
        foreach (LogicCerberusStation station in system.SortedStaticObjects.Values.OfType<LogicCerberusStation>())
        {
            Rename(station.VulnerableToPlayer);
        }
        foreach (LogicCapitalShip ship in system.SortedShips.Values.Where(ship => ship.OwnerPlayerId != 0 && ship.OwnerPlayerId != PlayerId))
        {
            ship.FleetName = string.Empty;
        }
        foreach (LogicStaticObject item in system.SortedStaticObjects.Values)
        {
            item.m_customName = string.Empty;
        }
        if (system.QuantumStar is LogicQuantumStarInstanceData quantum)
        {
            foreach (LogicQuantumStarIncomingGate gate in QuantumGates.GetValue(quantum) as List<LogicQuantumStarIncomingGate> ?? new List<LogicQuantumStarIncomingGate>())
            {
                Rename(gate.Member);
            }
            foreach (LogicQSReplayInfo replay in quantum.Replays.Values)
            {
                Rename(replay.PlayerInfo);
                replay.Description = string.Empty;
            }
        }
        foreach (LogicStarSystemLogEntry entry in system.SystemLog)
        {
            Rename(entry.PlayerInfo);
            Rename(entry.PlayerInfo2);
        }
    }

    // A ship refitted at the takeover, in place (LogicCapitalShip.ReplaceModule, which keeps a slot's type): your
    // Battleship from your stored modules, or another player's ship, as the simulator offers them while it has not engaged.
    private static void Refit(LogicCapitalShip ship, string loadout)
    {
        MethodInfo replaceModule = Internal("ReplaceModule");
        MethodInfo onModulesChanged = Internal("OnModulesChanged");
        foreach (string entry in loadout.Split(',', StringSplitOptions.RemoveEmptyEntries))
        {
            string[] parts = entry.Split(':');
            int slot = int.Parse(parts[0]);
            if (slot < 0 || slot >= ship.ModuleSlots.Count)
            {
                throw new ArgumentException($"ship {ship.ObjectID} has no slot {slot + 1}");
            }
            if (parts[1] == "")
            {
                ship.ModuleSlots[slot].Module = null;
                continue;
            }
            LogicModuleData data = LogicDataTables.Instance.GetModuleByName(parts[1]) ?? throw new ArgumentException($"no module named {parts[1]}");
            if (replaceModule.Invoke(ship, new object[] { data, Math.Min(int.Parse(parts[2]), data.NumLevels) - 1, slot, -1, -1 }) == null)
            {
                throw new ArgumentException($"{parts[1]} does not fit slot {slot + 1} ({ship.ModuleSlots[slot].SlotType})");
            }
        }
        onModulesChanged.Invoke(ship, null);
        Console.WriteLine($"{(ship.OwnerPlayerId == PlayerId ? "your Battleship" : $"ship {ship.ObjectID}")} refitted: {string.Join(", ", ship.ModuleSlots.Select(slot => slot.Module == null ? "empty" : $"{slot.Module.m_data.Name} {slot.Module.ZeroBasedUpgradeLevel + 1}"))}");
    }

    private static LogicCapitalShip[] OwnersShips(LogicSolarSystem system, long owner, LogicCapitalShipData data) =>
        system.SortedShips.Values.Where(ship => ship.OwnerPlayerId == owner && ship.GetCapitalShipData() == data && !ship.PendingJump).OrderBy(ship => ship.ObjectID).ToArray();

    private static LogicCapitalShip YourBattleship(LogicSolarSystem system) =>
        system.SortedShips.Values.FirstOrDefault(found => found.OwnerPlayerId == PlayerId && found.GetCapitalShipData() == LogicDataTables.Instance.GetBattleship() && !found.DestroyedPendingJump)
        ?? system.SortedShips.Values.FirstOrDefault(found => found.OwnerPlayerId == PlayerId && found.GetCapitalShipData() == LogicDataTables.Instance.GetBattleship());

    private static void FitTakeoverBaseWeapons(LogicSolarSystem system)
    {
        foreach ((int id, List<LogicModuleData> weapons) in TakeoverBaseWeapons)
        {
            if (system.GetStaticObjectByObjectId(id) is not LogicCerberusStation station)
            {
                continue;
            }
            List<LogicVector2> positions = station.m_lstCustomWeaponPositions ?? new List<LogicVector2>();
            station.GenerateCustomWeapons(weapons, weapons.Select(_ => 0).ToList(),
                weapons.Select((_, index) => index < positions.Count ? positions[index] : new LogicVector2(0, 0)).ToList());
        }
    }

    // Your Battleship as the takeover's one pilot, flown by the simulator's orders.
    private static Pilot TakeoverPilot(LogicSolarSystem system, Strategy strategy)
    {
        LogicCapitalShip ship = system.GetCapitalShipByObjectId(TakeoverShipId);
        if (ship == null)
        {
            // Not in the star: lost before a stateless run went on from its save (the carry has the fit Refresh at gate
            // brings back), or absent at the takeover with no fit sent for one to jump in.
            Console.WriteLine("your Battleship: none in the star until Refresh at gate brings one");
            return new Pilot { ShipId = -1, Strategy = strategy, Loadout = Stateless?.CarryModules ?? new List<(string Name, int Level)>() };
        }
        List<(string Name, int Level)> loadout = ship.ModuleSlots.Where(slot => slot.Module != null).Select(slot => (slot.Module.m_data.Name, slot.Module.ZeroBasedUpgradeLevel + 1)).ToList();
        Console.WriteLine($"your Battleship {ship.ShipUpgradeLevel + 1}: dock {ship.DockedObjectID}, hull {ship.CurrentHP}/{ship.MaxHP}, modules {string.Join(", ", loadout.Select(m => $"{m.Name} {m.Level}"))}");
        return new Pilot { Ship = ship, ShipId = ship.ObjectID, Current = ship.m_sector, Strategy = strategy, Loadout = loadout };
    }

    // Before each tick: a flare-up replacement due on the coming subtick goes to the game's queue, and with
    // --others-recorded another player's recorded command, unless it flies a ship the simulator's orders fly.
    private static void TakeoverTick(LogicSolarSystem system)
    {
        if (TakeoverJumpedIn)
        {
            Replay?.Note(TakeoverShipId, "Your Battleship was not in the star; a new one jumps in at your gate");
            TakeoverJumpedIn = false;
        }
        if (TakeoverCancelledJump)
        {
            Replay?.Note(TakeoverShipId, "Your Battleship was jumping out of the star; the takeover cancels the jump");
            TakeoverCancelledJump = false;
        }
        for (; TakeoverNext < TakeoverCommands.Count && TakeoverCommands[TakeoverNext].subtick <= system.CurrentSubtick + 1; TakeoverNext++)
        {
            LogicCommandManager.PendingCommand pending = TakeoverCommands[TakeoverNext];
            if (pending.subtick != system.CurrentSubtick + 1)
            {
                continue;
            }
            if (pending.cmd is LogicCommandServerReplaceSystemData)
            {
                system.CommandManager.ScheduleCommand(pending.cmd, pending.subtick);
                TakeoverReplacedAt = pending.subtick;
                Replay?.Note(null, "The flare-up arrives: the server replaces the star, as recorded");
            }
            else if (!(CommandFleet(pending.cmd) is int fleet && TakeoverOrderedShips.Contains(fleet)))
            {
                system.CommandManager.ScheduleCommand(pending.cmd, pending.subtick);
            }
        }
    }

    // After each tick, before the replay samples it: after a replacement, the edited bases get their weapons again and
    // your Battleship is found again, since the replacement builds every object anew.
    private static void TakeoverAfterTick(LogicSolarSystem system, List<Pilot> pilots)
    {
        foreach (LogicCapitalShip leaving in system.SortedShips.Values.Where(found => found.PendingJump && found.OwnerPlayerId != 0).ToList())
        {
            system.RemoveFleet(leaving, false, false, true);
        }
        if (TakeoverReplacedAt != system.CurrentSubtick)
        {
            return;
        }
        AnonymiseStar(system);
        FitTakeoverBaseWeapons(system);
        foreach (ShipRefit refit in TakeoverRefits)
        {
            LogicCapitalShip[] ships = OwnersShips(system, refit.Owner, refit.Data);
            if (refit.Place >= 0 && refit.Place < ships.Length)
            {
                Refit(ships[refit.Place], refit.Loadout);
            }
        }
        if (YourBattleship(system) is LogicCapitalShip ship && pilots.Count > 0)
        {
            if (TakeoverLoadout != null)
            {
                Refit(ship, TakeoverLoadout);
            }
            pilots[0].Ship = ship;
            pilots[0].ShipId = ship.ObjectID;
            Console.WriteLine($"sim ships {SimShipsJson(system, pilots)}");
        }
        LogicCerberusStation yourBase = system.SortedStaticObjects.Values.OfType<LogicCerberusStation>().FirstOrDefault(station => station.VulnerableToPlayer?.PlayerID == PlayerId);
        QuantumBaseId = yourBase?.ObjectID ?? QuantumBaseId;
    }
}
