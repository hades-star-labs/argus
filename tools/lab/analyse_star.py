"""Strategy report for a rebuilt Red or Dark Red Star: what each player did, and what the server's Cerberus did.

Reads the replay files `Capture.dll rebuild` writes (one per visit of the client to the star) and prints, per visit:
each player's ships and fits, the sectors each Battleship worked and for how long, module use (with the hull at the
time, the enemies near, and Hydras in reach for drones), Teleports, Depart now presses, kills by enemy type,
Destroyer deaths near player ships, Solitude uptime, artifact loading, and every Cerberus ship that appeared after the
visit began. Players are shown as "you" and "Player 1", "Player 2" and so on, never by name, so the report can be
shared; the replay files themselves hold names and stay private.

Usage: python3 -I analyse_star.py <replay-<star>-1.json> [<replay-<star>-2.json> ...]
"""
import collections
import json
import math
import sys

EMP_RADIUS = 1200
FLAG_DISABLED, FLAG_SOLITUDE = 1, 2
CONTROL = ("EMP", "Suspend", "AlphaShield", "Barrier")


def load(path):
    data = json.load(open(path))
    data["ships"] = {int(k): v for k, v in data["ships"].items()}
    step = data["frameTicks"] / data["ticksPerSecond"]
    data["step"] = step
    for frame in data["frames"]:
        frame["by_id"] = {row[0]: row for row in frame["ships"]}
    return data


def labels(data):
    """'you' for the local player, 'Player N' for the others in order of appearance, the kind for the rest."""
    names, n = {}, 0
    for index, player in enumerate(data["players"]):
        if player["kind"] == "me":
            names[index] = "you"
        elif player["kind"] == "player":
            n += 1
            names[index] = f"Player {n}"
        else:
            names[index] = player["kind"].capitalize()
    return names


def sector_of(data, x, y):
    best = min(data["sectors"], key=lambda s: (s["x"] - x) ** 2 + (s["y"] - y) ** 2)
    return best["q"], best["r"]


def frame_at(data, t):
    index = max(0, min(len(data["frames"]) - 1, int(round(t / data["step"]))))
    return data["frames"][index]


def clock(t):
    return f"{int(t // 60)}:{int(t % 60):02d}"


def short(name):
    for prefix in ("Dark", "Cerberus"):
        if name.startswith(prefix) and len(name) > len(prefix):
            return name[len(prefix):]
    return name


def hostile_near(data, frame, row, radius):
    """Cerberus ships within `radius` of a ship row in a frame."""
    out = []
    for other in frame["ships"]:
        info = data["ships"][other[0]]
        if data["players"][info["owner"]]["kind"] == "cerberus" and math.hypot(other[1] - row[1], other[2] - row[2]) <= radius:
            out.append(info["name"])
    return out


def report(path, visit):
    data = load(path)
    who = labels(data)
    ships, frames = data["ships"], data["frames"]
    duration = frames[-1]["t"]
    print(f"\n=== Visit {visit}: {clock(duration)} rebuilt, {len(frames)} frames ===")
    players = [i for i, p in enumerate(data["players"]) if p["kind"] in ("me", "player")]
    battleships = {i: [sid for sid, s in ships.items() if s["owner"] == i and s["name"] == "Battleship"] for i in players}

    print("\n-- Fleets")
    for i in players:
        fleet = collections.Counter(f"{s['name']} {s['level']}" for s in ships.values() if s["owner"] == i and not s["drone"])
        print(f"{who[i]}: " + ", ".join(f"{n} x{c}" if c > 1 else n for n, c in fleet.items()))
        fits = collections.Counter(" ".join(ships[sid]["modules"] or []) for sid in battleships[i])
        for fit, count in fits.items():
            print(f"   Battleship fit x{count}: {fit}")

    print("\n-- Where each Battleship worked (sector, from, to, seconds), stays of 10 s or more")
    for i in players:
        for sid in battleships[i]:
            stays, current, since = [], None, None
            for frame in frames:
                row = frame["by_id"].get(sid)
                place = sector_of(data, row[1], row[2]) if row else None
                if place != current:
                    if current is not None:
                        stays.append((current, since, frame["t"]))
                    current, since = place, frame["t"]
            if current is not None:
                stays.append((current, since, duration))
            long_stays = [f"({q},{r}) {clock(a)}-{clock(b)}" for (q, r), a, b in stays if b - a >= 10]
            print(f"{who[i]} Battleship {sid}: " + "; ".join(long_stays))

    events = data["events"]
    commands = [e for e in events if e["kind"] == "command" and e.get("owner") in players]
    print("\n-- Orders per player")
    for i in players:
        mine = [e for e in commands if e["owner"] == i]
        kinds = collections.Counter(e["command"] for e in mine)
        moves = kinds.get("SetStaticObjectWaypoint", 0)
        depart = kinds.get("FleetDepartNow", 0)
        print(f"{who[i]}: {moves} moves, {depart} Depart now ({depart / moves:.0%} of moves)" if moves else f"{who[i]}: no moves",
              "; other:", ", ".join(f"{k} {v}" for k, v in kinds.most_common() if k not in ("SetStaticObjectWaypoint", "FleetDepartNow", "ActivateModule")))
        # Seconds between a move order and the Depart now that skips the 9 s wait, for the same ship.
        last_move, waits = {}, []
        for e in mine:
            if e["command"] == "SetStaticObjectWaypoint":
                last_move[e["ship"]] = e["t"]
            elif e["command"] == "FleetDepartNow" and e["ship"] in last_move:
                waits.append(e["t"] - last_move.pop(e["ship"]))
        if waits:
            waits.sort()
            print(f"   Depart now came {waits[len(waits) // 2]:.1f} s after the move order (median), {waits[0]:.1f} to {waits[-1]:.1f} s")

    print("\n-- Module use per player: count; hull share at use; enemies within EMP range; Hydra in reach for drones")
    for i in players:
        mine = [e for e in commands if e["owner"] == i and e["command"] == "ActivateModule" and e.get("ran")]
        by_module = collections.defaultdict(list)
        for e in mine:
            frame = frame_at(data, e["t"])
            row = frame["by_id"].get(e["ship"])
            if not row:
                continue
            info = ships[e["ship"]]
            near = hostile_near(data, frame, row, EMP_RADIUS)
            hydra = [n for n in hostile_near(data, frame, row, 1600) if "Hydra" in n]
            by_module[e["module"]].append((e["t"], row[3] / max(1, info["maxHp"]), len(near), bool(hydra)))
        for module, uses in sorted(by_module.items(), key=lambda kv: -len(kv[1])):
            hulls = sorted(u[1] for u in uses)
            hydra = sum(1 for u in uses if u[3])
            extra = f", {hydra} with a Hydra in reach" if module.endswith("Drone") else ""
            print(f"   {who[i]} {module}: {len(uses)}x, hull median {hulls[len(hulls) // 2]:.0%} (lowest {hulls[0]:.0%}),"
                  f" enemies near median {sorted(u[2] for u in uses)[len(uses) // 2]}{extra}")
        # Control modules fired within 5 s of each other by the same ship.
        control = sorted((e["t"], e["ship"], e["module"]) for e in mine if e["module"] in CONTROL)
        pairs = collections.Counter()
        for a, b in zip(control, control[1:]):
            if a[1] == b[1] and b[0] - a[0] <= 5:
                pairs[" + ".join(sorted((a[2], b[2])))] += 1
        if pairs:
            print(f"   {who[i]} control modules within 5 s of each other: " + ", ".join(f"{k} {v}x" for k, v in pairs.items()))

    print("\n-- Teleports: count, median jump, jumps to another sector")
    for i in players:
        jumps = []
        for sid in battleships[i]:
            previous = None
            for frame in frames:
                row = frame["by_id"].get(sid)
                if row and previous and math.hypot(row[1] - previous[1], row[2] - previous[2]) > 1500:
                    jumps.append((frame["t"], math.hypot(row[1] - previous[1], row[2] - previous[2]),
                                  sector_of(data, previous[1], previous[2]) != sector_of(data, row[1], row[2])))
                previous = row
        if jumps:
            lengths = sorted(j[1] for j in jumps)
            print(f"{who[i]}: {len(jumps)} jumps, median {lengths[len(lengths) // 2]:,.0f}, {sum(1 for j in jumps if j[2])} into another sector")

    print("\n-- Kills by player (Cerberus ships whose last damage came from them)")
    losses = [e for e in events if e["kind"] == "lost"]
    for i in players:
        killed = collections.Counter(short(ships[e["ship"]]["name"]) for e in losses if e.get("by") == i and e["ship"] in ships)
        print(f"{who[i]}: {sum(killed.values())} - " + ", ".join(f"{k} {v}" for k, v in killed.most_common()))
    unattributed = collections.Counter(short(ships[e["ship"]]["name"]) for e in losses if e.get("by") is None
                                       and data["players"][ships[e["ship"]]["owner"]]["kind"] == "cerberus")
    if unattributed:
        print("no player credited: " + ", ".join(f"{k} {v}" for k, v in unattributed.most_common()))
    player_losses = [e for e in losses if ships.get(e["ship"]) and ships[e["ship"]]["owner"] in players and not ships[e["ship"]]["drone"]]
    gate = next((s for s in data["statics"] if s["kind"] == "SpaceBuilding"), None)
    for e in player_losses:
        # A ship that leaves through the gate disappears from the star the same way a destroyed one does; its last
        # hull and where it was tell them apart.
        last = frame_at(data, e["t"] - data["step"])["by_id"].get(e["ship"])
        info = ships[e["ship"]]
        where = f", {math.hypot(last[1] - gate['x'], last[2] - gate['y']):,.0f} from the gate" if last and gate else ""
        hull = f"hull {last[3] / max(1, info['maxHp']):.0%}" if last else "no frame"
        print(f"player ship gone: {who[info['owner']]} {info['name']} {e['ship']} at {clock(e['t'])}, {hull}{where}")

    print("\n-- Bombers: when each died and who was credited")
    for e in losses:
        if "Bomber" in ships[e["ship"]]["name"]:
            print(f"   {clock(e['t'])} {short(ships[e['ship']]['name'])} by {who.get(e.get('by'), 'nobody')}")

    print("\n-- Destroyers: death time, player Battleships within 1,000 (the blast) and their hull just before")
    for e in losses:
        if "Destroyer" not in ships[e["ship"]]["name"]:
            continue
        before = frame_at(data, e["t"] - data["step"])
        dest = before["by_id"].get(e["ship"])
        if not dest:
            continue
        close = []
        for i in players:
            for sid in battleships[i]:
                row = before["by_id"].get(sid)
                if row and math.hypot(row[1] - dest[1], row[2] - dest[2]) <= 1000:
                    close.append(f"{who[i]} {sid} at {math.hypot(row[1] - dest[1], row[2] - dest[2]):.0f}, hull {row[3]:,}")
        print(f"   {clock(e['t'])} in {sector_of(data, dest[1], dest[2])} by {who.get(e.get('by'), 'nobody')}: " + ("; ".join(close) or "no Battleship in the blast"))

    print("\n-- Solitude: share of time in a fight with Solitude on, per Battleship")
    for i in players:
        for sid in battleships[i]:
            fighting = on = 0
            for frame in frames:
                row = frame["by_id"].get(sid)
                if row and hostile_near(data, frame, row, ships[sid].get("range") or 1200):
                    fighting += 1
                    on += 1 if row[5] & FLAG_SOLITUDE else 0
            if fighting:
                print(f"   {who[i]} Battleship {sid}: {on / fighting:.0%} of {fighting * data['step']:.0f} s in a fight")

    print("\n-- Cerberus ships that appeared after the visit began (time, ship, sector, where it was 20 s later)")
    first = set(frames[0]["by_id"])
    seen = set(first)
    arrivals = []
    for frame in frames:
        for sid, row in frame["by_id"].items():
            if sid in seen:
                continue
            seen.add(sid)
            info = ships[sid]
            if data["players"][info["owner"]]["kind"] != "cerberus":
                continue
            later = frame_at(data, frame["t"] + 20)["by_id"].get(sid)
            arrivals.append((frame["t"], short(info["name"]), sector_of(data, row[1], row[2]),
                             sector_of(data, later[1], later[2]) if later else None, math.hypot(row[1], row[2])))
    groups = collections.defaultdict(list)
    for t, name, at, then, centre in arrivals:
        groups[(round(t / 5) * 5, at, then)].append((name, centre))
    for (t, at, then), members in sorted(groups.items(), key=lambda kv: (kv[0][0], str(kv[0][1]), str(kv[0][2]))):
        names = collections.Counter(n for n, _ in members)
        print(f"   {clock(t)} {', '.join(f'{n} x{c}' if c > 1 else n for n, c in names.items())} at {at}"
              f" ({members[0][1]:,.0f} from the centre), 20 s later in {then}")
    print(f"   {len(arrivals)} Cerberus ships appeared; {len(first)} ships were present when the visit began")


if __name__ == "__main__":
    for number, path in enumerate(sys.argv[1:], start=1):
        report(path, number)
