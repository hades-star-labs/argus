# Simulator bundle

`make sim-bundle` packs the wiki and the simulator into `build/hades-sim.zip` for a private PHP host: one that serves
PHP over HTTPS from a web root and can open no port. There the simulator runs as a static page and one PHP file. The
page keeps the run, and each request to `sim.php` runs the harness once in its stateless mode (`harness/Stateless.cs`,
`capture/replay/sim-stateless.js` and `sim.php`). Nothing is written on the host during a play.

The zip unpacks beside the web root:

| Folder | What it holds |
|---|---|
| `public/` | the wiki, as `make wiki-build` left it in `build/wiki` (build it with `REPLAY=` to include a replay page) |
| `public/sim/` | the simulator page, its scripts and art, `options.json`, `art.json`, the recording split into parts, `sim.php` |
| `hades-sim/` | outside the web root: the harness published self-contained for linux-x64, its data folder, the flare-up's packs |

The bundle holds the game's `Logic.dll`, so it is for a private host only and never published. `client_lib.dll` never
goes in it: the build and the packing both stop if it does. The target runs the key scan over everything that goes into
the zip.

Steps: `make sim-harness` publishes the harness for linux-x64 into `.cache/dotnet/harness-linux` (it fetches the .NET
runtime pack, so it has the network); `bundle.py` (in the harness image) builds the recording in
`~/hades-captures/flare-sim` if it is older than the packs, writes the page's options as the simulator server would
answer them, and zips it all.

`sim-probe.php` checks a host before installing: whether PHP may start processes, whether the bundled harness runs, the
CPU, memory and time limits, what is writable, and with `?stream=<seconds>` whether a long response streams. It runs
only fixed commands and writes nothing. Put it in the web root and open it over HTTPS.
