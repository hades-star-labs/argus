package metrics

import (
	"path/filepath"
	"slices"
	"testing"
)

func countLog(t *testing.T, lines ...string) *logTotals {
	t.Helper()
	path := filepath.Join(t.TempDir(), "watcher.log")
	write(t, path, lines...)
	totals := newLogTotals(path)
	if err := totals.update(nil); err != nil {
		t.Fatal(err)
	}
	return totals
}

func wantTrouble(t *testing.T, l *logTotals, problems, local int) {
	t.Helper()
	if l.problems != problems || l.localIssues != local {
		t.Errorf("%d problems and %d local issues, want %d and %d", l.problems, l.localIssues, problems, local)
	}
}

func TestProblemsAndLocalIssuesAreCountedApart(t *testing.T) {
	wantTrouble(t, countLog(t,
		"2026-11-14 03:15:12Z LOCAL: the shipment plan for 16 shipments took over 60 s; planning for 14",
		"2026-11-14 03:16:35Z LOCAL: 1 of the shipments planned at moon in hex 1 are gone",
		"2026-11-14 13:30:13Z PROBLEM: the client library logged an exception: System.ObjectDisposedException: Cannot access a disposed object.",
		"Object name: 'System.Net.Sockets.NetworkStream'.",
		"2026-11-15 07:30:15Z as planned",
	), 1, 2)
}

func TestOwnErrorsCountAsLocalWhicheverMarkerTheLogGaveThem(t *testing.T) {
	wantTrouble(t, countLog(t,
		"2026-11-19 04:00:18Z PROBLEM: the client refused a command: Not enough capacity to load this shipment",
		"2026-11-19 04:00:18Z PROBLEM: the client would not send transport 1's load",
		"2026-11-18 02:43:48Z PROBLEM: the visit ended before seeing the Miner setting off on its program within 60 s",
		"2026-11-21 04:00:00Z LOCAL: the client would not send transport 1's load",
		"2026-11-20 08:05:52Z PROBLEM: the server did not schedule UnloadJobFromFleetCommand (type 55) within 30 s",
		"2026-11-15 02:30:13Z PROBLEM: the client library logged an exception: System.ObjectDisposedException",
	), 2, 4)
}

func TestBothCountersAreServed(t *testing.T) {
	totals := countLog(t, "2026-11-14 03:15:12Z LOCAL: a plan over its time", "2026-11-14 04:00:00Z PROBLEM: the game skipped X as invalid")
	serve(t, func(out *exposition) { totals.metrics(out, 0) }).has("hades_watcher_problems_total 1", "hades_watcher_local_issues_total 1")
}

func TestTheLogIsReadOn(t *testing.T) {
	totals := countLog(t, "2026-11-14 04:00:00Z PROBLEM: one")
	update := func() {
		t.Helper()
		if err := totals.update(nil); err != nil {
			t.Fatal(err)
		}
	}
	appendText(t, totals.path, "2026-11-14 04:00:01Z PROBLEM: half")
	update() // a line still being written waits
	wantTrouble(t, totals, 1, 0)
	appendText(t, totals.path, " written\n2026-11-14 04:00:01Z LOCAL: more\n")
	update()
	update() // nothing is counted twice
	wantTrouble(t, totals, 2, 1)
	write(t, totals.path, "2026-11-14 04:00:00Z LOCAL: one") // a shorter file starts over
	update()
	wantTrouble(t, totals, 0, 1)
}

func TestTheLogReadsTheSameInItsAsteroidFieldAndAsteroidWording(t *testing.T) {
	totals := countLog(t,
		"2026-11-19 01:00:00Z hydrogen 7703 of 13390; 14 asteroid fields holding 1376 hydrogen; 1 Miner",
		"2026-11-19 01:05:00Z no asteroid field holds hydrogen, so the Miner stays",
		"2026-11-20 05:00:00Z no asteroid holds hydrogen, so the Miner stays",
		"2026-11-20 05:10:00Z hydrogen 7800 of 13390; 13 asteroids holding 1300 hydrogen; 1 Miner",
	)
	if totals.minerIdleVisits != 2 || !slices.Equal(totals.survey, []int{7800, 13390, 13, 1300, 1}) {
		t.Errorf("%d idle visits, survey %v", totals.minerIdleVisits, totals.survey)
	}
}

func TestSpeedUpsBrakesAndCrystalSpeedUpsAreCountedFromTheLog(t *testing.T) {
	totals := countLog(t,
		"2026-11-19 01:00:00Z speed-up: programming the Miner to mine hex 4, hex 2",
		"2026-11-19 01:30:00Z speed-up: stopping the Miner at ShortRangeScanner in hex 12",
		"2026-11-19 02:00:00Z programming the Miner to mine hex 4, hex 2",
		"2026-11-19 03:00:00Z the counter would be 2 past 481765119 at the finish: braking, the strategic artifact on lava_lv1 in hex 1 by 04:00Z until 09:00Z",
		"2026-11-19 03:30:00Z brake: the strategic artifact was not parked by 04:00Z; giving the brake up",
		"2026-11-19 05:00:00Z speeding up the scan for 14 crystals",
	)
	serve(t, func(out *exposition) { totals.metrics(out, 0) }).has(
		"hades_watcher_speedup_programs_total 1", "hades_watcher_miner_stops_total 1", "hades_watcher_miner_programs_total 2",
		"hades_watcher_brakes_total 1", "hades_watcher_brake_rolls_total 2", "hades_watcher_brakes_given_up_total 1",
		"hades_watcher_scan_speedups_total 1", "hades_watcher_scan_speedup_crystals_total 14")
}

func TestARollAndItsCauses(t *testing.T) {
	totals := countLog(t, "2026-11-19 01:00:00Z roll: counter 5 -> 8: shipment timer of a (all full); asteroid grown in hex 2; a surprise")
	serve(t, func(out *exposition) { totals.metrics(out, 0) }).has(
		"hades_watcher_rolls_total 3", "hades_watcher_last_counter 8",
		`hades_watcher_roll_causes_total{cause="shipment"} 0`, `hades_watcher_roll_causes_total{cause="shipment, all full"} 1`,
		`hades_watcher_roll_causes_total{cause="asteroid regrowth"} 1`, `hades_watcher_roll_causes_total{cause="unexplained"} 1`)
}

func TestTheWhiteStarWatchIsCountedBySide(t *testing.T) {
	l := countLog(t,
		"2026-12-19 08:16:34Z in the White Star; recording until 08:30Z",
		"2026-12-19 08:21:14Z White Star: theirs lost ChainRayDrone 14 (expired)",
		"2026-12-19 08:26:11Z White Star: theirs lost Battleship 7 (jumped out), last hit by ours",
		"2026-12-19 08:27:34Z White Star: 48 ships: Cerberus 7, ours 13, theirs 28; theirs: 1 expired, 1 jumped",
		"2026-12-19 08:31:10Z White Star look-ahead: session-20261219-081532-ws-2, 6 h ahead",
		"2026-12-19 08:31:10Z White Star look-ahead: client checksums: 45 sent, 45 compared, 45 match; all match",
		"2026-12-19 08:31:10Z White Star look-ahead: ahead 3:27:12 theirs lost BlastDrone 14 (destroyed), last hit by ours",
		"2026-12-19 08:31:10Z White Star look-ahead: ahead 5:12:12 ours lost BlastDrone 12 (destroyed)",
		"2026-12-19 08:31:10Z White Star look-ahead: in the star at the end: Cerberus 6, ours 10, theirs 25",
	)
	out := newExposition()
	l.whiteStar.metrics(out)
	samples := out.samples()
	for _, want := range []string{
		`hades_whitestar_watches_total 1`,
		`hades_whitestar_losses_total{side="theirs",how="expired"} 1`,
		`hades_whitestar_losses_total{side="theirs",how="jumped out"} 1`,
		`hades_whitestar_losses_total{side="ours",how="destroyed"} 0`,
		`hades_whitestar_ships{side="ours"} 13`,
		`hades_whitestar_ships{side="theirs"} 28`,
		`hades_whitestar_ships{side="Cerberus"} 7`,
		`hades_whitestar_lookahead_losses{side="ours",how="destroyed"} 1`,
		`hades_whitestar_lookahead_losses{side="theirs",how="destroyed"} 1`,
		`hades_whitestar_lookahead_ships{side="ours"} 10`,
		`hades_whitestar_lookahead_hours 6`,
	} {
		if !slices.Contains(samples, want) {
			t.Errorf("no %s in %q", want, samples)
		}
	}
}
