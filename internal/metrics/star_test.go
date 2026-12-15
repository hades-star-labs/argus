package metrics

import "testing"

func TestResearch(t *testing.T) {
	h := decode[home](t, `{"buildings": [{"name": "ResearchStation", "hex": 1, "research": {"slots": 3,
		"items": [[1, 600, 6, "Weapon", 2000, 10800], [0, 10800, 6, "Shield", 2000, 10800], [2, 0, 5, null, 700]]}}]}`)
	serve(t, func(out *exposition) { researchMetrics(out, h.Buildings, 1000) }).has(
		`hades_research_full{station="ResearchStation hex 1"} 1`, `hades_research_seconds_left{station="ResearchStation hex 1"} 600`,
		`hades_research_done_timestamp_seconds{station="ResearchStation hex 1"} 12400`, `hades_research_ready_credits{station="ResearchStation hex 1"} 700`,
		`hades_research_artifacts_by_kind{station="ResearchStation hex 1",state="ready to collect",level="5",module="unknown"} 1`)
}

func TestAStar(t *testing.T) {
	d := decode[document](t, `{"status": ["a"], "home": {"counter": 7, "t": 1.5, "player": {"credits": 50, "creditCap": 200},
		"sectors": [[0, 0, 0, 2, ""], [1, 0, 3, 2, "ice, planet, a, b"], [2, 0, 4, 0, null]],
		"planets": [{"id": 9, "name": "Ice", "level": 2, "owned": true, "hex": 3, "shipments": [4, 4, 1, 0]}],
		"moons": [{"id": 12, "planet": 9, "period": 60, "size": 2}, {"id": 11, "planet": 9, "period": 30, "size": 1, "shipments": [1, 4, 0, 0]}],
		"asteroids": [[21, 100], [22, 50], [99, 1]], "cargo": [[5, 1, 8, 2]]},
		"replay": {"sectors": [{"q": 0, "r": 0, "x": 0, "y": 0}, {"q": 1, "r": 0, "x": 100, "y": 0}],
			"statics": [{"id": 1, "kind": "Star", "x": 0, "y": 0}, {"id": 21, "kind": "AsteroidField", "x": 90, "y": 0}, {"id": 22, "kind": "AsteroidField", "x": 95, "y": 0}],
			"players": [{"kind": "me"}], "ships": {"5": {"name": "Transport", "owner": 0, "maxHp": 1, "level": 3}, "6": {"name": "Sentinel", "owner": null, "maxHp": 900}},
			"frames": [{"ships": [[5, 0, 0, 1]]}, {"ships": [[5, 3, 4, 1], [6, 100, 0, 450]]}]}}`)
	s := serve(t, func(out *exposition) { starMetrics(out, d, map[string]int{"ice": 2}, 1000) })
	s.has("hades_home_counter 7", "hades_home_replay_seconds 1.5", "hades_player_credit_fill_ratio 0.25",
		`hades_sector_info{hex="0",type="star",planets="",extras=""} 1`, `hades_sector_info{hex="3",type="ice",planets="planet",extras="a, b"} 1`,
		`hades_home_hexes{state="hidden"} 1`, `hades_home_hexes{state="explored"} 2`,
		// Moons are numbered by id, not by their place in the list.
		`hades_moon_orbit_seconds{moon="moon 1 of Ice hex 3"} 30`, `hades_holder_full{holder="Ice hex 3",kind="planet",hex="3"} 1`,
		`hades_holder_fill_ratio{holder="moon 1 of Ice hex 3",kind="moon",hex="3"} 0.25`, "hades_home_shipments_waiting 5", "hades_home_holders_full 1",
		// An asteroid with no position is left out.
		`hades_sector_asteroid_full{hex="3"} 1`, `hades_sector_asteroid_hydrogen{hex="3"} 150`, "hades_home_asteroid_fields 2", "hades_home_asteroid_room 0",
		`hades_ship_distance_from_star{ship="Transport 5",type="Transport",owner="account"} 5`, `hades_ship_shipments{ship="Transport 5",type="Transport",owner="account"} 2`,
		`hades_ship_hp{ship="Sentinel 6",type="Sentinel",owner="other"} 450`, "hades_home_anomaly 0", "hades_home_statuses 1")
	s.lacks(`hades_ship_hp{ship="Transport`, "hades_player_crystals")
}

func TestNumbers(t *testing.T) {
	for text, want := range map[string]string{"5": "5", "9007199254740993": "9007199254740993", "2.0": "2.0", "0.12345": "0.123", "1e3": "1000.0", `"x"`: "None", "null": "None"} {
		if got := decode[num](t, text).String(); got != want {
			t.Errorf("%s: %s, want %s", text, got, want)
		}
	}
}
