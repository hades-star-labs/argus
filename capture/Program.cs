using Logic;

// Usage:
//   Capture proxy --data <folder holding csv/> --out <folder> --server <address> --client-lib <client_lib.dll> [--ports 13990,25565]
//                 [--keep-login <file>]   (once, for the pilot: LoginKeeper)
//   Capture decode --data <folder holding csv/> --in <session folder>
//   Capture selftest --data <folder holding csv/> --out <folder>
//   Capture show --data <folder holding csv/> --in <message file>
//   Capture rebuild --data <folder holding csv/> --in <session folder> --star <star id> [--reload-at <seconds>] [--pack <folder> [--pack-every <seconds>]]
// "proxy" sits between the game client and its server (Proxy) and records each connection, decrypted, in a session
// folder of its own under --out. --server is the real server's address, which has to be looked up without the hosts
// file entry that points the client at the proxy. --client-lib is the installed game's client_lib.dll, which holds
// the startup encryption (StartupKey). "decode" describes the star systems and the player record in a saved session
// again and writes its command timeline (Timeline). "selftest" runs a fake client and server through the proxy on this machine. "show" prints one recorded message as
// bytes and fields (Show). "rebuild" plays one star's match again from the session with the game's own logic
// (Rebuild) and writes the replay the viewer in capture/viewer plays back (ReplayRecorder), and for the home star every
// shipment's movements (ShipmentRecorder); with --pack it saves the star through every visit for the simulator (PackWriter).
internal static class Program
{
    private const string Usage = "usage: Capture proxy|decode|selftest --data <folder holding csv/> [--out <folder>] [--server <address>] [--ports 13990,25565] [--keep-login <file>] [--in <session folder>]";

    private static int Main(string[] args)
    {
        if (args.Length == 0 || args.Length % 2 == 0)
        {
            Console.Error.WriteLine(Usage);
            return 2;
        }
        Dictionary<string, string> options = new Dictionary<string, string>();
        for (int i = 1; i < args.Length; i += 2)
        {
            options[args[i]] = args[i + 1];
        }
        if (!options.TryGetValue("--data", out string data))
        {
            Console.Error.WriteLine(Usage);
            return 2;
        }
        LogicConfig.initialize(false, data);
        LogicCallbacks.Instance = new LogicCallbacks();
        _ = new LogicDataTables();

        switch (args[0])
        {
            case "proxy":
                return RunProxy(options);
            case "decode":
                foreach (string file in Directory.GetFiles(options["--in"], $"*-server-{LogicMessageSolarSystemData.TYPE}.bin").OrderBy(path => path))
                {
                    string basePath = file[..file.IndexOf("-server-", StringComparison.Ordinal)] + "-system";
                    SystemExport.TryWrite(File.ReadAllBytes(file), basePath);
                    Console.WriteLine($"described {Path.GetFileName(basePath)}");
                }
                foreach (string file in Directory.GetFiles(options["--in"], $"*-server-{LogicMessageFullPlayerUpdate.TYPE}.bin").OrderBy(path => path))
                {
                    string basePath = file[..file.IndexOf("-server-", StringComparison.Ordinal)] + "-player";
                    PlayerExport.TryWrite(File.ReadAllBytes(file), basePath);
                    Console.WriteLine($"described {Path.GetFileName(basePath)}");
                }
                Timeline.Write(options["--in"]);
                return 0;
            case "selftest":
                return SelfTest.Run(options["--out"]);
            case "rebuild":
                Rebuild.Run(options["--in"], long.Parse(options["--star"]),
                    options.TryGetValue("--reload-at", out string reloadAt) ? double.Parse(reloadAt, System.Globalization.CultureInfo.InvariantCulture) : null,
                    options.TryGetValue("--pack", out string packFolder) ? new PackWriter(packFolder, int.Parse(options.GetValueOrDefault("--pack-every", "30"))) : null);
                return 0;
            case "show":
                Show.Print(options["--in"]);
                return 0;
            case "probe":
                // Whether a frame saved before its connection was decrypted opens with the client's startup encryption;
                // prints only the message type and class it finds.
                byte[] opened = StartupKey.Load(options["--client-lib"]).Decrypt(File.ReadAllBytes(options["--in"]));
                Console.WriteLine($"type {Messages.TypeOf(opened)} {Messages.NameOf(Messages.TypeOf(opened))}, {opened.Length} bytes");
                return 0;
            default:
                Console.Error.WriteLine(Usage);
                return 2;
        }
    }

    private static int RunProxy(Dictionary<string, string> options)
    {
        string server = options["--server"];
        int[] ports = (options.TryGetValue("--ports", out string list) ? list : "13990,25565").Split(',').Select(int.Parse).ToArray();
        Directory.CreateDirectory(options["--out"]);
        LoginKeeper keeper = options.TryGetValue("--keep-login", out string loginFile) ? new LoginKeeper(loginFile, options["--out"]) : null;
        Proxy proxy = new Proxy(options["--out"], StartupKey.Load(options["--client-lib"]), keeper);
        using CancellationTokenSource stop = new CancellationTokenSource();
        Console.CancelKeyPress += (_, e) =>
        {
            e.Cancel = true;
            stop.Cancel();
        };
        Task[] serving = ports.Select(port => proxy.ServeAsync(Proxy.Listen(port), server, port, stop.Token)).ToArray();
        Console.WriteLine($"relaying ports {string.Join(", ", ports)} to {server}; press Ctrl+C to stop");
        Task.WaitAll(serving);
        return 0;
    }
}
