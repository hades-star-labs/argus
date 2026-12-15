"""Tests for the metrics exporter's log totals and the backfill's history points.

Usage: python3 -I tooling/dev/metrics/test_metrics.py

Each test writes a made-up watcher.log in a temporary folder; nothing reads the real recordings.
"""

import importlib.util
import json
import pathlib
import re
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
GRAFANA = HERE.parent / "grafana"


def load(name):
    spec = importlib.util.spec_from_file_location(name, (HERE if (HERE / f"{name}.py").exists() else GRAFANA) / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


exporter = load("exporter")
backfill = load("backfill")


class LogTotalsTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.path = pathlib.Path(self.folder.name) / "watcher.log"

    def tearDown(self):
        self.folder.cleanup()

    def write(self, *lines, mode="w"):
        with open(self.path, mode, encoding="utf-8") as handle:
            handle.write("".join(line + "\n" for line in lines))

    def totals(self):
        totals = exporter.LogTotals(self.path)
        totals.update()
        return totals

    def test_problems_and_local_issues_are_counted_apart(self):
        self.write(
            "2026-11-14 03:15:12Z LOCAL: the shipment plan for 16 shipments took over 60 s; planning for 14",
            "2026-11-14 03:16:35Z LOCAL: 1 of the shipments planned at moon in hex 1 are gone",
            "2026-11-14 13:30:13Z PROBLEM: the client library logged an exception: System.ObjectDisposedException: Cannot access a disposed object.",
            "Object name: 'System.Net.Sockets.NetworkStream'.",
            "2026-11-15 07:30:15Z as planned",
        )
        totals = self.totals()
        self.assertEqual(1, totals.problems)
        self.assertEqual(2, totals.local_issues)

    def test_the_watchers_own_errors_count_as_local_whichever_marker_the_log_gave_them(self):
        self.write(
            "2026-11-19 04:00:18Z PROBLEM: the client refused a command: Not enough capacity to load this shipment",
            "2026-11-19 04:00:18Z PROBLEM: the client would not send transport 1's load",
            "2026-11-18 02:43:48Z PROBLEM: the visit ended before seeing the Miner setting off on its program within 60 s",
            "2026-11-21 04:00:00Z LOCAL: the client would not send transport 1's load",
            "2026-11-20 08:05:52Z PROBLEM: the server did not schedule UnloadJobFromFleetCommand (type 55) within 30 s",
            "2026-11-15 02:30:13Z PROBLEM: the client library logged an exception: System.ObjectDisposedException",
        )
        totals = self.totals()
        self.assertEqual(2, totals.problems)
        self.assertEqual(4, totals.local_issues)

    def test_both_counters_are_served(self):
        self.write("2026-11-14 03:15:12Z LOCAL: a plan over its time", "2026-11-14 04:00:00Z PROBLEM: the game skipped X as invalid")
        out = exporter.Metrics()
        exporter.log_metrics(out, self.totals(), now=0)
        text = out.text()
        self.assertIn("hades_watcher_problems_total 1", text)
        self.assertIn("hades_watcher_local_issues_total 1", text)

    def test_a_line_still_being_written_waits_for_the_next_read(self):
        self.write("2026-11-14 04:00:00Z PROBLEM: one")
        with open(self.path, "a", encoding="utf-8") as handle:
            handle.write("2026-11-14 04:00:01Z PROBLEM: half")
        totals = exporter.LogTotals(self.path)
        totals.update()
        self.assertEqual(1, totals.problems)
        with open(self.path, "a", encoding="utf-8") as handle:
            handle.write(" written\n")
        totals.update()
        self.assertEqual(2, totals.problems)

    def test_a_shorter_file_starts_the_totals_over(self):
        self.write("2026-11-14 04:00:00Z PROBLEM: one", "2026-11-14 04:00:01Z PROBLEM: two")
        totals = exporter.LogTotals(self.path)
        totals.update()
        self.assertEqual(2, totals.problems)
        self.write("2026-11-14 04:00:00Z LOCAL: one")
        totals.update()
        self.assertEqual(0, totals.problems)
        self.assertEqual(1, totals.local_issues)

    def test_reading_on_counts_only_new_lines(self):
        self.write("2026-11-14 04:00:00Z PROBLEM: one")
        totals = exporter.LogTotals(self.path)
        totals.update()
        self.write("2026-11-14 04:00:01Z LOCAL: two", mode="a")
        totals.update()
        totals.update()
        self.assertEqual(1, totals.problems)
        self.assertEqual(1, totals.local_issues)


class ServiceTests(unittest.TestCase):
    def test_a_fresh_state_serves_the_next_login(self):
        out = exporter.Metrics()
        exporter.service_metrics(out, {"updated": 1000, "inGame": False, "nextLogin": 4000}, now=1010)
        text = out.text()
        self.assertIn("hades_service_up 1", text)
        self.assertIn("hades_service_in_game 0", text)
        self.assertIn("hades_service_next_login_timestamp_seconds 4000", text)

    def test_logged_in_has_no_next_login(self):
        out = exporter.Metrics()
        exporter.service_metrics(out, {"updated": 1000, "inGame": True, "nextLogin": None}, now=1010)
        text = out.text()
        self.assertIn("hades_service_in_game 1", text)
        self.assertNotIn("hades_service_next_login", text)

    def test_a_stale_or_missing_state_means_the_service_is_down(self):
        for state, now in (({"updated": 1000, "inGame": False, "nextLogin": 4000}, 1000 + exporter.SERVICE_STALE_SECONDS), (None, 0)):
            out = exporter.Metrics()
            exporter.service_metrics(out, state, now=now)
            text = out.text()
            self.assertIn("hades_service_up 0", text)
            self.assertNotIn("hades_service_next_login", text)


class LeverTests(unittest.TestCase):
    def test_the_log_reads_the_same_in_its_asteroid_field_and_asteroid_wording(self):
        with tempfile.TemporaryDirectory() as folder:
            log = pathlib.Path(folder) / "watcher.log"
            log.write_text("\n".join([
                "2026-11-19 01:00:00Z hydrogen 7703 of 13390; 14 asteroid fields holding 1376 hydrogen; 1 Miner",
                "2026-11-19 01:05:00Z no asteroid field holds hydrogen, so the Miner stays",
                "2026-11-20 05:00:00Z no asteroid holds hydrogen, so the Miner stays",
                "2026-11-20 05:10:00Z hydrogen 7800 of 13390; 13 asteroids holding 1300 hydrogen; 1 Miner",
            ]) + "\n")
            totals = exporter.LogTotals(log)
            totals.update()
        self.assertEqual(2, totals.miner_idle_visits)
        self.assertEqual((7800, 13390, 13, 1300, 1), totals.survey[:5])

    def test_speed_ups_brakes_and_crystal_speed_ups_are_counted_from_the_log(self):
        with tempfile.TemporaryDirectory() as folder:
            log = pathlib.Path(folder) / "watcher.log"
            log.write_text("\n".join([
                "2026-11-19 01:00:00Z speed-up: programming the Miner to mine hex 4, hex 2",
                "2026-11-19 01:30:00Z speed-up: stopping the Miner at ShortRangeScanner in hex 12",
                "2026-11-19 02:00:00Z programming the Miner to mine hex 4, hex 2",
                "2026-11-19 03:00:00Z the counter would be 2 past 481765119 at the finish: braking, the strategic artifact on lava_lv1 in hex 1 by 04:00Z until 09:00Z",
                "2026-11-19 03:30:00Z brake: the strategic artifact was not parked by 04:00Z; giving the brake up",
                "2026-11-19 05:00:00Z speeding up the scan for 14 crystals",
            ]) + "\n")
            totals = exporter.LogTotals(log)
            totals.update()
            out = exporter.Metrics()
            exporter.log_metrics(out, totals)
            text = out.text()
        self.assertIn("hades_watcher_speedup_programs_total 1", text)
        self.assertIn("hades_watcher_miner_stops_total 1", text)
        self.assertIn("hades_watcher_miner_programs_total 2", text)
        self.assertIn("hades_watcher_brakes_total 1", text)
        self.assertIn("hades_watcher_brake_rolls_total 2", text)
        self.assertIn("hades_watcher_brakes_given_up_total 1", text)
        self.assertIn("hades_watcher_scan_speedups_total 1", text)
        self.assertIn("hades_watcher_scan_speedup_crystals_total 14", text)


class AlertTests(unittest.TestCase):
    @staticmethod
    def alerts(document, state, now=1010):
        out = exporter.Metrics()
        exporter.alert_metrics(out, document, state, now)
        return out.text()

    def test_a_strategic_artifact_in_a_research_slot_is_at_the_station_not_missing(self):
        text = self.alerts({"home": {"strategic": {"where": "station", "id": 31, "atResearchStation": True}}}, None)
        self.assertIn('hades_alert{alert="strategic_artifact_at_research_station",level="fail"} 1', text)
        self.assertIn('hades_alert{alert="strategic_artifact_missing",level="fail"} 0', text)

    def test_a_missing_strategic_artifact_is_a_fail_and_one_aboard_is_not(self):
        missing = self.alerts({"home": {"strategic": {"where": "missing", "atResearchStation": False}}}, None)
        self.assertIn('hades_alert{alert="strategic_artifact_missing",level="fail"} 1', missing)
        aboard = self.alerts({"home": {"strategic": {"where": "ship", "id": 250, "atResearchStation": False}}}, None)
        self.assertIn('hades_alert{alert="strategic_artifact_missing",level="fail"} 0', aboard)
        self.assertIn('hades_alert{alert="strategic_artifact_at_research_station",level="fail"} 0', aboard)

    def test_the_strategic_artifact_at_the_research_station_is_a_fail(self):
        text = self.alerts({"home": {"strategic": {"where": "ship", "id": 249, "atResearchStation": True}}}, None)
        self.assertIn('hades_alert{alert="strategic_artifact_at_research_station",level="fail"} 1', text)

    def test_the_scans_alerts_come_from_a_fresh_service_state(self):
        state = {"updated": 1000, "alerts": [{"name": "counter_unreachable", "level": "fail", "text": "past"},
                                             {"name": "crystals", "level": "warn", "text": "14 planned"},
                                             {"name": "roll_freeze", "level": "warn", "text": "the counter is 2 where the plan had 1"}]}
        text = self.alerts(None, state)
        self.assertIn('hades_alert{alert="counter_unreachable",level="fail"} 1', text)
        self.assertIn('hades_alert{alert="crystals",level="warn"} 1', text)
        self.assertIn('hades_alert{alert="roll_freeze",level="warn"} 1', text)
        quiet = self.alerts(None, {"updated": 1000, "alerts": []})
        self.assertIn('hades_alert{alert="counter_unreachable",level="fail"} 0', quiet)
        self.assertIn('hades_alert{alert="roll_freeze",level="warn"} 0', quiet)

    def test_the_strategic_miner_reads_ready_speeding_up_storage_full_or_missing(self):
        def code(home):
            out = exporter.Metrics()
            exporter.alert_metrics(out, {"home": home}, None, 1010)
            return out.text()
        idle = {"miners": [{"id": 308, "text": "Miner 2 in hex 6: waiting for orders, 0 of 200 hydrogen aboard"}], "player": {"hydrogen": 10, "hydrogenCap": 100}}
        self.assertIn("hades_strategic_miner 0", code(idle))
        self.assertIn('hades_alert{alert="strategic_miner_missing",level="fail"} 0', code(idle))
        mining = {"miners": [{"id": 308, "text": "Miner 2 in hex 6: mining hex 4, 20 of 200 hydrogen aboard"}], "player": {"hydrogen": 10, "hydrogenCap": 100}}
        self.assertIn("hades_strategic_miner 7", code(mining))
        full = dict(idle, player={"hydrogen": 100, "hydrogenCap": 100})
        self.assertIn("hades_strategic_miner 5", code(full))
        # A scan keeping it at work is the speed-up, the storage full or not.
        out = exporter.Metrics()
        exporter.alert_metrics(out, {"home": dict(mining, player={"hydrogen": 100, "hydrogenCap": 100}), "levers": {"speedUp": True}}, None, 1010)
        self.assertIn("hades_strategic_miner 1", out.text())
        missing = code({"miners": [], "player": {}})
        self.assertIn("hades_strategic_miner 6", missing)
        self.assertIn('hades_alert{alert="strategic_miner_missing",level="fail"} 1', missing)

    def test_an_alert_with_nothing_to_go_on_is_left_out(self):
        text = self.alerts({"home": {}}, {"updated": 1000 - exporter.SERVICE_STALE_SECONDS, "alerts": [{"name": "crystals"}]})
        self.assertNotIn("hades_alert", text)


class SteeringTests(unittest.TestCase):
    def test_each_neighbour_is_out_of_reach_free_or_its_crystals(self):
        out = exporter.Metrics()
        counters = [{"offset": -1, "counter": 481765118, "reached": 2000, "until": 3000}, {"offset": 0, "counter": 481765119, "reached": 3000, "until": 4000},
                    {"offset": 1, "counter": 481765120, "reached": 4000, "until": None}]
        exporter.steering_metrics(out, {"updated": 1000, "scan": {"counter": 481765119, "reach": [14, 0, None], "counters": counters}}, now=1010)
        text = out.text()
        self.assertIn("hades_scan_planned_counter 481765119", text)
        self.assertIn('hades_scan_reach{offset="-1",counter="481765118"} 14', text)
        self.assertIn('hades_scan_reach{offset="0",counter="481765119"} 0', text)
        self.assertIn('hades_scan_reach{offset="1",counter="481765120"} -1', text)
        self.assertIn('hades_scan_counter_reached_timestamp_seconds{offset="0",counter="481765119"} 3000', text)
        self.assertIn('hades_scan_counter_until_timestamp_seconds{offset="0",counter="481765119"} 4000', text)
        self.assertNotIn('hades_scan_counter_until_timestamp_seconds{offset="1"', text)

    def test_the_levers_and_the_finish_come_with_their_counters(self):
        out = exporter.Metrics()
        levers = [{"offset": -1, "counter": 481765118, "lever": "brake", "how": "keep the artifact on longer", "until": 5000},
                  {"offset": 1, "counter": 481765120, "lever": "miner", "how": "keep the Miner at work for 10 min", "until": 6000}]
        room = {"brakeBack": 3, "brakeForward": 8, "minerForward": 0}
        state = {"updated": 1000, "scan": {"counter": 481765119, "finish": 9000, "reach": [-4, 0, -5], "levers": levers, "room": room}}
        exporter.steering_metrics(out, state, now=1010)
        text = out.text()
        self.assertIn("hades_scan_finish_timestamp_seconds 9000", text)
        self.assertIn('hades_scan_reach{offset="-1",counter="481765118"} -4', text)
        self.assertIn('hades_scan_reach{offset="1",counter="481765120"} -5', text)
        self.assertIn('hades_scan_brake_until_timestamp_seconds{offset="-1",counter="481765118",brake="keep the artifact on longer"} 5000', text)
        self.assertIn('hades_scan_miner_until_timestamp_seconds{offset="1",counter="481765120",miner="keep the Miner at work for 10 min"} 6000', text)
        self.assertIn('hades_scan_lever_room{lever="brake",direction="back"} 3', text)
        self.assertIn('hades_scan_lever_room{lever="brake",direction="forward"} 8', text)
        self.assertIn('hades_scan_lever_room{lever="miner",direction="forward"} 0', text)

    def test_the_phones_windows_come_in_their_order(self):
        out = exporter.Metrics()
        windows = [{"opens": 1000, "closes": 3100}, {"opens": 4000, "closes": 6400}]
        exporter.steering_metrics(out, {"updated": 1000, "scan": {"counter": 481765119, "reach": [0], "windows": windows}}, now=1010)
        text = out.text()
        self.assertIn('hades_scan_phone_window_opens_timestamp_seconds{window="0"} 1000', text)
        self.assertIn('hades_scan_phone_window_closes_timestamp_seconds{window="0"} 3100', text)
        self.assertIn('hades_scan_phone_window_opens_timestamp_seconds{window="1"} 4000', text)
        self.assertIn('hades_scan_phone_window_closes_timestamp_seconds{window="1"} 6400', text)

    def test_without_the_services_finish_the_live_files_plan_gives_it(self):
        document = {"nextScan": {"planned": {"counter": 481765119, "started": True, "finish": 1795130744088}}}
        out = exporter.Metrics()
        exporter.steering_metrics(out, {"updated": 1000, "scan": {"counter": 481765119, "reach": [0]}}, now=1010, document=document)
        self.assertIn("hades_scan_finish_timestamp_seconds 1795130744.088", out.text())
        other = exporter.Metrics()
        exporter.steering_metrics(other, {"updated": 1000, "scan": {"counter": 5, "reach": [0]}}, now=1010, document=document)
        self.assertNotIn("hades_scan_finish", other.text())

    def test_no_scan_or_a_stale_state_says_nothing(self):
        for state, now in (({"updated": 1000, "scan": None}, 1010), ({"updated": 1000, "scan": {"counter": 5, "reach": [0, 0, 0]}}, 1000 + exporter.SERVICE_STALE_SECONDS)):
            out = exporter.Metrics()
            exporter.steering_metrics(out, state, now=now)
            self.assertNotIn("hades_scan_", out.text())


class ResearchTests(unittest.TestCase):
    def test_a_research_row_with_its_research_time_is_read(self):
        out = exporter.Metrics()
        building = {"name": "ResearchStation", "hex": 1, "research": {"slots": 8, "items": [[1, 600, 6, "Weapon", 2000, 10800], [0, 10800, 6, "Shield", 2000, 10800]]}}
        exporter.research_metrics(out, [building], now=0)
        self.assertIn("hades_research", out.text())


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


class BackfillTests(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.watcher = pathlib.Path(self.folder.name)

    def tearDown(self):
        self.folder.cleanup()

    def login(self, name, ended=None, player=None):
        folder = self.watcher / name
        folder.mkdir()
        if ended is not None:
            (folder / "home-1.json").write_text(json.dumps({"updated": ended, "home": {"player": player}}), encoding="utf-8")

    def test_credits_and_hydrogen_are_estimated_at_each_hourly_payment_until_the_next_login(self):
        start = exporter.calendar.timegm((2026, 11, 18, 0, 0, 0)) * 1000
        player = {"credits": 900, "creditCap": 1000, "hydrogen": 50, "hydrogenCap": 400, "creditsPerHour": 60,
                  "hydrogenPerHour": 100, "nextIncomeSeconds": 600}
        self.login("session-20261118-000000-mine-1", ended=start, player=player)
        self.login("session-20261118-030000-mine-2")
        self.login("session-20261118-020000-1")
        points, gaps = backfill.estimate_points(self.watcher)
        self.assertEqual(1, gaps)
        credits = [point for point in points if point.startswith("hades_player_credits ")]
        hydrogen = [point for point in points if point.startswith("hades_player_hydrogen ")]
        minutes = lambda value: start + value * 60 * 1000
        # The login's end, then payments at 10, 70 and 130 minutes; credits stop at the storage, and the Quantum Star
        # recorder's login at 2:00 does not end the estimate.
        self.assertEqual([f"hades_player_credits 900 {start}", f"hades_player_credits 960 {minutes(10)}",
                          f"hades_player_credits 1000 {minutes(70)}", f"hades_player_credits 1000 {minutes(130)}"], credits)
        self.assertEqual(["50", "150", "250", "350"], [point.split()[1] for point in hydrogen])

    def test_a_store_over_its_storage_is_left_alone(self):
        player = {"credits": 1200, "creditCap": 1000, "hydrogen": 0, "hydrogenCap": 0, "creditsPerHour": 60,
                  "hydrogenPerHour": 0, "nextIncomeSeconds": 0}
        start = exporter.calendar.timegm((2026, 11, 18, 0, 0, 0)) * 1000
        self.login("session-20261118-000000-mine-1", ended=start, player=player)
        self.login("session-20261118-020000-mine-2")
        points, _ = backfill.estimate_points(self.watcher)
        self.assertEqual({"1200"}, {point.split()[1] for point in points if point.startswith("hades_player_credits ")})

    def test_the_time_since_the_last_login_waits_for_the_next(self):
        start = exporter.calendar.timegm((2026, 11, 18, 0, 0, 0)) * 1000
        self.login("session-20261118-000000-mine-1", ended=start, player={"credits": 1, "creditCap": 9, "hydrogen": 1, "hydrogenCap": 9,
                                                                         "creditsPerHour": 1, "hydrogenPerHour": 1, "nextIncomeSeconds": 1})
        self.assertEqual(([], 0), backfill.estimate_points(self.watcher))

    def points(self, *lines):
        (self.watcher / "watcher.log").write_text("".join(line + "\n" for line in lines), encoding="utf-8")
        points, _ = backfill.log_points(self.watcher)
        return [point for point in points if point.startswith("hades_watcher_local_issues_total ")]

    def test_a_change_is_preceded_by_the_old_value_one_millisecond_earlier(self):
        points = self.points(
            "2026-11-14 03:00:00Z logged in",
            "2026-11-14 03:15:12Z LOCAL: a plan over its time",
            "2026-11-14 03:16:35Z LOCAL: planned shipments gone",
        )
        at = lambda text: int(exporter.calendar.timegm(exporter.time.strptime(text, "%Y-%m-%d %H:%M:%S")) * 1000)
        self.assertEqual([
            f"hades_watcher_local_issues_total 0 {at('2026-11-14 03:00:00')}",
            f"hades_watcher_local_issues_total 0 {at('2026-11-14 03:15:12') - 1}",
            f"hades_watcher_local_issues_total 1 {at('2026-11-14 03:15:12')}",
            f"hades_watcher_local_issues_total 1 {at('2026-11-14 03:16:35') - 1}",
            f"hades_watcher_local_issues_total 2 {at('2026-11-14 03:16:35')}",
        ], points)

    def test_an_unchanged_value_adds_no_points(self):
        points = self.points("2026-11-14 03:00:00Z logged in", "2026-11-14 03:01:00Z as planned", "2026-11-14 03:02:00Z logged in")
        self.assertEqual(1, len(points))



class QuantumStarTests(unittest.TestCase):
    """qs_metrics.py on made-up flare-up files and live documents."""

    ALICE = {"id": 1, "name": "Alice"}
    BOB = {"id": 2, "name": "Bob"}

    def flare(self):
        epoch = exporter.qs_metrics.GAME_EPOCH
        return {"flare": "20261218-10", "updated": 1797600000000, "end": 1797600000, "first": 1797513600,
                "log": [{"type": "QS_FirePlanetShipmentLoaded", "time": 1797520000 - epoch, "player": self.ALICE, "player2": None, "object": 486202, "data": 0},
                        {"type": "QS_CerbBaseDestroyed", "time": 1797530000 - epoch, "player": self.BOB, "player2": None, "object": 17, "data": 0},
                        {"type": "QS_FlareupRushed", "time": 1797500000 - epoch, "player": self.BOB, "player2": None, "object": 2, "data": 0}],
                "events": [{"kind": "kill", "time": 1797520000, "ship": "QuantumSentinel", "level": 1, "owner": None, "by": self.ALICE, "cost": None},
                           {"kind": "kill", "time": 1797540000, "ship": "QuantumSentinel", "level": 1, "owner": None, "by": self.ALICE, "cost": None},
                           {"kind": "jump", "time": 1797514000, "ship": "Battleship", "level": 6, "owner": self.BOB, "by": None, "cost": 25600},
                           {"kind": "refresh", "time": 1797535000, "ship": "Battleship", "level": 6, "owner": self.BOB, "by": None, "cost": 25600},
                           {"kind": "loss", "time": 1797530500, "ship": "Battleship", "level": 6, "owner": self.BOB, "by": None, "cost": None}],
                "damage": {"1": {"toCerberus": 5000, "toBases": 0, "received": 100}},
                "last": {"gates": [{"player": self.ALICE}, {"player": self.BOB}],
                         "bases": [{"name": "DN_Lv12", "hp": 0, "shield": 0, "vulnerableTo": self.BOB},
                                   {"name": "DN_Lv11", "hp": 5, "shield": 0, "vulnerableTo": self.ALICE}],
                         "icePlanet": {"id": 9, "max": 40, "boosted": 12}}}

    def values(self, flare, upto=None):
        out = exporter.Metrics()
        exporter.qs_metrics.flare_metrics(out, flare, upto)
        return {line.rsplit(" ", 1)[0]: float(line.rsplit(" ", 1)[1]) for line in backfill.samples(out)}

    def test_a_flare_ups_totals_per_player(self):
        values = self.values(self.flare())
        self.assertEqual(values['hades_qs_kills_total{flare="20261218-10",player="Alice",player_id="1",ship="QuantumSentinel"}'], 2)
        self.assertEqual(values['hades_qs_jump_hydrogen_total{flare="20261218-10",player="Bob",player_id="2"}'], 51200)
        self.assertEqual(values['hades_qs_jumps_total{flare="20261218-10",kind="refresh",player="Bob",player_id="2",ship="Battleship"}'], 1)
        self.assertEqual(values['hades_qs_fire_credits{flare="20261218-10",player="Alice",player_id="1"}'], 486202)
        self.assertEqual(values['hades_qs_fire_collected{flare="20261218-10",player="Bob",player_id="2"}'], 0)
        self.assertEqual(values['hades_qs_rush_hours_total{flare="20261218-10",player="Bob",player_id="2"}'], 2)
        self.assertEqual(values['hades_qs_damage_total{flare="20261218-10",kind="toCerberus",player="Alice",player_id="1"}'], 5000)
        self.assertEqual(values['hades_qs_base_alive{flare="20261218-10",base="DN_Lv12",player="Bob",player_id="2"}'], 0)
        self.assertEqual(values['hades_qs_ice_slots{flare="20261218-10",kind="used"}'], 12)

    def test_totals_up_to_a_moment(self):
        values = self.values(self.flare(), upto=1797530000)
        self.assertEqual(values['hades_qs_kills_total{flare="20261218-10",player="Alice",player_id="1",ship="QuantumSentinel"}'], 1)
        self.assertNotIn('hades_qs_jumps_total{flare="20261218-10",kind="refresh",player="Bob",player_id="2",ship="Battleship"}', values)
        # Damage and the last document come only at the file's last write.
        self.assertFalse(any(name.startswith("hades_qs_damage_total") for name in values))

    def test_no_fire_planet_no_one_is_behind(self):
        flare = self.flare()
        flare["log"] = [entry for entry in flare["log"] if entry["type"] != "QS_FirePlanetShipmentLoaded"]
        self.assertFalse(any(name.startswith("hades_qs_fire_collected") for name in self.values(flare)))

    def test_the_live_star(self):
        state = {"timers": {"ticksToReveal": 0, "ticksToConceal": 20 * 3600, "daysPerReveal": 10, "hoursRushed": 3, "supernova": 0},
                 "counters": {"basesDestroyed": 80, "shipmentsCollected": 4, "shipmentMultiplierFP": 1000000, "lastTotalHydro": 1, "lastCollectedHydro": 0,
                              "showIcePlanet": True},
                 "gates": [{"player": self.ALICE, "storage": {"max": 8, "artifacts": [{"quantum": True}, {"quantumBoosted": True, "quantum": True}, {"artifactBoosted": True}]}},
                           {"player": None, "storage": {"max": 8, "artifacts": []}}],
                 "players": [self.ALICE], "bases": [{"hp": 1, "shield": 0}, {"hp": 0, "shield": 0}], "cerberus": {"QuantumGuardian": 3},
                 "icePlanet": None}
        out = exporter.Metrics()
        exporter.qs_metrics.live_metrics(out, {"updated": 1797520000000, "state": state}, now=1797520030)
        values = {line.rsplit(" ", 1)[0]: float(line.rsplit(" ", 1)[1]) for line in backfill.samples(out)}
        self.assertEqual(values["hades_qs_flare_ends_at"], 1797520000 + 3600)
        self.assertEqual(values["hades_qs_bases_remaining"], 1)
        self.assertEqual(values['hades_qs_gate_artifacts{state="quantum",player="Alice",player_id="1"}'], 1)
        # Boosted on the Ice Planet; a Red Star Artifact Boost is plain here.
        self.assertEqual(values['hades_qs_gate_artifacts{state="ice",player="Alice",player_id="1"}'], 1)
        self.assertEqual(values['hades_qs_gate_artifacts{state="plain",player="Alice",player_id="1"}'], 1)
        self.assertEqual(values['hades_qs_cerberus_alive{ship="QuantumGuardian"}'], 3)
        stale = exporter.Metrics()
        exporter.qs_metrics.live_metrics(stale, {"updated": 1797520000000, "state": state}, now=1797520000 + 600)
        self.assertEqual(backfill.samples(stale), ["hades_qs_live 0"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
