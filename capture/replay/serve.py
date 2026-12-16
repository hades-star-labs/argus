"""Serves the replay viewer for one replay, on 127.0.0.1 unless --host says otherwise (`make replay` runs it).

A replay is either a recorded star rebuilt by `Capture.dll rebuild` (replay-<star id>.json in its session folder) or
a simulated run from the harness (`run ... --replay`). A recorded one holds other players' names, so it is read where
it lies and served to this machine alone; the one copy made is --export's, for the site. The viewer draws with the game's own art and
font from data/site (site/README.md), and the script and style in viewer/:

- models/models.json (site/scripts/export_models.py) gives the sprites each ship and rocket model draws, and
  models/planets holds each planet model's image
- models/render.json and models/textures (site/scripts/export_render.py) give the client's colours, map camera and the
  prefabs the map is drawn from: stars, hex overlays, Blue Star circles, asteroid fields, bars, shields and beams
- the capital_ships, modules and projectiles tables give display names, module icons and rocket models
- sprites-web holds the other images, fonts/RobotoCondensed-Regular.ttf the game's UI font

A star the client visited more than once in a session has a replay per visit (replay-<star id>-<n>.json). Given the
session folder and that star, the server joins them into one replay in memory (join_visits) and serves it compressed.

A joined replay too large for a page to hold whole can be split into an index and parts of frames (split_replay), which
the viewer fetches as its time bar reaches them (viewer.js FrameParts); the simulator reads the recorded flare-up so.

--export writes the replay with the viewer, its art and font into a folder instead of serving it (export): a static
copy for the site, which build_site.py takes as its optional last argument and publishes under the folder's name with no
link to it, a page shared by its address. --title names the replay in the viewer.

Usage: python3 -I serve.py <session folder> [<session folder> ...] [--star <id>] [--port 6943] [--title <text>] [--export <folder>]
       python3 -I serve.py <replay .json file> [--port 6943] [--title <text>] [--export <folder>]
"""
import argparse
import csv
import datetime
import gzip
import http.server
import json
import pathlib
import re
import struct
import sys
import zlib

HERE = pathlib.Path(__file__).resolve().parent
PROJECT = HERE.parent.parent
EXTRACTED = PROJECT / "data" / "site"
VIEWER = PROJECT / "viewer"
SPRITE_NAME = re.compile(r"^[A-Za-z0-9_ -]+$")
STATIC_FILES = {"/": ("index.html", "text/html"), "/viewer.js": ("viewer.js", "text/javascript"), "/viewer.css": ("viewer.css", "text/css")}


def rows(table):
    """Rows of a game table; a row with an empty Name continues the row above (one row per level)."""
    with open(EXTRACTED / "textassets" / f"{table}.txt", newline="", encoding="utf-8") as f:
        name = None
        for row in csv.DictReader(f):
            if row.get("Name"):
                name = row["Name"]
                yield name, row, True
            elif name:
                yield name, row, False


def qs_single_use():
    """Modules spent once used in a Quantum Star until Refresh at gate, as LogicModule.StartModuleActivation sets
    ActivatedOnQS for every module without QSMultiUse that it starts: the activated ones, and those the ship starts
    itself at a hull threshold (AutoActivateHealth: Vengeance)."""
    return sorted(name for name, row, first in rows("modules")
                  if first and (row.get("ActivationType") == "Activated" or float(row.get("AutoActivateHealth") or 0) > 0)
                  and (row.get("QSMultiUse") or "").strip().lower() in ("", "0", "false"))


def strings():
    with open(EXTRACTED / "textassets" / "loc_strings_en.txt", newline="", encoding="utf-8") as f:
        return {row[0]: row[1] for row in csv.reader(f) if len(row) >= 2}


def art():
    text = strings()
    models = json.loads((EXTRACTED / "models" / "models.json").read_text())
    ship_names = {name: text.get(row["TID"], name) for name, row, first in rows("capital_ships") if first}
    module_names = {name: text.get(row["TID"], name) for name, row, first in rows("modules") if first}
    module_icons = {name: row["Icon"] for name, row, first in rows("modules") if first and row.get("Icon")}
    # Weapon slot modules only: support modules such as EMPRocket carry the "projectile" type for the rocket they fire.
    weapon_effects = {name: row["WeaponEffectType"] for name, row, first in rows("modules") if first and row.get("SlotType") == "Weapon" and row.get("WeaponEffectType")}
    # The range round a drone that heals as it dies (capital_ships OnDeathHealRange): the Repair Drone's ring.
    heal_ranges = {name: float(row["OnDeathHealRange"]) for name, row, first in rows("capital_ships") if first and float(row.get("OnDeathHealRange") or 0) > 0}
    rockets = {}
    for name, row, first in rows("projectiles"):
        model = row.get("Model", "").split("/")[-1]
        if first and model in models["projectiles"]:
            rockets[name] = models["projectiles"][model]
    render = json.loads((EXTRACTED / "models" / "render.json").read_text())
    return {"ships": models["ships"], "rockets": rockets, "planets": models["planets"], "shipNames": ship_names, "moduleNames": module_names, "moduleIcons": module_icons, "weaponEffects": weapon_effects, "healRanges": heal_ranges,
            "qsSingleUse": qs_single_use(), "render": render}


def visit_replays(session, star):
    """The star's per-visit replays, replay-<star>-<n>.json, in visit order; a session with one visit has
    replay-<star>.json instead."""
    found = []
    for path in session.glob(f"replay-{star}-*.json"):
        match = re.fullmatch(rf"replay-{re.escape(star)}-(\d+)\.json", path.name)
        if match:
            found.append((int(match.group(1)), path))
    single = session / f"replay-{star}.json"
    return [path for _, path in sorted(found)] or ([single] if single.is_file() else [])


def pick_replay(session, star):
    """A replay file, or the list of a star's visit replays when the session holds one per visit."""
    if session.is_file():
        return session
    if star:
        path = session / f"replay-{star}.json"
        if path.exists():
            return path
        visits = visit_replays(session, star)
        if not visits:
            sys.exit(f"{path.name} is not in {session}; run `Capture.dll rebuild --star {star}` on this session first")
        return visits
    found = sorted(session.glob("replay-*.json"))
    if len(found) != 1:
        sys.exit(f"{len(found)} replays in {session}; pick one with --star: " + ", ".join(p.stem[7:] for p in found))
    return found[0]


# Seconds of a joined replay shown before a flare-up's start, so the reveal can be watched.
FLAREUP_LEAD_SECONDS = 60
SNAPSHOT_TYPE = "20003"


def snapshot_starts(session, star):
    """Each snapshot of the star the session holds (LogicMessageSolarSystemData), in order: when it arrived, in seconds
    of the session, and the subtick the star starts at. A recorded message is a ushort type, then the int64 star id, a
    bool, an int32 length, the zipped star and an int32 starting subtick."""
    starts = []
    with open(session / "index.tsv", encoding="utf-8") as index:
        next(index, None)
        for line in index:
            cells = line.rstrip("\n").split("\t")
            if len(cells) < 6 or cells[2] != SNAPSHOT_TYPE or not cells[5].endswith(".bin") or not (session / cells[5]).is_file():
                continue
            data = (session / cells[5]).read_bytes()
            if struct.unpack_from("<q", data, 2)[0] != int(star):
                continue
            length = struct.unpack_from("<i", data, 11)[0]
            starts.append((float(cells[0]), struct.unpack_from("<i", data, 15 + length)[0]))
    return starts


def checked_until(session, replay_path):
    """Seconds into a visit of its last client checksum that the rebuild matched before the first that it did not, the
    visit's end when all matched, or 0 with none compared (rebuild-<star>-<n>.json next to the replay)."""
    rebuild = session / replay_path.name.replace("replay-", "rebuild-", 1)
    if not rebuild.is_file():
        return 0
    last = 0
    for checksum in json.loads(rebuild.read_text()).get("checksums", []):
        if not checksum["match"]:
            return last
        last = checksum["seconds"]
    return None if last else 0


def session_start(session):
    """When a session began, in seconds since 1970: its folder is named session-<YYYYMMDD>-<HHMMSS>-<n> in UTC, and its
    index.tsv times count from then."""
    match = re.match(r"session-(\d{8})-(\d{6})-", session.name)
    if not match:
        return 0.0
    return datetime.datetime.strptime(match.group(1) + match.group(2), "%Y%m%d%H%M%S").replace(tzinfo=datetime.timezone.utc).timestamp()


def session_visits(sessions, star):
    """Each visit to the star across sessions, in order: (session, its per-visit replay)."""
    return [(session, path) for session in sorted(sessions, key=session_start) for path in visit_replays(session, star)]


def join_visits(star, visits, title=None, unnamed_label=None):
    """One replay of every visit, gzip-compressed, on one clock: from FLAREUP_LEAD_SECONDS before the flare-up's start
    when the first visit holds one, else from the first visit's start. visits are (session, replay) pairs in order; a
    star visited in several sessions (the client reconnected) joins across them, each session's times placed by when it
    began (session_start).

    - Visits on the same run of the star share its subtick count, so they are placed by subtick; a visit whose start
      subtick is below the previous visit's last one comes from a fresh run (the server reloads a star nobody is in)
      and is placed by when its snapshot arrived.
    - The time between visits gets one empty frame where it begins, so the map is empty there (the viewer finds the frame
      at or before a moment, frameIndex), and gaps lists those stretches.
    - Player numbers are each replay's own, so they are renumbered by name and kind into one list.
    - An object first seen at a visit's start arrived while the client was away, and one missing at a visit's start
      went then.
    - unchecked lists the stretch of each visit after its last matching client checksum (checked_until), and
      clockZero is the flare-up's start, which the viewer's clock counts from.
    - With unnamed_label, a player the recording knew only by account id ("player <id>") is shown as that label and a
      number instead.
    - visits says where each visit sits on the clock: its number, the shift added to its own times, and its first and
      last frame. hiddenSectors joins each visit's stretches when a sector was hidden from the client ([q, r, from,
      to]); one hidden at a visit's end and again at the next visit's start stays hidden across the gap between.

    Returns the compressed replay, what it draws (used_art) and the visits' places.
    """
    starts = {}
    compressor = zlib.compressobj(6, zlib.DEFLATED, 31)
    chunks = [compressor.compress(b'{"frames":[')]
    players, player_numbers = [], {}
    rocket_names = set()
    unnamed = 0
    ships, statics, events, gaps, unchecked = {}, {}, [], [], []
    # Ship spawners by id and place: an id is the star run's own, so a later run of the star can give it to another.
    spawners = {}
    alive = set()
    origin = clock_zero = step = None
    emitted = 0
    last_t = None
    run_anchor = previous_end = None
    last = flareup = supernova = None
    places = []
    hidden = {}
    # Each rocket's landing (Replay.cs RocketPath) on the joined clock, one path for a rocket seen across visits.
    rocket_paths = {}
    previous_visit_end = None

    def emit(frame):
        nonlocal emitted, last_t
        chunks.append(compressor.compress(((b"," if emitted else b"") + json.dumps(frame, separators=(",", ":")).encode())))
        emitted += 1
        last_t = frame["t"]

    seen_in_session = {}
    for number, (session, path) in enumerate(visits, 1):
        if session not in starts:
            starts[session] = snapshot_starts(session, star)
        index_in_session = seen_in_session.get(session, 0)
        seen_in_session[session] = index_in_session + 1
        if index_in_session >= len(starts[session]):
            continue
        arrived, subtick = starts[session][index_in_session]
        arrived += session_start(session)
        visit = json.loads(path.read_text())
        ticks = visit["ticksPerSecond"]
        step = visit["frameTicks"] / ticks
        if previous_end is None or subtick < previous_end:
            run_anchor = arrived - subtick / ticks
        begins = run_anchor + subtick / ticks
        previous_end = subtick + visit["frames"][-1]["t"] * ticks
        if origin is None:
            flare_start = (visit.get("flareup") or [None])[0]
            if flare_start is not None and flare_start >= FLAREUP_LEAD_SECONDS:
                origin = begins + flare_start - FLAREUP_LEAD_SECONDS
                clock_zero = FLAREUP_LEAD_SECONDS
            else:
                origin, clock_zero = begins, 0
        shift = round((begins - origin) / step) * step
        print(f"  joining visit {number} of {len(visits)}", flush=True)

        numbers = []
        for player in visit["players"]:
            key = (player["name"], player["kind"])
            if key not in player_numbers:
                player_numbers[key] = len(players)
                if unnamed_label and re.fullmatch(r"player \d+", player["name"]):
                    unnamed += 1
                    player = {**player, "name": f"{unnamed_label} {unnamed}"}
                players.append(player)
            numbers.append(player_numbers[key])

        def renumber(value):
            return None if value is None else numbers[value]

        def on_grid(t):
            return round(round(t / step) * step, 3)

        first_t = on_grid(visit["frames"][0]["t"] + shift)
        if last_t is not None and first_t > last_t + step * 1.5:
            gap_start = on_grid(last_t + step)
            gaps.append([gap_start, first_t])
            seconds = round(first_t - gap_start)
            hours, minutes = seconds // 3600, seconds // 60 % 60
            length = f"{hours} h {minutes} min" if hours else f"{minutes} min {seconds % 60} s" if minutes else f"{seconds} s"
            events.append({"t": gap_start, "kind": "note", "ship": None, "text": f"Not recorded for {length}: you were away from this star"})
            emit({"t": gap_start, "ships": [], "rockets": []})
        visit_start = None
        for frame in visit["frames"]:
            t = on_grid(frame["t"] + shift)
            # Before the clock's start (a minute before the flare-up), or already covered by the visit before.
            if t < 0 or last_t is not None and t <= last_t:
                continue
            frame["t"] = t
            visit_start = t if visit_start is None else visit_start
            for rocket in frame.get("rockets") or []:
                rocket[4] = renumber(rocket[4])
                rocket_names.add(rocket[1])
            emit(frame)
        if visit_start is None:
            continue
        visit_end = last_t

        for ship_id, ship in visit["ships"].items():
            if ship_id not in ships:
                ship["owner"] = renumber(ship.get("owner"))
                ships[ship_id] = ship
        present = set()
        for item in visit["statics"]:
            present.add(item["id"])
            appeared = item.get("appeared")
            gone = item.get("gone")
            if item["id"] not in statics:
                for field in ("vulnerableTo", "member"):
                    if item.get(field) is not None:
                        item[field] = renumber(item[field])
                item["appeared"] = round(appeared + shift, 2) if appeared is not None else (visit_start if number > 1 else None)
                if item["appeared"] is not None and item["appeared"] <= 0:
                    item["appeared"] = None
                item["gone"] = None
                statics[item["id"]] = item
            if gone is not None and statics[item["id"]]["gone"] is None:
                statics[item["id"]]["gone"] = round(gone + shift, 2)
        for item_id in alive - present:
            if statics[item_id]["gone"] is None:
                statics[item_id]["gone"] = visit_start
        for spawner in visit.get("spawners") or []:
            gone = visit_end if spawner.get("gone") is None else round(spawner["gone"] + shift, 2)
            known = spawners.get((spawner["id"], spawner["x"], spawner["y"]))
            if known:
                known["gone"] = gone
            else:
                spawners[(spawner["id"], spawner["x"], spawner["y"])] = {**spawner, "appeared": max(visit_start, round(spawner["appeared"] + shift, 2)),
                                                                        "spawnsAt": round(spawner["spawnsAt"] + shift, 2), "gone": gone}
        alive = {item_id for item_id in present if statics[item_id]["gone"] is None}

        for event in visit["events"]:
            t = round(event["t"] + shift, 2)
            if t < 0:
                continue
            event["t"] = t
            for field in ("owner", "by"):
                if event.get(field) is not None:
                    event[field] = renumber(event[field])
            events.append(event)
        checked = checked_until(session, path)
        if checked is not None:
            from_t = max(visit_start, round(checked + shift, 2))
            if from_t < visit_end:
                unchecked.append([from_t, visit_end])
                if checked > 0:
                    events.append({"t": from_t, "kind": "note", "ship": None, "text": "Last client checksum match: approximate from here until the next gap"})
        for q, r, start, end in visit.get("hiddenSectors") or []:
            start = max(visit_start, round(start + shift, 2))
            end = visit_end if end is None else round(end + shift, 2)
            spans = hidden.setdefault((q, r), [])
            if spans and start == visit_start and spans[-1][1] == previous_visit_end:
                spans[-1][1] = end
            elif end > start:
                spans.append([start, end])
        for rocket, path in (visit.get("rocketPaths") or {}).items():
            joined_path = rocket_paths.setdefault(rocket, {"area": path.get("area"), "to": []})
            for t, x, y in path.get("to") or []:
                if not joined_path["to"] or joined_path["to"][-1][1:] != [x, y]:
                    joined_path["to"].append([round(t + shift, 2), x, y])
        places.append({"session": session.name, "number": index_in_session + 1, "shift": shift, "start": visit_start, "end": visit_end})
        previous_visit_end = visit_end
        if visit.get("flareup") and flareup is None:
            flareup = [round(visit["flareup"][0] + shift, 2), round(visit["flareup"][1] + shift, 2)]
        if visit.get("supernova") is not None and supernova is None:
            supernova = round(visit["supernova"] + shift, 2)
        last = visit
        del visit

    events.sort(key=lambda event: event["t"])
    rest = {key: last[key] for key in ("star", "title", "dark", "starType", "level", "starModel", "ticksPerSecond", "damageFrameTicks", "frameTicks", "edge", "asteroidSizes", "sectors")}
    if title:
        rest["title"] = title
    rest.update(statics=list(statics.values()), spawners=list(spawners.values()), players=players, ships=ships, events=events, supernova=supernova, flareup=flareup, gaps=gaps, unchecked=unchecked, clockZero=clock_zero,
                visits=places, hiddenSectors=[[q, r, start, end] for (q, r), spans in hidden.items() for start, end in spans], rocketPaths=rocket_paths)
    chunks.append(compressor.compress(b"]," + json.dumps(rest, separators=(",", ":")).encode()[1:]))
    chunks.append(compressor.flush())
    duration = last_t or 0
    missing = sum(end - start for start, end in gaps)
    checked_seconds = duration - missing - sum(end - start for start, end in unchecked)
    print(f"joined {len(places)} visits from {len(starts)} session{'s' if len(starts) != 1 else ''}: {round(duration / 60)} min from {clock_zero} s before the flare-up, "
          f"{len(gaps)} gaps ({round(missing)} s not recorded), {round(checked_seconds / 60)} min checked against the client", flush=True)
    return b"".join(chunks), used_art(ships, statics.values(), rocket_names, [coming[1] for spawner in spawners.values() for coming in spawner["ships"]]), places


# Frames in each part of a split replay: about 17 minutes of recorded play at 4 frames a second.
PART_FRAMES = 4000
# join_visits writes the frames first and the rest of the replay after them, so the rest starts here.
JOINED_PREFIX = '{"frames":['
REST_START = b'],"star":'


def joined_rest(path, tail_bytes=1 << 25):
    """Everything in a joined replay but its frames, from the end of the file alone: the rest is a few MB, the frames
    hundreds."""
    tail = b""
    with gzip.open(path, "rb") as stream:
        while chunk := stream.read(1 << 22):
            tail = (tail + chunk)[-tail_bytes:]
    start = tail.rfind(REST_START)
    if start < 0:
        raise ValueError(f"{path} is not a joined replay: no end to its frames in its last {tail_bytes >> 20} MB")
    return json.loads(b"{" + tail[start + 2:])


def joined_frames(path):
    """A joined replay's frames, one at a time, read as a stream."""
    decoder = json.JSONDecoder()
    with gzip.open(path, "rt", encoding="utf-8") as stream:
        buffer = stream.read(1 << 20)
        if not buffer.startswith(JOINED_PREFIX):
            raise ValueError(f"{path} is not a joined replay: its frames do not come first")
        position = len(JOINED_PREFIX)
        while True:
            if position > 1 << 20:
                buffer, position = buffer[position:], 0
            if position < len(buffer) and buffer[position] == ",":
                position += 1
            if position < len(buffer) and buffer[position] == "]":
                return
            try:
                frame, position = decoder.raw_decode(buffer, position)
            except json.JSONDecodeError:
                more = stream.read(1 << 20)
                if not more:
                    raise
                buffer += more
                continue
            yield frame


def anonymous_names(players):
    """Players' names to "Player <n>": other players numbered in the order the replay first meets them, then you, so
    adding you leaves the others' numbers as they were."""
    names = {}
    for kind in ("player", "me"):
        for player in players:
            if player.get("kind") == kind and player["name"] not in names:
                names[player["name"]] = f"Player {len(names) + 1}"
    return names


def split_replay(source, folder, part_frames=PART_FRAMES, anonymous=False):
    """A joined replay (join_visits's gzip-compressed JSON) as an index and parts of frames in folder, for a page that
    cannot hold all of it at once (viewer.js FrameParts). index.json.gz holds everything but the frames, with:
    - parts: each part's file and the times of its first and last frame
    - duration: the last frame's time
    - battleships: your Battleships, each with the stretches it was in the star (consecutive frames holding it) and
      when it first fired or was hit, or null; the simulator reads them to choose the ship a takeover flies and whether
      its loadout can still change
    - shipsEngaged: when each other player's ship (not a drone) first fired or was hit, by id, for whether the
      simulator can still change its loadout
    part-NNN.json.gz holds part_frames frames and then the next part's first frame, so a part draws up to the moment
    the next one takes over. The frames are read as a stream, never all at once. In a Quantum Star (starType 4, a
    corporation star), qsUses lists by ship id each [module index, time] at which a module spent once used there
    (qs_single_use) was activated: its prep over and its effect or cooldown started (viewer.js moduleFires). The viewer
    keeps such a module dark from then on, and a part loaded alone cannot show an activation from an earlier part. With
    anonymous, the index names every
    player "Player <n>", you included (anonymous_names), and says so (anonymous: true), and the names it replaced come
    back with the index, for runs on the same star to show the same names (the harness --names); else they come back as
    None."""
    folder.mkdir(parents=True, exist_ok=True)
    for stale in folder.glob("part-*.json.gz"):
        stale.unlink()
    rest = joined_rest(source)
    names = anonymous_names(rest["players"]) if anonymous else None
    if names is not None:
        rest["players"] = [{**player, "name": names[player["name"]]} if player.get("kind") in ("player", "me") else player for player in rest["players"]]
        rest["anonymous"] = True
    yours = {int(ship_id): info for ship_id, info in rest["ships"].items()
             if info.get("name") == "Battleship" and info.get("owner") is not None and rest["players"][info["owner"]].get("kind") == "me"}
    stretches = {ship_id: [] for ship_id in yours}
    engaged = {}
    theirs = {int(ship_id): info for ship_id, info in rest["ships"].items()
              if not info.get("drone") and info.get("owner") is not None and rest["players"][info["owner"]].get("kind") == "player"}
    others_engaged = {}
    parts = []
    held = []

    def write(frames, ahead):
        name = f"part-{len(parts):03d}.json.gz"
        body = json.dumps({"frames": frames + ([ahead] if ahead else [])}, separators=(",", ":")).encode()
        (folder / name).write_bytes(gzip.compress(body, 6))
        parts.append({"file": name, "start": frames[0]["t"], "end": frames[-1]["t"]})

    previous_t = None
    single_use = set(qs_single_use()) if str(rest.get("starType")) == "4" else set()
    qs_uses = {}
    preps = {}
    for frame in joined_frames(source):
        t = frame["t"]
        if single_use:
            now = {}
            for ship_id, index, prep, effect, cooldown, *_ in frame.get("modules") or []:
                now[(ship_id, index)] = prep
                modules = rest["ships"].get(str(ship_id), {}).get("modules") or []
                before = preps.get((ship_id, index))
                if index < len(modules) and modules[index] in single_use and prep == 0 and (effect > 0 or cooldown > 0) and (before is None or before > 0):
                    qs_uses.setdefault(str(ship_id), []).append([index, t])
            preps = now
        present = {row[0]: row for row in frame["ships"] if row[0] in yours}
        for ship_id, row in present.items():
            spans = stretches[ship_id]
            if spans and spans[-1][1] == previous_t:
                spans[-1][1] = t
            else:
                spans.append([t, t])
            if ship_id not in engaged and row[3] < (yours[ship_id].get("maxHp") or 0):
                engaged[ship_id] = t
        for row in frame["ships"]:
            if row[0] in theirs and row[0] not in others_engaged and row[3] < (theirs[row[0]].get("maxHp") or 0):
                others_engaged[row[0]] = t
        for shot in frame.get("fire") or []:
            if shot[0] in yours and shot[0] not in engaged:
                engaged[shot[0]] = t
            if shot[0] in theirs and shot[0] not in others_engaged:
                others_engaged[shot[0]] = t
        previous_t = t
        if len(held) == part_frames:
            write(held, frame)
            held = []
        held.append(frame)
    if held:
        write(held, None)
    if single_use:
        rest["qsUses"] = qs_uses
    rest.update(parts=parts, duration=previous_t, shipsEngaged={str(ship_id): t for ship_id, t in others_engaged.items()},
                battleships=[{"id": ship_id, "stretches": spans, "engaged": engaged.get(ship_id)} for ship_id, spans in stretches.items() if spans])
    (folder / "index.json.gz").write_bytes(gzip.compress(json.dumps(rest, separators=(",", ":")).encode(), 6))
    return rest, names


def used_art(ships, statics, rocket_names, spawner_models=()):
    """The ship models, base and planet models, rockets and modules a replay draws, which export keeps of art(); a
    spawner's ships to come are drawn as previews of their models."""
    ships = list(ships.values())
    statics = list(statics)
    modules = {name for ship in ships for name in ship.get("modules") or [] if name}
    modules |= {name for item in statics for name in item.get("weapons") or []}
    return {"shipModels": ({ship.get("model") for ship in ships} | set(spawner_models)) - {None}, "staticModels": {item.get("model") for item in statics} - {None},
            "rockets": set(rocket_names) - {None}, "modules": modules}


VIEWER_FILES = ("index.html", "viewer.js", "viewer.css")
# Names the viewer's code asks for itself, beyond those in art.json: page buttons and the sky with no star prefab.
VIEWER_IMAGE_NAME = re.compile(r"""["'`(]([A-Za-z][A-Za-z0-9_ -]*)["'`)]|art/([A-Za-z0-9_ -]+)\.png""")


def export(folder, replay_gz, used, art_data, title, split=False):
    """A static copy of the viewer for one replay in folder: the page, its script and style, the font, the replay
    gzip-compressed (the page unpacks it), art.json cut down to what the replay draws, and those images only. The page
    asks search engines not to list it, as it is shared by its address alone. With split, the replay is a joined one
    (join_visits), written split and with every player anonymous (split_replay) into replay/, so a phone can hold it."""
    folder.mkdir(parents=True, exist_ok=True)
    for stale in (folder / "replay.json.gz", folder / "replay"):
        if stale.is_dir():
            for path in stale.iterdir():
                path.unlink()
            stale.rmdir()
        elif stale.exists():
            stale.unlink()
    keep = {
        "ships": {name: value for name, value in art_data["ships"].items() if name in used["shipModels"]},
        "rockets": {name: value for name, value in art_data["rockets"].items() if name in used["rockets"]},
        "planets": {name: value for name, value in art_data["planets"].items() if name in used["staticModels"]},
        "moduleIcons": {name: value for name, value in art_data["moduleIcons"].items() if name in used["modules"]},
    }
    render = dict(art_data["render"])
    for part, models in (("ships", used["shipModels"]), ("bases", used["staticModels"]), ("baseScalers", used["staticModels"]),
                         ("buildings", used["staticModels"]), ("buildingIndicators", used["staticModels"])):
        if isinstance(render.get(part), dict):
            render[part] = {name: value for name, value in render[part].items() if name in models}
    # The game's HUD layout is for the home star viewer (home.js), which is never exported.
    render.pop("hud", None)
    cut = {**art_data, **keep, "render": render}
    (folder / "art.json").write_text(json.dumps(cut, separators=(",", ":")))
    (folder / "replay.json.gz").write_bytes(replay_gz)
    source = 'window.REPLAY_SOURCE = "replay.json.gz";'
    if split:
        split_replay(folder / "replay.json.gz", folder / "replay", anonymous=True)
        (folder / "replay.json.gz").unlink()
        source = 'window.REPLAY_PARTS = "replay/";'
    page = (HERE / "index.html").read_text().replace('<script src="viewer.js"></script>', f'<script>{source}</script>\n<script src="viewer.js"></script>')
    page = page.replace("<head>", '<head>\n<meta name="robots" content="noindex, nofollow">', 1)
    if title:
        page = re.sub(r"<title>.*?</title>", f"<title>{title}</title>", page, count=1)
    (folder / "index.html").write_text(page)
    for name in VIEWER_FILES[1:]:
        (folder / name).write_bytes((VIEWER / name).read_bytes())
    (folder / "font.ttf").write_bytes((EXTRACTED / "fonts" / "RobotoCondensed-Regular.ttf").read_bytes())

    names = set()

    def walk(value):
        if isinstance(value, str):
            names.add(value)
        elif isinstance(value, dict):
            for key, item in value.items():
                walk(key)
                walk(item)
        elif isinstance(value, list):
            for item in value:
                walk(item)

    walk(cut)
    for name in VIEWER_FILES:
        names.update(word for pair in VIEWER_IMAGE_NAME.findall(((HERE if name == "index.html" else VIEWER) / name).read_text()) for word in pair if word)
    copied = 0
    for name in names:
        for prefix, source, target in (("tex:", EXTRACTED / "models" / "textures", "tex"), ("", EXTRACTED / "sprites-web", "art")):
            if not name.startswith(prefix) or not SPRITE_NAME.match(name[len(prefix):]):
                continue
            image = source / f"{name[len(prefix):]}.png"
            if image.is_file():
                (folder / target).mkdir(exist_ok=True)
                (folder / target / image.name).write_bytes(image.read_bytes())
                copied += 1
    for model in used["staticModels"]:
        image = EXTRACTED / "models" / "planets" / f"{model}.png"
        if SPRITE_NAME.match(model) and image.is_file():
            (folder / "planet").mkdir(exist_ok=True)
            (folder / "planet" / image.name).write_bytes(image.read_bytes())
            copied += 1
    size = sum(path.stat().st_size for path in folder.rglob("*") if path.is_file())
    print(f"exported to {folder}: {copied} images, {round(size / 1e6, 1)} MB", flush=True)


def handler(replay_path, art_json, joined=None):
    class Handler(http.server.BaseHTTPRequestHandler):
        def send(self, body, kind, encoding=None):
            self.send_response(200)
            self.send_header("Content-Type", kind)
            if encoding:
                self.send_header("Content-Encoding", encoding)
            self.send_header("Content-Length", str(len(body)))
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            self.wfile.write(body)

        def do_GET(self):
            path = self.path.split("?")[0]
            if path in STATIC_FILES:
                name, kind = STATIC_FILES[path]
                return self.send(((HERE if name == "index.html" else VIEWER) / name).read_bytes(), kind)
            if path == "/replay.json" and joined is not None:
                if "gzip" in self.headers.get("Accept-Encoding", ""):
                    return self.send(joined, "application/json", encoding="gzip")
                return self.send(gzip.decompress(joined), "application/json")
            if path == "/replay.json":
                return self.send(replay_path.read_bytes(), "application/json")
            if path == "/art.json":
                return self.send(art_json, "application/json")
            if path == "/font.ttf":
                return self.send((EXTRACTED / "fonts" / "RobotoCondensed-Regular.ttf").read_bytes(), "font/ttf")
            for prefix, folder in (("/art/", EXTRACTED / "sprites-web"), ("/planet/", EXTRACTED / "models" / "planets"), ("/tex/", EXTRACTED / "models" / "textures")):
                if path.startswith(prefix) and path.endswith(".png"):
                    name = path[len(prefix):-4].replace("%20", " ")
                    image = folder / f"{name}.png"
                    if SPRITE_NAME.match(name) and image.is_file():
                        return self.send(image.read_bytes(), "image/png")
            self.send_error(404)

        def log_message(self, format, *args):
            pass

    return Handler


def main():
    parser = argparse.ArgumentParser(description="Serve the replay viewer for a rebuilt star")
    parser.add_argument("session", type=pathlib.Path, nargs="+",
                        help="a session folder holding replay-<star id>.json, or a replay file; several sessions join one star's visits across them")
    parser.add_argument("--star")
    parser.add_argument("--port", type=int, default=6943)
    parser.add_argument("--host", default="127.0.0.1", help="the address to answer on")
    parser.add_argument("--title")
    parser.add_argument("--export", type=pathlib.Path, help="write a static copy of the viewer and replay into this folder")
    parser.add_argument("--unnamed-label", default="Unnamed player", help="with --export, the label for players known only by account id")
    args = parser.parse_args()
    sessions = [path.expanduser().resolve() for path in args.session]
    session = sessions[0]
    replay_path = pick_replay(session, args.star) if len(sessions) == 1 else session_visits(sessions, args.star)
    joined = used = None
    split = isinstance(replay_path, list)
    if split:
        visits = session_visits(sessions, args.star)
        joined, used, _ = join_visits(args.star, visits, args.title, args.unnamed_label if args.export else None)
        replay_path = session / f"replay-{args.star}.json"
    art_data = art()
    if args.export:
        if joined is None:
            single = json.loads(replay_path.read_text())
            if args.title:
                single["title"] = args.title
            used = used_art(single["ships"], single["statics"], {rocket[1] for frame in single["frames"] for rocket in frame.get("rockets") or []})
            joined = gzip.compress(json.dumps(single, separators=(",", ":")).encode())
        export(args.export.expanduser().resolve(), joined, used, art_data, args.title, split)
        return
    art_json = json.dumps(art_data).encode()
    server = http.server.ThreadingHTTPServer((args.host, args.port), handler(replay_path, art_json, joined))
    print(f"replay viewer for {replay_path.name}: http://127.0.0.1:{args.port}/", flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
