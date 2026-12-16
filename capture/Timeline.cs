using System.Reflection;
using System.Text.Json;
using FlatBuffers;
using Logic;

// Every command the server confirmed in a session (LogicMessageScheduleCommands), in tick order per star system,
// written to timeline.json: the subtick it runs on, the command's class and its plain fields. Ship and module IDs
// are named from the latest snapshot of that system saved in the session (<n>-system.fb), so an ActivateModule
// command reads as "Battleship 7: EMP".
internal static class Timeline
{
    public static void Write(string sessionFolder)
    {
        Dictionary<long, LogicSolarSystem> systems = LoadSnapshots(sessionFolder);
        List<object> entries = new List<object>();
        foreach (string file in Directory.GetFiles(sessionFolder, $"*-server-{LogicMessageScheduleCommands.TYPE}.bin").OrderBy(path => path))
        {
            if (Messages.Unpack(File.ReadAllBytes(file)) is not LogicMessageScheduleCommands message)
            {
                continue;
            }
            systems.TryGetValue(message.SolarSystemId, out LogicSolarSystem system);
            foreach (LogicCommandManager.PendingCommand pending in message.m_lstCommandsToSchedule)
            {
                Dictionary<string, object> fields = Fields(pending.cmd);
                entries.Add(new
                {
                    system = message.SolarSystemId,
                    subtick = pending.subtick,
                    command = pending.cmd.GetType().Name,
                    ship = Ship(system, fields),
                    module = Module(system, fields),
                    fields,
                });
            }
        }
        File.WriteAllText(Path.Combine(sessionFolder, "timeline.json"), JsonSerializer.Serialize(entries, new JsonSerializerOptions { WriteIndented = true }));
        Console.WriteLine($"timeline: {entries.Count} commands");
    }

    private static Dictionary<long, LogicSolarSystem> LoadSnapshots(string sessionFolder)
    {
        Dictionary<long, LogicSolarSystem> systems = new Dictionary<long, LogicSolarSystem>();
        foreach (string file in Directory.GetFiles(sessionFolder, $"*-server-{LogicMessageSolarSystemData.TYPE}.bin").OrderBy(path => path))
        {
            try
            {
                LogicMessageSolarSystemData message = (LogicMessageSolarSystemData)Messages.Unpack(File.ReadAllBytes(file));
                Compression.Decompress(message.m_solarSystemBinaryCompressed, out byte[] saved);
                LogicSolarSystem system = new LogicSolarSystem(message.m_solarSystemId);
                system.LoadFromFB(new ByteBuffer(saved));
                systems[message.m_solarSystemId] = system;
            }
            catch (Exception)
            {
                // A snapshot that does not load only leaves its system's IDs unnamed.
            }
        }
        return systems;
    }

    // Every field of the command and its base classes that holds a number, a flag or text.
    internal static Dictionary<string, object> Fields(LogicCommand command)
    {
        Dictionary<string, object> fields = new Dictionary<string, object>();
        for (Type type = command.GetType(); type != null && type != typeof(object); type = type.BaseType)
        {
            foreach (FieldInfo field in type.GetFields(BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic | BindingFlags.DeclaredOnly))
            {
                object value = field.GetValue(command);
                if (value is int or long or short or byte or bool or string or uint or ulong)
                {
                    fields.TryAdd(field.Name, value);
                }
            }
        }
        return fields;
    }

    private static int? IntField(Dictionary<string, object> fields, string name) =>
        fields.TryGetValue(name, out object value) ? Convert.ToInt32(value) : null;

    private static string Ship(LogicSolarSystem system, Dictionary<string, object> fields)
    {
        int? id = IntField(fields, "m_fleetId");
        LogicCapitalShip ship = id == null ? null : system?.GetCapitalShipByObjectId(id.Value);
        return ship == null ? null : $"{ship.GetCapitalShipData().Name} {ship.ShipUpgradeLevel + 1}";
    }

    private static string Module(LogicSolarSystem system, Dictionary<string, object> fields)
    {
        int? fleet = IntField(fields, "m_fleetId");
        int? id = IntField(fields, "m_moduleId");
        LogicCapitalShip ship = fleet == null ? null : system?.GetCapitalShipByObjectId(fleet.Value);
        return id == null ? null : ship?.FindModule(id.Value)?.m_data.Name;
    }
}
