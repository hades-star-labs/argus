package metrics

import (
	"fmt"
	"math"
	"strings"
	"testing"
)

const alice, bob = `{"id": 1, "name": "Alice"}`, `{"id": 2, "name": "Bob"}`

func testFlare(t *testing.T, fire string) *flare {
	t.Helper()
	entry := func(kind string, at int, player string, object int) string {
		return fmt.Sprintf(`{"type": %q, "time": %d, "player": %s, "object": %d}`, kind, at-gameEpoch, player, object)
	}
	return decode[flare](t, `{"flare": "20261218-10", "updated": 1797600000000, "end": 1797600000, "first": 1797513600, "log": [`+
		entry(fire, 1797520000, alice, 486202)+","+entry("QS_CerbBaseDestroyed", 1797530000, bob, 17)+","+entry("QS_FlareupRushed", 1797500000, bob, 2)+`],
		"events": [{"kind": "kill", "time": 1797520000, "ship": "QuantumSentinel", "owner": null, "by": `+alice+`, "cost": null},
			{"kind": "kill", "time": 1797540000, "ship": "QuantumSentinel", "by": `+alice+`},
			{"kind": "jump", "time": 1797514000, "ship": "Battleship", "owner": `+bob+`, "cost": 25600},
			{"kind": "refresh", "time": 1797535000, "ship": "Battleship", "owner": `+bob+`, "cost": 25600},
			{"kind": "loss", "time": 1797530500, "ship": "Battleship", "owner": `+bob+`}],
		"damage": {"1": {"toCerberus": 5000, "toBases": 0}},
		"last": {"gates": [{"player": `+alice+`}, {"player": `+bob+`}],
			"bases": [{"name": "DN_Lv12", "hp": 0, "shield": 0, "vulnerableTo": `+bob+`}, {"name": "DN_Lv11", "hp": 5, "shield": 0, "vulnerableTo": `+alice+`}],
			"icePlanet": {"id": 9, "max": 40, "boosted": 12}}}`)
}

func TestAFlareUpsTotalsPerPlayer(t *testing.T) {
	s := serve(t, func(out *exposition) { testFlare(t, "QS_FirePlanetShipmentLoaded").metrics(out, math.Inf(1)) })
	s.has(`hades_qs_kills_total{flare="20261218-10",player="Alice",player_id="1",ship="QuantumSentinel"} 2`,
		`hades_qs_losses_total{flare="20261218-10",player="Bob",player_id="2",ship="Battleship"} 1`,
		`hades_qs_jump_hydrogen_total{flare="20261218-10",player="Bob",player_id="2"} 51200`,
		`hades_qs_jumps_total{flare="20261218-10",kind="refresh",player="Bob",player_id="2",ship="Battleship"} 1`,
		`hades_qs_fire_credits{flare="20261218-10",player="Alice",player_id="1"} 486202`,
		`hades_qs_fire_collected{flare="20261218-10",player="Bob",player_id="2"} 0`,
		`hades_qs_rush_hours_total{flare="20261218-10",player="Bob",player_id="2"} 2`,
		`hades_qs_damage_total{flare="20261218-10",kind="toCerberus",player="Alice",player_id="1"} 5000`,
		`hades_qs_base_alive{flare="20261218-10",base="DN_Lv12",player="Bob",player_id="2"} 0`,
		`hades_qs_ice_slots{flare="20261218-10",kind="used"} 12`)
	s.lacks(`kind="received"`) // not counted in that recording, so absent
}

func TestTotalsUpToAMoment(t *testing.T) {
	s := serve(t, func(out *exposition) { testFlare(t, "QS_FirePlanetShipmentLoaded").metrics(out, 1797530000) })
	s.has(`hades_qs_kills_total{flare="20261218-10",player="Alice",player_id="1",ship="QuantumSentinel"} 1`)
	// Damage and the latest document come only at the file's last write.
	s.lacks(`kind="refresh"`, "hades_qs_damage_total", "hades_qs_base_alive")
}

func TestNoFirePlanetNoOneIsBehind(t *testing.T) {
	serve(t, func(out *exposition) { testFlare(t, "other").metrics(out, math.Inf(1)) }).lacks("hades_qs_fire_collected")
}

func TestTheLiveStar(t *testing.T) {
	live := decode[liveStar](t, `{"updated": 1797520000000, "state": {"timers": {"ticksToReveal": 0, "ticksToConceal": 72000, "hoursRushed": 3},
		"counters": {"basesDestroyed": 80, "shipmentsCollected": 4, "shipmentMultiplierFP": 1000000, "lastTotalHydro": 1, "lastCollectedHydro": 0},
		"gates": [{"player": `+alice+`, "storage": {"max": 8, "artifacts": [{"quantum": true}, {"quantumBoosted": true, "quantum": true}, {"artifactBoosted": true}]}},
			{"player": null, "storage": {"max": 8, "artifacts": []}}],
		"players": [`+alice+`], "bases": [{"hp": 1, "shield": 0}, {"hp": 0, "shield": 0}], "cerberus": {"QuantumGuardian": 3}, "icePlanet": null}}`)
	serve(t, func(out *exposition) { quantumLive(out, live, 1797520030) }).has(
		"hades_qs_flare_ends_at 1797523600", "hades_qs_bases_remaining 1", "hades_qs_shipment_multiplier 1.0",
		`hades_qs_gate_artifacts{state="quantum",player="Alice",player_id="1"} 1`,
		// Boosted on the Ice Planet; a Red Star Artifact Boost is plain here.
		`hades_qs_gate_artifacts{state="ice",player="Alice",player_id="1"} 1`, `hades_qs_gate_artifacts{state="plain",player="Alice",player_id="1"} 1`,
		`hades_qs_cerberus_alive{ship="QuantumGuardian"} 3`)
	out := newExposition()
	quantumLive(out, live, 1797520000+600)
	if got := out.samples(); len(got) != 1 || got[0] != "hades_qs_live 0" {
		t.Errorf("a stale file serves %q", got)
	}
}

func flareWithLog(t *testing.T, log, last string) *flare {
	t.Helper()
	return decode[flare](t, `{"flare": "20261218-11", "updated": 1797600000000, "end": 1797600000, "first": 1797513600,
		"log": [`+log+`], "last": {"log": [`+last+`]}}`)
}

func logEntryAt(kind string, at int, player string, object int) string {
	return fmt.Sprintf(`{"type": %q, "time": %d, "player": %s, "object": %d, "data": 10, "position": [260, 0]}`, kind, at-gameEpoch, player, object)
}

func TestOnlyTheFlareUpsOwnEntriesCount(t *testing.T) {
	// The star's log reaches back past earlier flare-ups: a base, credits and a rush from then are not this one's.
	f := flareWithLog(t, logEntryAt("QS_CerbBaseDestroyed", 1797000000, alice, 12)+","+
		logEntryAt("QS_FirePlanetShipmentLoaded", 1797100000, alice, 486202)+","+
		logEntryAt("QS_FlareupRushed", 1797200000, bob, 8)+","+
		logEntryAt("QS_FlareupRushed", 1797400000, bob, 1)+","+
		logEntryAt("QS_CerbBaseDestroyed", 1797520000, alice, 23), "")
	f.Since = 1797300000
	s := serve(t, func(out *exposition) { f.metrics(out, math.Inf(1)) })
	s.has(`hades_qs_bases_destroyed_total{flare="20261218-11",player="Alice",player_id="1"} 1`,
		`hades_qs_rush_hours_total{flare="20261218-11",player="Bob",player_id="2"} 1`)
	s.lacks("hades_qs_fire_credits")
	if moments := f.moments(); moments[0] < f.start() {
		t.Errorf("a point at %v, before the flare-up began", moments[0])
	}
}

func TestTheLastReadOfTheLogIsWhole(t *testing.T) {
	// Read again after a reload, the game gives entries a second later; the last read holds each once, and two boosts
	// of alike artifacts in one second are two.
	boost := func(at int) string { return logEntryAt("QS_IcePlanetArtifactBoosted", at, alice, 3) }
	merged := strings.Join([]string{boost(1797500000), boost(1797520000), boost(1797520001), boost(1797530000), boost(1797530001)}, ",")
	last := strings.Join([]string{boost(1797500000), boost(1797520001), boost(1797530001), boost(1797530002)}, ",")
	serve(t, func(out *exposition) { flareWithLog(t, merged, last).metrics(out, math.Inf(1)) }).has(
		`hades_qs_ice_boosts_total{flare="20261218-11",player="Alice",player_id="1"} 3`)
}

func TestAMergedLogCountsARereadEntryOnce(t *testing.T) {
	// The last read falls short of the start, so the merged log counts, an entry read again a second later once.
	boost := func(at int) string { return logEntryAt("QS_IcePlanetArtifactBoosted", at, alice, 3) }
	merged := strings.Join([]string{boost(1797520000), boost(1797520001), boost(1797525000)}, ",")
	last := strings.Join([]string{boost(1797520001), boost(1797525000)}, ",")
	serve(t, func(out *exposition) { flareWithLog(t, merged, last).metrics(out, math.Inf(1)) }).has(
		`hades_qs_ice_boosts_total{flare="20261218-11",player="Alice",player_id="1"} 2`)
}

func TestHydrogenIsTotalledPerPlayerWhenTheRecordingHasIt(t *testing.T) {
	f := decode[flare](t, `{"flare": "20261218-11", "updated": 1797600000000, "end": 1797600000, "first": 1797513600,
		"players": [], "damage": {"1": {"toCerberus": 10, "hydrogenMined": 5200, "hydrogenUploaded": 4100, "hydrogenDelivered": 0},
		"2": {"toCerberus": 7}}}`)
	s := serve(t, func(out *exposition) { f.metrics(out, math.Inf(1)) })
	s.has(`hades_qs_hydrogen_total{flare="20261218-11",kind="mined",player="player 1",player_id="1"} 5200`,
		`hades_qs_hydrogen_total{flare="20261218-11",kind="uploaded",player="player 1",player_id="1"} 4100`,
		`hades_qs_hydrogen_total{flare="20261218-11",kind="delivered",player="player 1",player_id="1"} 0`)
	// An older recording, without hydrogen, has none rather than 0.
	s.lacks(`hades_qs_hydrogen_total{flare="20261218-11",kind="mined",player="player 2",player_id="2"}`)
}

func TestEveryPlayerInTheStarIsListed(t *testing.T) {
	f := decode[flare](t, `{"flare": "20261218-11", "updated": 1797600000000, "end": 1797600000, "first": 1797513600,
		"last": {"players": [`+alice+`]}}`)
	serve(t, func(out *exposition) { f.metrics(out, math.Inf(1)) }).has(
		`hades_qs_player_in_star{flare="20261218-11",player="Alice",player_id="1"} 1`)
}

func TestAlikeBoostsInTheSameSecondAreEachCounted(t *testing.T) {
	// Two artifacts of the same type and level boosted in one second are two entries, in the last read and in a merged
	// log whose last read falls short of the start.
	boost := func(at int) string { return logEntryAt("QS_IcePlanetArtifactBoosted", at, alice, 3) }
	both := boost(1797520000) + "," + boost(1797520000)
	serve(t, func(out *exposition) { flareWithLog(t, both, boost(1797500000)+","+both).metrics(out, math.Inf(1)) }).has(
		`hades_qs_ice_boosts_total{flare="20261218-11",player="Alice",player_id="1"} 2`)
	serve(t, func(out *exposition) { flareWithLog(t, both, both).metrics(out, math.Inf(1)) }).has(
		`hades_qs_ice_boosts_total{flare="20261218-11",player="Alice",player_id="1"} 2`)
}
