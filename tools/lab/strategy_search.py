"""Generates strategies the library does not have and compares them with the strategy they came from.

Every variant is an ordinary strategy file in data/strategies/<drs|rs>/generated/, so any of them can be played,
watched or varied again. Three kinds:

- play: the base strategy's loadout, with one way of playing changed (approach, recovery, Destroyer tactic, when
  modules fire, thresholds), plus random combinations of those changes;
- loadout: the base strategy's play, with one module swapped for another of the same slot type from
  modules-owned.json (a player's researched modules, in data/strategies), given a firing rule that suits it;
- combine: the loadout swaps that beat the base, put together in pairs and all at once.

All variants play the same seeds as the base. The table ranks them: every target sector cleared most often, then fewest
ships lost, then fastest. Every run is saved to ~/hades-lab/search-<time>.json. The scripted player is weaker than a
person, so a ranking says which strategy does better under its rules, not by how much a person playing it would win.

Usage: python3 -I strategy_search.py --level 11 --base solitude-regen --mode play,loadout,combine
           --seeds 12345,1,2,3,4,5,6,7,8,9,10,11 [--random 8] [--jobs 8] [--red]
"""
import argparse
import copy
import importlib.util
import itertools
import json
import pathlib
import random

DEV = pathlib.Path(__file__).resolve().parent
DATA = pathlib.Path("/data")
_spec = importlib.util.spec_from_file_location("lab_compare", DEV / "lab_compare.py")
lab = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(lab)

# Firing rules for modules the base strategy may not have; activated modules only, passive ones need none.
RULES = {
    "EMP": {"when": "threat"},
    "Suspend": {"when": "threat"},
    "AlphaShield": {"when": "threat"},
    "Vengeance": {"when": "never"},
    "Barrier": {"when": "threat"},
    "DamageAmplifier": {"when": "threat", "crowdAtLeast": 3},
    "Fortify": {"when": "threat"},
    "Bond": {"when": "threat"},
    "Destiny": {"when": "enemy", "hullBelow": 0.3},
    "Impulse": {"when": "contact"},
    "OmegaShield": {"when": "contact"},
    "BlastShield": {"when": "contact"},
    "AreaShield": {"when": "contact"},
    "RepairDrone": {"when": "enemy", "hullBelow": 0.65},
    "DecoyDrone": {"when": "enemy", "hullBelow": 0.5, "alsoWithHydra": True},
    "PassiveShield": {"when": "never"},
}


def play_changes(base):
    """(group, tag, description, function changing a strategy) for one way of playing at a time; changes in one group
    conflict, so a combination takes at most one from each."""
    def set_path(path, value):
        def change(s):
            node = s
            for key in path[:-1]:
                node = node.setdefault(key, {})
            node[path[-1]] = value
        return change

    def drop(key):
        return lambda s: s.pop(key, None)

    def rule(module, **fields):
        def change(s):
            s.setdefault("modules", {}).setdefault(module, {}).update(fields)
        return change

    changes = [
        ("approach", "approach-planet", "docks on the planet instead of the sector's edge", set_path(["movement", "approach"], "planet")),
        ("recover", "no-recover", "never stops to recover between fights", drop("recover")),
        ("recover", "recover-full", "recovers until the shield is full", set_path(["recover", "shieldShare"], 1.0)),
        ("recover", "recover-half", "recovers only until the shield is half full", set_path(["recover", "shieldShare"], 0.5)),
        ("chase", "chase-5", "chases after 5 s out of range", set_path(["movement", "chaseAfterSeconds"], 5)),
        ("chase", "chase-30", "waits 30 s for enemies before chasing", set_path(["movement", "chaseAfterSeconds"], 30)),
        ("destroyer", "destroyer-standoff", "stands off from Destroyers instead of avoiding their blast late", set_path(["destroyers", "tactic"], "standoff")),
        ("destroyer", "destroyer-stay", "fights Destroyers where it is", set_path(["destroyers", "tactic"], "stay")),
        ("control", "control-contact", "fires EMP and Suspend at the first enemy in range", lambda s: (rule("EMP", when="contact")(s), rule("Suspend", when="contact")(s))),
        ("crowd", "threat-crowd-2", "counts 2 enemies in range as a threat", set_path(["threat", "crowd"], 2)),
        ("crowd", "threat-crowd-5", "counts only 5 enemies in range as a threat", set_path(["threat", "crowd"], 5)),
        ("repair", "repair-80", "sends Repair Drone out below 80% hull", lambda s: (rule("RepairDrone", hullBelow=0.8)(s), s.__setitem__("hurt", 0.8))),
        ("repair", "repair-40", "sends Repair Drone out below 40% hull", lambda s: (rule("RepairDrone", hullBelow=0.4)(s), s.__setitem__("hurt", 0.4))),
        ("bombers", "bombers-first", "hunts a planet's Bombers just before that planet instead of all Bombers first", set_path(["fleet", "bombers"], "first")),
        ("teleport", "teleport-free", "uses Teleport for chases even with a Destroyer near", set_path(["movement", "keepTeleportForDestroyers"], False)),
        ("teleport", "teleport-never", "never uses Teleport for chases", set_path(["movement", "teleport"], "never")),
        ("depart", "depart-9s", "waits the game's 9 s before every flight instead of pressing Depart now", set_path(["movement", "departNowSeconds"], -1)),
        ("stagger", "no-stagger", "fires EMP, Alpha Shield and Suspend without staggering them", set_path(["rules", "staggerControl"], False)),
        ("decoy", "decoy-hydra-only", "sends Decoy out only against Hydras", rule("DecoyDrone", hullBelow=0.0)),
    ]
    return [c for c in changes if not (c[1] == "decoy-hydra-only" and "DecoyDrone" not in base_modules(base))]


def base_modules(strategy):
    return [item.split(":")[0] for item in strategy["loadout"]["modules"].split(",")]


def with_loadout(strategy, fit):
    out = copy.deepcopy(strategy)
    out["loadout"] = {"modules": ",".join(f"{name}:{level}" for name, level in fit), "requires": []}
    rules = out.setdefault("modules", {})
    names = [name for name, _ in fit]
    for name in names:
        if name in RULES and name not in rules:
            rules[name] = dict(RULES[name])
    if "Vengeance" in names and "AlphaShield" in names:
        # The game fires the shield when Vengeance arms (LogicModule.OnVengeanceActivated).
        rules["AlphaShield"] = {"when": "never"}
    return out


def loadout_variants(base, owned):
    """One module swapped for another of the same slot type, plus the Alpha Shield and Vengeance pair."""
    slot_of = {name: slot for slot, modules in owned.items() if slot != "source" for name in modules}
    fit = [(item.split(":")[0], int(item.split(":")[1])) for item in base["loadout"]["modules"].split(",")]
    variants = []
    for index, (name, _) in enumerate(fit):
        slot = slot_of.get(name)
        for other, level in (owned.get(slot) or {}).items():
            if other in [n for n, _ in fit]:
                continue
            swapped = fit[:index] + [(other, level)] + fit[index + 1:]
            variants.append((f"{name}-to-{other}".lower(), f"swaps {name} for {other} {level}", swapped))
    shield = next((i for i, (n, _) in enumerate(fit) if slot_of.get(n) == "Shield"), None)
    support = next((i for i, (n, _) in enumerate(fit) if n == "Suspend"), None)
    if shield is not None and support is not None:
        pair = list(fit)
        pair[shield] = ("AlphaShield", owned["Shield"]["AlphaShield"])
        pair[support] = ("Vengeance", owned["Support"]["Vengeance"])
        variants.append(("alpha-vengeance-pair", "swaps its shield for Alpha Shield and Suspend for Vengeance", pair))
    return variants


def write(kind, base_name, tag, description, strategy):
    name = f"{base_name}--{tag}"
    out = copy.deepcopy(strategy)
    out["description"] = f"Generated from {base_name}: {description}."
    path = DATA / "strategies" / kind / "generated" / f"{name}.json"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(out, indent=1) + "\n")
    return f"generated/{name}"


def rank(rows):
    return sorted(rows, key=lambda r: (-r["wins"], r["lost"], r["median"] if r["median"] is not None else 10 ** 6, -r["sectors"]))


def main():
    parser = argparse.ArgumentParser(description="Generate and compare unseen strategies")
    parser.add_argument("--red", action="store_true")
    parser.add_argument("--level", type=int, required=True)
    parser.add_argument("--base", required=True)
    parser.add_argument("--mode", default="play,loadout,combine")
    parser.add_argument("--seeds", required=True)
    parser.add_argument("--random", type=int, default=8, help="random combinations of play changes")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--rng", type=int, default=1, help="seed for picking the random combinations")
    args = parser.parse_args()
    dark = not args.red
    kind = lab.kind(dark)
    seeds = [int(s) for s in args.seeds.split(",") if s.strip()]
    base = json.loads((DATA / "strategies" / kind / f"{args.base}.json").read_text())
    owned = json.loads((DATA / "strategies" / "modules-owned.json").read_text())
    modes = args.mode.split(",")
    report = {"level": args.level, "dark": dark, "seeds": seeds, "base": args.base, "stages": {}}

    def run_stage(stage, fleets, notes):
        results = lab.compare(args.level, dark, seeds, [args.base] + fleets, args.jobs)
        rows = rank([lab.summarise(results, fleet) for fleet in [args.base] + fleets])
        print(f"\n== {stage}: {len(fleets)} variants of {args.base}, {len(seeds)} seeds")
        print(lab.table(rows, width=58))
        for row in rows:
            row["change"] = notes.get(row["fleet"], "the base strategy")
        report["stages"][stage] = {"rows": rows, "runs": results}
        return rows

    if "play" in modes:
        changes = play_changes(base)
        fleets, notes = [], {}
        for _, tag, description, change in changes:
            variant = copy.deepcopy(base)
            change(variant)
            fleets.append(write(kind, args.base, tag, description, variant))
            notes[fleets[-1]] = description
        picker = random.Random(args.rng)
        for number in range(args.random):
            by_group = {}
            for change in changes:
                by_group.setdefault(change[0], []).append(change)
            chosen = [picker.choice(by_group[group]) for group in picker.sample(sorted(by_group), picker.choice((2, 3)))]
            variant = copy.deepcopy(base)
            for _, _, _, change in chosen:
                change(variant)
            tag = "mix-" + "+".join(c[1] for c in chosen)
            description = "; ".join(c[2] for c in chosen)
            name = write(kind, args.base, tag, description, variant)
            if name not in notes:
                fleets.append(name)
                notes[name] = description
        run_stage("play", fleets, notes)

    improvers = []
    if "loadout" in modes:
        fleets, notes, fits = [], {}, {}
        for tag, description, fit in loadout_variants(base, owned):
            fleets.append(write(kind, args.base, tag, description, with_loadout(base, fit)))
            notes[fleets[-1]] = description
            fits[fleets[-1]] = (tag, fit)
        rows = run_stage("loadout", fleets, notes)
        base_row = next(r for r in rows if r["fleet"] == args.base)
        better = [r for r in rows if r["fleet"] != args.base and (r["wins"], -r["lost"]) > (base_row["wins"], -base_row["lost"])]
        improvers = [fits[r["fleet"]] for r in better[:4] if r["fleet"] in fits]

    if "combine" in modes and len(improvers) >= 2:
        fleets, notes = [], {}
        base_fit = [(i.split(":")[0], int(i.split(":")[1])) for i in base["loadout"]["modules"].split(",")]

        def merge(parts):
            fit = list(base_fit)
            for _, swapped in parts:
                for index, (before, after) in enumerate(zip(base_fit, swapped)):
                    if before != after:
                        fit[index] = after
            names = [n for n, _ in fit]
            return fit if len(set(names)) == len(names) else None

        for size in [2] + ([len(improvers)] if len(improvers) > 2 else []):
            for parts in itertools.combinations(improvers, size):
                fit = merge(parts)
                if fit:
                    tag = "combo-" + "+".join(p[0] for p in parts)
                    fleets.append(write(kind, args.base, tag, "combines " + ", ".join(p[0] for p in parts), with_loadout(base, fit)))
                    notes[fleets[-1]] = "combines " + ", ".join(p[0] for p in parts)
        if fleets:
            run_stage("combine", fleets, notes)
    out = lab.save("search", report)
    print(f"\nevery run: {out}")


if __name__ == "__main__":
    main()
