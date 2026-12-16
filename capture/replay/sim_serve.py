"""Serves the simulator viewer (sim.html), and runs the simulator behind it (`make simulator`).

The simulator is the harness's lab run with orders (`run ... --orders`, harness/Sim.cs): the game's own logic
plays a Dark Red Star with the lab's scripted player flying each Battleship until the viewer's orders take it over,
in the manner of the game's White Star time machine. A change to the setup starts a fresh run from 0:00, so the same orders always give the same star. A change to the orders goes to the run
already going, as a rewind to the first tick where the orders differ (change_tick): the harness plays on from its
latest save of the star before that tick. It keeps saves only while every ship is flown by orders, so when the lab
player still flies one there, the harness refuses and a fresh run starts instead. Either way the viewer keeps showing
the old run up to the change, which the new one repeats exactly. The run rewrites its replay as it goes; the viewer
polls /api/state and reloads /replay.json when a newer one is written. A run stops at a horizon HORIZON_AHEAD_SECONDS
past the time being looked at (at least FIRST_HORIZON_SECONDS) and waits; the viewer asks for more (/api/extend) as its
time bar nears the end, so the star never ends but at a supernova.

Files go to ~/hades-lab/sim, or the folder --lab names; each server needs its own, as it
writes its orders and replay there. A Quantum Star plays on a star the capture saved (--quantum-star, a <n>-system.fb
inside ~/hades-captures): its runs read and write in that file's folder, because a recording and what is made from it
stay in ~/hades-captures. The recorded flare-up shows the recording itself (its visits joined by serve.join_visits into
recording.json.gz) until you take your Battleship over; a run then starts at that moment from the capture's pack (`rebuild
--pack`, harness Takeover.cs) with no recorded command after it but the flare-up's arrival. Its folder is --flare-sim,
inside ~/hades-captures, holding pack/ and what is made from it. Orders there are timed on the recording's clock, and a
run's own clock starts at the takeover, which is your earliest order or takeover rounded down to a replay frame. The
art, sprites and fonts come from serve.py, the replay viewer's server, so the two viewers draw the same way.
--harness names the Harness build and --data the game data it reads; --captures moves the recordings folder and --host
the address it answers on. On a PHP host that keeps
nothing between requests sim-stateless.js stands in for this server in the page, mirroring the
recorded flare-up's logic here (apply_flare, takeover_tick, flare_horizon, Recording.locate), so change the two together.
Usage: python3 -I sim_serve.py [--port 7100] [--lab ~/hades-lab/sim] [--quantum-star ~/hades-captures/qs-sim/00604-system.fb]
                               [--flare-sim ~/hades-captures/flare-sim] [--captures ~/hades-captures] [--host 127.0.0.1]
                               --harness <Harness executable> --data <data folder>
"""
import argparse
import collections
import hashlib
import importlib.util
import json
import os
import pathlib
import re
import subprocess
import threading
import time
import urllib.parse

HERE = pathlib.Path(__file__).resolve().parent
DEFAULT_LAB = pathlib.Path.home() / "hades-lab" / "sim"
TICKS_PER_SECOND = 20

_spec = importlib.util.spec_from_file_location("serve", HERE / "serve.py")
serve = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(serve)

LEVEL = 11
SEEDS = [12345, 6, 2, 3]
# Map sets as the lab trials run them: the maps before artifacts, and the artifact maps with the support wave held back.
MAPS = {
    "artifact": {"label": "Artifact maps", "strategy": "generated/check-newmaps-planets", "args": ["--support", "off"]},
    "old": {"label": "Maps without artifacts", "strategy": "generated/check-oldmaps-planets", "args": []},
}
# The lab player's switches (harness --fix) from the trial set that lost the fewest ships and planets.
DEFAULT_FIXES = ("rocketCapacity,bomberSectorDock,rushOccupies,movingBlast,blastMargin,retreatSafe,followStorm,decoyIntake,"
                 "stormsHarmless,decoyHydra,huntInHaven,safeLanding,empBeforeRetreat,exitFreeRoute,bomberDockDistance,"
                 "defenceReady,meetBomber,baitGuards")
SHIPS = 3
BATTLESHIP_LEVEL = 7
# A Quantum Star (harness Quantum.cs): the saved star in a flare-up with your base of the cerberus_stations row
# DN_Lv<level> and these weapons, one Battleship, for at most QUANTUM_SECONDS.
STARS = {"drs": "Dark Red Star 11", "quantum": "Quantum Star", "flare": "Quantum Star flare-up, 8 November 2026 (recorded)"}
BASE_LEVEL = 14
BASE_WEAPONS = ["QBBattery", "QBMassBattery", "QBLaser"]
# A flare-up's length (DNExpeditionTime): a Quantum Star run's cap.
QUANTUM_SECONDS = 86400
FIRST_HORIZON_SECONDS = 630
HORIZON_AHEAD_SECONDS = 300
CAPTURES = pathlib.Path.home() / "hades-captures"
# The Harness and the data folder it reads (csv/, strategies/, spawn-plans/), set by --harness and --data.
HARNESS = None
DATA = None
# The recorded flare-up (harness Takeover.cs): the recording until you take over, then the game's logic alone.
FLARE_TITLE = "Quantum Star: flare-up of 8 November 2026"
# Replay frames are this many ticks apart; a takeover starts on one, so the run's frames join the recording's.
FRAME_TICKS = 5
# A recorded flare-up run goes on this long past your last order or takeover, then stops.
FLARE_AFTER_LAST_SECONDS = 600
# The longest a page's request for the state is held while nothing changes (Simulator.state_after), and the least time
# it is held when only a run's progress has changed.
STATE_WAIT_SECONDS = 20
PROGRESS_SECONDS = 5
# A run's progress in its report: news to show, but not worth an answer of its own more often than PROGRESS_SECONDS.
PROGRESS_FIELDS = ("clock", "frames", "version", "log", "fits")
# Player ships' slot types in the modules table (a Battleship's four, a Transport's Trade, a Miner's Mining); a module with
# Hide 1 is a Cerberus or flagship one no player fits.
PLAYER_SLOTS = ("Weapon", "Shield", "Support", "Drone", "Trade", "Mining")
# The player ships whose modules the recorded flare-up's setup can change (capital_ships NewModuleSlots).
SLOTTED_SHIPS = ("Battleship", "Transport", "Miner")
# Seconds past the order being looked at that the run writes its replay first, so the viewer shows what follows it.
FOCUS_LEAD_SECONDS = 5


def strategy_loadout(strategy):
    path = DATA / "strategies" / "drs" / f"{strategy}.json"
    return json.loads(path.read_text())["loadout"]["modules"]


def ship_levels(ship):
    return sum(1 for name, row, first in serve.rows("capital_ships") if name == ship)


def base_levels():
    return sum(1 for name, row, first in serve.rows("cerberus_stations") if name.startswith("DN_Lv"))


def base_weapons():
    text = serve.strings()
    return [{"name": name, "title": text.get(row["TID"], name)} for name, row, first in serve.rows("modules")
            if first and name.startswith("QB") and row.get("SlotType") == "Weapon"]


def module_catalogue():
    text = serve.strings()
    catalogue = {}
    for name, row, first in serve.rows("modules"):
        if first:
            if row.get("SlotType") in PLAYER_SLOTS and row.get("Hide") != "1":
                catalogue[name] = {"name": name, "title": text.get(row["TID"], name), "slot": row["SlotType"], "icon": row.get("Icon") or None, "levels": 1}
        elif name in catalogue:
            catalogue[name]["levels"] += 1
    order = {slot: index for index, slot in enumerate(PLAYER_SLOTS)}
    return sorted(catalogue.values(), key=lambda module: (order[module["slot"]], module["title"]))


def ship_slots():
    """Each player ship's module slots at each of its levels (capital_ships NewModuleSlots, gained level by level)."""
    slots = {}
    for name, row, first in serve.rows("capital_ships"):
        if name in SLOTTED_SHIPS:
            levels = slots.setdefault(name, [])
            levels.append((levels[-1] if levels else []) + [slot for slot in (row.get("NewModuleSlots") or "").split("!") if slot])
    return slots


def orders_json(orders, takeovers, focus, horizon=None):
    """The orders as the harness reads them (Sim.cs), with a replay write FOCUS_LEAD_SECONDS past the focus and the
    horizon (in ticks; by default a little past the focus)."""
    checkpoints = [] if focus is None else [max(1, int((focus + FOCUS_LEAD_SECONDS) * TICKS_PER_SECOND))]
    if horizon is None:
        horizon = int(max(FIRST_HORIZON_SECONDS, (focus or 0) + HORIZON_AHEAD_SECONDS) * TICKS_PER_SECOND)
    return json.dumps({"orders": orders, "takeovers": takeovers, "checkpoints": checkpoints, "horizon": horizon})


def loadout_entry(entry):
    """One slot of a loadout as the harness takes it: "<slot>:<module>:<level>", or "<slot>::0" for an empty slot."""
    slot, name, level = str(entry).split(":")
    if name and not re.fullmatch(r"[A-Za-z0-9_]+", name):
        raise ValueError(f"bad module name {name}")
    return f"{int(slot)}:{name}:{int(level or 0)}"


def takeover_tick(orders, takeovers):
    """The recorded flare-up's takeover: the earliest order or takeover, rounded down to a replay frame; None when there
    is neither."""
    ticks = [order["tick"] for order in orders] + [entry["tick"] for entry in takeovers]
    return min(ticks) // FRAME_TICKS * FRAME_TICKS if ticks else None


def flare_horizon(orders):
    """A recorded flare-up run's end on its own clock: FLARE_AFTER_LAST_SECONDS past its last order, or its start."""
    return max([0] + [order["tick"] for order in orders]) + FLARE_AFTER_LAST_SECONDS * TICKS_PER_SECOND


def flare_fleet(folder):
    """Your stored fleet from the recorded session's player record (<n>-player.json, written by the capture's decode):
    the Battleship's slots at its level (capital_ships NewModuleSlots, gained level by level) and every module you have
    unlocked for a Battleship slot, at your level (stored from zero). None without a pack or a player record."""
    pack = folder / "pack" / "pack.json"
    if not pack.is_file():
        return None
    session = CAPTURES / json.loads(pack.read_text())["session"]
    records = sorted(session.glob("*-player.json"))
    if not records:
        return None
    record = json.loads(records[0].read_text())
    level = record.get("shipDesignLevels", {}).get("Battleship", 0) + 1
    slots = []
    for name, row, first in serve.rows("capital_ships"):
        if name == "Battleship" and len(slots) < 100:
            slots.append(row.get("NewModuleSlots", ""))
    slots = [slot for added in slots[:level] for slot in added.split("!") if slot]
    catalogue = {module["name"]: module for module in module_catalogue()}
    modules = [{**catalogue[entry["name"]], "level": entry["level"] + 1} for entry in record.get("modules", [])
               if entry["name"] in catalogue and entry["level"] >= 0]
    return {"level": level, "slots": slots, "modules": modules}


def shifted(orders, offset):
    """Orders on the recording's clock moved onto a run's clock that starts at offset ticks."""
    return [dict(order, tick=max(1, order["tick"] - offset)) for order in orders]


class Recording:
    """The recorded flare-up as one replay (serve.join_visits), built once into recording.json.gz from the sessions the
    packs name (pack/ and pack-<session>/, one for each session the client recorded the star in, as it reconnected),
    with where each visit sits on its clock (recording-visits.json), so a moment can be found in a visit and its pack.
    The page reads it split (serve.split_replay, in recording/): an index, then parts of frames as the time bar reaches
    them, since the whole of it takes more memory than a phone has. Every player, you included, is anonymous there
    ("Player <n>"), and runs show the same names through the map in player-names.json, which holds the real names and
    stays beside the packs, never in recording/."""

    def __init__(self, folder):
        self.folder = folder
        self.path = folder / "recording.json.gz"
        self.places_path = folder / "recording-visits.json"
        self.parts = folder / "recording"
        self.names = folder / "player-names.json"
        self.state = "missing"
        self.error = None
        self.places = []

    def packs(self):
        """Each pack's session name and its folder's name."""
        return {json.loads(pack.read_text())["session"]: pack.parent.name for pack in sorted(self.folder.glob("pack*/pack.json"))}

    def ensure(self):
        packs = sorted(self.folder.glob("pack*/pack.json"))
        if not packs:
            self.state, self.error = "missing", f"no pack in {self.folder} (the capture's rebuild --pack writes it)"
            return
        joined = self.path.is_file() and self.places_path.is_file() and self.path.stat().st_mtime >= max(pack.stat().st_mtime for pack in packs)
        if joined and self.split():
            self.places = json.loads(self.places_path.read_text())
            self.state = "ready"
            return
        self.state = "building"
        threading.Thread(target=self.build, args=(not joined,), daemon=True).start()

    def split(self):
        """Whether the split recording and its name map are there, and newer than the joined recording."""
        index = self.parts / "index.json.gz"
        return index.is_file() and self.names.is_file() and min(index.stat().st_mtime, self.names.stat().st_mtime) >= self.path.stat().st_mtime

    def build(self, join=True):
        try:
            if join:
                first = json.loads(sorted(self.folder.glob("pack*/pack.json"))[0].read_text())
                star = str(first["star"])
                sessions = [CAPTURES / name for name in self.packs()]
                joined, _, places = serve.join_visits(star, serve.session_visits(sessions, star), FLARE_TITLE)
                self.path.write_bytes(joined)
                self.places_path.write_text(json.dumps(places))
            _, names = serve.split_replay(self.path, self.parts, anonymous=True)
            self.names.write_text(json.dumps(names))
            self.places = json.loads(self.places_path.read_text())
            self.state = "ready"
        except (OSError, ValueError, KeyError) as error:
            self.state, self.error = "failed", str(error)

    def file(self, name):
        """A file of the split recording by name (index.json or part-<n>.json), gzip-compressed, or None."""
        if not re.fullmatch(r"index|part-\d{3}", name):
            return None
        path = self.parts / f"{name}.json.gz"
        return path.read_bytes() if path.is_file() else None

    def locate(self, seconds):
        """The pack folder, visit and seconds into it holding a moment of the recording, or None in a stretch not
        recorded or in a session with no pack."""
        packs = self.packs()
        for place in self.places:
            if place["start"] <= seconds <= place["end"] and place.get("session") in packs:
                return packs[place["session"]], place["number"], round(seconds - place["shift"], 3)
        return None


def change_tick(old_orders, orders, old_takeovers, takeovers):
    """The first tick at which two sets of orders and takeovers differ, or None when they are the same. An order that
    moved counts at both its old and its new tick."""
    ticks = []
    before = {order["id"]: order for order in old_orders}
    after = {order["id"]: order for order in orders}
    for order_id in before.keys() | after.keys():
        if before.get(order_id) != after.get(order_id):
            ticks += [order["tick"] for order in (before.get(order_id), after.get(order_id)) if order]
    before = {entry["ship"]: entry["tick"] for entry in old_takeovers}
    after = {entry["ship"]: entry["tick"] for entry in takeovers}
    for ship in before.keys() | after.keys():
        if before.get(ship) != after.get(ship):
            ticks += [tick for tick in (before.get(ship), after.get(ship)) if tick is not None]
    return min(ticks) if ticks else None


class Run:
    """One harness run: its process, and what its output has reported so far."""

    def __init__(self, number, lab, setup, orders, takeovers, focus, quantum_star, flare_sim, takeover=None):
        self.number = number
        self.state = "starting"
        self.clock = 0
        self.frames = 0
        self.version = 0
        self.ships = []
        self.fits = []
        self.results = {}
        self.takeovers = {}
        self.result = None
        self.base_down = None
        self.gate = None
        # The base the server set against you, in the recorded flare-up.
        self.base = None
        # In the recorded flare-up: the takeover tick on the recording's clock, which the run's own clock starts from,
        # and the harness's reason when it cannot take over there.
        self.takeover = takeover is not None
        self.offset = takeover[0] if takeover else 0
        self.error = None
        self.lines = collections.deque(maxlen=400)
        # The orders a rewind has been sent for, until the harness reports it; and what to do when it refuses one.
        self.rewinding = None
        self.on_refused = None
        # Called after each line of the run's output, so a page waiting on the state hears of it at once.
        self.on_change = None
        # The seconds the run last picked up from after a rewind, or None.
        self.resumed = None
        quantum = setup["star"] == "quantum"
        flare = setup["star"] == "flare"
        if quantum:
            lab = quantum_star.parent
        if flare:
            lab = flare_sim
            orders, takeovers = shifted(orders, self.offset), []
            focus = None if focus is None else max(0, focus - self.offset / TICKS_PER_SECOND)
        maps = MAPS[setup["maps"]]
        # Every simulator server running the flare-up or the Quantum Star shares its folder, so a server's files carry its
        # process id and it clears only its own.
        run_name = f"drs{LEVEL}-{setup['seed']}-{pathlib.Path(maps['strategy']).name}-{os.getpid()}"
        self.replay = lab / f"{run_name}.json"
        for stale in (self.replay, self.replay.with_name(self.replay.name + ".part")):
            stale.unlink(missing_ok=True)
        # A file of its own for each run: Docker Desktop's shared folders can show a container a file rewritten on the
        # host with the size it had before, cutting it short.
        for stale in lab.glob(f"orders-{os.getpid()}-*.json"):
            stale.unlink(missing_ok=True)
        self.orders_path = lab / f"orders-{os.getpid()}-{number}.json"
        self.orders_path.write_text(orders_json(orders, takeovers, focus, flare_horizon(orders) if flare else None))
        # As `make lab` starts it: the strategies by name, the recorded spawn plan when there is one, the replay.
        names = maps["strategy"].split(",")
        spawns = DATA / "spawn-plans" / f"drs{LEVEL}.json"
        command = [str(HARNESS), "run", str(DATA), str(LEVEL), "1", str(setup["seed"]), "--ships", str(SHIPS),
                   "--strategies", ",".join(str(DATA / "strategies" / "drs" / f"{name}.json") for name in names),
                   "--replay", str(self.replay), *(["--spawns", str(spawns)] if spawns.is_file() else []), *maps["args"],
                   "--modules", "|".join(setup["fleet"]), "--bs", str(setup["bs"]), "--orders", str(self.orders_path)]
        if quantum:
            command += ["--star-file", str(lab / quantum_star.name), "--quantum-base", f"{setup['baseLevel']}:{','.join(setup['baseWeapons'])}",
                        "--ships", "1", "--cap", str(QUANTUM_SECONDS)]
        if flare:
            pack, visit, seconds = takeover[1]
            command += ["--pack", str(lab / f"{pack}/pack.json"), "--takeover", f"{visit}:{seconds}", "--ships", "1", "--cap", str(QUANTUM_SECONDS)]
            if (flare_sim / "player-names.json").is_file():
                command += ["--names", str(lab / "player-names.json")]
            bases = ";".join(f"{base}:{','.join(weapons)}" for base, weapons in sorted(setup.get("bases", {}).items()))
            if bases:
                command += ["--base-weapons", bases]
            if setup.get("loadout"):
                command += ["--loadout", ",".join(setup["loadout"])]
            if setup.get("spawnLoadout"):
                command += ["--spawn-loadout", ",".join(setup["spawnLoadout"])]
            if setup.get("shipLoadouts"):
                command += ["--ship-loadouts", ";".join(f"{ship}={','.join(entries)}" for ship, entries in sorted(setup["shipLoadouts"].items()))]
            if setup.get("othersRecorded"):
                command += ["--others-recorded", "1"]
        if setup["fixes"].strip():
            command += ["--fix", setup["fixes"].strip()]
        self.process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        threading.Thread(target=self.read, daemon=True).start()

    def read(self):
        for raw in self.process.stdout:
            line = raw.rstrip("\n")
            self.lines.append(line)
            self.take(line)
            if self.on_change:
                self.on_change()
        code = self.process.wait()
        if self.state not in ("stopped", "refused"):
            self.state = "done" if code == 0 and self.result else "failed"
            if self.replay.exists():
                self.version += 1
        if self.on_change:
            self.on_change()

    def can_rewind(self):
        return self.process.poll() is None and self.state in ("running", "paused", "done", "rewinding")

    def rewind(self, tick, orders, takeovers):
        """Sends the orders to the run going, to change from this tick on (Sim.cs SimRewind)."""
        if self.takeover:
            tick, orders, takeovers = max(1, tick - self.offset), shifted(orders, self.offset), []
        # The orders go on the line, since the run's own file reaches it only as it was at the start.
        text = orders_json(orders, takeovers, tick / TICKS_PER_SECOND, flare_horizon(orders) if self.takeover else None)
        self.rewinding = {order["id"]: order["tick"] for order in orders}
        self.state = "rewinding"
        try:
            self.process.stdin.write(f"rewind {tick} {text}\n")
            self.process.stdin.flush()
        except (BrokenPipeError, ValueError):
            self.refused("the run had ended")

    def take(self, line):
        if line.startswith("sim ships "):
            self.ships = json.loads(line[len("sim ships "):])
            self.state = "running"
        elif line.startswith("sim clock "):
            self.clock = int(line.split()[2])
        elif line.startswith("sim frames "):
            self.frames = int(line.split()[2])
            self.version += 1
        elif line.startswith("sim paused "):
            self.state = "paused"
        elif line.startswith("sim ended "):
            self.state = "done"
        elif line.startswith("sim rewound "):
            # The run is back at this tick: what it reported for later ticks is to come again, and it reports its
            # takeovers and the base again.
            tick = int(line.split()[2])
            ticks = self.rewinding or {}
            self.results = {order_id: result for order_id, result in self.results.items() if ticks.get(order_id, tick + 1) <= tick}
            self.takeovers = {}
            self.base_down = None
            self.result = None
            self.clock = tick // TICKS_PER_SECOND
            self.frames = min(self.frames, tick // TICKS_PER_SECOND)
            self.rewinding = None
            self.resumed = tick // TICKS_PER_SECOND
            self.state = "running"
        elif line.startswith("sim rewind refused "):
            self.refused(line[len("sim rewind refused "):])
        elif line.startswith("sim extended "):
            self.state = "running"
        elif line.startswith("sim takeover "):
            _, _, ship, at = line.split(" ", 3)
            self.takeovers[ship] = at
        elif line.startswith("sim order "):
            # sim order <id> ran <clock> | sim order <id> refused <clock>: <reason>
            _, _, order_id, outcome, rest = line.split(" ", 4)
            at, _, reason = rest.partition(": ")
            self.results[order_id] = {"state": outcome, "at": at, "reason": reason or None}
        elif line.startswith("result: "):
            self.result = line[len("result: "):]
        elif line.startswith("sim error "):
            self.error = line[len("sim error "):]
            self.state = "failed"
        elif line.startswith("sim base destroyed "):
            self.base_down = line.split()[3]
        elif line.startswith("your gate: dock "):
            self.gate = int(line.split()[3])
            mine = re.search(r"your base: dock (\d+)", line)
            self.base = int(mine.group(1)) if mine else None
        elif "fitted " in line or "could not fit " in line:
            self.fits.append(line.strip())
        elif line.startswith("Unhandled exception"):
            # The harness's process stays up after an unhandled exception, so it is stopped here.
            self.state = "failed"
            self.process.kill()

    def extend(self, seconds):
        """Moves a paused or running run's horizon to this many seconds."""
        if self.process.poll() is None:
            try:
                self.process.stdin.write(f"extend {int(seconds * TICKS_PER_SECOND - self.offset)}\n")
                self.process.stdin.flush()
            except (BrokenPipeError, ValueError):
                pass

    def refused(self, reason):
        self.state = "refused"
        self.rewinding = None
        self.lines.append(f"rewind refused: {reason}; starting again from 0:00")
        if self.on_refused:
            threading.Thread(target=self.on_refused, daemon=True).start()

    def stop(self):
        self.state = "stopped"
        self.process.kill()

    def report(self):
        return {"number": self.number, "state": self.state, "clock": self.clock, "frames": self.frames, "version": self.version,
                "ships": self.ships, "fits": self.fits, "results": self.results, "takeovers": self.takeovers, "result": self.result, "baseDown": self.base_down, "gate": self.gate, "base": self.base,
                "resumed": self.resumed, "takeover": self.offset / TICKS_PER_SECOND if self.takeover else None, "error": self.error,
                "log": list(self.lines)[-60:]}


class Simulator:
    def __init__(self, lab, quantum_star, flare_sim, recording):
        self.lab = lab
        self.quantum_star = quantum_star
        self.flare_sim = flare_sim
        self.recording = recording
        self.lock = threading.Lock()
        # Woken when the state may have changed, for pages waiting on it (state_after).
        self.changed = threading.Condition()
        loadout = strategy_loadout(MAPS["artifact"]["strategy"])
        # The recorded flare-up when its pack is there: watching it starts no run.
        self.setup = {"star": "flare" if any(flare_sim.glob("pack*/pack.json")) else "drs", "seed": SEEDS[0], "maps": "artifact", "bs": BATTLESHIP_LEVEL, "fleet": [loadout] * SHIPS, "fixes": DEFAULT_FIXES,
                      "baseLevel": BASE_LEVEL, "baseWeapons": BASE_WEAPONS}
        self.orders = []
        self.takeovers = []
        # Each other star's orders and takeovers, kept while the setup plays another star (the page puts them here).
        self.stash = {}
        self.run = None
        self.count = 0
        # Seconds into the run of the latest change to the orders, which the viewer keeps the old run up to; None after
        # a change to the setup.
        self.change = None

    def apply(self, body):
        with self.lock:
            setup = body.get("setup") or self.setup
            star = setup.get("star", "drs")
            if star not in STARS:
                raise ValueError(f"unknown star {star}")
            # The arena's map is an artifact map emptied of Cerberus.
            maps = "artifact" if star in ("quantum", "flare") else setup.get("maps")
            if maps not in MAPS:
                raise ValueError(f"unknown map set {maps}")
            setup = {"star": star, "seed": int(setup["seed"]), "maps": maps, "bs": int(setup["bs"]), "fixes": str(setup.get("fixes", "")),
                     "fleet": [str(loadout) for loadout in setup["fleet"]][:SHIPS],
                     "baseLevel": int(setup.get("baseLevel", BASE_LEVEL)), "baseWeapons": [str(name) for name in setup.get("baseWeapons", BASE_WEAPONS)],
                     "bases": {str(int(base)): [str(name) for name in weapons] for base, weapons in (setup.get("bases") or {}).items()},
                     "loadout": [loadout_entry(entry) for entry in (setup.get("loadout") or [])],
                     # Other players' ships refitted at the takeover, by object id.
                     "shipLoadouts": {str(int(ship)): [loadout_entry(entry) for entry in entries] for ship, entries in (setup.get("shipLoadouts") or {}).items() if entries},
                     "spawnLoadout": [loadout_entry(entry) for entry in (setup.get("spawnLoadout") or [])],
                     # Other players' recorded commands go on after the takeover (harness --others-recorded).
                     "othersRecorded": bool(setup.get("othersRecorded"))}
            orders = [{"id": str(o["id"]), "tick": int(o["tick"]), "ship": int(o["ship"]), "kind": str(o["kind"]),
                       **({"dock": int(o["dock"])} if o.get("dock") is not None else {}),
                       **({"module": str(o["module"])} if o.get("module") else {}),
                       **({"target": int(o["target"])} if o.get("target") else {}),
                       # Another player's ship by object id, flown as its owner (harness Sim.cs ShipId, TargetId).
                       **({"shipId": int(o["shipId"])} if o.get("shipId") else {}),
                       **({"targetId": int(o["targetId"])} if o.get("targetId") else {})}
                      for o in body.get("orders", self.orders)]
            takeovers = [{"ship": int(t["ship"]), "tick": int(t["tick"])} for t in body.get("takeovers", self.takeovers)]
            if isinstance(body.get("stash"), dict):
                self.stash = {str(star): kept for star, kept in body["stash"].items() if star in STARS}
            if star == "flare":
                return self.apply_flare(setup, orders, takeovers, body.get("focus"))
            same_setup = setup == self.setup
            change = change_tick(self.orders, orders, self.takeovers, takeovers) if same_setup else None
            self.setup, self.orders, self.takeovers = setup, orders, takeovers
            self.change = None if not same_setup else change / TICKS_PER_SECOND if change is not None else self.change
            if same_setup and change is None and self.run and self.run.state != "failed":
                return
            if same_setup and change is not None and self.run and self.run.can_rewind():
                self.run.rewind(change, orders, takeovers)
                return
            self.start(body.get("focus") if self.change is None else self.change)

    def apply_flare(self, setup, orders, takeovers, focus):
        """The recorded flare-up: no run until a takeover; a new run when the takeover or the setup changes, else the run
        going rewinds to the change. Call with the lock held."""
        tick = takeover_tick(orders, takeovers)
        place = None
        if tick is not None:
            if self.recording.state != "ready":
                raise ValueError("the recording is not ready yet")
            place = self.recording.locate(tick / TICKS_PER_SECOND)
            if place is None:
                raise ValueError(f"nothing was recorded at {tick / TICKS_PER_SECOND:.1f} s, so there is no star to take over there")
        same = setup == self.setup and self.run is not None and self.run.offset == tick and self.run.state != "failed"
        change = change_tick(self.orders, orders, self.takeovers, takeovers) if same else None
        self.setup, self.orders, self.takeovers = setup, orders, takeovers
        if tick is None:
            if self.run:
                self.run.stop()
            self.run, self.change = None, None
            return
        if same and change is None:
            return
        if same and self.run.can_rewind():
            self.change = change / TICKS_PER_SECOND
            self.run.rewind(change, orders, takeovers)
            return
        self.change = tick / TICKS_PER_SECOND
        self.start(focus, (tick, place))

    def start(self, focus, takeover=None):
        """A fresh run of the setup and orders from 0:00, or in the recorded flare-up from its takeover; call with the lock
        held."""
        if self.run:
            self.run.stop()
        self.count += 1
        self.lab.mkdir(parents=True, exist_ok=True)
        if self.setup["star"] == "quantum" and not self.quantum_star.is_file():
            raise ValueError(f"no saved Quantum Star at {self.quantum_star}")
        run = Run(self.count, self.lab, self.setup, self.orders, self.takeovers, focus, self.quantum_star, self.flare_sim, takeover)
        run.on_refused = lambda: self.refused(run)
        run.on_change = self.touch
        self.run = run

    def refused(self, run):
        """A run refused a rewind: the same orders from 0:00, unless another run has taken its place since."""
        with self.lock:
            if self.run is run:
                self.start(self.change)

    def extend(self, seconds):
        with self.lock:
            if self.run:
                self.run.extend(seconds)

    def state(self):
        with self.lock:
            return {"setup": self.setup, "orders": self.orders, "takeovers": self.takeovers, "stash": self.stash, "change": self.change,
                    "recording": {"state": self.recording.state, "error": self.recording.error},
                    "run": self.run.report() if self.run else None}

    def touch(self):
        with self.changed:
            self.changed.notify_all()

    def state_after(self, since, until=None, wait_seconds=STATE_WAIT_SECONDS):
        """The state for a page that last had the revision since, held until it is worth sending (long polling): at once
        when something the page acts on changes (a run starting, stopping or being replaced, an order's outcome, the ships,
        the setup or the orders) or when the run's frames reach until (seconds on the run's clock: the moment a change
        the page waits to show is at); after PROGRESS_SECONDS when only the run's progress has (PROGRESS_FIELDS: it
        reports every second of game time while it computes); else after wait_seconds. With no revision, at once. A
        revision is the fingerprint of the state without the progress, then with it. A run's output and every apply wake
        the wait (touch); anything else is seen within a second."""
        def fingerprint(value):
            return hashlib.sha1(json.dumps(value, sort_keys=True).encode()).hexdigest()[:16]

        start = time.monotonic()
        last_key, _, last_full = (since or "").partition("|")
        while True:
            state = self.state()
            run = state["run"]
            key = fingerprint({**state, "run": run and {k: v for k, v in run.items() if k not in PROGRESS_FIELDS}})
            full = fingerprint(state)
            waited = time.monotonic() - start
            reached = until is not None and run is not None and run["frames"] >= until
            if (since is None or key != last_key or reached or (full != last_full and waited >= PROGRESS_SECONDS)
                    or waited >= wait_seconds):
                return {**state, "revision": f"{key}|{full}"}
            with self.changed:
                self.changed.wait(timeout=min(1.0, max(0.05, wait_seconds - waited)))


def handler(simulator, art_json, options_json):
    base = serve.handler(None, art_json)

    class Handler(base):
        def send_json(self, value, status=200):
            body = json.dumps(value).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            path = self.path.split("?")[0]
            if path in ("/", "/sim.html"):
                return self.send((HERE / "sim.html").read_bytes(), "text/html")
            if path == "/sim.js":
                return self.send((HERE / "sim.js").read_bytes(), "text/javascript")
            if path == "/sim.css":
                return self.send((HERE / "sim.css").read_bytes(), "text/css")
            if path == "/api/options":
                return self.send(options_json, "application/json")
            if path == "/api/state":
                query = urllib.parse.parse_qs(urllib.parse.urlsplit(self.path).query)
                until = query.get("until", [None])[0]
                return self.send_json(simulator.state_after(query.get("since", [None])[0], float(until) if until else None))
            if path.startswith("/recording/") and path.endswith(".json"):
                if simulator.recording.state != "ready":
                    return self.send_json({"state": simulator.recording.state, "error": simulator.recording.error}, 503)
                body = simulator.recording.file(path[len("/recording/"):-len(".json")])
                if body is None:
                    return self.send_error(404)
                if "gzip" in self.headers.get("Accept-Encoding", ""):
                    return self.send(body, "application/json", encoding="gzip")
                return self.send(serve.gzip.decompress(body), "application/json")
            if path == "/replay.json":
                run = simulator.run
                if run is None or not run.replay.exists():
                    return self.send_error(404)
                return self.send(run.replay.read_bytes(), "application/json")
            return super().do_GET()

        def do_POST(self):
            path = self.path.split("?")[0]
            if path not in ("/api/apply", "/api/extend"):
                return self.send_error(404)
            length = int(self.headers.get("Content-Length", "0"))
            try:
                body = json.loads(self.rfile.read(length) or b"{}")
                if path == "/api/extend":
                    simulator.extend(float(body["to"]))
                else:
                    simulator.apply(body)
            except (ValueError, KeyError, TypeError) as error:
                return self.send_json({"error": str(error)}, 400)
            simulator.touch()
            return self.send_json(simulator.state())

    return Handler


def main():
    parser = argparse.ArgumentParser(description="Serve the simulator viewer")
    parser.add_argument("--port", type=int, default=7100)
    parser.add_argument("--lab", type=pathlib.Path, default=DEFAULT_LAB, help="the folder for this server's orders and replay")
    parser.add_argument("--quantum-star", type=pathlib.Path, help="a saved Quantum Star (<n>-system.fb) inside the captures folder")
    parser.add_argument("--flare-sim", type=pathlib.Path, help="the recorded flare-up's folder (packs and joined recording), inside the captures folder")
    parser.add_argument("--captures", type=pathlib.Path, help="the recordings folder, by default ~/hades-captures")
    parser.add_argument("--host", default="127.0.0.1", help="the address to answer on")
    parser.add_argument("--harness", type=pathlib.Path, required=True, help="the Harness executable runs start")
    parser.add_argument("--data", type=pathlib.Path, required=True, help="the data folder it reads")
    args = parser.parse_args()
    global CAPTURES, HARNESS, DATA
    if args.captures:
        CAPTURES = args.captures.expanduser().resolve()
    HARNESS, DATA = args.harness.expanduser().resolve(), args.data.expanduser().resolve()
    art_json = json.dumps(serve.art()).encode()
    options = {"level": LEVEL, "seeds": SEEDS, "maps": {key: value["label"] for key, value in MAPS.items()}, "ships": SHIPS,
               "bs": BATTLESHIP_LEVEL, "bsLevels": ship_levels("Battleship"), "fixes": DEFAULT_FIXES, "modules": module_catalogue(),
               "stars": STARS, "baseLevel": BASE_LEVEL, "baseLevels": base_levels(), "baseWeapons": BASE_WEAPONS, "baseWeaponChoices": base_weapons(),
               "loadouts": {key: strategy_loadout(value["strategy"]) for key, value in MAPS.items()}, "ticksPerSecond": TICKS_PER_SECOND,
               "flareAfterLast": FLARE_AFTER_LAST_SECONDS, "shipSlots": ship_slots()}
    quantum_star = (args.quantum_star or CAPTURES / "qs-sim" / "00604-system.fb").expanduser().resolve()
    if not quantum_star.is_relative_to(CAPTURES.resolve()):
        parser.error("--quantum-star must be inside ~/hades-captures, where recordings and what is made from them stay")
    flare_sim = (args.flare_sim or CAPTURES / "flare-sim").expanduser().resolve()
    if not flare_sim.is_relative_to(CAPTURES.resolve()):
        parser.error("--flare-sim must be inside ~/hades-captures, where recordings and what is made from them stay")
    recording = Recording(flare_sim)
    recording.ensure()
    options["fleet"] = flare_fleet(flare_sim)
    simulator = Simulator(args.lab.expanduser().resolve(), quantum_star, flare_sim, recording)
    if not quantum_star.is_file():
        # Without its star file the assumed Quantum Star is not offered.
        options["stars"] = {key: label for key, label in STARS.items() if key != "quantum"}
    server = serve.http.server.ThreadingHTTPServer((args.host, args.port), handler(simulator, art_json, json.dumps(options).encode()))
    print(f"simulator viewer: http://{args.host}:{args.port}/", flush=True)
    try:
        server.serve_forever()
    finally:
        if simulator.run:
            simulator.run.stop()


if __name__ == "__main__":
    main()
