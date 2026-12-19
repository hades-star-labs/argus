"""Writes the White Star dashboard, grafana/dashboards/hades-ws.json, "Hades White Star (Argus)", which is generated:
change this file and run it. It reads the hades_whitestar_* series the service counts from the White Star watch's log
(internal/metrics/log.go): the ships by side at each minute of a watch, each ship gone and how, and the look ahead each
watch ends with.

Usage: python3 -I ws_dashboard.py

Sides are the account's corporation (ours), the other (theirs) and Cerberus, each in one fixed colour of the game's
palette (dashboard.py SERIES). A value now reads the last one seen, as a watch is minutes long and the star is not seen
between watches. Panel text stays short: what a number is, not how it was got. No player names.
"""

import importlib.util
import json
from pathlib import Path

spec = importlib.util.spec_from_file_location("dashboard", Path(__file__).with_name("dashboard.py"))
dashboard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(dashboard)

OUT = Path(__file__).with_name("dashboards") / "hades-ws.json"
SERIES = dashboard.SERIES
SIDES = ["ours", "theirs", "Cerberus"]
SIDE_COLOURS = dict(zip(SIDES, SERIES))
LAST_WATCH = "As of the last White Star watch: the star is only seen while a watch is in it."
AHEAD = ("The last watch's recording played on with no new orders, as the game would run it: a forecast that holds only "
         "until someone gives an order.")
BLAST = "A Blast Drone that hits blows itself up, so it counts as destroyed."


def last(expr):
    return f"last_over_time({expr}[30d])"


def side_overrides():
    return [{"matcher": {"id": "byName", "options": side},
             "properties": [{"id": "color", "value": {"mode": "fixed", "fixedColor": colour}}]}
            for side, colour in SIDE_COLOURS.items()]


class WhiteStarDashboard(dashboard.Dashboard):
    def write(self):
        board = {"uid": "hades-ws", "title": "Hades White Star (Argus)", "tags": ["hades"], "editable": True,
                 "schemaVersion": 39, "time": {"from": "now-7d", "to": "now"}, "refresh": "1m", "timezone": "browser",
                 "graphTooltip": 1, "panels": self.panels, "templating": {"list": []}, "annotations": {"list": []}}
        OUT.write_text(json.dumps(board, indent=2) + "\n")
        return len([panel for panel in self.panels if panel["type"] != "row"])


def per_side(metric, where=""):
    """One target per side, each the last value seen: (expression, side)."""
    extra = f", {where}" if where else ""
    return [(f'sum({last(f'{metric}{{side="{side}"{extra}}}')})', side) for side in SIDES]


def build():
    d = WhiteStarDashboard()
    d.row("The White Star at the last watch")
    d.stat("Ships by side", per_side("hades_whitestar_ships"), 0, 10, h=5, description=LAST_WATCH, overrides=side_overrides(), color_mode="value")
    d.stat("Last counted", [(f"{last('hades_whitestar_ships_timestamp_seconds')} * 1000", "")], 10, 5, h=5,
           unit="dateTimeFromNow", description="When the last watch last counted the ships.")
    d.stat("Watches", [(last("hades_whitestar_watches_total"), "")], 15, 3, h=5,
           description="White Star watches that reached the star.")
    d.stat("Destroyed while watched", per_side("hades_whitestar_losses_total", 'how="destroyed"'), 18, 6, h=5, description="Ships destroyed while a watch was in the star, all watches. " + BLAST,
           overrides=side_overrides())
    d.next_line(5)
    # The service serves the last count until the next watch: only a count under 3 minutes old is a watch's.
    d.series("Ships by side over time",
             [('sum by (side) (hades_whitestar_ships{side!="unknown"}) '
               "and on () (time() - hades_whitestar_ships_timestamp_seconds < 180)", "{{side}}")],
             0, 24, h=8, colours=SIDES, description="Each minute of each watch; blank between watches.")
    d.next_line(8)

    d.row("Ships gone while watched")
    d.series("Destroyed per hour", [(dashboard.per_bucket('hades_whitestar_losses_total{how="destroyed"}', by="side"), "{{side}}")],
             0, 12, h=8, style="bars", stack=True, colours=SIDES, description=BLAST)
    d.series("Jumped out or expired per hour",
             [(dashboard.per_bucket('hades_whitestar_losses_total{how!="destroyed"}', by="how"), "{{how}}")],
             12, 12, h=8, style="bars", stack=True, colours=["jumped out", "expired"],
             description="Ships that left by jumping, and drones and shields at the end of their time: not losses in a fight.")
    d.next_line(8)

    d.row("Look ahead, no new orders")
    d.stat("Destroyed ahead", per_side("hades_whitestar_lookahead_losses", 'how="destroyed"'), 0, 9, h=5, description=AHEAD + " " + BLAST, overrides=side_overrides())
    d.stat("Ships at the end", per_side("hades_whitestar_lookahead_ships"), 9, 9, h=5, description=AHEAD, overrides=side_overrides())
    d.stat("Hours ahead", [(last("hades_whitestar_lookahead_hours"), "")], 18, 3, h=5, description=AHEAD)
    d.stat("Made", [(f"{last('hades_whitestar_lookahead_timestamp_seconds')} * 1000", "")], 21, 3, h=5,
           unit="dateTimeFromNow", description="When the last look ahead was made, at the end of a watch.")
    d.next_line(5)
    return d.write()


if __name__ == "__main__":
    print(f"wrote {OUT}: {build()} panels")
