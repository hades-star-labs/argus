using System.IO.Compression;
using System.Text.Json;
using Logic;

// A recorded star saved through every visit, for the simulator's takeover (harness run --pack): `rebuild ... --pack
// <folder>`. Each visit's rebuild saves the star (Rebuild.Save, gzip-compressed) at its start and every --pack-every
// seconds after, and the visit's commands go beside them packed as one LogicMessageScheduleCommands (the game's own
// Package). A takeover loads the latest save before its moment and plays that visit's commands up to it, so it
// starts from the rebuild's own star at that moment. The save holds no queued commands (LogicSolarSystem.SaveToFB).
// pack.json lists the star, the local player, the session, and each visit's number, start subtick, last checkpoint,
// commands file and saves (seconds into the visit, subtick, file). Everything in the folder holds other players'
// ships, so it must be inside ~/hades-captures.
internal sealed class PackWriter
{
    private readonly string folder;
    private readonly int everyTicks;
    private readonly List<object> visits = new List<object>();
    private List<object> saves;
    private int visitNumber;
    private int startSubtick;
    private int lastCheckpoint;
    private string commandsFile;

    public PackWriter(string folder, int everySeconds)
    {
        this.folder = folder;
        everyTicks = everySeconds * LogicTime.CONST_TicksPerSecond;
        Directory.CreateDirectory(folder);
    }

    public void BeginVisit(int number, LogicSolarSystem system, List<LogicCommandManager.PendingCommand> commands, int lastCheckpoint)
    {
        visitNumber = number;
        startSubtick = system.CurrentSubtick;
        this.lastCheckpoint = lastCheckpoint;
        saves = new List<object>();
        commandsFile = $"visit-{number}-commands.bin";
        using (MemoryStream packed = new MemoryStream())
        {
            using (BinaryWriter writer = new BinaryWriter(packed))
            {
                new LogicMessageScheduleCommands { SolarSystemId = system.SolarSystemID, m_lstCommandsToSchedule = commands }.Package(writer);
            }
            File.WriteAllBytes(Path.Combine(folder, commandsFile), packed.ToArray());
        }
        Sample(system);
    }

    // Called after each tick of the visit.
    public void Sample(LogicSolarSystem system)
    {
        int ticks = system.CurrentSubtick - startSubtick;
        if (ticks % everyTicks != 0)
        {
            return;
        }
        int seconds = ticks / LogicTime.CONST_TicksPerSecond;
        string name = $"visit-{visitNumber}-{seconds:D5}.fb.gz";
        using (FileStream file = File.Create(Path.Combine(folder, name)))
        using (GZipStream zip = new GZipStream(file, CompressionLevel.Optimal))
        {
            zip.Write(Rebuild.Save(system));
        }
        saves.Add(new { seconds, subtick = system.CurrentSubtick, file = name });
    }

    public void EndVisit()
    {
        visits.Add(new { number = visitNumber, startSubtick, lastCheckpoint, commands = commandsFile, saves });
    }

    public void Write(long starId, long localPlayerId, string session)
    {
        File.WriteAllText(Path.Combine(folder, "pack.json"), JsonSerializer.Serialize(new { star = starId, localPlayer = localPlayerId, session, visits },
            new JsonSerializerOptions { WriteIndented = true }));
        Console.WriteLine($"pack: {visits.Count} visits saved to {folder}");
    }
}
