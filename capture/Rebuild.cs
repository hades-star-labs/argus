using System.Text.Json;
using FlatBuffers;
using Logic;
using Logic.Utils;

// Rebuilds one star's match from a recorded session the way the client plays it live: the star's first snapshot
// (LogicMessageSolarSystemData, set up as LogicMessageSolarSystemDataHandler does), then every command the server
// confirmed for it afterwards (LogicMessageScheduleCommands) at its subtick, ticking the game's own logic up to the
// last checkpoint the server sent for the star. Each command is checked with IsValidCommandForSolarSystem just before
// it runs. Writes rebuild-<star id>.json:
// the commands and whether each ran, every ship lost (when, its last hull, the last player to damage it), each
// player Battleship's hull every 5 seconds, and what is left at the end. Also writes replay-<star id>.json for the
// replay viewer (ReplayRecorder), and for the local player's home star shipments-<star id>.json (ShipmentRecorder) and
// home-<star id>.json for the home star viewer (HomeView).
//
// The real client sent its own checksum of the star (LogicMessageValidateClientTurn: CalculateChecksum() at
// CurrentSubtick, from ClientApplication.ValidateChecksumWithServer). The rebuild computes the same checksum at each
// of those ticks; every one matching means the rebuilt match is the one the client played, rejected commands included,
// since the game skips a command that is invalid when its tick comes (LogicCommandManager.ExecuteCommand).
// The star's listener, as the client always has one (ClientSolarSystem): the logic takes some paths only with one, such
// as LogicCerberusStation.DestroyObject turning an artifact Quantum at each member gate when a Quantum Star base falls.
// It keeps the base class's defaults, which the client's overrides change only for its own drawing, and passes the
// effects the replay draws to the recorder.
internal sealed class RebuildListener : LogicSolarSystemListener
{
    public ReplayRecorder Replay;

    public override void PlayQSBaseDestroyedEffectAtPosition(LogicVector2 basePosition, LogicStaticObject receivingGate)
    {
        Replay?.QSBaseDestroyed(basePosition, receivingGate);
    }
}

internal static class Rebuild
{
    // One stay of the client in the star: the snapshot it got on arriving, and what it received until it left. The
    // client only receives a star's commands, checkpoints and checksum requests while it is in that star, so each
    // visit is rebuilt from its own snapshot.
    internal sealed class Visit
    {
        public LogicMessageSolarSystemData Snapshot;
        public readonly List<LogicCommandManager.PendingCommand> Commands = new List<LogicCommandManager.PendingCommand>();
        public readonly SortedDictionary<int, int> ClientChecksums = new SortedDictionary<int, int>();
        public int LastCheckpoint;
        // The local player's credits and hydrogen from arriving until a snapshot of another star shows the client left.
        public double ArrivalSeconds;
        public bool Present;
        public readonly List<PlayerReading> PlayerReadings = new List<PlayerReading>();
        // The session's player record, shared by its visits: once ReadVisits is done, as the session's last message
        // left it.
        public PlayerRecord Player;
        // When the visit's last message arrived, in seconds of the session.
        public double LastSeconds;
    }

    // reloadAt: seconds into each visit at which the star is reloaded from its own save (Reload), to check a save carries
    // everything the rest of the match needs; the client checksums after it then say whether it does. Such a run writes
    // no files.
    // pack: also saves the star through every visit for the simulator's takeover (PackWriter).
    // Returns, for each visit in order, whether the client's checksums all matched the rebuild: null when none fell inside
    // the rebuilt ticks, such as a session whose client sent none.
    public static List<bool?> Run(string sessionFolder, long starId, double? reloadAt = null, PackWriter pack = null)
    {
        (List<Visit> visits, long localPlayerId) = ReadVisits(sessionFolder, starId);
        List<bool?> matched = new List<bool?>();
        if (visits.Count == 0)
        {
            Console.WriteLine($"no snapshot of star {starId} in this session");
            return matched;
        }
        for (int i = 0; i < visits.Count; i++)
        {
            matched.Add(RunVisit(sessionFolder, starId, visits[i], i + 1, visits.Count == 1 ? "" : $"-{i + 1}", localPlayerId, reloadAt, pack));
        }
        pack?.Write(starId, localPlayerId, Path.GetFileName(sessionFolder.TrimEnd('/')));
        return matched;
    }

    // Each visit to the star in a session, in order, and the local player's id.
    internal static (List<Visit> Visits, long LocalPlayerId) ReadVisits(string sessionFolder, long starId)
    {
        List<(double Seconds, string Path)> files = File.ReadAllLines(Path.Combine(sessionFolder, "index.tsv")).Skip(1)
            .Select(line => line.Split('\t')).Where(cells => cells.Length >= 6 && cells[5].EndsWith(".bin"))
            .Select(cells => (double.Parse(cells[0], System.Globalization.CultureInfo.InvariantCulture), Path.Combine(sessionFolder, cells[5]))).ToList();
        long localPlayerId = 0;
        PlayerRecord player = new PlayerRecord();
        List<Visit> visits = new List<Visit>();
        Visit current = null;
        foreach ((double seconds, string file) in files)
        {
            LogicMessage message = Messages.Unpack(File.ReadAllBytes(file));
            if (message is LogicMessageFullPlayerUpdate || message is LogicMessagePartialPlayerUpdate)
            {
                localPlayerId = localPlayerId == 0 && message is LogicMessageFullPlayerUpdate full ? full.m_playerId : localPlayerId;
                if (player.Apply(message, seconds) is PlayerReading reading && current?.Present == true)
                {
                    current.PlayerReadings.Add(reading);
                }
            }
            else if (message is LogicMessageSolarSystemData snapshot && snapshot.m_solarSystemId == starId)
            {
                current = new Visit { Snapshot = snapshot, ArrivalSeconds = seconds, Present = true, Player = player };
                visits.Add(current);
                if (player.Latest is PlayerReading atArrival)
                {
                    current.PlayerReadings.Add(atArrival);
                }
            }
            else if (current != null && message is LogicMessageSolarSystemData)
            {
                current.Present = false;
            }
            else if (current != null && message is LogicMessageScheduleCommands scheduled && scheduled.SolarSystemId == starId)
            {
                current.Commands.AddRange(scheduled.m_lstCommandsToSchedule);
            }
            else if (current != null && message is LogicMessageValidateClientTurn turn && turn.SolarSystemID == starId)
            {
                current.ClientChecksums[turn.m_lastSubtick] = turn.m_checksum;
            }
            else if (current != null && message is LogicMessageCheckpoint checkpoint && checkpoint.StarID == starId)
            {
                current.LastCheckpoint = Math.Max(current.LastCheckpoint, checkpoint.m_subtick);
                current.LastSeconds = seconds;
            }
        }
        return (visits, localPlayerId);
    }

    // Rebuilds one visit and writes rebuild-<star id><suffix>.json and replay-<star id><suffix>.json; the suffix is
    // empty when the session holds a single visit to the star, else -1, -2 and so on.
    private static bool? RunVisit(string sessionFolder, long starId, Visit visit, int number, string suffix, long localPlayerId, double? reloadAt, PackWriter pack)
    {
        RebuildListener listener = new RebuildListener();
        LogicSolarSystem system = Load(visit.Snapshot, listener);
        int startSubtick = system.CurrentSubtick;
        PrintArtifacts(system, suffix, localPlayerId);
        int lastCheckpoint = visit.LastCheckpoint;
        SortedDictionary<int, int> clientChecksums = visit.ClientChecksums;
        // Commands for ticks the snapshot already holds were run on the server before it was taken.
        List<LogicCommandManager.PendingCommand> commands = visit.Commands.Where(pending => pending.subtick > startSubtick).ToList();
        foreach (LogicCommandManager.PendingCommand pending in commands)
        {
            system.CommandManager.ScheduleCommand(pending.cmd, pending.subtick);
        }

        pack?.BeginVisit(number, system, commands, lastCheckpoint);
        ReplayRecorder replay = new ReplayRecorder(system, startSubtick, localPlayerId);
        listener.Replay = replay;
        ShipmentRecorder shipments = ShipmentRecorder.Applies(system, localPlayerId) ? new ShipmentRecorder(system, startSubtick) : null;
        Dictionary<long, string> playerNames = system.m_lstAllPlayersInThisSystem.ToDictionary(pair => pair.Key, pair => pair.Value.PlayerName);
        Dictionary<int, (string Name, long Owner, int Hp, long LastDamager)> alive = new Dictionary<int, (string, long, int, long)>();
        List<object> losses = new List<object>();
        List<object> hulls = new List<object>();
        List<object> ran = new List<object>();
        List<object> checksums = new List<object>();
        int matched = 0;
        double? firstMismatch = null;
        void Compare()
        {
            if (!clientChecksums.TryGetValue(system.CurrentSubtick, out int client))
            {
                return;
            }
            int rebuilt = system.CalculateChecksum();
            matched += rebuilt == client ? 1 : 0;
            firstMismatch ??= rebuilt == client ? null : Math.Round(Seconds(), 1);
            checksums.Add(new { seconds = Math.Round(Seconds(), 1), subtick = system.CurrentSubtick, client, rebuilt, match = rebuilt == client });
        }
        int rejected = 0;
        bool reloaded = false;
        double Seconds() => (system.CurrentSubtick - startSubtick) / (double)LogicTime.CONST_TicksPerSecond;
        void Watch()
        {
            HashSet<int> seen = new HashSet<int>();
            foreach (LogicCapitalShip ship in system.SortedShips.Values)
            {
                seen.Add(ship.ObjectID);
                alive[ship.ObjectID] = ($"{ship.GetCapitalShipData().Name} {ship.ShipUpgradeLevel + 1}", ship.OwnerPlayerId, ship.CurrentHP, ship.LastDamagerPlayerId);
            }
            foreach (int id in alive.Keys.Where(id => !seen.Contains(id)).ToList())
            {
                (string name, long owner, int hp, long lastDamager) = alive[id];
                losses.Add(new { seconds = Math.Round(Seconds(), 1), ship = name, owner = Name(playerNames, owner), lastHull = hp, lastDamagedBy = Name(playerNames, lastDamager) });
                replay.Lost(id, lastDamager);
                alive.Remove(id);
            }
        }

        Watch();
        replay.Sample();
        Compare();
        int end = Math.Max(lastCheckpoint, commands.Count > 0 ? commands.Max(c => c.subtick) : 0);
        while (system.CurrentSubtick < end)
        {
            foreach (LogicCommandManager.PendingCommand pending in commands.Where(c => c.subtick == system.CurrentSubtick + 1))
            {
                bool valid = pending.cmd.IsValidCommandForSolarSystem(system, pending.cmd.m_playerId);
                rejected += valid ? 0 : 1;
                ran.Add(new { seconds = Math.Round(Seconds(), 1), command = pending.cmd.GetType().Name, player = Name(playerNames, pending.cmd.m_playerId), ran = valid });
                replay.Command(pending.cmd, valid);
                shipments?.Command(pending.cmd, valid);
            }
            system.Tick();
            pack?.Sample(system);
            Watch();
            replay.Sample();
            shipments?.Sample();
            Compare();
            if (reloadAt is double at && Seconds() >= at)
            {
                system = Reload(system);
                shipments = null;
                foreach (LogicCommandManager.PendingCommand pending in commands.Where(c => c.subtick > system.CurrentSubtick))
                {
                    system.CommandManager.ScheduleCommand(pending.cmd, pending.subtick);
                }
                Console.WriteLine($"  reloaded the star from its own save at {Math.Round(Seconds(), 2)} s");
                reloadAt = null;
                reloaded = true;
            }
            if ((system.CurrentSubtick - startSubtick) % (5 * LogicTime.CONST_TicksPerSecond) == 0)
            {
                hulls.Add(new
                {
                    seconds = Math.Round(Seconds(), 1),
                    battleships = system.SortedShips.Values.Where(ship => ship.IsPlayerShip() && ship.GetCapitalShipData() == LogicDataTables.Instance.GetBattleship())
                        .Select(ship => new { owner = Name(playerNames, ship.OwnerPlayerId), hull = ship.CurrentHP, maxHull = ship.MaxHP }).ToList(),
                });
            }
        }

        var survivors = system.SortedShips.Values.GroupBy(ship => Name(playerNames, ship.OwnerPlayerId))
            .ToDictionary(group => group.Key, group => group.GroupBy(ship => ship.GetCapitalShipData().Name).ToDictionary(g => g.Key, g => g.Count()));
        object result = new
        {
            star = starId,
            seconds = Math.Round(Seconds(), 1),
            commands = ran.Count,
            rejected,
            clientChecksums = new { sent = clientChecksums.Count, compared = checksums.Count, matched, firstMismatchSeconds = firstMismatch },
            checksums,
            ran,
            losses,
            hulls,
            survivors,
        };
        string path = Path.Combine(sessionFolder, $"rebuild-{starId}{suffix}.json");
        if (!reloaded)
        {
            File.WriteAllText(path, JsonSerializer.Serialize(result, new JsonSerializerOptions { WriteIndented = true }));
            replay.Write(Path.Combine(sessionFolder, $"replay-{starId}{suffix}.json"), starId);
        }
        Console.WriteLine($"rebuilt {Math.Round(Seconds())} s of star {starId}{(suffix == "" ? "" : $", visit {suffix[1..]}")}: {ran.Count} commands ({rejected} skipped as invalid), {losses.Count} ships lost; "
            + (reloaded ? "nothing written after a reload" : $"written to {Path.GetFileName(path)}"));
        string verdict = checksums.Count == 0 ? "none fall inside the rebuilt ticks" : matched == checksums.Count ? "all match" : $"first mismatch at {firstMismatch} s";
        Console.WriteLine($"client checksums: {clientChecksums.Count} sent, {checksums.Count} compared, {matched} match; {verdict}");
        shipments?.Write(Path.Combine(sessionFolder, $"shipments-{starId}{suffix}.json"), starId, visit.ArrivalSeconds, visit.PlayerReadings);
        // The local player's home star as the home star viewer shows it, at the visit's last checkpoint; the player's
        // resources are the record at the session's end (Visit.Player).
        if (ShipmentRecorder.Applies(system, localPlayerId) && !reloaded)
        {
            long updated = (long)((SessionStart(sessionFolder) + visit.LastSeconds) * 1000);
            File.WriteAllText(Path.Combine(sessionFolder, $"home-{starId}{suffix}.json"),
                HomeView.Document(false, updated, $"rebuild of {Path.GetFileName(sessionFolder.TrimEnd('/'))}", null, system, visit.Player?.Player, replay, starId));
        }
        pack?.EndVisit();
        return checksums.Count == 0 ? null : matched == checksums.Count;
    }

    // When a session began, in seconds since 1970: its folder is session-<yyyyMMdd>-<HHmmss>-<n> in UTC, and its
    // index.tsv times count from then (viewer/serve.py session_start); 0 for a folder named otherwise.
    internal static double SessionStart(string sessionFolder)
    {
        string[] parts = Path.GetFileName(sessionFolder.TrimEnd('/')).Split('-');
        return parts.Length >= 3 && DateTime.TryParseExact(parts[1] + parts[2], "yyyyMMddHHmmss", System.Globalization.CultureInfo.InvariantCulture,
            System.Globalization.DateTimeStyles.AssumeUniversal | System.Globalization.DateTimeStyles.AdjustToUniversal, out DateTime start)
            ? (start - DateTime.UnixEpoch).TotalSeconds
            : 0;
    }

    private static string Name(Dictionary<long, string> names, long playerId) =>
        playerId == 0 ? "Cerberus" : names.TryGetValue(playerId, out string name) && !string.IsNullOrEmpty(name) ? name : $"player {playerId}";

    // The visit's artifacts as the server set them (level, load time, cargo slots, boost so far), counted per planet for
    // the local player and for the others together, and the star's time left; no names or ids.
    private static void PrintArtifacts(LogicSolarSystem system, string suffix, long localPlayerId)
    {
        Console.WriteLine($"visit{suffix}: star explodes in {(system.m_star?.GetTicksUntilStarExplosion() ?? -1) / LogicTime.CONST_TicksPerSecond} s");
        foreach (LogicPlanet planet in system.SortedStaticObjects.Values.OfType<LogicPlanet>())
        {
            IEnumerable<string> items = planet.m_lstTradeJobs.Where(item => item.Artifact != null)
                .GroupBy(item => (Mine: item.RestrictPickupToPlayerId == localPlayerId, Level: item.Artifact.ModuleRSLevel_ZeroBased + 1, Load: item.Artifact.TimeToLoadInSec,
                    Slots: item.Artifact.TransportSlotsUsed, Boost: item.Artifact.ArtifactYieldBonus, Points: item.Artifact.DRSPoints))
                .Select(group => $"{group.Count()} x {(group.Key.Mine ? "yours" : "others'")} level {group.Key.Level}, load {group.Key.Load} s, slots {group.Key.Slots}, boost {group.Key.Boost}, points {group.Key.Points}");
            Console.WriteLine($"  planet {planet.getPlanetData()?.Name} at ({system.HexGrid.GetSectorAtPosition(planet.GetPosition())?.q},{system.HexGrid.GetSectorAtPosition(planet.GetPosition())?.r}): {string.Join("; ", items.DefaultIfEmpty("no artifacts"))}");
        }
    }

    // The star saved and loaded into a new one the way the game's time machine restores a star
    // (LogicTimeMachine.ReloadInitialState): the subtick and the last simulated tick are set back by hand, and scheduled
    // commands are not part of the save.
    private static LogicSolarSystem Reload(LogicSolarSystem system)
    {
        LogicSolarSystem copy = new LogicSolarSystem(system.SolarSystemID);
        copy.LoadFromFB(new ByteBuffer(Save(system)));
        copy.m_currentSubtick = system.CurrentSubtick;
        if (system.m_tickConfig != null && copy.m_tickConfig != null)
        {
            copy.m_tickConfig.LastActualSimulatedTick = system.m_tickConfig.LastActualSimulatedTick;
        }
        return copy;
    }

    // The star's own save, server-only fields included, as the server keeps a star for a player re-entering it. The
    // subtick is not in it (LogicTimeMachine.ReloadInitialState sets it after loading).
    internal static byte[] Save(LogicSolarSystem system)
    {
        FlatBufferBuilder builder = new FlatBufferBuilder(32768);
        system.SaveToFB(builder, includeServerOnlyFields: true);
        FlatBufferHelper.GetArrayFromFB(builder, out byte[] saved);
        return saved;
    }

    internal static LogicSolarSystem Load(LogicMessageSolarSystemData snapshot, LogicSolarSystemListener listener = null)
    {
        Compression.Decompress(snapshot.m_solarSystemBinaryCompressed, out byte[] saved);
        LogicSolarSystem system = new LogicSolarSystem(snapshot.m_solarSystemId);
        system.Listener = listener;
        system.LoadFromFB(new ByteBuffer(saved));
        // Fog of war: a ship may only be sent to a sector its player can see (LogicSetStaticObjectWaypointCommand,
        // TID_CMD_CANT_SEND_SHIP_OUTSIDE_FOW); player 0 in a sector's list means everyone (LogicSector.IsVisibleByPlayer).
        List<LogicSector> loaded = system.HexGrid.Sectors.Where(sector => sector != null).ToList();
        Console.WriteLine($"  sectors seen at load: {loaded.Count(sector => sector.ExploredByPlayers?.Contains(0L) == true)} of {loaded.Count} by everyone, "
            + $"{loaded.Count(sector => sector.ExploredByPlayers == null || sector.ExploredByPlayers.Count == 0)} by no one");
        Console.WriteLine($"  snapshot: starts at subtick {snapshot.m_startingSubtick}, init call {snapshot.CallInitFunction}, "
            + $"fast forward {snapshot.m_numSecondsToFastForward} s, {snapshot.m_lstInitialCommandsToSchedule?.Count ?? 0} commands already scheduled, {saved.Length} bytes"
            + (snapshot.OverrideInitialHydrogenAmount == -1 ? "" : $", owner hydrogen {snapshot.OverrideInitialHydrogenAmount} (the save holds {system.CurrentOwnerPlayerHydrogenAmount})"));
        system.VisitSolarSystemWithInitialSubTick(snapshot.m_startingSubtick);
        if (snapshot.CallInitFunction)
        {
            system.OnInitialized();
        }
        // The star checksum counts the owner's hydrogen, and the message can carry a newer figure than the save inside
        // it; the client applies it at this point (LogicMessageSolarSystemDataHandler).
        if (snapshot.OverrideInitialHydrogenAmount != -1)
        {
            system.CurrentOwnerPlayerHydrogenAmount = snapshot.OverrideInitialHydrogenAmount;
        }
        if (snapshot.m_numSecondsToFastForward > 0)
        {
            system.FastForwardSystem(snapshot.m_numSecondsToFastForward);
        }
        if (system.m_tickConfig != null)
        {
            system.CatchUpToSubtick(snapshot.StartingSubtickForWSCatchup, snapshot.ScheduledFutureCommands);
        }
        if (snapshot.m_lstInitialCommandsToSchedule != null)
        {
            foreach (LogicCommandManager.PendingCommand pending in snapshot.m_lstInitialCommandsToSchedule)
            {
                system.CommandManager.ScheduleCommand(pending.cmd, pending.subtick);
            }
        }
        return system;
    }
}
