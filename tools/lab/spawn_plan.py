"""Writes a spawn plan from a recorded Red or Dark Red Star, for the lab (harness run --spawns).

The server adds Cerberus to a Red Star through two generator hooks the client does not have: star-wide "random map
spawns" (Ghost packs and Interceptors sent to a sector picked by GhostsSpawnWeight) and scheduled spawns in some
sectors. The star carries both in its saved state, which capture/SystemExport.cs writes to <n>-system.json. This keeps
them with the sector types they belong to, so the plan fits any map of the same star type and level. Spawn rules
differ by star type and level, so each plan only stands for the type and level it was recorded in.

Take the system file of the first snapshot of the star in a session: later snapshots have already used up some
entries.

Usage: python3 -I spawn_plan.py <session folder>/<n>-system.json <textassets> <out .json>
"""
import csv
import json
import os
import sys


def sector_names(textassets, dark):
    table = "dark_red_star_sectors" if dark else "red_star_sectors"
    with open(os.path.join(textassets, f"{table}.txt"), newline="", encoding="utf-8") as f:
        return [row["Name"] for row in csv.DictReader(f)]


def main(system_path, textassets, out_path):
    system = json.load(open(system_path))
    red = system.get("redStar")
    if red is None:
        sys.exit(f"{system_path} is not a Red or Dark Red Star")
    names = sector_names(textassets, system["darkRedStar"])
    by_type = {}
    for sector in system["sectors"]:
        if sector.get("scheduledSpawns") and 0 <= sector["index"] < len(names):
            # Sectors of one type get the same schedule, give or take a few seconds; the first one stands for them.
            by_type.setdefault(names[sector["index"]], sector["scheduledSpawns"])
    plan = {
        "dark": system["darkRedStar"],
        "level": system["level"],
        "source": os.path.join(os.path.basename(os.path.dirname(system_path)), os.path.basename(system_path)),
        "destroyerSeconds": red.get("destroyerSeconds"),
        "randomMapSpawns": red.get("randomMapSpawns") or [],
        "sectorSpawns": by_type,
    }
    with open(out_path, "w") as f:
        json.dump(plan, f, indent=1)
    print(f"{out_path}: {len(plan['randomMapSpawns'])} star-wide spawns, scheduled spawns for {', '.join(by_type) or 'no sector type'}")


if __name__ == "__main__":
    main(*sys.argv[1:4])
