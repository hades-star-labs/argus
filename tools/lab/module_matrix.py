"""Measures how well modules work, alone and in pairs, in single planet sector trials (sector_trials.py).

The candidate firing rules for each module come from a rules file (harness/strategies/<drs|rs>/module-rules.json):

    {"core": {"modules": "MassBattery:14,PassiveShield:14,RepairDrone:13,DecoyDrone:9", "rules": {...core drone rules...}},
     "modules": {"EMP": {"level": 14, "rules": {"threat": {"when": "threat"}, "regen": {...}}}, ...},
     "strategy": {...the strategy fields every trial shares, as in a strategy file...}}

Stage "single": the core fit with one module added, once per candidate rule, plus the core alone. Each module's best
rule is the one that clears most sectors with the most hull and shield left.
Stage "pairs": the core with every pair of modules, each on its best rule. Synergy is the pair's mean hull and shield
left minus what the two singles predict (core + each module's gain over the core alone): above zero the two work
better together than apart, below zero they get in each other's way.

--add fits modules to every trial on top of the core, each on a named rule from the rules file, so the next slot can be
measured against a settled set (for example --add Suspend:hydra,Teleport:movement).

Every trial uses the same seeds and target sectors, so differences come from the modules. Strategies are written to
data/strategies/<drs|rs>/generated/<rules file name>[+<added module>-<rule>...]--*.json; results to
~/hades-lab/matrix-<time>.json.

Usage: python3 -I module_matrix.py --level 11 --seeds 12345,1,2 --stage single,pairs [--modules EMP,Suspend,...]
           [--add Suspend:hydra,...] [--arrive 90] [--destroyers 1] [--jobs 8]
"""
import argparse
import copy
import importlib.util
import itertools
import json
import pathlib

DEV = pathlib.Path(__file__).resolve().parent
DATA = pathlib.Path("/data")
_spec = importlib.util.spec_from_file_location("sector_trials", DEV / "sector_trials.py")
trials = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(trials)
lab = trials.lab


def score(row):
    """Sectors cleared first, then hull and shield left."""
    return (row["won"], row["left"])


def write(kind, name, rules, fit, module_rules, prefix="module-rules"):
    strategy = copy.deepcopy(rules["strategy"])
    strategy["description"] = f"Module matrix trial: {name}."
    strategy["loadout"] = {"modules": fit, "requires": []}
    strategy.setdefault("modules", {}).update(copy.deepcopy(rules["core"].get("rules", {})))
    strategy["modules"].update(module_rules)
    path = DATA / "strategies" / kind / "generated" / f"{prefix}--{name}.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(strategy, indent=1) + "\n")
    return f"generated/{prefix}--{name}"


def play(names, args, dark, seeds):
    results = trials.run_trials(args.level, dark, seeds, names, args.arrive, args.destroyers, args.destroyer_at, args.jobs)
    return {name: trials.summarise(results, name) for name in names}, results


def main():
    parser = argparse.ArgumentParser(description="Measure modules alone and in pairs in sector trials")
    parser.add_argument("--red", action="store_true")
    parser.add_argument("--level", type=int, required=True)
    parser.add_argument("--seeds", required=True)
    parser.add_argument("--stage", default="single,pairs")
    parser.add_argument("--modules", help="limit to these modules, comma separated")
    parser.add_argument("--rules", default="module-rules.json", help="rules file in harness/strategies/<drs|rs>")
    parser.add_argument("--add", help="Module:rule pairs fitted to every trial on top of the core, comma separated")
    parser.add_argument("--arrive", type=int, default=90)
    parser.add_argument("--destroyers", type=int, default=1)
    parser.add_argument("--destroyer-at", type=int, default=60)
    parser.add_argument("--jobs", type=int, default=8)
    args = parser.parse_args()
    dark = not args.red
    kind = lab.kind(dark)
    seeds = [int(s) for s in args.seeds.split(",") if s.strip()]
    rules = json.loads((DATA / "strategies" / kind / args.rules).read_text())
    added = dict(entry.split(":") for entry in args.add.split(",")) if args.add else {}
    added_rules = {module: rules["modules"][module]["rules"][rule_name] for module, rule_name in added.items()}
    prefix = pathlib.Path(args.rules).stem + "".join(f"+{module}-{rule_name}" for module, rule_name in added.items())
    modules = {name: spec for name, spec in rules["modules"].items()
               if (not args.modules or name in args.modules.split(",")) and name not in added}
    core = rules["core"]["modules"] + "".join(f",{module}:{rules['modules'][module]['level']}" for module in added)
    report = {"level": args.level, "seeds": seeds, "core": core, "added": added, "single": {}, "pairs": {}}

    core_name = write(kind, "core", rules, core, added_rules, prefix)
    singles = {core_name: (None, None)}
    for module, spec in modules.items():
        for rule_name, rule in spec["rules"].items():
            name = write(kind, f"{module}-{rule_name}", rules, f"{core},{module}:{spec['level']}", {**added_rules, module: rule}, prefix)
            singles[name] = (module, rule_name)
    rows, results = play(list(singles), args, dark, seeds)
    base = rows[core_name]
    print(f"\n== single modules on the core ({core}), {len(seeds)} seeds")
    print(trials.table(sorted(rows.values(), key=score, reverse=True)))
    best = {}
    for name, (module, rule_name) in singles.items():
        if module and (module not in best or score(rows[name]) > score(rows[best[module]])):
            best[module] = name
    report["single"] = {"rows": rows, "best": {m: singles[n][1] for m, n in best.items()}, "trials": results}
    print("\nbest rule per module: " + ", ".join(f"{m} {singles[n][1]} ({rows[n]['left'] - base['left']:+.0%} left vs core)" for m, n in best.items()))

    if "pairs" in args.stage.split(","):
        pairs = {}
        for a, b in itertools.combinations(sorted(best), 2):
            rule_a, rule_b = modules[a]["rules"][singles[best[a]][1]], modules[b]["rules"][singles[best[b]][1]]
            name = write(kind, f"{a}+{b}", rules, f"{core},{a}:{modules[a]['level']},{b}:{modules[b]['level']}",
                         {**added_rules, a: rule_a, b: rule_b}, prefix)
            pairs[name] = (a, b)
        pair_rows, pair_results = play(list(pairs), args, dark, seeds)
        matrix = {}
        for name, (a, b) in pairs.items():
            predicted = base["left"] + (rows[best[a]]["left"] - base["left"]) + (rows[best[b]]["left"] - base["left"])
            matrix[f"{a}+{b}"] = {"left": pair_rows[name]["left"], "won": pair_rows[name]["won"], "synergy": round(pair_rows[name]["left"] - predicted, 3)}
        report["pairs"] = {"rows": pair_rows, "matrix": matrix, "trials": pair_results}
        names = sorted(best)
        print(f"\n== synergy: pair's hull and shield left minus what the singles predict, {len(seeds)} seeds")
        print(" " * 16 + "".join(f"{n[:9]:>10}" for n in names))
        for a in names:
            cells = []
            for b in names:
                key = f"{min(a, b)}+{max(a, b)}"
                cells.append(f"{'':>10}" if a == b else f"{matrix[key]['synergy']:>+10.0%}")
            print(f"{a[:15]:<16}" + "".join(cells))
    out = lab.save("matrix", report)
    print(f"\nevery trial: {out}")


if __name__ == "__main__":
    main()
