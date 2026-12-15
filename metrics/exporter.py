"""Prometheus metrics for the watching account's home star, read from the watcher's files.

Usage: python3 -I exporter.py --watcher <folder> [--port 9470]

Serves /metrics. Each request reads, under the watcher's recordings folder (~/hades-captures/watcher):
- live/service.json, which the watcher service rewrites every 15 seconds (watcher/Service.cs WriteServiceState): whether
  it is up and logged in, and when it next logs in (hades_service_*); a file not rewritten for SERVICE_STALE_SECONDS
  means the service is down.
- live/home.json, which the watcher rewrites about once a second while it is in its home star (watcher/HomeLive.cs,
  capture/HomeView.cs, and its replay part from capture/Replay.cs). The star's series (hades_home_*, hades_player_*,
  hades_holder_*, hades_sector_*, hades_asteroid_*, hades_building_*, hades_scan_*, hades_miner_*, hades_ship_*,
  hades_planet_*, hades_moon_*) are served only while that file is live and fresh, so a chart shows a gap while nobody
  is logged in, when the server does not tick the star at all.
- watcher.log, every job's log (hades_watcher_*): running totals counted from the start of the file, and the last
  values the log states, which stay available while nobody is logged in.
- session-*/index.tsv, one per login (hades_session_*): sessions, time connected, and messages and bytes by job,
  direction and message class.
- tables/<newest>/csv/yellow_star_sectors.csv, for each sector type's most asteroid fields;
- fulltest/forecast.txt, the full-planet test's forecast (hades_forecast_counter, during its login windows; Forecast).
- live/qs.json and qs/flare-*.json, the service's Quantum Star watch (hades_qs_*, qs_metrics.py beside this file): the
  star now while the watch is in it, and the totals of the flare-up under way.
"""

import argparse
import calendar
import importlib.util
import csv
import json
import math
import re
import time
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path

# The live file counts as current for this long after its last write; the watcher writes it every second.
FRESH_SECONDS = 15
# The service's state file counts as current for this long; the service writes it every 15 seconds.
SERVICE_STALE_SECONDS = 90
# HomeView's sector states.
SECTOR_STATES = {0: "hidden", 1: "scannable", 2: "explored"}
EXPLORED = 2
# The watcher's descriptions (watcher/Program.cs Describe) of the reasons worth charting, served from zero so the
# first of each counts as an increase.
KNOWN_DISCONNECTS = (
    "out of sync with the server",
    "the account logged in on another device",
    "the server ends every login after 6 hours",
    "server maintenance",
    "no connection to the server",
)
# A mining job's announced visit counts until this long after it was due; one not made by then means the job stopped.
NEXT_VISIT_GRACE = 20 * 60
# What a Miner can be doing, in the order of hades_miner_state_code.
MINER_STATES = ("waiting for orders", "mining", "flying to a field", "flying to unload", "other")
ROLL_CAUSES = ("shipment", "shipment, all full", "asteroid regrowth", "unexplained")
JOBS = ("mine", "scan", "home", "record")
LOG_LINE = re.compile(r"^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)Z (.*)$")
ROLL = re.compile(r"^roll: counter (\d+) -> (\d+): (.*)$")
COUNTER_STATED = re.compile(r"^(?:home star loaded: counter|leaving: counter|plan from counter) (\d+)")
COMMAND_RAN = re.compile(r"^the game ran (\w+)")
# The scan counter's levers (watcher/ArtifactBrake.cs, MiningDuty.cs) and the scan's crystal speed-ups, as the jobs log them.
BRAKE_STARTED = re.compile(r"^the counter would be (\d+) past \d+ at the finish: braking")
SCAN_SPEEDUP = re.compile(r"^speeding up the scan for (\d+) crystals")
# The watcher's own errors, which its log marked PROBLEM up to 21 November 2026 and LOCAL since: a command the client
# refused or would not send, an effect its own checks did not see, a transport's run cut short.
OWN_ERRORS_MARKED_PROBLEM = tuple("PROBLEM: " + start for start in (
    "the client refused a command", "the client would not send", "no sign of", "the visit ended before seeing",
    "leaving with finished research", "no shipment drone appeared", "transport ", "the stop ", "no leg for "))
COMMAND_SKIPPED = re.compile(r"^PROBLEM: the game skipped (\w+)")
LEG = re.compile(r"^sending transport (\d+) to (.+?) for ([\d.]+) hydrogen(?:, delivering (.+))?$")
LOADING = re.compile(r"^transport (\d+) loading (.+?) at (.+)$")
UNLOADING = re.compile(r"^transport (\d+) unloading (.+?) at (.+?) for a later run$")
PLAN = re.compile(r"^shipment plan: (\d+) shipments, (\d+) delivered for (\d+) credits, (\d+) left nearer their destination; "
                  r"(\d+) hydrogen(?:, \d+ transports?)?(?:; (\d+) wait for the next run)?")
# The log says "asteroid fields" up to 20 November 2026 and "asteroids" after; the parsers take both.
SURVEY = re.compile(r"^hydrogen (\d+) of (\d+); (\d+) asteroid(?: field)?s? holding (\d+) hydrogen; (\d+) Miner")
VISIT = re.compile(r"^connecting; recording to \S*session-\d{8}-\d{6}(?:-(mine|scan|home))?(?:-\d+)?$")
NEXT_VISIT = re.compile(r"^(?:next|first) visit in (\d+) min")
NOTICE = re.compile(r"^game notice: (\w+)")
PUSH = re.compile(r"^server info PushNotification (\w+)")
SCAN_PLAN = re.compile(r"^planning the scan of hex (\d+) with the scanner in hex (\d+), for (\d+) credits")
STAR_DATA = re.compile(r"compressed size=(\d+) bytes, decompressed size=(\d+) bytes")
SESSION_NAME = re.compile(r"^session-(\d{8})-(\d{6})(?:-(mine|scan|home))?(?:-\d+)?$")


class Metrics:
    """Prometheus text exposition, each family's HELP and TYPE written once before its samples."""

    def __init__(self):
        self.families = {}

    def add(self, name, value, help_text, metric_type="gauge", **labels):
        if value is None:
            return
        family = self.families.setdefault(name, (help_text, metric_type, []))
        label_text = ",".join(f'{key}="{escape(str(text))}"' for key, text in labels.items())
        number = round(value, 3) if isinstance(value, float) else value
        family[2].append(f"{name}{{{label_text}}} {number}" if label_text else f"{name} {number}")

    def text(self):
        lines = []
        for name, (help_text, metric_type, samples) in self.families.items():
            lines.append(f"# HELP {name} {help_text}")
            lines.append(f"# TYPE {name} {metric_type}")
            lines.extend(samples)
        return "\n".join(lines) + "\n"


def escape(text):
    return text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")


def ids(text):
    return [part for part in (text or "").split(", ") if part.strip()]


def bump(totals, key, amount=1):
    totals[key] = totals.get(key, 0) + amount


def read_json(path):
    """The live file, or None; a read that meets a half-written file is tried again."""
    for _ in range(3):
        try:
            with open(path, encoding="utf-8") as handle:
                return json.load(handle)
        except FileNotFoundError:
            return None
        except (json.JSONDecodeError, UnicodeDecodeError, OSError):
            time.sleep(0.1)
    return None


class AsteroidLimits:
    """Sector type name to AsteroidsMax, from the newest data tables the watcher kept, reloaded when they change."""

    def __init__(self, watcher):
        self.tables = watcher / "tables"
        self.source = None
        self.limits = {}

    def get(self):
        candidates = sorted(self.tables.glob("*/csv/yellow_star_sectors.csv"), key=lambda path: path.stat().st_mtime)
        if not candidates:
            return {}
        newest = candidates[-1]
        stamp = (newest, newest.stat().st_mtime)
        if stamp != self.source:
            with open(newest, encoding="utf-8", newline="") as handle:
                self.limits = {row["Name"]: int(row["AsteroidsMax"] or 0) for row in csv.DictReader(handle) if row.get("Name")}
            self.source = stamp
        return self.limits


class Forecast:
    """The full-planet test's forecast (tooling/dev/rolltest writes fulltest/forecast.txt): for each login window, the
    counter the watcher should see under each rule. Served only while a window runs, at the time it describes, so each
    rule's line draws beside the live counter as the login goes; VictoriaMetrics serves no points ahead of the present,
    so a forecast cannot be stored in advance. Under "full planets skip" the server disconnects the watcher out of sync
    soon after a full planet's firing, and that window's line ends there."""

    RULES = (("H1", "full planets roll"), ("H2", "full planets skip"))
    WINDOW = re.compile(r"^-- Window (\w+): (\d\d)-(\d\d) (\d\d:\d\d:\d\d) to (\d\d:\d\d:\d\d)Z, the star loaded at (\d\d:\d\d:[\d.]+)Z")
    AFTER = re.compile(r"^after the fast-forward:\s+H1 (\d+), H2 (\d+)")
    ROLL = re.compile(r"^\s+(\d\d)-(\d\d) (\d\d:\d\d:[\d.]+)Z \(subtick \d+\): .*counter (\d+) -> (\d+)")
    H2_LOGOUT = re.compile(r"the H2 server's logout is about (\d\d:\d\d:\d\d)Z")
    WRITTEN = re.compile(r"written (\d{4})-")

    def __init__(self, watcher):
        self.path = watcher / "fulltest" / "forecast.txt"
        self.stamp = None
        self.windows = []

    def load(self):
        try:
            stamp = self.path.stat().st_mtime
        except FileNotFoundError:
            self.windows = []
            return
        if stamp == self.stamp:
            return
        self.stamp = stamp
        self.windows = []
        year = time.gmtime().tm_year
        window = None

        def at(month, day, clock):
            whole, _, part = clock.partition(".")
            return calendar.timegm(time.strptime(f"{year}-{month}-{day} {whole}", "%Y-%m-%d %H:%M:%S")) + float(f"0.{part or 0}")

        for line in self.path.read_text(encoding="utf-8", errors="replace").splitlines():
            if found := self.WRITTEN.search(line):
                year = int(found.group(1))
            if found := self.WINDOW.match(line):
                month, day = found.group(2), found.group(3)
                window = {"name": found.group(1), "loaded": at(month, day, found.group(6)), "end": at(month, day, found.group(5)),
                          "start": {}, "rolls": [], "h2_end": None, "date": (month, day)}
                self.windows.append(window)
            elif line.startswith("-- "):
                window = None
            if window is None:
                continue
            if found := self.AFTER.match(line):
                window["start"] = {"H1": int(found.group(1)), "H2": int(found.group(2))}
            elif found := self.ROLL.match(line):
                window["rolls"].append((at(found.group(1), found.group(2), found.group(3)), int(found.group(5)) - int(found.group(4))))
            elif found := self.H2_LOGOUT.search(line):
                window["h2_end"] = at(*window["date"], found.group(1))

    def values(self, now):
        """(window, rule, counter) for each rule with a value at `now`."""
        self.load()
        for window in self.windows:
            if not window["start"] or not window["loaded"] <= now < window["end"]:
                continue
            rolled = sum(delta for when, delta in window["rolls"] if when <= now)
            for key, rule in self.RULES:
                if key == "H2" and window["h2_end"] is not None and now >= window["h2_end"]:
                    continue
                yield window["name"], rule, window["start"][key] + rolled


class LogTotals:
    """Running totals and last stated values from watcher.log, read on from where the last request stopped; a shorter
    file starts them over."""

    def __init__(self, path):
        self.path = path
        self.reset()

    def reset(self):
        self.offset = 0
        self.lines = 0
        self.rolls = 0
        self.causes = {}
        self.problems = 0
        self.local_issues = 0
        self.logins = 0
        self.commands = {}
        self.command_runs = {}
        self.command_skips = {}
        self.disconnects = {}
        self.phone_logins = 0
        self.visits = {}
        self.notices = {}
        self.pushes = {}
        self.legs = 0
        self.leg_hydrogen = 0.0
        self.legs_delivering = 0
        self.delivering = 0
        self.loaded = 0
        self.unloaded = 0
        self.runs_over = 0
        self.plans = 0
        self.planned = {"shipments": 0, "delivered": 0, "credits": 0, "staged": 0, "hydrogen": 0}
        self.last_plan = None
        self.programs = 0
        self.miner_idle_visits = 0
        self.speedup_programs = 0
        self.miner_stops = 0
        self.brakes = 0
        self.brake_rolls = 0
        self.brakes_given_up = 0
        self.scan_speedups = 0
        self.scan_speedup_crystals = 0
        self.miner_stays = 0
        self.scan_plans = 0
        self.star_loads = 0
        self.last_star_size = None
        self.survey = None
        self.counter = None
        self.next_visit = None
        self.last = None

    def update(self):
        try:
            size = self.path.stat().st_size
        except FileNotFoundError:
            self.reset()
            return
        if size < self.offset:
            self.reset()
        with open(self.path, "rb") as handle:
            handle.seek(self.offset)
            data = handle.read()
        # Only whole lines; a line still being written waits for the next request.
        end = data.rfind(b"\n") + 1
        self.offset += end
        for raw in data[:end].decode("utf-8", "replace").splitlines():
            self.count(raw)

    def count(self, raw):
        match = LOG_LINE.match(raw)
        if not match:
            return
        at = calendar.timegm(time.strptime(match.group(1), "%Y-%m-%d %H:%M:%S"))
        self.last = at
        self.lines += 1
        text = match.group(2)
        # PROBLEM: trouble talking to the server or the client library; LOCAL: the watcher's own errors (watcher/Outcomes.cs).
        # Lines from before that rule marked some of the watcher's own errors PROBLEM; they count as local.
        if "PROBLEM:" in text and not text.startswith(OWN_ERRORS_MARKED_PROBLEM):
            self.problems += 1
        elif text.startswith("LOCAL:") or text.startswith(OWN_ERRORS_MARKED_PROBLEM):
            self.local_issues += 1
        if text == "logged in":
            self.logins += 1
        if text.startswith("the game ran "):
            bump(self.commands, "ran")
        elif text.startswith("PROBLEM: the game skipped "):
            bump(self.commands, "skipped")
        elif text.startswith("PROBLEM: the server did not schedule "):
            bump(self.commands, "not scheduled")
        if found := COMMAND_RAN.match(text):
            bump(self.command_runs, found.group(1))
        if found := COMMAND_SKIPPED.match(text):
            bump(self.command_skips, found.group(1))
        if text.startswith("connection ended ("):
            bump(self.disconnects, text[len("connection ended ("):].split(")")[0])
        elif "the server ended the login: " in text:
            bump(self.disconnects, text.split("the server ended the login: ", 1)[1].split(";")[0])
        if text.startswith("the account was logged in on another device"):
            self.phone_logins += 1
        if found := ROLL.match(text):
            self.rolls += int(found.group(2)) - int(found.group(1))
            self.counter = (int(found.group(2)), at)
            for cause in found.group(3).split("; "):
                if cause.startswith("shipment timer of"):
                    bump(self.causes, "shipment, all full" if cause.endswith("(all full)") else "shipment")
                elif cause.startswith(("asteroid grown", "asteroid field grown")):
                    bump(self.causes, "asteroid regrowth")
                else:
                    bump(self.causes, "unexplained")
        if found := COUNTER_STATED.match(text):
            self.counter = (int(found.group(1)), at)
        if found := VISIT.match(text):
            job = found.group(1) or "record"
            bump(self.visits, job)
            if job != "mine":
                self.next_visit = None
        if found := NEXT_VISIT.match(text):
            self.next_visit = at + 60 * int(found.group(1))
        if found := NOTICE.match(text):
            bump(self.notices, found.group(1))
        if found := PUSH.match(text):
            bump(self.pushes, found.group(1))
        if found := LEG.match(text):
            self.legs += 1
            self.leg_hydrogen += float(found.group(3))
            if found.group(4):
                self.legs_delivering += 1
                self.delivering += len(ids(found.group(4)))
        if found := LOADING.match(text):
            self.loaded += len(ids(found.group(2)))
        if found := UNLOADING.match(text):
            self.unloaded += len(ids(found.group(2)))
        if text == "the shipment run is over":
            self.runs_over += 1
        if found := PLAN.match(text):
            self.plans += 1
            shipments, delivered, credits, staged, hydrogen = (int(found.group(n)) for n in range(1, 6))
            for key, value in (("shipments", shipments), ("delivered", delivered), ("credits", credits), ("staged", staged), ("hydrogen", hydrogen)):
                self.planned[key] += value
            self.last_plan = {"shipments": shipments, "delivered": delivered, "credits": credits, "staged": staged,
                              "hydrogen": hydrogen, "waiting for the next run": int(found.group(6) or 0)}
        if text.startswith("programming the Miner to mine "):
            self.programs += 1
        if text.startswith("speed-up: programming the Miner to mine "):
            self.programs += 1
            self.speedup_programs += 1
        if text.startswith("speed-up: stopping the Miner at "):
            self.miner_stops += 1
        found = BRAKE_STARTED.match(text)
        if found:
            self.brakes += 1
            self.brake_rolls += int(found.group(1))
        if text.startswith("brake: ") and text.endswith("giving the brake up"):
            self.brakes_given_up += 1
        found = SCAN_SPEEDUP.match(text)
        if found:
            self.scan_speedups += 1
            self.scan_speedup_crystals += int(found.group(1))
        if text.startswith(("no asteroid holds hydrogen", "no asteroid field holds hydrogen")):
            self.miner_idle_visits += 1
        if text.startswith("staying while the Miner works"):
            self.miner_stays += 1
        if SCAN_PLAN.match(text):
            self.scan_plans += 1
        if text.startswith("Received solar system data"):
            self.star_loads += 1
            if found := STAR_DATA.search(text):
                self.last_star_size = (int(found.group(1)), int(found.group(2)))
        if found := SURVEY.match(text):
            self.survey = tuple(int(found.group(n)) for n in range(1, 6)) + (at,)


class Sessions:
    """Each session folder's index.tsv summed up, re-read only when it changes."""

    def __init__(self, watcher):
        self.watcher = watcher
        self.cache = {}

    def summaries(self):
        seen = set()
        for folder in self.watcher.glob("session-*"):
            index = folder / "index.tsv"
            match = SESSION_NAME.match(folder.name)
            if not match or not index.is_file():
                continue
            seen.add(folder)
            stat = index.stat()
            stamp = (stat.st_mtime, stat.st_size)
            cached = self.cache.get(folder)
            if cached and cached[0] == stamp:
                continue
            start = calendar.timegm(time.strptime(match.group(1) + match.group(2), "%Y%m%d%H%M%S"))
            self.cache[folder] = (stamp, self.read(index, match.group(3) or "record", start))
        for gone in set(self.cache) - seen:
            del self.cache[gone]
        return [summary for _, summary in self.cache.values()]

    @staticmethod
    def read(index, job, start):
        summary = {"job": job, "start": start, "seconds": 0.0, "messages": {}, "bytes": {}, "withheld": 0, "blocked": 0}
        with open(index, encoding="utf-8", errors="replace") as handle:
            for line in handle:
                if line.startswith("#") or line.startswith("seconds\t"):
                    continue
                parts = line.rstrip("\n").split("\t")
                if len(parts) < 6:
                    continue
                try:
                    seconds = float(parts[0])
                    size = int(parts[4])
                except ValueError:
                    continue
                summary["seconds"] = max(summary["seconds"], seconds)
                sender, message_class, file_name = parts[1], parts[3], parts[5]
                if sender.startswith("blocked"):
                    summary["blocked"] += 1
                    continue
                bump(summary["messages"], (sender, message_class))
                bump(summary["bytes"], sender, size)
                if file_name == "(withheld)":
                    summary["withheld"] += 1
        return summary


def star_metrics(out, document, limits, now=None):
    """The star's series from a home document; `now` is the time they describe, the present unless given."""
    now = now or time.time()
    home = document["home"]
    replay = document.get("replay") or {}
    out.add("hades_home_counter", home["counter"], "The home star's random counter (LogicSolarSystem.m_planetGenerationSeed)")
    out.add("hades_home_replay_seconds", home.get("t"), "Seconds of the watcher's replay of this login so far")

    player = home.get("player")
    if player:
        for key, help_text in (
            ("credits", "Credits stored"), ("creditCap", "Credit storage"), ("hydrogen", "Hydrogen stored"),
            ("hydrogenCap", "Hydrogen storage"), ("crystals", "Crystals"), ("level", "Player level"),
            ("xp", "Progress through the player level, 0 to 1"), ("ships", "Fleet slots used"), ("shipSlots", "Fleet slots"),
        ):
            if player.get(key) is not None:
                out.add(f"hades_player_{re.sub(r'([A-Z])', lambda m: '_' + m.group(1).lower(), key)}", player[key], help_text)
        if player.get("creditCap"):
            out.add("hades_player_credit_fill_ratio", player["credits"] / player["creditCap"], "Credits stored over credit storage")
        if player.get("hydrogenCap"):
            out.add("hades_player_hydrogen_fill_ratio", player["hydrogen"] / player["hydrogenCap"], "Hydrogen stored over hydrogen storage")

    # Hexes by axial cell, and each sector centre, to place objects that carry only a position.
    hexes = {(row[0], row[1]): row for row in home.get("sectors", [])}
    centres = [(cell["x"], cell["y"], (cell["q"], cell["r"])) for cell in replay.get("sectors", [])]

    def hex_at(x, y):
        if not centres:
            return None
        cell = min(centres, key=lambda centre: (centre[0] - x) ** 2 + (centre[1] - y) ** 2)[2]
        return hexes.get(cell, [None, None, None])[2]

    star_x, star_y = next(((item["x"], item["y"]) for item in replay.get("statics", []) if item.get("kind") == "Star"), (0, 0))

    def from_star(x, y):
        return round(math.hypot(x - star_x, y - star_y))

    # Sectors.
    states = {name: 0 for name in SECTOR_STATES.values()}
    for row in hexes.values():
        state = SECTOR_STATES.get(row[3], str(row[3]))
        bump(states, state)
        if row[3] == EXPLORED:
            # The star's own hex (number 0) has no sector type.
            parts = [part.strip() for part in row[4].split(",")] if row[2] != 0 else ["star"]
            out.add("hades_sector_info", 1, "One per explored hex, labelled with what it is", hex=row[2], type=parts[0],
                    planets=parts[1] if len(parts) > 1 else "", extras=", ".join(parts[2:]))
    for state, count in states.items():
        out.add("hades_home_hexes", count, "Hexes by state, the star's own included", state=state)

    # Planets, moons and buildings that hold shipments.
    planets = {planet["id"]: planet for planet in home.get("planets", [])}
    for planet in planets.values():
        labels = {"planet": f"{planet['name']} hex {planet['hex']}"}
        if planet.get("owned"):
            out.add("hades_planet_level", planet["level"], "Planet level", **labels)
        out.add("hades_planet_owned", 1 if planet.get("owned") else 0, "1 for a colonised planet", **labels)
    holders = []
    for planet in planets.values():
        if planet.get("shipments"):
            holders.append((f"{planet['name']} hex {planet['hex']}", "planet", planet["hex"], planet["shipments"]))
    moons_by_planet = {}
    for moon in sorted(home.get("moons", []), key=lambda moon: moon["id"]):
        moons_by_planet.setdefault(moon["planet"], []).append(moon)
    for planet_id, moons in moons_by_planet.items():
        planet = planets.get(planet_id)
        owner = f"{planet['name']} hex {planet['hex']}" if planet else f"planet {planet_id}"
        for number, moon in enumerate(moons, start=1):
            name = f"moon {number} of {owner}"
            out.add("hades_moon_orbit_seconds", moon.get("period"), "A moon's orbit period", moon=name)
            out.add("hades_moon_size", moon.get("size"), "A moon's size", moon=name)
            if moon.get("shipments"):
                holders.append((name, "moon", planet["hex"] if planet else hex_at(moon["x"], moon["y"]), moon["shipments"]))
    for building in home.get("buildings", []):
        if building.get("shipments"):
            holders.append((f"{building['name']} hex {building['hex']}", "building", building["hex"], building["shipments"]))
    totals = {"waiting": 0, "slots": 0, "full": 0, "crystal": 0, "blocked": 0}
    for name, kind, hex_number, (count, most, crystal, blocked) in holders:
        labels = {"holder": name, "kind": kind, "hex": hex_number}
        full = 1 if most and count >= most else 0
        out.add("hades_holder_shipments", count, "Shipments waiting at a planet, moon or building", **labels)
        out.add("hades_holder_shipments_max", most, "Most shipments the holder takes", **labels)
        out.add("hades_holder_fill_ratio", count / most if most else None, "Shipments waiting over the most the holder takes", **labels)
        out.add("hades_holder_full", full, "1 when the holder is full", **labels)
        out.add("hades_holder_crystal_shipments", crystal, "Crystal shipments waiting at the holder", **labels)
        out.add("hades_holder_blocked_shipments", blocked, "Shipments at the holder the player cannot take now", **labels)
        totals["waiting"] += count
        totals["slots"] += most
        totals["full"] += full
        totals["crystal"] += crystal
        totals["blocked"] += blocked
    out.add("hades_home_holders", len(holders), "Planets, moons and buildings holding shipments")
    out.add("hades_home_holders_full", totals["full"], "Holders that are full")
    out.add("hades_home_shipments_waiting", totals["waiting"], "Shipments waiting in the star")
    out.add("hades_home_shipment_slots", totals["slots"], "Shipment slots in the star")
    out.add("hades_home_crystal_shipments", totals["crystal"], "Crystal shipments waiting in the star")
    out.add("hades_home_blocked_shipments", totals["blocked"], "Shipments in the star the player cannot take now")

    # Asteroid fields per explored hex, against the sector type's most (yellow_star_sectors AsteroidsMax).
    positions = {item["id"]: (item["x"], item["y"]) for item in replay.get("statics", []) if item.get("kind") == "AsteroidField"}
    fields = {}
    for field_id, hydrogen in home.get("asteroids", []):
        if field_id not in positions:
            continue
        number = hex_at(*positions[field_id])
        fields.setdefault(number, []).append(hydrogen)
        labels = {"field": f"field {field_id}", "hex": number}
        out.add("hades_asteroid_field_hydrogen", hydrogen, "Hydrogen in one asteroid for the player", **labels)
        out.add("hades_asteroid_field_distance_from_star", from_star(*positions[field_id]), "An asteroid's distance from the star", **labels)
    room = 0
    for row in hexes.values():
        name = row[4].split(",")[0] if row[3] == EXPLORED else None
        most = limits.get(name, 0) if name else 0
        if most <= 0 and row[2] not in fields:
            continue
        held = fields.get(row[2], [])
        out.add("hades_sector_asteroid_fields", len(held), "Asteroid fields in an explored hex", hex=row[2])
        out.add("hades_sector_asteroid_fields_max", most, "Most asteroids the hex's sector type grows", hex=row[2])
        out.add("hades_sector_asteroid_full", 1 if most and len(held) >= most else 0,
                "1 when the hex holds its most asteroids, so its regrowth timer does not roll", hex=row[2])
        out.add("hades_sector_asteroid_hydrogen", sum(held), "Hydrogen in the hex's asteroids for the player", hex=row[2])
        room += max(most - len(held), 0)
    all_fields = [hydrogen for held in fields.values() for hydrogen in held]
    out.add("hades_home_asteroid_fields", len(all_fields), "Asteroid fields in the star")
    out.add("hades_home_asteroid_hydrogen", sum(all_fields), "Hydrogen in the star's asteroids for the player")
    out.add("hades_home_asteroid_room", room, "Asteroid fields the star's explored hexes can still grow")

    # Miners.
    for miner in home.get("miners", []):
        labels = {"miner": f"Miner {miner['id']}"}
        state = miner_state(miner)
        out.add("hades_miner_hydrogen", miner["hydrogen"][0], "Hydrogen aboard a Miner", **labels)
        out.add("hades_miner_hold", miner["hydrogen"][1], "A Miner's hydrogen hold", **labels)
        out.add("hades_miner_busy", 1 if miner.get("busy") else 0, "1 while a Miner mines or flies", **labels)
        out.add("hades_miner_program_hexes", len(miner.get("program") or []), "Hexes in a Miner's mining program", **labels)
        for code, each in enumerate(MINER_STATES):
            out.add("hades_miner_state", 1 if state == each else 0, "1 for what a Miner is doing", state=each, **labels)
            if state == each:
                out.add("hades_miner_state_code", code, "What a Miner is doing, as a code: " + ", ".join(f"{n} {name}" for n, name in enumerate(MINER_STATES)), **labels)

    # Ships, from the replay: their type and owner, and the latest frame's position and hit points.
    players = replay.get("players") or []
    latest = (replay.get("frames") or [{}])[-1]
    rows = {row[0]: row for row in latest.get("ships") or []}
    cargo = {row[0]: row for row in home.get("cargo", [])}
    by_kind = {}
    for ship_id, ship in (replay.get("ships") or {}).items():
        ship_id = int(ship_id)
        owner = players[ship["owner"]]["kind"] if isinstance(ship.get("owner"), int) and ship["owner"] < len(players) else "other"
        owner = "account" if owner == "me" else owner
        kind = ship.get("name") or "ship"
        bump(by_kind, (kind, owner))
        row = rows.get(ship_id)
        if not row:
            continue
        labels = {"ship": f"{kind} {ship_id}", "type": kind, "owner": owner}
        # Miners and transports carry a placeholder of 1 hit point; only ships that can be hurt are charted.
        if (ship.get("maxHp") or 0) > 1:
            out.add("hades_ship_hp", row[3], "A ship's hit points", **labels)
            out.add("hades_ship_hp_max", ship.get("maxHp"), "A ship's most hit points", **labels)
        out.add("hades_ship_level", ship.get("level"), "A ship's level", **labels)
        out.add("hades_ship_modules", len(ship.get("modules") or []), "Modules fitted to a ship", **labels)
        out.add("hades_ship_hex", hex_at(row[1], row[2]), "The hex a ship is in", **labels)
        out.add("hades_ship_distance_from_star", from_star(row[1], row[2]), "A ship's distance from the star", **labels)
        if ship_id in cargo:
            _, used, total, count = cargo[ship_id]
            out.add("hades_ship_cargo_used", used, "Cargo slots in use on one of the account's ships", **labels)
            out.add("hades_ship_cargo_slots", total, "Cargo slots on one of the account's ships", **labels)
            out.add("hades_ship_shipments", count, "Shipments aboard one of the account's ships", **labels)
    for (kind, owner), count in sorted(by_kind.items()):
        out.add("hades_home_ships", count, "Ships in the star by type and owner", type=kind, owner=owner)

    # Buildings and scans.
    working = 0
    for building in home.get("buildings", []):
        labels = {"building": f"{building['name']} hex {building['hex']}", "type": building["name"], "hex": building["hex"]}
        out.add("hades_building_level", building["level"], "Building level", **labels)
        out.add("hades_building_working", 1 if building.get("working") else 0, "1 while a building scans or researches", **labels)
        working += 1 if building.get("working") else 0
        if building.get("construction"):
            left, total, level = building["construction"]
            out.add("hades_building_construction_seconds_left", left, "Seconds until a building's construction or upgrade ends", **labels)
            out.add("hades_building_construction_progress", 1 - left / total if total else None, "How far a construction or upgrade is, 0 to 1", **labels)
            out.add("hades_building_construction_level", level, "The level a construction or upgrade finishes at", **labels)
        if building.get("scan"):
            hex_number, left, total = building["scan"]
            scan_labels = {"scanner": labels["building"], "hex": hex_number}
            out.add("hades_scan_seconds_left", left, "Seconds until a sector scan finishes", **scan_labels)
            out.add("hades_scan_seconds_total", total, "A sector scan's length in seconds", **scan_labels)
            out.add("hades_scan_progress", 1 - left / total if total else None, "How far a sector scan is, 0 to 1", **scan_labels)
    research_metrics(out, home.get("buildings", []), now)
    out.add("hades_home_buildings", len(home.get("buildings", [])), "Buildings in the star")
    out.add("hades_home_buildings_working", working, "Buildings scanning or researching")

    anomaly = home.get("anomaly")
    out.add("hades_home_anomaly", 1 if anomaly else 0, "1 when the Blue Star anomaly is in the star")
    if anomaly:
        out.add("hades_home_anomaly_distance_from_star", from_star(*anomaly), "The Blue Star anomaly's distance from the star")
        out.add("hades_home_anomaly_hex", hex_at(*anomaly), "The hex the Blue Star anomaly is in")
    out.add("hades_home_statuses", len(document.get("status") or []), "Status lines in the live file")


# HomeView's research row states.
RESEARCH_STATES = {0: "queued", 1: "under research", 2: "ready to collect"}


def research_metrics(out, buildings, now):
    """Each research station's slots and artifacts (HomeView.Research): rows of [state, seconds left, Red Star level,
    module type, credit reward, research time]; fields after the reward are not charted."""
    for building in buildings:
        research = building.get("research")
        if not research:
            continue
        station = f"{building['name']} hex {building['hex']}"
        items = research.get("items") or []
        counts = {state: 0 for state in RESEARCH_STATES.values()}
        groups = {}
        queue_seconds = 0
        current = 0
        ready_credits = 0
        for state_code, seconds_left, level, module, credits, *_ in items:
            state = RESEARCH_STATES.get(state_code, str(state_code))
            counts[state] += 1
            bump(groups, (state, level, module or "unknown"))
            queue_seconds += seconds_left
            if state_code == 1:
                current = seconds_left
            if state_code == 2:
                ready_credits += credits
        out.add("hades_research_slots", research.get("slots", 0), "Research slots at a station", station=station)
        out.add("hades_research_free_slots", research.get("slots", 0) - len(items), "Research slots with no artifact", station=station)
        out.add("hades_research_full", 1 if len(items) >= research.get("slots", 0) else 0, "1 when a station has no free slot for another artifact", station=station)
        for state, count in counts.items():
            out.add("hades_research_artifacts", count, "Artifacts at a station, by state", station=station, state=state)
        for (state, level, module), count in sorted(groups.items()):
            out.add("hades_research_artifacts_by_kind", count, "Artifacts at a station, by state, Red Star level and module type",
                    station=station, state=state, level=level, module=module)
        out.add("hades_research_seconds_left", current, "Seconds until the artifact under research is done", station=station)
        out.add("hades_research_queue_seconds", queue_seconds, "Seconds until every artifact at the station is researched, one at a time", station=station)
        out.add("hades_research_done_timestamp_seconds", round(now + queue_seconds), "When every artifact at the station will be researched", station=station)
        out.add("hades_research_ready_credits", ready_credits, "Credit rewards of the artifacts ready to collect", station=station)


def log_metrics(out, totals, now=None):
    now = now or time.time()
    out.add("hades_watcher_log_lines_total", totals.lines, "Lines in the watcher's log", "counter")
    out.add("hades_watcher_rolls_total", totals.rolls, "Rolls of the random counter the watch-only job saw", "counter")
    for cause in ROLL_CAUSES:
        out.add("hades_watcher_roll_causes_total", totals.causes.get(cause, 0), "Causes of the rolls the watch-only job saw", "counter", cause=cause)
    if totals.counter:
        out.add("hades_watcher_last_counter", totals.counter[0], "The last random counter the log states, kept while nobody is logged in")
        out.add("hades_watcher_last_counter_timestamp_seconds", totals.counter[1], "When the log last stated the counter")
    out.add("hades_watcher_problems_total", totals.problems,
            "Log lines marked PROBLEM: trouble talking to the server or the client library", "counter")
    out.add("hades_watcher_local_issues_total", totals.local_issues,
            "Log lines marked LOCAL: the watcher's own errors, such as a command it built wrong or a shipment plan out of date", "counter")
    out.add("hades_watcher_logins_total", totals.logins, "Logins by any watcher job", "counter")
    out.add("hades_watcher_phone_logins_total", totals.phone_logins, "Times the account was found logged in on another device", "counter")
    for job in JOBS:
        out.add("hades_watcher_visits_total", totals.visits.get(job, 0), "Connections the jobs made, by job", "counter", watcher_job=job)
    for outcome in ("ran", "skipped", "not scheduled"):
        out.add("hades_watcher_commands_total", totals.commands.get(outcome, 0), "Commands the jobs sent, by what the game did with them", "counter", outcome=outcome)
    for command, count in sorted(totals.command_runs.items()):
        out.add("hades_watcher_command_runs_total", count, "Commands the game ran, by command", "counter", command=command)
    for command, count in sorted(totals.command_skips.items()):
        out.add("hades_watcher_command_skips_total", count, "Commands the game skipped as invalid, by command", "counter", command=command)
    for reason in sorted(set(KNOWN_DISCONNECTS) | set(totals.disconnects)):
        out.add("hades_watcher_disconnects_total", totals.disconnects.get(reason, 0), "Connections the server ended, by reason", "counter", reason=reason)
    for notice, count in sorted(totals.notices.items()):
        out.add("hades_watcher_game_notices_total", count, "Notices the star sent the player, by notice", "counter", notice=notice)
    for push, count in sorted(totals.pushes.items()):
        out.add("hades_watcher_push_notifications_total", count, "Push notifications the server sent, by name", "counter", notification=push)
    out.add("hades_watcher_shipment_legs_total", totals.legs, "Legs the transports flew", "counter")
    out.add("hades_watcher_shipment_leg_hydrogen_total", totals.leg_hydrogen, "Hydrogen the transports' legs cost", "counter")
    out.add("hades_watcher_shipment_legs_delivering_total", totals.legs_delivering, "Legs that ended at a destination of shipments aboard", "counter")
    out.add("hades_watcher_shipments_delivering_total", totals.delivering, "Shipments carried to their destination", "counter")
    out.add("hades_watcher_shipments_loaded_total", totals.loaded, "Shipments loaded onto transports", "counter")
    out.add("hades_watcher_shipments_staged_total", totals.unloaded, "Shipments unloaded nearer their destination for a later run", "counter")
    out.add("hades_watcher_shipment_runs_total", totals.runs_over, "Shipment runs finished", "counter")
    out.add("hades_watcher_shipment_plans_total", totals.plans, "Shipment plans worked out", "counter")
    for key, help_text in (("shipments", "Shipments in the plans"), ("delivered", "Shipments the plans deliver"),
                           ("credits", "Credits the plans' deliveries pay"), ("staged", "Shipments the plans leave nearer their destination"),
                           ("hydrogen", "Hydrogen the plans cost")):
        out.add(f"hades_watcher_planned_{key}_total", totals.planned[key], help_text, "counter")
    if totals.last_plan:
        for key, value in totals.last_plan.items():
            out.add("hades_watcher_last_plan", value, "The latest shipment plan, by part", part=key)
    out.add("hades_watcher_miner_programs_total", totals.programs, "Mining programs given", "counter")
    out.add("hades_watcher_speedup_programs_total", totals.speedup_programs, "Mining programs a scan gave to speed the counter up (--mining yes)", "counter")
    out.add("hades_watcher_miner_stops_total", totals.miner_stops, "Times a scan stopped the Miner once the counter needed no more rolls (--mining yes)", "counter")
    out.add("hades_watcher_brakes_total", totals.brakes, "Brakes started: the strategic artifact parked to take rolls out of a running scan's counter", "counter")
    out.add("hades_watcher_brake_rolls_total", totals.brake_rolls, "Rolls the brakes set out to take out", "counter")
    out.add("hades_watcher_brakes_given_up_total", totals.brakes_given_up, "Brakes given up, such as the artifact not parked in time", "counter")
    out.add("hades_watcher_scan_speedups_total", totals.scan_speedups, "Crystal speed-ups of a scan", "counter")
    out.add("hades_watcher_scan_speedup_crystals_total", totals.scan_speedup_crystals, "Crystals the scans' speed-ups cost", "counter")
    out.add("hades_watcher_miner_idle_visits_total", totals.miner_idle_visits, "Visits where no asteroid held hydrogen", "counter")
    out.add("hades_watcher_miner_stays_total", totals.miner_stays, "Visits that stayed while the Miner worked", "counter")
    out.add("hades_watcher_scan_plans_total", totals.scan_plans, "Sector scan plans worked out", "counter")
    out.add("hades_watcher_star_loads_total", totals.star_loads, "Stars the server sent", "counter")
    if totals.last_star_size:
        out.add("hades_watcher_last_star_bytes", totals.last_star_size[0], "Size of the last star the server sent", form="compressed")
        out.add("hades_watcher_last_star_bytes", totals.last_star_size[1], "Size of the last star the server sent", form="decompressed")
    if totals.survey:
        hydrogen, cap, field_count, field_hydrogen, miners, at = totals.survey
        for part, value in (("hydrogen stored", hydrogen), ("hydrogen storage", cap), ("asteroid fields", field_count),
                            ("hydrogen in asteroid fields", field_hydrogen), ("Miners", miners)):
            out.add("hades_watcher_last_survey", value, "The mining job's last look at the star, by part", part=part)
        out.add("hades_watcher_last_survey_timestamp_seconds", at, "When the mining job last looked at the star")
    if totals.next_visit and totals.next_visit > now - NEXT_VISIT_GRACE:
        out.add("hades_watcher_next_visit_timestamp_seconds", totals.next_visit, "When the mining job said its next visit is")
    if totals.last is not None:
        out.add("hades_watcher_log_last_timestamp_seconds", totals.last, "Time of the watcher's latest log line")


def service_metrics(out, state, now):
    """The watcher service's state file: up while fresh, and then whether it is logged in and when it next logs in."""
    up = bool(state) and now - state.get("updated", 0) < SERVICE_STALE_SECONDS
    out.add("hades_service_up", 1 if up else 0, "1 while the watcher service rewrites its state file")
    if not up:
        return
    out.add("hades_service_in_game", 1 if state.get("inGame") else 0, "1 while the watcher service is logged in to the home star")
    if state.get("nextLogin") is not None:
        out.add("hades_service_next_login_timestamp_seconds", state["nextLogin"],
                "When the watcher service next logs in; absent while it is logged in, idle or holding for nothing")


# What needs doing, for the dashboard's alerts row: a fail needs doing now, a warning needs a look. Each is 1 while it
# fires and 0 otherwise, and absent while its source says nothing: the strategic artifact's from the live document (the
# star as last seen, logged in or not), the scan's from the watcher service while it is up.
ALERTS = (
    ("strategic_miner_missing", "fail"),
    ("strategic_artifact_missing", "fail"),
    ("strategic_artifact_at_research_station", "fail"),
    ("counter_unreachable", "fail"),
    ("crystals", "warn"),
    ("roll_freeze", "warn"),
)


def miner_state(miner):
    """What a Miner is doing, one of MINER_STATES, from the live document's description of it (HomeView.DescribeMiner)."""
    text = miner.get("text", "")
    return ("waiting for orders" if "waiting for orders" in text else "mining" if ": mining " in text
            else "flying to a field" if "on its way to an asteroid" in text
            else "flying to unload" if "on its way to unload" in text else "other")


# The strategic Miner, the counter's speed-up: a Miner at work keeps the asteroid sectors below their maximum, so each
# regrowth timer rolls the counter. As a code, in this order. Speeding up only while a scan keeps it at work (the live
# document's levers.speedUp), full storage or not, since a scan programs it regardless; mining on its own, otherwise.
# Storage full: idle with the hydrogen storage full, outside a scan, so the mining job gives it no program.
STRATEGIC_MINER = ("ready", "speeding up", "flying to a field", "unloading", "other", "storage full", "missing", "mining")


def strategic_miner(home, speeding_up):
    miners = home.get("miners") or []
    if not miners:
        return "missing"
    state = miner_state(miners[0])
    if speeding_up and state != "waiting for orders":
        return "speeding up"
    player = home.get("player") or {}
    if state == "waiting for orders" and not speeding_up and player.get("hydrogenCap") and player.get("hydrogen", 0) >= player["hydrogenCap"]:
        return "storage full"
    return {"waiting for orders": "ready", "mining": "mining", "flying to a field": "flying to a field",
            "flying to unload": "unloading"}.get(state, "other")


def alert_metrics(out, document, state, now):
    firing = {}
    home = (document or {}).get("home") or {}
    if "miners" in home:
        miner = strategic_miner(home, bool(((document or {}).get("levers") or {}).get("speedUp")))
        firing["strategic_miner_missing"] = miner == "missing"
        out.add("hades_strategic_miner", STRATEGIC_MINER.index(miner),
                "The strategic Miner, the scan counter's speed-up, as a code: " + ", ".join(f"{n} {name}" for n, name in enumerate(STRATEGIC_MINER)))
    strategic = home.get("strategic")
    if strategic is not None:
        firing["strategic_artifact_missing"] = strategic.get("where") == "missing"
        firing["strategic_artifact_at_research_station"] = bool(strategic.get("atResearchStation"))
    if state and now - state.get("updated", 0) < SERVICE_STALE_SECONDS:
        names = {alert.get("name") for alert in state.get("alerts") or []}
        firing["counter_unreachable"] = "counter_unreachable" in names
        firing["crystals"] = "crystals" in names
        firing["roll_freeze"] = "roll_freeze" in names
    for name, level in ALERTS:
        if name in firing:
            out.add("hades_alert", 1 if firing[name] else 0, "1 while an alert fires: a fail needs doing now, a warning needs a look", alert=name, level=level)


# The scan's room to steer (the service's scan.reach): for the counters back, the planned counter and as many forward
# (as many either side as the service sends), -1 while out of reach, 0 while free, -2 while the store is short of the
# scan's cost before the start, -3 while a speed-up costs more crystals than are in store, -4 while the strategic
# artifact's brake can bring it, -5 while the Miner can, or the crystals it would take. Each free lever's option on a
# counter (scan.levers: brake or miner) is the time it can be done until, its action as a label; and how far each lever
# can still move the counter at the finish (scan.room), whatever the span. The planned finish comes from the service
# (scan.finish), or else from the live file's plan. Absent with no scan planned.
LEVER_METRICS = {"brake": "hades_scan_brake_until_timestamp_seconds", "miner": "hades_scan_miner_until_timestamp_seconds"}
LEVER_ROOM = (("brake", "back", "brakeBack"), ("brake", "forward", "brakeForward"), ("miner", "forward", "minerForward"))


def steering_metrics(out, state, now, document=None):
    if not state or now - state.get("updated", 0) >= SERVICE_STALE_SECONDS or not state.get("scan"):
        return
    scan = state["scan"]
    out.add("hades_scan_planned_counter", scan["counter"], "The counter the scan under way plans to finish on")
    finish = scan.get("finish")
    if finish is None:
        planned = ((document or {}).get("nextScan") or {}).get("planned") or {}
        if planned.get("counter") == scan["counter"] and planned.get("finish"):
            finish = planned["finish"] / 1000
    if finish is not None:
        out.add("hades_scan_finish_timestamp_seconds", finish, "When the scan under way finishes and reveals its hex, by the latest plan")
    reach = scan.get("reach") or []
    for offset, crystals in zip(range(-(len(reach) // 2), len(reach) // 2 + 1), reach):
        out.add("hades_scan_reach", -1 if crystals is None else crystals,
                "Whether the scan can still finish on a counter near the planned one: -1 out of reach, 0 free, -4 by the brake, -5 by the Miner, "
                "else the crystals a speed-up takes", offset=str(offset), counter=str(scan["counter"] + offset))
    for lever in scan.get("levers") or []:
        name = LEVER_METRICS.get(lever.get("lever"))
        if name:
            out.add(name, lever["until"], f"Until when the {lever['lever']} can still bring a counter near the planned one at the finish, its action as a label",
                    **{"offset": str(lever["offset"]), "counter": str(lever["counter"]), lever["lever"]: lever["how"]})
    room = scan.get("room") or {}
    for lever, direction, key in LEVER_ROOM:
        out.add("hades_scan_lever_room", room.get(key), "How many rolls a free lever can still move the counter at the finish from the planned one",
                lever=lever, direction=direction)
    for row in scan.get("counters") or []:
        labels = {"offset": str(row["offset"]), "counter": str(row["counter"])}
        out.add("hades_scan_counter_reached_timestamp_seconds", row["reached"], "When the star's counter reaches a counter near the planned one, by the latest plan", **labels)
        if row.get("until") is not None:
            out.add("hades_scan_counter_until_timestamp_seconds", row["until"], "When the next roll takes the counter on from it, by the latest plan", **labels)
    for index, window in enumerate(scan.get("windows") or []):
        out.add("hades_scan_phone_window_opens_timestamp_seconds", window["opens"],
                "When the phone can take the account and keep it a while, by the latest plan: now, or just after a roll", window=str(index))
        out.add("hades_scan_phone_window_closes_timestamp_seconds", window["closes"],
                "When the service takes the account back from the phone for the next roll or the finish, by the latest plan", window=str(index))


def session_metrics(out, summaries):
    by_job = {job: {"sessions": 0, "seconds": 0.0, "withheld": 0, "blocked": 0} for job in JOBS}
    messages = {}
    sizes = {}
    latest = {}
    for summary in summaries:
        job = summary["job"]
        totals = by_job.setdefault(job, {"sessions": 0, "seconds": 0.0, "withheld": 0, "blocked": 0})
        totals["sessions"] += 1
        totals["seconds"] += summary["seconds"]
        totals["withheld"] += summary["withheld"]
        totals["blocked"] += summary["blocked"]
        for (sender, message_class), count in summary["messages"].items():
            bump(messages, (job, sender, message_class), count)
        for sender, size in summary["bytes"].items():
            bump(sizes, (job, sender), size)
        if job not in latest or summary["start"] > latest[job]["start"]:
            latest[job] = summary
    for job, totals in sorted(by_job.items()):
        out.add("hades_session_count", totals["sessions"], "Recorded sessions, by job", watcher_job=job)
        out.add("hades_session_seconds", round(totals["seconds"], 1), "Seconds connected across the recorded sessions, by job", watcher_job=job)
        out.add("hades_session_withheld_messages", totals["withheld"], "Messages the recorder listed but did not write (logins and keys)", watcher_job=job)
        out.add("hades_session_blocked_messages", totals["blocked"], "Outgoing messages the watcher's allow list dropped", watcher_job=job)
    for (job, sender, message_class), count in sorted(messages.items()):
        out.add("hades_session_messages", count, "Messages recorded, by job, sender and message class", watcher_job=job, direction=sender, message=message_class)
    for (job, sender), size in sorted(sizes.items()):
        out.add("hades_session_bytes", size, "Bytes recorded, by job and sender", watcher_job=job, direction=sender)
    for job, summary in sorted(latest.items()):
        out.add("hades_session_last_start_timestamp_seconds", summary["start"], "When the job's latest session began", watcher_job=job)
        out.add("hades_session_last_seconds", round(summary["seconds"], 1), "How long the job's latest session was connected", watcher_job=job)


_qs_spec = importlib.util.spec_from_file_location("qs_metrics", Path(__file__).with_name("qs_metrics.py"))
qs_metrics = importlib.util.module_from_spec(_qs_spec)
_qs_spec.loader.exec_module(qs_metrics)


def quantum_metrics(out, watcher, now):
    """The Quantum Star now (live/qs.json), and the totals of the flare-up under way (qs/flare-*.json)."""
    qs_metrics.live_metrics(out, read_json(watcher / "live" / "qs.json"), now)
    for path in sorted((watcher / "qs").glob("flare-*.json")):
        flare = read_json(path)
        if flare and qs_metrics.is_current(flare, now):
            qs_metrics.flare_metrics(out, flare)


def collect(watcher, limits, log_totals, sessions, forecast):
    began = time.time()
    out = Metrics()
    document = read_json(watcher / "live" / "home.json")
    age = None
    live = False
    if document:
        age = time.time() - document.get("updated", 0) / 1000
        live = bool(document.get("live")) and age < FRESH_SECONDS
    out.add("hades_home_live", 1 if live else 0, "1 while the watcher is in the home star and its live file is fresh")
    if age is not None:
        out.add("hades_home_file_age_seconds", round(age, 1), "Seconds since the watcher last wrote its live file")
    if live:
        star_metrics(out, document, limits.get())
    service = read_json(watcher / "live" / "service.json")
    service_metrics(out, service, time.time())
    alert_metrics(out, document, service, time.time())
    steering_metrics(out, service, time.time(), document)
    log_totals.update()
    log_metrics(out, log_totals)
    session_metrics(out, sessions.summaries())
    for window, rule, counter in forecast.values(time.time()):
        out.add("hades_forecast_counter", counter, "The counter the full-planet test's forecast expects the watcher to see now, by rule",
                rule=rule, window=window)
    quantum_metrics(out, watcher, time.time())
    out.add("hades_exporter_seconds", round(time.time() - began, 4), "Seconds this exporter took to answer")
    return out.text()


def main():
    parser = argparse.ArgumentParser(description="Serve the home star's metrics")
    parser.add_argument("--watcher", type=Path, required=True, help="the watcher's recordings folder")
    parser.add_argument("--port", type=int, default=9470)
    args = parser.parse_args()
    limits = AsteroidLimits(args.watcher)
    log_totals = LogTotals(args.watcher / "watcher.log")
    sessions = Sessions(args.watcher)
    forecast = Forecast(args.watcher)

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            if self.path != "/metrics":
                self.send_error(404)
                return
            body = collect(args.watcher, limits, log_totals, sessions, forecast).encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/plain; version=0.0.4; charset=utf-8")
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, format, *values):
            pass

    # One request at a time: the log totals and the session cache carry state from one request to the next.
    server = HTTPServer(("0.0.0.0", args.port), Handler)
    server.serve_forever()


if __name__ == "__main__":
    main()
