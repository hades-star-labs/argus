"""Tests for the dashboard generators. Usage: python3 -I grafana/test_dashboards.py (make dashboards-test)"""

import importlib.util
import json
import pathlib
import re
import unittest


def load(name):
    spec = importlib.util.spec_from_file_location(name, pathlib.Path(__file__).resolve().with_name(f"{name}.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


class DashboardTests(unittest.TestCase):
    def test_each_series_reads_what_was_seen_or_what_was_filled_in(self):
        dashboard = load("dashboard")
        self.assertEqual('sum by (state) (hades_research_artifacts{filled="", state="ready"})',
                         dashboard.with_filled('sum by (state) (hades_research_artifacts{state="ready"})', False))
        self.assertEqual('last_over_time(hades_player_credits{filled!=""}[30d])',
                         dashboard.with_filled("last_over_time(hades_player_credits[30d])", True))


class QuantumDashboardTests(unittest.TestCase):
    def test_every_query_is_filtered_by_the_flare_up_or_reads_the_star_now(self):
        qs_dashboard = load("qs_dashboard")
        qs_dashboard.build()
        exprs = []
        for name in ("hades-qs.json", "hades-qs-player.json"):
            board = json.loads((qs_dashboard.FOLDER / name).read_text())
            panels = [panel for panel in board["panels"] if panel["type"] != "row"]
            exprs += [target["expr"] for panel in panels for target in panel.get("targets", [])]
            # A total or a value now is read as of now, whatever the time range; only the running totals follow it.
            for panel in panels:
                for target in panel.get("targets", []):
                    self.assertEqual(panel["type"] != "timeseries", "@ now()" in target["expr"], panel["title"])
        self.assertTrue(exprs)
        for expr in exprs:
            per_flare = re.search(r"hades_qs_(kills|losses|jumps|jump_hydrogen|bases_destroyed|ice_boosts|rush_hours|artifacts_dropped|"
                                  r"artifacts_picked_up|damage)_total|hades_qs_fire_|hades_qs_base_alive", expr)
            if per_flare and "by (flare" not in expr and "hades_qs_flare_" not in expr:
                self.assertIn('flare="$flare"', expr)


class WhiteStarDashboardTests(unittest.TestCase):
    def test_every_query_reads_the_white_star_series_and_no_side_is_left_out(self):
        ws_dashboard = load("ws_dashboard")
        ws_dashboard.build()
        board = json.loads(ws_dashboard.OUT.read_text())
        panels = [panel for panel in board["panels"] if panel["type"] != "row"]
        exprs = [target["expr"] for panel in panels for target in panel.get("targets", [])]
        self.assertTrue(exprs)
        for expr in exprs:
            self.assertRegex(expr, r"hades_whitestar_(ships|losses_total|watches_total|lookahead_)")
        for title in ("Ships by side", "Destroyed while watched", "Destroyed ahead", "Ships at the end"):
            panel = next(panel for panel in panels if panel["title"] == title)
            self.assertEqual(["ours", "theirs", "Cerberus"], [target["legendFormat"] for target in panel["targets"]], title)


if __name__ == "__main__":
    unittest.main()
