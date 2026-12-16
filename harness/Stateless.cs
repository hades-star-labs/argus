using System.Diagnostics;
using System.IO.Compression;
using System.Text.Json;
using FlatBuffers;
using Logic;
using Logic.Utils;

// The simulator on a server that keeps nothing between requests (behind PHP: capture/replay/sim.php): `run ... --pack <pack.json> --takeover <visit>:<seconds> --stateless 1`, with the request as JSON on
// standard input:
//   { "orders": [...], "horizon": <tick>, "from": <tick>, "budget": <seconds>,
//     "save": "<base64>", "subtick": <n>, "carry": { "level": <n>, "modules": [["<name>", <level>], ...], "loadout": "<slots>" } }
// Ticks count from the takeover, as the orders' do (Sim.cs). Without a save the run takes over from the pack
// (Takeover.cs); with one it loads that star, a save this mode wrote, at its subtick, and plays on from tick "from":
// orders at that tick or before ran in the request that wrote the save. "carry" is what the run needs that the save
// lacks (your Battleship's level and modules for Refresh at gate, and the fit the flare-up's replacement gets), as the
// result gave it. The run stops at the horizon, or at the first 5-second mark after "budget" seconds of computing, and
// writes one JSON object to standard output: the replay of the stretch it played; a save of the star where it stopped
// and every StatelessSaveSeconds of game time before that, each with its tick and subtick; the tick it stopped at and
// why; the orders' outcomes; the ships; your gate and base, and when the base fell; the peak memory in MB; and the carry.
// A takeover the run cannot make gives {"error": "<reason>"}. Its log goes to standard error. Nothing is written to
// disk: the browser keeps the saves and sends one back to go on.
internal static partial class Program
{
    private sealed class StatelessRequest
    {
        public string Json = "{}";
        public int From;
        public int Horizon;
        public double Budget = 45;
        public byte[] Save;
        public int Subtick;
        public int CarryLevel;
        public List<(string Name, int Level)> CarryModules = new List<(string Name, int Level)>();
        public string CarryLoadout;
    }

    // Game seconds between the saves a result carries, so the browser can rewind to a point within the stretch.
    private const int StatelessSaveSeconds = 30;

    // Null outside a stateless run.
    private static StatelessRequest Stateless;
    private static TextWriter StatelessOut;
    private static readonly Stopwatch StatelessClock = new Stopwatch();
    private static readonly List<object> StatelessResults = new List<object>();
    private static readonly List<object> StatelessSaves = new List<object>();

    private static void StartStateless()
    {
        StatelessClock.Start();
        StatelessOut = Console.Out;
        Console.SetOut(Console.Error);
        // An error the run did not expect still answers the request and ends the process: the runtime's own abort can
        // leave it waiting (as the first process of a container, which ignores the abort signal), holding the request.
        AppDomain.CurrentDomain.UnhandledException += (_, error) =>
        {
            Console.Error.WriteLine($"Unhandled exception. {error.ExceptionObject}");
            StatelessError($"the run failed: {(error.ExceptionObject as Exception)?.Message ?? error.ExceptionObject}");
            Environment.Exit(1);
        };
        string json = Console.In.ReadToEnd();
        using JsonDocument document = JsonDocument.Parse(json);
        JsonElement root = document.RootElement;
        Stateless = new StatelessRequest
        {
            Json = json,
            From = root.TryGetProperty("from", out JsonElement from) ? from.GetInt32() : 0,
            Horizon = root.TryGetProperty("horizon", out JsonElement horizon) ? horizon.GetInt32() : 0,
            Budget = root.TryGetProperty("budget", out JsonElement budget) ? budget.GetDouble() : 45,
            Save = root.TryGetProperty("save", out JsonElement save) && save.ValueKind == JsonValueKind.String ? Convert.FromBase64String(save.GetString() ?? "") : null,
            Subtick = root.TryGetProperty("subtick", out JsonElement subtick) ? subtick.GetInt32() : 0,
        };
        if (root.TryGetProperty("carry", out JsonElement carry) && carry.ValueKind == JsonValueKind.Object)
        {
            Stateless.CarryLevel = carry.TryGetProperty("level", out JsonElement level) ? level.GetInt32() : 0;
            Stateless.CarryLoadout = carry.TryGetProperty("loadout", out JsonElement loadout) && loadout.ValueKind == JsonValueKind.String ? loadout.GetString() : null;
            if (carry.TryGetProperty("modules", out JsonElement modules))
            {
                Stateless.CarryModules = modules.EnumerateArray().Select(entry => (entry[0].GetString() ?? "", entry[1].GetInt32())).ToList();
            }
        }
    }

    private static void StatelessError(string reason)
    {
        StatelessOut.Write(JsonSerializer.Serialize(new { error = reason }));
        StatelessOut.Flush();
    }

    private static object StatelessSave(LogicSolarSystem system, int tick)
    {
        AnonymiseStar(system);
        FlatBufferBuilder builder = new FlatBufferBuilder(65536);
        system.SaveToFB(builder, includeServerOnlyFields: true);
        FlatBufferHelper.GetArrayFromFB(builder, out byte[] saved);
        using MemoryStream packed = new MemoryStream();
        using (GZipStream zip = new GZipStream(packed, CompressionLevel.Optimal, leaveOpen: true))
        {
            zip.Write(saved);
        }
        return new { tick, subtick = system.CurrentSubtick, save = Convert.ToBase64String(packed.ToArray()) };
    }

    // After each tick's orders: a save every StatelessSaveSeconds, past the one the request started from.
    private static void StatelessKeep(LogicSolarSystem system, int tick)
    {
        if (tick > Stateless.From && tick % (StatelessSaveSeconds * TicksPerSecond) == 0)
        {
            StatelessSaves.Add(StatelessSave(system, tick));
        }
    }

    // A save this mode wrote, loaded as the time machine loads one (the subtick is not in it).
    private static LogicSolarSystem LoadStatelessSave(long starId)
    {
        using MemoryStream unpacked = new MemoryStream();
        using (GZipStream zip = new GZipStream(new MemoryStream(Stateless.Save), CompressionMode.Decompress))
        {
            zip.CopyTo(unpacked);
        }
        LogicSolarSystem system = new LogicSolarSystem(starId);
        system.LoadFromFB(new ByteBuffer(unpacked.ToArray()));
        system.m_currentSubtick = Stateless.Subtick;
        return system;
    }

    // Whether to stop after this tick: at the horizon, or at a 5-second mark once the budget is spent.
    private static string StatelessStop(int tick)
    {
        if (Stateless.Horizon > 0 && tick >= Stateless.Horizon)
        {
            return "horizon";
        }
        return tick % (5 * TicksPerSecond) == 0 && StatelessClock.Elapsed.TotalSeconds >= Stateless.Budget ? "budget" : null;
    }

    private static void StatelessFinish(LogicSolarSystem system, List<Pilot> pilots, int tick, string why)
    {
        if (StatelessSaves.Count == 0 || tick > Stateless.From && tick % (StatelessSaveSeconds * TicksPerSecond) != 0)
        {
            StatelessSaves.Add(StatelessSave(system, tick));
        }
        // The replay is JSON already, so it goes in as it is rather than as a string inside the JSON.
        string head = JsonSerializer.Serialize(new
        {
            tick,
            stopped = why,
            saves = StatelessSaves,
            results = StatelessResults,
            seconds = Math.Round(StatelessClock.Elapsed.TotalSeconds, 1),
            memory = Process.GetCurrentProcess().PeakWorkingSet64 >> 20,
            gate = TrialStart?.ObjectID,
            @base = QuantumBaseId >= 0 ? QuantumBaseId : (int?)null,
            baseDown = SimBaseDownTick >= 0 ? Clock(SimBaseDownTick) : null,
            carry = new
            {
                level = TakeoverLevel,
                modules = pilots.Count == 0 ? new List<object[]>() : pilots[0].Loadout.Select(module => new object[] { module.Name, module.Level }).ToList(),
                loadout = TakeoverLoadout,
            },
        });
        StatelessOut.Write(head.Substring(0, head.Length - 1));
        StatelessOut.Write($",\"ships\":{SimShipsJson(system, pilots)},\"replay\":{Replay?.Json(system.SolarSystemID) ?? "null"}}}");
        StatelessOut.Flush();
        Environment.Exit(0);
    }
}
