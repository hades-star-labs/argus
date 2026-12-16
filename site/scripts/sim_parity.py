"""Reference fights for the simulator parity check: Python's fight() and best_loadout() on sampled loadouts.

Usage: python3 -I sim_parity.py <the seven build_site.py arguments> <work_dir>

Writes <work_dir>/sim-<star>.json (the data the simulator pages load) and <work_dir>/parity.json (loadouts,
scenarios and Python's results). sim_parity.js then replays every case through site-src/sim-engine.js.
Fights use the fixed scenarios, so both sides must agree to floating point.
"""
import json
import os
import random
import runpy
import sys

SAMPLES_PER_LEVEL = 8
BATTLESHIP_LEVELS = (1, 3, 5, 7)
SEARCH_LEVELS = (3, 7)

work_dir = sys.argv.pop()
sys.argv = ["build_site.py"] + sys.argv[1:]
g = runpy.run_path(os.path.join(os.path.dirname(os.path.abspath(__file__)), "build_site.py"), run_name="sim_parity")
rng = random.Random(7)
cases, searches = [], []


def plain(loadout):
    return {"weapon": loadout["weapon"], "shield": loadout.get("shield"), "supports": list(loadout.get("supports", ())), "drones": list(loadout.get("drones", ())),
            "quantum": dict(loadout.get("quantum") or {})}


for definition in g["STAR_PAGE_DEFS"]:
    key, code = definition[0], definition[5]
    data = g["build_sim_data"](key, code)
    with open(os.path.join(work_dir, f"sim-{key}.json"), "w") as fh:
        json.dump(data, fh)
    ladders = {} if key in g["DUEL_STARS"] else {t: g["fight_ladder"](key, tactic=t) for t in g["BOMBER_TACTICS"]}
    ladder = ladders.get("hunt")
    # One Battleship clearing a Red or Dark Red Star alone, against the star's own limit in the other cases.
    lone = {t: g["fight_ladder"](key, tactic=t, ships=1) for t in g["BOMBER_TACTICS"]} if key in ("red", "darkred") else None

    def scenario(index, tactic="hunt", fleet=None):
        if fleet == 1:
            return lone[tactic][index]
        if ladder is not None:
            return ladders[tactic][index]
        opponent = data["rungs"][index]["opponent"]
        return g["duel_scenario"](g["opponent_battleship"](opponent["loadout"], code, opponent["bs"]), code)

    for bs in BATTLESHIP_LEVELS:
        levels = {k: g["module_level_for"](k, bs) for k in data["modules"]}
        owned = [k for k in data["modules"] if g["module_available"](k, bs)]
        slots = g["battleship_slots"](bs)
        pool = {slot: [k for k in data["slots"][slot] if k in owned] for slot in data["slots"]}
        for _ in range(SAMPLES_PER_LEVEL):
            loadout = {"weapon": rng.choice(pool["Weapon"]),
                       "shield": rng.choice(pool["Shield"]) if slots.get("Shield") and pool["Shield"] else None,
                       "supports": tuple(rng.sample(pool["Support"], min(len(pool["Support"]), slots.get("Support", 0)))),
                       "drones": tuple(rng.sample(pool["Drone"], min(len(pool["Drone"]), slots.get("Drone", 0))))}
            quantum = {}
            for module_key in g["loadout_keys"](loadout):
                if data["modules"][module_key].get("quantum") and rng.random() < 0.7:
                    quantum[module_key] = [rng.choice(("dark", "light")), rng.randint(1, 5)]
            loadout["quantum"] = quantum
            plays = [(t, "launch") for t in g["BOMBER_TACTICS"]] if key in ("red", "darkred") else [("hunt", "launch")]
            quantum_plays = [{}, {"escort": True}, {"retreat_at": 0.25}] if key == "quantum" else [{}]
            if key in ("red", "darkred"):
                plays = plays + [("hunt", "hurt")]
                quantum_plays = [{}, {"control": "hurt", "escape_hull": 0.6}, {"destroyers": "stay"}, {"tele_finish": False},
                                 {"standoff_roll": 0.9, "orbit_phase": 0.1}, {"fleet": 1}, {"teleport_travel": False}]
            for index in range(len(data["rungs"])):
                for (tactic, drones), extra in [(p, q) for p in plays for q in quantum_plays]:
                    for survive in (False, True):
                        fleet = extra.get("fleet")
                        scen = dict(scenario(index, tactic, fleet), drones=drones, **{k: v for k, v in extra.items() if k != "fleet"})
                        scen = g["survival_scenario"](scen) if survive else scen
                        stats = {}
                        expect = list(g["fight"](bs, loadout, scen, code, stats))
                        cases.append({"star": key, "bs": bs, "levels": levels, "loadout": plain(loadout), "rung": index, "survive": survive,
                                      "tactic": tactic, "drones": drones, "escort": extra.get("escort", False), "retreatAt": extra.get("retreat_at", 0),
                                      "control": extra.get("control"), "escapeHull": extra.get("escape_hull"),
                                      "destroyers": extra.get("destroyers"), "teleFinish": extra.get("tele_finish"),
                                      "standoffRoll": extra.get("standoff_roll"), "orbitPhase": extra.get("orbit_phase"), "fleet": fleet,
                                      "teleportTravel": extra.get("teleport_travel"),
                                      "expect": expect + [stats["station_dealt"]]})
        if bs in SEARCH_LEVELS:
            index = len(data["rungs"]) // 2 if ladder is not None else bs - 1
            for survive in (False, True):
                scen = g["survival_scenario"](scenario(index)) if survive else scenario(index)
                loadout, result, _ = g["best_loadout"](bs, scen, code, score=g["survival_score"] if survive else g["fight_score"])
                searches.append({"star": key, "bs": bs, "levels": levels, "owned": owned, "rung": index, "survive": survive,
                                 "expect": plain(loadout), "result": list(result)})

with open(os.path.join(work_dir, "parity.json"), "w") as fh:
    json.dump({"cases": cases, "searches": searches}, fh)
print(f"{len(cases)} fights and {len(searches)} searches written to {work_dir}")
