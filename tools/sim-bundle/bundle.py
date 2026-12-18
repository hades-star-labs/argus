"""Packs the wiki and the simulator for a private PHP host into one zip (README.md beside this file).

The host serves PHP over HTTPS from <live>/public and can open no port, so the simulator runs there as a static page
and one PHP file: the page keeps the run, and each request to sim.php runs the harness once in its stateless mode
(harness/Stateless.cs, capture/replay/sim-stateless.js and sim.php). Nothing is written on the host during a play. The
zip unpacks into <live>:
  public/       the wiki, as built in build/wiki
  public/sim/   the simulator page, its scripts and art, options.json, art.json, the recording split into parts and
                sim.php
  hades-sim/    outside the web root: the harness built self-contained for linux-x64, the game data it reads and the
                flare-up's packs
The bundle carries the game's Logic.dll, for that private host only; client_lib.dll never goes in it.

Usage: bundle.py --wiki <dir> --harness <linux-x64 publish dir> --data <game data> --captures <recordings> --out <zip>
"""
import argparse
import importlib.util
import json
import pathlib
import shutil
import sys
import tempfile
import time
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
PROJECT = HERE.parent.parent
REPLAY = PROJECT / "capture" / "replay"
VIEWER = PROJECT / "viewer"
SITE = PROJECT / "data" / "site"

README = """# Hades' Star simulator

The Hades' Star wiki and the simulator, packed for a private PHP host. The wiki is at `/` and the simulator at
`/sim/`. The simulator plays the recorded Quantum Star flare-up and lets you take your Battleship over at any
recorded moment. It runs the game's own logic, so this bundle holds the game's `Logic.dll`; it is for a private host
only.

## Installing it

Unzip `hades-sim.zip` in the folder that holds the web root, so the wiki and the simulator page go in `public/` and
the simulator's engine in `hades-sim/` beside it, then open `https://<server>/` for the wiki and
`https://<server>/sim/` for the simulator. The host needs PHP with `proc_open` and nothing else: the harness in
`hades-sim/harness` carries its own .NET runtime. Opening `https://<server>/sim/sim.php` reports whether the harness
is in place.

## How it runs

The page holds the run. Each request to `sim.php` runs the harness once, for up to about 30 seconds of computing,
from the takeover or from a save of the star the page sends back, and answers with that stretch of the replay and
saves of the star along it. The page chains requests until it reaches 10 minutes past your last order, and goes on
from the latest save before a change when you change an order. Nothing is written on the host.

The recording holds other players' names, so keep the host on a private network.

## What is in it

- `public`: the wiki
- `public/sim`: the simulator page, its scripts and art, the recording split into parts and `sim.php`
- `hades-sim/harness`: the harness, built self-contained for linux-x64
- `hades-sim/data`: the game's data tables, the scripted player's strategies and the recorded spawn plans
- `hades-sim/flare-sim`: the flare-up's saves for each recorded session
"""


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def page(live, flare_sim, harness, data, captures):
    """public/sim: the page with the stand-in for its server, its files, and what sim_serve.py would answer."""
    sim = live / "public" / "sim"
    sim.mkdir(parents=True)
    html = (REPLAY / "sim.html").read_text()
    html = html.replace('<script src="sim.js"></script>',
                        '<script>window.SIM_ENDPOINT = "sim.php";</script>\n<script src="sim-stateless.js"></script>\n<script src="sim.js"></script>')
    html = html.replace("<head>", '<head>\n<meta name="robots" content="noindex, nofollow">', 1)
    (sim / "index.html").write_text(html)
    for name in ("sim.js", "sim-stateless.js", "sim.css", "sim.php"):
        shutil.copy(REPLAY / name, sim / name)
    for name in ("viewer.js", "viewer.css"):
        shutil.copy(VIEWER / name, sim / name)
    shutil.copy(SITE / "fonts" / "RobotoCondensed-Regular.ttf", sim / "font.ttf")
    shutil.copytree(SITE / "sprites-web", sim / "art")
    shutil.copytree(SITE / "models" / "textures", sim / "tex")
    shutil.copytree(SITE / "models" / "planets", sim / "planet")

    sim_serve = load("sim_serve", REPLAY / "sim_serve.py")
    sim_serve.CAPTURES, sim_serve.HARNESS, sim_serve.DATA = captures, harness, data
    # The joined recording and its split, as the simulator server keeps them: made again when older than the packs.
    recording = sim_serve.Recording(flare_sim)
    recording.ensure()
    while recording.state == "building":
        time.sleep(1)
    if recording.state != "ready":
        sys.exit(f"the recording is not ready: {recording.error}")
    maps = sim_serve.MAPS
    options = {"level": sim_serve.LEVEL, "seeds": sim_serve.SEEDS, "maps": {key: value["label"] for key, value in maps.items()},
               "ships": sim_serve.SHIPS, "bs": sim_serve.BATTLESHIP_LEVEL, "bsLevels": sim_serve.ship_levels("Battleship"),
               "fixes": sim_serve.DEFAULT_FIXES, "modules": sim_serve.module_catalogue(), "stars": {"flare": sim_serve.STARS["flare"]},
               "baseLevel": sim_serve.BASE_LEVEL, "baseLevels": sim_serve.base_levels(), "baseWeapons": sim_serve.BASE_WEAPONS,
               "baseWeaponChoices": sim_serve.base_weapons(),
               "loadouts": {key: sim_serve.strategy_loadout(value["strategy"]) for key, value in maps.items()},
               "ticksPerSecond": sim_serve.TICKS_PER_SECOND, "flareAfterLast": sim_serve.FLARE_AFTER_LAST_SECONDS,
               "fleet": sim_serve.flare_fleet(flare_sim), "packs": recording.packs(), "shipSlots": sim_serve.ship_slots()}
    loadout = sim_serve.strategy_loadout(maps["artifact"]["strategy"])
    options["defaultSetup"] = {"star": "flare", "seed": sim_serve.SEEDS[0], "maps": "artifact", "bs": sim_serve.BATTLESHIP_LEVEL,
                               "fleet": [loadout] * sim_serve.SHIPS, "fixes": sim_serve.DEFAULT_FIXES,
                               "baseLevel": sim_serve.BASE_LEVEL, "baseWeapons": sim_serve.BASE_WEAPONS}
    (sim / "options.json").write_text(json.dumps(options))
    (sim / "art.json").write_text(json.dumps(sim_serve.serve.art(), separators=(",", ":")))
    shutil.copytree(flare_sim / "recording", sim / "recording")


def engine(live, flare_sim, harness, data):
    """hades-sim: the harness, its data folder and the flare-up's packs."""
    private = live / "hades-sim"
    shutil.copytree(harness, private / "harness")
    (private / "harness" / "Harness").chmod(0o755)
    for name in ("csv", "strategies", "spawn-plans"):
        shutil.copytree(data / name, private / "data" / name)
    (private / "flare-sim").mkdir()
    for pack in sorted(flare_sim.glob("pack*")):
        (shutil.copytree if pack.is_dir() else shutil.copy2)(pack, private / "flare-sim" / pack.name)
    shutil.copy2(flare_sim / "player-names.json", private / "flare-sim" / "player-names.json")
    (private / "README.md").write_text(README)


def main():
    parser = argparse.ArgumentParser(description="Pack the wiki and the simulator for a private PHP host")
    parser.add_argument("--wiki", type=pathlib.Path, required=True)
    parser.add_argument("--harness", type=pathlib.Path, required=True, help="the harness published for linux-x64")
    parser.add_argument("--data", type=pathlib.Path, required=True, help="the harness's data folder")
    parser.add_argument("--captures", type=pathlib.Path, required=True, help="the recordings, holding flare-sim")
    parser.add_argument("--out", type=pathlib.Path, required=True)
    args = parser.parse_args()
    if (args.harness / "client_lib.dll").exists():
        sys.exit("client_lib.dll is in the harness build; stopping")
    if (args.wiki / "sim").exists():
        sys.exit("the wiki has a sim/ of its own, which the simulator would replace; stopping")
    flare_sim = args.captures / "flare-sim"
    with tempfile.TemporaryDirectory() as folder:
        live = pathlib.Path(folder)
        shutil.copytree(args.wiki, live / "public")
        page(live, flare_sim, args.harness.resolve(), args.data.resolve(), args.captures.resolve())
        engine(live, flare_sim, args.harness, args.data)
        partial = args.out.with_suffix(".partial")
        with zipfile.ZipFile(partial, "w", zipfile.ZIP_DEFLATED) as zipped:
            for path in sorted(live.rglob("*")):
                if path.name == ".DS_Store" or path.is_dir():
                    continue
                info = zipfile.ZipInfo.from_file(path, path.relative_to(live).as_posix())
                info.date_time = (1980, 1, 1, 0, 0, 0)
                info.compress_type = zipfile.ZIP_DEFLATED
                zipped.writestr(info, path.read_bytes())
        names = zipfile.ZipFile(partial).namelist()
        if any(name.endswith("client_lib.dll") for name in names):
            sys.exit("client_lib.dll is in the zip; stopping")
        partial.replace(args.out)
    print(f"packed {args.out.stat().st_size / 1e6:.0f} MB, {len(names)} files, into {args.out.name}; no client_lib.dll")


if __name__ == "__main__":
    main()
