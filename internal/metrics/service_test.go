package metrics

import (
	"fmt"
	"testing"
)

const stale = 1000 + staleAfter

func TestAFreshStateServesTheNextLogin(t *testing.T) {
	state := decode[serviceState](t, `{"updated": 1000, "inGame": false, "nextLogin": 4000}`)
	serve(t, func(out *exposition) { serviceMetrics(out, state, 1010) }).
		has("hades_service_up 1", "hades_service_in_game 0", "hades_service_next_login_timestamp_seconds 4000")
	for _, each := range []struct {
		state *serviceState
		now   float64
	}{{state, stale}, {nil, 0}} {
		down := serve(t, func(out *exposition) { serviceMetrics(out, each.state, each.now) })
		down.has("hades_service_up 0")
		down.lacks("hades_service_next_login")
	}
}

func TestLoggedInHasNoNextLogin(t *testing.T) {
	state := decode[serviceState](t, `{"updated": 1000, "inGame": true, "nextLogin": null}`)
	s := serve(t, func(out *exposition) { serviceMetrics(out, state, 1010) })
	s.has("hades_service_in_game 1")
	s.lacks("hades_service_next_login")
}

func alerts(t *testing.T, home, state string) served {
	t.Helper()
	var d *document
	var s *serviceState
	if home != "" {
		d = decode[document](t, home)
	}
	if state != "" {
		s = decode[serviceState](t, state)
	}
	return serve(t, func(out *exposition) { alertMetrics(out, d, s, 1010) })
}

func TestTheStrategicArtifactsAlerts(t *testing.T) {
	const (
		missing = `hades_alert{alert="strategic_artifact_missing",level="fail"} `
		station = `hades_alert{alert="strategic_artifact_at_research_station",level="fail"} `
	)
	for artifact, want := range map[string][2]int{
		`{"where": "station", "id": 31, "atResearchStation": true}`: {0, 1},
		`{"where": "missing", "atResearchStation": false}`:          {1, 0},
		`{"where": "ship", "id": 250, "atResearchStation": false}`:  {0, 0},
		`{"where": "ship", "id": 249, "atResearchStation": true}`:   {0, 1},
	} {
		alerts(t, `{"home": {"strategic": `+artifact+`}}`, "").has(fmt.Sprint(missing, want[0]), fmt.Sprint(station, want[1]))
	}
}

func TestTheScansAlertsComeFromAFreshServiceState(t *testing.T) {
	alerts(t, "", `{"updated": 1000, "alerts": [{"name": "counter_unreachable", "level": "fail"}, {"name": "crystals"}, {"name": "roll_freeze"}]}`).has(
		`hades_alert{alert="counter_unreachable",level="fail"} 1`, `hades_alert{alert="crystals",level="warn"} 1`, `hades_alert{alert="roll_freeze",level="warn"} 1`)
	alerts(t, "", `{"updated": 1000, "alerts": []}`).has(
		`hades_alert{alert="counter_unreachable",level="fail"} 0`, `hades_alert{alert="roll_freeze",level="warn"} 0`)
	alerts(t, `{"home": {}}`, fmt.Sprintf(`{"updated": %d, "alerts": [{"name": "crystals"}]}`, 1000-staleAfter)).lacks("hades_alert")
}

func TestTheStrategicMiner(t *testing.T) {
	const (
		idle   = `"miners": [{"id": 308, "text": "Miner 2 in hex 6: waiting for orders, 0 of 200 hydrogen aboard"}]`
		mining = `"miners": [{"id": 308, "text": "Miner 2 in hex 6: mining hex 4, 20 of 200 hydrogen aboard"}]`
		room   = `"player": {"hydrogen": 10, "hydrogenCap": 100}`
		full   = `"player": {"hydrogen": 100, "hydrogenCap": 100}`
	)
	for home, want := range map[string]int{
		`{"home": {` + idle + `, ` + room + `}}`:   0,
		`{"home": {` + mining + `, ` + room + `}}`: 7,
		`{"home": {` + idle + `, ` + full + `}}`:   5,
		// A scan keeping it at work is the speed-up, the storage full or not.
		`{"home": {` + mining + `, ` + full + `}, "levers": {"speedUp": true}}`: 1,
		`{"home": {"miners": [], "player": {}}}`:                                6,
	} {
		missing := 0
		if want == 6 {
			missing = 1
		}
		alerts(t, home, "").has(fmt.Sprintf("hades_strategic_miner %d", want), fmt.Sprintf(`hades_alert{alert="strategic_miner_missing",level="fail"} %d`, missing))
	}
}

func steering(t *testing.T, state, home string, now float64) served {
	t.Helper()
	return serve(t, func(out *exposition) {
		steeringMetrics(out, decode[serviceState](t, state), decode[document](t, home), now)
	})
}

func TestEachNeighbourIsOutOfReachFreeOrItsCrystals(t *testing.T) {
	s := steering(t, `{"updated": 1000, "scan": {"counter": 481765119, "reach": [14, 0, null], "counters": [
		{"offset": -1, "counter": 481765118, "reached": 2000, "until": 3000}, {"offset": 0, "counter": 481765119, "reached": 3000, "until": 4000},
		{"offset": 1, "counter": 481765120, "reached": 4000, "until": null}]}}`, `{}`, 1010)
	s.has("hades_scan_planned_counter 481765119",
		`hades_scan_reach{offset="-1",counter="481765118"} 14`, `hades_scan_reach{offset="0",counter="481765119"} 0`,
		`hades_scan_reach{offset="1",counter="481765120"} -1`,
		`hades_scan_counter_reached_timestamp_seconds{offset="0",counter="481765119"} 3000`,
		`hades_scan_counter_until_timestamp_seconds{offset="0",counter="481765119"} 4000`)
	s.lacks(`hades_scan_counter_until_timestamp_seconds{offset="1"`)
}

func TestTheLeversTheFinishAndThePhonesWindows(t *testing.T) {
	steering(t, `{"updated": 1000, "scan": {"counter": 481765119, "finish": 9000, "reach": [-4, 0, -5],
		"levers": [{"offset": -1, "counter": 481765118, "lever": "brake", "how": "keep the artifact on longer", "until": 5000},
			{"offset": 1, "counter": 481765120, "lever": "miner", "how": "keep the Miner at work for 10 min", "until": 6000}],
		"room": {"brakeBack": 3, "brakeForward": 8, "minerForward": 0},
		"windows": [{"opens": 1000, "closes": 3100}, {"opens": 4000, "closes": 6400}]}}`, `{}`, 1010).has(
		"hades_scan_finish_timestamp_seconds 9000",
		`hades_scan_reach{offset="-1",counter="481765118"} -4`, `hades_scan_reach{offset="1",counter="481765120"} -5`,
		`hades_scan_brake_until_timestamp_seconds{offset="-1",counter="481765118",brake="keep the artifact on longer"} 5000`,
		`hades_scan_miner_until_timestamp_seconds{offset="1",counter="481765120",miner="keep the Miner at work for 10 min"} 6000`,
		`hades_scan_lever_room{lever="brake",direction="back"} 3`, `hades_scan_lever_room{lever="brake",direction="forward"} 8`,
		`hades_scan_lever_room{lever="miner",direction="forward"} 0`,
		`hades_scan_phone_window_opens_timestamp_seconds{window="0"} 1000`, `hades_scan_phone_window_closes_timestamp_seconds{window="0"} 3100`,
		`hades_scan_phone_window_opens_timestamp_seconds{window="1"} 4000`, `hades_scan_phone_window_closes_timestamp_seconds{window="1"} 6400`)
}

func TestWithoutTheServicesFinishTheHomeDocumentsPlanGivesIt(t *testing.T) {
	const home = `{"nextScan": {"planned": {"counter": 481765119, "started": true, "finish": 1795130744088}}}`
	steering(t, `{"updated": 1000, "scan": {"counter": 481765119, "reach": [0]}}`, home, 1010).has("hades_scan_finish_timestamp_seconds 1795130744.088")
	steering(t, `{"updated": 1000, "scan": {"counter": 5, "reach": [0]}}`, home, 1010).lacks("hades_scan_finish")
}

func TestNoScanOrAStaleStateSaysNothing(t *testing.T) {
	steering(t, `{"updated": 1000, "scan": null}`, `{}`, 1010).lacks("hades_scan_")
	steering(t, `{"updated": 1000, "scan": {"counter": 5, "reach": [0, 0, 0]}}`, `{}`, stale).lacks("hades_scan_")
}
