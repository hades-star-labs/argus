"""Plays strategies against the same lab stars and tabulates how each did.

A fleet is one to three strategy names from harness/strategies/<drs|rs> (generated ones as generated/<name>), one per
Battleship; the last repeats, so one name plays three ships alike. Every fleet plays the same seeds of the same star type and level, with the recorded spawn plan for
that type and level when there is one, so the differences come from the strategies and the loadouts they carry. The
table goes to the terminal; every run's result goes to ~/hades-lab/compare-<time>.json for later reading, for example
by a search that writes new strategies and keeps the better ones.

Usage: python3 -I lab_compare.py [--red] --level 11 --seeds 12345,1,2,3 --fleet solitude-regen --fleet rush [--jobs 4]
"""
import argparse
import collections
import concurrent.futures
import datetime
import json
import pathlib
import re
import statistics
import subprocess
import sys

# Where `make lab-tool` mounts the harness, the folder it reads and the results.
HARNESS = "/build/harness/Harness"
DATA = pathlib.Path("/data")
LAB = pathlib.Path("/lab")
RESULT = re.compile(r"^result: (?P<outcome>.+?) at (?P<m>\d+):(?P<s>\d+), cleared (?P<cleared>\d+) sectors, killed (?P<bombers>\d+) Bombers"
                    r"(?:.*?, planets lost (?P<planets>\d+))?(?:, target planets lost (?P<targets_lost>\d+))?")
TARGETS = re.compile(r"^targets \([^)]*\): (?P<list>.*?), bombers")
START_CLEARED = re.compile(r"^start cleared: (?:(?P<m>\d+):(?P<s>\d+)|no)")
LOSS = re.compile(r"^\s*\d+:\d+\s+(?:BS\d+: )?in reach at the loss \((?P<step>[a-z]+)\): (?P<list>.*)$")


def kind(dark):
    return "drs" if dark else "rs"


def play(level, dark, seed, fleet, spawns):
    names = fleet.split(",")
    command = [HARNESS, "run", str(DATA), str(level), "1" if dark else "0", str(seed), "--ships", "3",
               "--strategies", ",".join(f"/data/strategies/{kind(dark)}/{name}.json" for name in names)]
    if spawns:
        command += ["--spawns", spawns]
    output = subprocess.run(command, capture_output=True, text=True).stdout
    result = {"fleet": fleet, "seed": seed, "lost": output.count("Battleship destroyed"), "outcome": "no result", "losses": []}
    for line in output.splitlines():
        if (loss := LOSS.match(line)):
            # "DarkSentinel x4, DarkHydra" -> {"DarkSentinel": 4, "DarkHydra": 1}; "nothing" -> {}
            reaching = {}
            for item in loss["list"].split(", "):
                name, _, count = item.partition(" x")
                if name != "nothing":
                    reaching[name] = int(count or 1)
            result["losses"].append({"step": loss["step"], "inReach": reaching})
        if (targets := TARGETS.match(line)):
            result["targets"] = targets["list"].count("(")
        if (cleared := START_CLEARED.match(line)):
            result["startCleared"] = int(cleared["m"]) * 60 + int(cleared["s"]) if cleared["m"] else None
        if (found := RESULT.match(line)):
            result.update(outcome=found["outcome"], seconds=int(found["m"]) * 60 + int(found["s"]),
                          cleared=int(found["cleared"]), bombers=int(found["bombers"]), planetsLost=int(found["planets"] or 0),
                          targetPlanetsLost=int(found["targets_lost"]) if found["targets_lost"] else None)
    return result


def clock(seconds):
    return f"{seconds // 60}:{seconds % 60:02d}"


def spawn_plan(level, dark):
    plan = f"{kind(dark)}{level}.json"
    return f"/data/spawn-plans/{plan}" if (DATA / "spawn-plans" / plan).exists() else None


def compare(level, dark, seeds, fleets, jobs=4):
    """Every fleet on every seed, in parallel; one result dict per run."""
    spawns = spawn_plan(level, dark)
    work = [(f, s) for f in fleets for s in seeds]
    done = []

    def one(job):
        result = play(level, dark, job[1], job[0], spawns)
        done.append(job)
        print(f"  {len(done)}/{len(work)} {job[0]} seed {job[1]}: {result['outcome']}, cleared {result.get('cleared', 0)}, lost {result['lost']}", file=sys.stderr, flush=True)
        return result

    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        return list(pool.map(one, work))


def summarise(results, fleet):
    """One fleet's runs: how often every target sector was cleared, the median time of those, sectors, losses."""
    runs = [r for r in results if r["fleet"] == fleet]
    # A run clearing the whole star (fleet.clear "star") fights the server's spawns to the time cap, so it counts as
    # cleared once every Cerberus ship present at the start is destroyed, at that time.
    if any("startCleared" in r for r in runs):
        wins = [dict(r, seconds=r["startCleared"]) for r in runs if r.get("startCleared") is not None]
    else:
        # The cleared count includes planet defence sectors and target sectors whose planet fell, so a win also needs
        # every target planet standing (runs saved before the harness reported it fall back to the count alone).
        wins = [r for r in runs if r["outcome"] == "done" and r.get("cleared", 0) >= r.get("targets", 1) and not r.get("targetPlanetsLost")]
    return {
        "fleet": fleet,
        "runs": len(runs),
        "wins": len(wins),
        "median": int(statistics.median(r["seconds"] for r in wins)) if wins else None,
        "sectors": sum(r.get("cleared", 0) for r in runs),
        "possible": sum(r.get("targets", 0) for r in runs),
        "lost": sum(r["lost"] for r in runs),
        "bombers": sum(r.get("bombers", 0) for r in runs),
        "planetsLost": sum(r.get("planetsLost", 0) for r in runs),
        "targetPlanetsLost": sum(r.get("targetPlanetsLost") or 0 for r in runs),
        # How many losses had each enemy type in reach, and the step each loss happened in.
        "lossesWith": dict(sorted(collections.Counter(name for r in runs for loss in r.get("losses", []) for name in loss["inReach"]).items(), key=lambda item: -item[1])),
        "lossSteps": dict(collections.Counter(loss["step"] for r in runs for loss in r.get("losses", []))),
    }


def table(rows, width=44):
    # "all cleared" is every target sector cleared with its planet standing, or the whole star for fleets that clear
    # it (fleet.clear "star"). "planets lost" counts every planet in the star, "targets lost" the target planets.
    lines = [f"{'fleet':<{width}} {'all cleared':>11} {'median time':>11} {'sectors':>8} {'ships lost':>10} {'Bombers':>8} {'planets lost':>12} {'targets lost':>12}"]
    for row in rows:
        time = clock(row["median"]) if row["median"] is not None else "-"
        lines.append(f"{row['fleet']:<{width}} {row['wins']:>5} of {row['runs']:<3} {time:>11} {row['sectors']:>3} of {row['possible']:<3} {row['lost']:>4} of {3 * row['runs']:<4} {row['bombers']:>7} {row.get('planetsLost', 0):>12} {row.get('targetPlanetsLost', 0):>12}")
    return "\n".join(lines)


def save(name, payload):
    out = LAB / f"{name}-{datetime.datetime.now():%Y%m%d-%H%M%S}.json"
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(payload, indent=1))
    return out


def main():
    parser = argparse.ArgumentParser(description="Compare lab strategies on the same stars")
    parser.add_argument("--red", action="store_true", help="Red Star instead of Dark Red Star")
    parser.add_argument("--level", type=int, required=True)
    parser.add_argument("--seeds", required=True, help="comma separated map seeds")
    parser.add_argument("--fleet", action="append", required=True, help="strategy names, comma separated, one per Battleship")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    dark = not args.red
    seeds = [int(seed) for seed in args.seeds.split(",") if seed.strip()]
    for fleet in args.fleet:
        for name in fleet.split(","):
            if not (DATA / "strategies" / kind(dark) / f"{name}.json").exists():
                parser.error(f"no strategy named {name} in harness/strategies/{kind(dark)}")
    spawns = spawn_plan(args.level, dark)
    if not spawns:
        print(f"no spawn plan recorded for {kind(dark)}{args.level}: the server's extra spawns are left out")
    results = compare(args.level, dark, seeds, args.fleet, args.jobs)
    print(f"\n{'Dark Red' if dark else 'Red'} Star {args.level}, seeds {args.seeds}, 3 Battleships, {'with' if spawns else 'without'} the recorded spawn plan")
    print(table([summarise(results, fleet) for fleet in args.fleet]))
    out = save("compare", {"level": args.level, "dark": dark, "seeds": seeds, "spawnPlan": bool(spawns), "runs": results})
    print(f"\nevery run: {out}")


if __name__ == "__main__":
    main()
