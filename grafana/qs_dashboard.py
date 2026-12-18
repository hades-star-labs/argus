"""Writes the Quantum Star dashboards, which are generated: change this file and run it.
- grafana/dashboards/hades-qs.json, "Hades Quantum Star (Argus)": the corporation in a flare-up;
- grafana/dashboards/hades-qs-player.json, "Hades Quantum Star: one player": one player in a flare-up, and across them.
Both read the hades_qs_* series of qs_metrics.py.

Usage: python3 -I qs_dashboard.py

Grafana cannot move the time range when a variable changes, so every total and every "now" value is read as of now
(VictoriaMetrics' `@ now()`), whatever the range: the flare-up filter alone picks the flare-up. Only the running totals
follow the time range; the flare-ups list and the "Zoom to the flare-up" link set it to the flare-up picked. A player's
name opens that player's dashboard on the same flare-up.

Panel text stays short: what a number is, not how it was got. The ship types keep three fixed colours of the game's
palette (dashboard.py SERIES); no chart draws a line per player for the whole corporation.
"""

import importlib.util
import json
from pathlib import Path

spec = importlib.util.spec_from_file_location("dashboard", Path(__file__).with_name("dashboard.py"))
dashboard = importlib.util.module_from_spec(spec)
spec.loader.exec_module(dashboard)

FOLDER = Path(__file__).with_name("dashboards")
DS = dashboard.DS
SERIES = dashboard.SERIES
# Every total looks this far back from now: every flare-up kept.
KEEP = "1y"
FLARE = 'flare="$flare"'
SHIP_COLOURS = dict(zip(["Transport", "Miner", "Battleship"], SERIES))
LOSSES = "Transports, Miners and Battleships destroyed (not drones)."
JUMPS = "Ships jumped in; again: after a loss."
HYDROGEN = "Hydrogen paid to jump ships in, where the player's Red Star level is known."
KILLS = "Cerberus ships destroyed, credited to the player who hit each last."
PLAYER_LINK = "/d/hades-qs-player/?var-flare=${flare}&var-player=${__value.text}&${__url_time_range}"


def selector(*parts):
    return "{" + ", ".join(part for part in parts if part) + "}"


def total(metric, where="", by="player"):
    return f"sum by ({by}) (last_over_time({metric}{selector(FLARE, where)}[{KEEP}] @ now()))"


def overall(metric, where=""):
    return f"sum(last_over_time({metric}{selector(FLARE, where)}[{KEEP}] @ now()))"


def now(expr):
    """The value now, or the last seen in 30 days."""
    return f"last_over_time({expr}[30d] @ now())"


def running(metric, where):
    """A running total through the flare-up, each value carried forward to the next."""
    return f"sum(last_over_time({metric}{selector(where)}[1d]))"


def flare_variable():
    return {"name": "flare", "label": "Flare-up", "type": "query", "datasource": DS, "refresh": 2, "sort": 2,
            "definition": "label_values(hades_qs_flare_info, flare)",
            "query": {"query": "label_values(hades_qs_flare_info, flare)", "refId": "flare"}, "multi": False, "includeAll": False}


def moment_variable(name, metric, extra=""):
    """A hidden variable holding the flare-up's start or end (Unix s), for the zoom link."""
    query = f'query_result(max_over_time({metric}{{flare="$flare"}}[{KEEP}] @ now()){extra})'
    return {"name": name, "type": "query", "hide": 2, "datasource": DS, "refresh": 2, "definition": query,
            "query": {"query": query, "refId": name}, "regex": "/\\} ([0-9]+)/"}


def link(title, url, tooltip):
    return {"title": title, "type": "link", "icon": "dashboard", "url": url, "keepTime": False, "includeVars": False,
            "targetBlank": False, "tooltip": tooltip}


class QuantumDashboard(dashboard.Dashboard):
    def joined(self, title, columns, x, w, h=10, units=None, links=None, description="", sort=None, unknown=(), hidden=()):
        """One row per key (the player, unless the queries sum by something else): each column a query, joined. No
        value shows a dash: none, or not recorded."""
        targets = [{**self._target(expr, header, chr(65 + i), True), "format": "table"} for i, (header, expr) in enumerate(columns)]
        rename = {f"Value #{chr(65 + i)}": header for i, (header, _) in enumerate(columns)}
        rename.update({"player": "Player", "flare": "Flare-up", "base": "Base"})
        overrides = [{"matcher": {"id": "byName", "options": header}, "properties": [{"id": "unit", "value": unit}]}
                     for header, unit in (units or {}).items()]
        overrides += [{"matcher": {"id": "byName", "options": field}, "properties": [{"id": "links", "value": [{"title": text, "url": url}]}]}
                      for field, (text, url) in (links or {}).items()]
        overrides += [{"matcher": {"id": "byName", "options": field}, "properties": [{"id": "noValue", "value": "-"}]} for field in unknown]
        self._add({"type": "table", "title": title, "description": description, "targets": targets,
                   "transformations": [{"id": "merge", "options": {}},
                                       {"id": "organize", "options": {"excludeByName": {"Time": True, **{
                                           f"Value #{chr(65 + i)}": True for i, (header, _) in enumerate(columns) if header in hidden}},
                                           "renameByName": rename}},
                                       {"id": "sortBy", "options": {"sort": [{"field": sort or columns[0][0], "desc": True}]}}],
                   "fieldConfig": {"defaults": {"unit": "locale", "decimals": 0, "noValue": "-"}, "overrides": overrides},
                   "options": {"showHeader": True, "cellHeight": "sm", "footer": {"show": False}}}, x, w, h)

    def override(self, field, *properties):
        self.panels[-1]["fieldConfig"]["overrides"].append(
            {"matcher": {"id": "byName", "options": field}, "properties": [{"id": key, "value": value} for key, value in properties]})

    def stacked(self, title, expr, x, w, h=10, description=""):
        """Ships by type for each player: one bar a player, stacked Transport, Miner, Battleship, the longest first."""
        target = {**self._target(expr, "", "A", True), "format": "table"}
        overrides = [{"matcher": {"id": "byName", "options": ship}, "properties": [{"id": "color", "value": {"mode": "fixed", "fixedColor": colour}}]}
                     for ship, colour in SHIP_COLOURS.items()]
        self._add({"type": "barchart", "title": title, "description": description, "targets": [target],
                   "transformations": [{"id": "groupingToMatrix", "options": {"columnField": "ship", "rowField": "player", "valueField": "Value"}},
                                       {"id": "organize", "options": {"renameByName": {"player\\ship": "Player"},
                                                                      "indexByName": {"player\\ship": 0, "Transport": 1, "Miner": 2, "Battleship": 3}}},
                                       {"id": "calculateField", "options": {"mode": "reduceRow", "reduce": {"reducer": "sum"}, "alias": "Total"}},
                                       {"id": "sortBy", "options": {"sort": [{"field": "Total", "desc": True}]}},
                                       {"id": "organize", "options": {"excludeByName": {"Total": True}}}],
                   "fieldConfig": {"defaults": {"unit": "locale", "decimals": 0, "min": 0, "noValue": "0",
                                                "custom": {"fillOpacity": 85, "lineWidth": 0, "gradientMode": "none"}},
                                   "overrides": overrides},
                   "options": {"orientation": "horizontal", "xField": "Player", "stacking": "normal", "showValue": "never",
                               "barWidth": 0.7, "groupWidth": 0.7, "legend": {"showLegend": True, "displayMode": "list", "placement": "bottom"},
                               "tooltip": {"mode": "multi", "sort": "none"}, "xTickLabelRotation": 0}}, x, w, h)

    def bars(self, *args, **kwargs):
        """The home dashboard's bars, with names and values at a size that fits a small panel."""
        super().bars(*args, **kwargs)
        self.panels[-1]["options"]["text"] = {"titleSize": 13, "valueSize": 15}

    def write(self, uid, title, variables, links, path):
        board = {"uid": uid, "title": title, "tags": ["hades"], "editable": True, "schemaVersion": 39,
                 "time": {"from": "now-7d", "to": "now"}, "refresh": "1m", "timezone": "browser", "graphTooltip": 1,
                 "panels": self.panels, "templating": {"list": variables}, "annotations": {"list": []}, "links": links}
        path.write_text(json.dumps(board, indent=2) + "\n")
        return len([panel for panel in self.panels if panel["type"] != "row"])


LEADERBOARD = [
    ("Kills", "hades_qs_kills_total", ""),
    ("Bases", "hades_qs_bases_destroyed_total", ""),
    ("Damage to Cerberus", "hades_qs_damage_total", 'kind="toCerberus"'),
    ("Damage to bases", "hades_qs_damage_total", 'kind="toBases"'),
    ("Damage taken", "hades_qs_damage_total", 'kind="received"'),
    ("Ships lost", "hades_qs_losses_total", ""),
    ("Jumps", "hades_qs_jumps_total", 'kind="jump"'),
    ("Jumps again", "hades_qs_jumps_total", 'kind="refresh"'),
    ("Ice boosts", "hades_qs_ice_boosts_total", ""),
    ("Credits", "hades_qs_fire_credits", ""),
    ("Hydrogen to jump", "hades_qs_jump_hydrogen_total", ""),
    ("Hydrogen mined", "hades_qs_hydrogen_total", 'kind="mined"'),
    ("Hydrogen uploaded", "hades_qs_hydrogen_total", 'kind="uploaded"'),
    ("Hours rushed", "hades_qs_rush_hours_total", ""),
    # Gives a row to every player in the star, those who did nothing counted included.
    ("In the star", "hades_qs_player_in_star", ""),
]
LEADERBOARD_HIDDEN = ("Bases", "Jumps again", "In the star")
DAMAGE_COLUMNS = ("Damage to Cerberus", "Damage to bases", "Damage taken", "Hydrogen to jump", "Hydrogen mined",
                  "Hydrogen uploaded", "Credits")


def corporation():
    d = QuantumDashboard()
    d.row("Flare-ups")
    d.joined("Flare-ups", [
        ("Started", f"max by (flare) (last_over_time(hades_qs_flare_start_seconds[{KEEP}] @ now())) * 1000"),
        ("Ended", f"max by (flare) (last_over_time(hades_qs_flare_end_seconds[{KEEP}] @ now())) * 1000"),
        ("info", f"max by (flare, source, missing) (last_over_time(hades_qs_flare_info[{KEEP}] @ now()))"),
        ("from", f"max by (flare) (last_over_time(hades_qs_flare_start_seconds[{KEEP}] @ now())) * 1000"),
        ("to", f"max by (flare) (last_over_time(hades_qs_flare_end_seconds[{KEEP}] @ now())) * 1000 + 3600000"),
    ], 0, 24, h=7, sort="Ended", units={"Started": "dateTimeAsLocal", "Ended": "dateTimeAsLocal"},
             links={"Flare-up": ("Show this flare-up", "/d/hades-qs/?var-flare=${__value.text}&from=${__data.fields.from}&to=${__data.fields.to}")},
             description="Click a flare-up to show it.")
    for field in ("info", "from", "to"):
        d.override(field, ("custom.hidden", True))
    d.override("source", ("displayName", "Recorded by"))
    d.override("missing", ("displayName", "Missing"))
    d.next_line(7)

    d.row("The star now")
    for title, expr, x, w, extra in [
        ("Watch", "last_over_time(hades_qs_live[5m] @ now())", 0, 3, {"mappings": dashboard.LIVE_STAT}),
        ("Next flare-up", f"{now('hades_qs_flare_starts_at')} * 1000", 3, 4, {"unit": "dateTimeFromNow"}),
        ("Flare-up ends", f"{now('hades_qs_flare_ends_at')} * 1000", 7, 4, {"unit": "dateTimeFromNow"}),
        ("Bases standing", now("hades_qs_bases_remaining"), 11, 3, {}),
        ("Players in the star", now("hades_qs_players_present"), 14, 3, {}),
        ("Hours rushed", now("hades_qs_hours_rushed"), 21, 3, {}),
    ]:
        d.stat(title, [(expr, "")], x, w, h=3, no_value="-", **extra)
    d.stat("Ice Planet boosts", [(now("hades_qs_ice_slots_now"), "used"), (now("hades_qs_ice_slots_max"), "of")], 17, 4, h=3, no_value="-")
    d.next_line(3)

    d.row("Flare-up totals")
    for i, (title, expr, description) in enumerate([
        ("Kills", overall("hades_qs_kills_total"), KILLS),
        ("Bases destroyed", overall("hades_qs_bases_destroyed_total"), ""),
        ("Ships lost", overall("hades_qs_losses_total"), LOSSES),
        ("Jumps", overall("hades_qs_jumps_total"), JUMPS),
        ("Hydrogen to jump", overall("hades_qs_jump_hydrogen_total"), HYDROGEN),
        ("Damage to Cerberus", overall("hades_qs_damage_total", 'kind="toCerberus"'), "Hit points dealt to Cerberus ships."),
        ("Damage taken", overall("hades_qs_damage_total", 'kind="received"'), "Hit points taken from Cerberus."),
        ("Credit Planet", overall("hades_qs_fire_credits"), "Credits loaded from the Credit Planet."),
    ]):
        d.stat(title, [(expr, "")], i * 3, 3, h=3, unit="short", description=description, no_value="-")
    d.next_line(3)

    d.row("Leaderboard")
    d.joined("Leaderboard", [(header, total(metric, where)) for header, metric, where in LEADERBOARD], 0, 24, h=22,
             links={"Player": ("Open this player", PLAYER_LINK)}, unknown=DAMAGE_COLUMNS, sort="Ice boosts",
             hidden=LEADERBOARD_HIDDEN, description=f"{KILLS} {LOSSES} {JUMPS} A dash: none, or not recorded.")
    d.next_line(22)

    d.row("Ships")
    d.stacked("Ships jumped", total("hades_qs_jumps_total", by="player, ship"), 0, 12, h=14, description=JUMPS)
    d.stacked("Ships lost", total("hades_qs_losses_total", by="player, ship"), 12, 12, h=14, description=LOSSES)
    d.next_line(14)
    d.bars("Kills by Cerberus ship", [("sort_desc(" + total("hades_qs_kills_total", by="ship") + ")", "{{ship}}")], 0, 12, h=9)
    d.bars("Kills by player", [("sort_desc(" + total("hades_qs_kills_total") + ")", "{{player}}")], 12, 12, h=9, description=KILLS)
    d.next_line(9)

    d.row("Through the flare-up")
    d.series("Kills, ships lost and jumps", [
        (running("hades_qs_kills_total", FLARE), "kills"),
        (running("hades_qs_losses_total", FLARE), "ships lost"),
        (running("hades_qs_jumps_total", FLARE), "jumps"),
    ], 0, 12, h=9)
    d.series("Damage", [
        (running("hades_qs_damage_total", f'{FLARE}, kind="toCerberus"'), "to Cerberus"),
        (running("hades_qs_damage_total", f'{FLARE}, kind="toBases"'), "to bases"),
        (running("hades_qs_damage_total", f'{FLARE}, kind="received"'), "taken"),
    ], 12, 12, h=9)
    d.next_line(9)
    d.series("Bases destroyed", [(running("hades_qs_bases_destroyed_total", FLARE), "bases destroyed")], 0, 12, h=8)
    d.series("Hydrogen to jump", [(running("hades_qs_jump_hydrogen_total", FLARE), "hydrogen")], 12, 12, h=8)
    d.next_line(8)

    d.row("Gates, Credit Planet and bases")
    d.joined("Link gates now", [
        ("Quantum", "sum by (player) (" + now('hades_qs_gate_artifacts{state="quantum"}') + ")"),
        ("Ice Planet boosted", "sum by (player) (" + now('hades_qs_gate_artifacts{state="ice"}') + ")"),
        ("Other", "sum by (player) (" + now('hades_qs_gate_artifacts{state="plain"}') + ")"),
        ("Holds", "sum by (player) (" + now("hades_qs_gate_capacity") + ")"),
    ], 0, 8, h=13, links={"Player": ("Open this player", PLAYER_LINK)}, description="Artifacts on each player's link gate.")
    d.joined("Credit Planet", [
        ("Credits", total("hades_qs_fire_credits")),
        ("Collected", total("hades_qs_fire_collected")),
    ], 8, 8, h=13, links={"Player": ("Open this player", PLAYER_LINK)}, units={"Collected": "none"})
    d.override("Collected", ("mappings", dashboard.value_map([(0, "not yet", dashboard.SERIOUS), (1, "collected", dashboard.GOOD)])),
               ("custom.cellOptions", {"type": "color-text"}))
    d.joined("Bases", [("Standing", total("hades_qs_base_alive", by="player, base"))], 16, 8, h=13, sort="Standing",
             links={"Player": ("Open this player", PLAYER_LINK)})
    d.override("Standing", ("mappings", dashboard.value_map([(0, "destroyed", dashboard.GOOD), (1, "standing", dashboard.SERIOUS)])),
               ("custom.cellOptions", {"type": "color-text"}))
    d.next_line(13)

    d.row("Cerberus now")
    d.bars("Cerberus ships in the star", [(f"sort_desc(sum by (ship) ({now('hades_qs_cerberus_alive')}))", "{{ship}}")], 0, 24, h=8)
    d.next_line(8)
    return d.write("hades-qs", "Hades Quantum Star (Argus)",
                   [flare_variable(), moment_variable("flare_from", "hades_qs_flare_start_seconds"),
                    moment_variable("flare_to", "hades_qs_flare_end_seconds", " + 3600")],
                   [link("Zoom to the flare-up", "/d/hades-qs/?var-flare=${flare}&from=${flare_from}000&to=${flare_to}000",
                         "Set the time range to the flare-up"),
                    link("One player", "/d/hades-qs-player/?var-flare=${flare}&${__url_time_range}", "Each player on their own")],
                   FOLDER / "hades-qs.json")


def player():
    d = QuantumDashboard()
    one = 'player="$player"'
    mine = f"{FLARE}, {one}"

    def own(metric, where=""):
        return f"sum(last_over_time({metric}{selector(mine, where)}[{KEEP}] @ now()))"

    def every(metric, where=""):
        return f"sum by (flare) (last_over_time({metric}{selector(one, where)}[{KEEP}] @ now()))"

    d.row("Flare-up totals")
    stats = [
        ("Kills", own("hades_qs_kills_total"), KILLS),
        ("Base destroyed", own("hades_qs_bases_destroyed_total"), ""),
        ("Ships lost", own("hades_qs_losses_total"), LOSSES),
        ("Jumps", own("hades_qs_jumps_total", 'kind="jump"'), ""),
        ("Jumps again", own("hades_qs_jumps_total", 'kind="refresh"'), "After a loss."),
        ("Hydrogen to jump", own("hades_qs_jump_hydrogen_total"), HYDROGEN),
        ("Damage to Cerberus", own("hades_qs_damage_total", 'kind="toCerberus"'), "Hit points dealt to Cerberus ships."),
        ("Damage to bases", own("hades_qs_damage_total", 'kind="toBases"'), ""),
        ("Damage taken", own("hades_qs_damage_total", 'kind="received"'), "Hit points taken from Cerberus."),
        ("Credit Planet", own("hades_qs_fire_credits"), "Credits loaded from the Credit Planet."),
        ("Ice Planet boosts", own("hades_qs_ice_boosts_total"), ""),
        ("Hours rushed", own("hades_qs_rush_hours_total"), ""),
    ]
    for i, (title, expr, description) in enumerate(stats):
        d.stat(title, [(expr, "")], (i % 6) * 4, 4, h=3, unit="short", description=description, no_value="-")
        if i % 6 == 5:
            d.next_line(3)

    d.row("Ships")
    for i, (title, metric, description) in enumerate([
        ("Ships jumped", "hades_qs_jumps_total", JUMPS),
        ("Ships lost", "hades_qs_losses_total", LOSSES),
        ("Kills by Cerberus ship", "hades_qs_kills_total", ""),
    ]):
        d.bars(title, [(f"sort_desc(sum by (ship) (last_over_time({metric}{selector(mine)}[{KEEP}] @ now())))", "{{ship}}")],
               i * 8, 8, h=7, description=description)
    d.next_line(7)

    d.row("Through the flare-up")
    d.series("Kills, ships lost and jumps", [
        (running("hades_qs_kills_total", mine), "kills"),
        (running("hades_qs_losses_total", mine), "ships lost"),
        (running("hades_qs_jumps_total", mine), "jumps"),
    ], 0, 12, h=9)
    d.series("Damage", [
        (running("hades_qs_damage_total", f'{mine}, kind="toCerberus"'), "to Cerberus"),
        (running("hades_qs_damage_total", f'{mine}, kind="toBases"'), "to bases"),
        (running("hades_qs_damage_total", f'{mine}, kind="received"'), "taken"),
    ], 12, 12, h=9)
    d.next_line(9)

    d.row("Link gate now")
    for i, (title, expr) in enumerate([
        ("Quantum", now(f'hades_qs_gate_artifacts{{{one}, state="quantum"}}')),
        ("Ice Planet boosted", now(f'hades_qs_gate_artifacts{{{one}, state="ice"}}')),
        ("Other", now(f'hades_qs_gate_artifacts{{{one}, state="plain"}}')),
        ("Holds", now(f"hades_qs_gate_capacity{{{one}}}")),
    ]):
        d.stat(title, [(f"sum({expr})", "")], i * 6, 6, h=3, no_value="-")
    d.next_line(3)

    d.row("Every flare-up")
    d.joined("Every flare-up", [
        ("Kills", every("hades_qs_kills_total")),
        ("Bases", every("hades_qs_bases_destroyed_total")),
        ("Ships lost", every("hades_qs_losses_total")),
        ("Jumps", every("hades_qs_jumps_total")),
        ("Hydrogen to jump", every("hades_qs_jump_hydrogen_total")),
        ("Hydrogen mined", every("hades_qs_hydrogen_total", 'kind="mined"')),
        ("Hydrogen uploaded", every("hades_qs_hydrogen_total", 'kind="uploaded"')),
        ("Damage to Cerberus", every("hades_qs_damage_total", 'kind="toCerberus"')),
        ("Damage taken", every("hades_qs_damage_total", 'kind="received"')),
        ("Credits", every("hades_qs_fire_credits")),
        ("Ice boosts", every("hades_qs_ice_boosts_total")),
    ], 0, 24, h=8, sort="Flare-up", unknown=DAMAGE_COLUMNS,
             links={"Flare-up": ("Show this flare-up", "/d/hades-qs-player/?var-player=${player}&var-flare=${__value.text}&${__url_time_range}")})
    d.next_line(8)
    variable = {"name": "player", "label": "Player", "type": "query", "datasource": DS, "refresh": 2, "sort": 5,
                "definition": 'label_values({__name__=~"hades_qs_.+", flare="$flare"}, player)',
                "query": {"query": 'label_values({__name__=~"hades_qs_.+", flare="$flare"}, player)', "refId": "player"},
                "multi": False, "includeAll": False}
    return d.write("hades-qs-player", "Hades Quantum Star: one player",
                   [flare_variable(), variable, moment_variable("flare_from", "hades_qs_flare_start_seconds"),
                    moment_variable("flare_to", "hades_qs_flare_end_seconds", " + 3600")],
                   [link("Zoom to the flare-up", "/d/hades-qs-player/?var-flare=${flare}&var-player=${player}&from=${flare_from}000&to=${flare_to}000",
                         "Set the time range to the flare-up"),
                    link("The corporation", "/d/hades-qs/?var-flare=${flare}&${__url_time_range}", "The whole corporation")],
                   FOLDER / "hades-qs-player.json")


def build():
    return corporation(), player()


if __name__ == "__main__":
    corp, one = build()
    print(f"wrote {FOLDER / 'hades-qs.json'}: {corp} panels; {FOLDER / 'hades-qs-player.json'}: {one} panels")
