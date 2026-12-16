"""Plays strategies against single planet sectors (harness "trial" mode) and tabulates how each did.

A trial is one Battleship against one target sector of a lab star, alone: the sector's own guards and its scheduled
reinforcements from the recorded spawn plan, a Destroyer sent to its planet when asked, nothing else. Each takes a
second or two, so a rule can be tried on every target sector of many seeds in minutes before a full-star check
(lab_compare.py). Roaming spawns and the other Battleships are left out, and so are Bombers in neighbouring sectors unless
--covering-bombers keeps those whose shelling reaches the target.

For each strategy the table gives how often the sector was cleared and the ship survived, the median time to clear,
the mean hull and shield left (out of the Battleship's full hull plus shield), retreats, and planets lost. Every trial
goes to ~/hades-lab/trials-<time>.json.

Usage: python3 -I sector_trials.py [--red] --level 11 --seeds 12345,1,2 --fleet solitude-regen --fleet <other>
           [--arrive 90] [--destroyers 1] [--destroyer-at 60] [--jobs 8]
"""
import argparse
import concurrent.futures
import importlib.util
import pathlib
import re
import statistics
import subprocess
import sys

DEV = pathlib.Path(__file__).resolve().parent
_spec = importlib.util.spec_from_file_location("lab_compare", DEV / "lab_compare.py")
lab = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(lab)

RESULT = re.compile(r"^result: (?P<outcome>.+?) at (?P<m>\d+):(?P<s>\d+), cleared (?P<cleared>\d+) sectors.*?hull (?P<hull>\d+)(?:/\d+)?, planets lost (?P<planets>\d+)")
TRIAL = re.compile(r"^trial: sector \((?P<q>-?\d+),(?P<r>-?\d+)\)")
HEALTH = re.compile(r"^Battleship \d+.*?: hull \d+/(?P<hull>\d+), shield (?P<shield>\d+)")
LEFT = re.compile(r"hull (?P<hull>\d+)/\d+, shield (?P<shield>\d+)")


def trial(level, dark, seed, index, fleet, spawns, arrive, destroyers, destroyer_at, covering=False):
    command = [lab.HARNESS, "trial", str(lab.DATA), str(level), "1" if dark else "0", str(seed), "--sector", str(index),
               "--arrive", str(arrive), "--destroyers", str(destroyers), "--destroyer-at", str(destroyer_at), "--cap", "600",
               "--covering-bombers", "on" if covering else "off", "--strategies", f"/data/strategies/{lab.kind(dark)}/{fleet}.json"]
    if spawns:
        command += ["--spawns", spawns]
    output = subprocess.run(command, capture_output=True, text=True).stdout
    result = {"fleet": fleet, "seed": seed, "index": index, "outcome": "no sector" if "no target sector" in output else "no result",
              "retreats": output.count("retreat:")}
    full, last = None, None
    for line in output.splitlines():
        if (found := TRIAL.match(line)):
            result["sector"] = [int(found["q"]), int(found["r"])]
        if (found := HEALTH.match(line)):
            full = int(found["hull"]) + int(found["shield"])
        if (found := LEFT.search(line)) and "BS" not in line[:12]:
            last = int(found["hull"]) + int(found["shield"])
        if (found := RESULT.match(line)):
            result.update(outcome=found["outcome"], seconds=int(found["m"]) * 60 + int(found["s"]), cleared=int(found["cleared"]),
                          planetsLost=int(found["planets"]), hull=int(found["hull"]))
    if full:
        result["left"] = round((last if result.get("hull", 0) > 0 and last is not None else 0) / full, 3)
    return result


def summarise(results, fleet):
    runs = [r for r in results if r["fleet"] == fleet and r["outcome"] != "no sector"]
    won = [r for r in runs if r["outcome"] == "done" and r.get("cleared") and r.get("hull", 0) > 0]
    return {
        "fleet": fleet,
        "trials": len(runs),
        "won": len(won),
        "survived": sum(1 for r in runs if r.get("hull", 0) > 0),
        "median": int(statistics.median(r["seconds"] for r in won)) if won else None,
        "left": round(statistics.mean(r.get("left", 0) for r in runs), 3) if runs else 0,
        "retreats": sum(r["retreats"] for r in runs),
        "planetsLost": sum(r.get("planetsLost", 0) for r in runs),
    }


def table(rows, width=48):
    lines = [f"{'fleet':<{width}} {'cleared':>11} {'survived':>11} {'median':>7} {'left':>6} {'retreats':>9} {'planets lost':>13}"]
    for row in rows:
        time = lab.clock(row["median"]) if row["median"] is not None else "-"
        lines.append(f"{row['fleet']:<{width}} {row['won']:>4} of {row['trials']:<4} {row['survived']:>4} of {row['trials']:<4} {time:>7} {row['left']:>6.0%} {row['retreats']:>9} {row['planetsLost']:>13}")
    return "\n".join(lines)


def run_trials(level, dark, seeds, fleets, arrive, destroyers, destroyer_at, jobs, sectors=3, covering=False):
    spawns = lab.spawn_plan(level, dark)
    work = [(fleet, seed, index) for fleet in fleets for seed in seeds for index in range(sectors)]
    done = []

    def one(job):
        result = trial(level, dark, job[1], job[2], job[0], spawns, arrive, destroyers, destroyer_at, covering)
        done.append(job)
        if len(done) % 25 == 0 or len(done) == len(work):
            print(f"  {len(done)}/{len(work)} trials", file=sys.stderr, flush=True)
        return result

    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        return list(pool.map(one, work))


def main():
    parser = argparse.ArgumentParser(description="Play strategies against single planet sectors")
    parser.add_argument("--red", action="store_true")
    parser.add_argument("--level", type=int, required=True)
    parser.add_argument("--seeds", required=True)
    parser.add_argument("--fleet", action="append", required=True, help="one strategy name per --fleet")
    parser.add_argument("--arrive", type=int, default=90, help="star time in seconds when the Battleship arrives")
    parser.add_argument("--destroyers", type=int, default=1)
    parser.add_argument("--destroyer-at", type=int, default=60, help="seconds after arrival")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--covering-bombers", action="store_true", help="keep the Bombers in neighbouring sectors that shell the target")
    args = parser.parse_args()
    dark = not args.red
    seeds = [int(s) for s in args.seeds.split(",") if s.strip()]
    results = run_trials(args.level, dark, seeds, args.fleet, args.arrive, args.destroyers, args.destroyer_at, args.jobs, covering=args.covering_bombers)
    print(f"\n{'Dark Red' if dark else 'Red'} Star {args.level}, every target sector of seeds {args.seeds}, arriving at {args.arrive} s, "
          f"{args.destroyers} Destroyer(s) {args.destroyer_at} s later{', covering Bombers kept' if args.covering_bombers else ''}")
    print(table([summarise(results, fleet) for fleet in args.fleet]))
    out = lab.save("trials", {"level": args.level, "dark": dark, "seeds": seeds, "arrive": args.arrive, "destroyers": args.destroyers, "trials": results})
    print(f"\nevery trial: {out}")


if __name__ == "__main__":
    main()
