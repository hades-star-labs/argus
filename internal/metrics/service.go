package metrics

import (
	"slices"
	"strconv"
)

// staleAfter is how long the pilot's state file counts as current, in seconds; it is written every 15.
const staleAfter = 90

// serviceState is live/service.json. Its times are Unix seconds.
type serviceState struct {
	Updated   num  `json:"updated"`
	InGame    bool `json:"inGame"`
	NextLogin num  `json:"nextLogin"`
	Alerts    []struct {
		Name string `json:"name"`
	} `json:"alerts"`
	Scan *scanState `json:"scan"`
}

// scanState is the scan under way and the room left to steer it.
type scanState struct {
	Counter num   `json:"counter"`
	Finish  num   `json:"finish"`
	Reach   []num `json:"reach"`
	Levers  []struct {
		Offset  num    `json:"offset"`
		Counter num    `json:"counter"`
		Lever   string `json:"lever"`
		How     string `json:"how"`
		Until   num    `json:"until"`
	} `json:"levers"`
	Room struct {
		BrakeBack    num `json:"brakeBack"`
		BrakeForward num `json:"brakeForward"`
		MinerForward num `json:"minerForward"`
	} `json:"room"`
	Counters []struct {
		Offset  num `json:"offset"`
		Counter num `json:"counter"`
		Reached num `json:"reached"`
		Until   num `json:"until"`
	} `json:"counters"`
	Windows []struct {
		Opens  num `json:"opens"`
		Closes num `json:"closes"`
	} `json:"windows"`
}

func (s *serviceState) fresh(now float64) bool { return s != nil && now-s.Updated.f < staleAfter }

// serviceMetrics adds whether the service is up, and then whether it is logged in and when it next logs in.
func serviceMetrics(out *exposition, s *serviceState, now float64) {
	out.gauge("hades_service_up", "1 while the service rewrites its state file", flag(s.fresh(now)))
	if !s.fresh(now) {
		return
	}
	out.gauge("hades_service_in_game", "1 while the service is logged in to the home star", flag(s.InGame))
	out.gauge("hades_service_next_login_timestamp_seconds",
		"When the service next logs in; absent while it is logged in, idle or holding for nothing", s.NextLogin)
}

// strategicMiner is what the strategic Miner, the counter's speed-up, can be doing, in the order of
// hades_strategic_miner. A Miner at work keeps the asteroid sectors below their maximum, so each regrowth timer rolls
// the counter. "speeding up" is while a scan keeps it at work, full storage or not; "storage full" is idle with the
// hydrogen storage full outside a scan, so the mining job gives it no program.
var strategicMiner = []string{"ready", "speeding up", "flying to a field", "unloading", "other", "storage full", "missing", "mining"}

func (h *home) strategicMiner(speedingUp bool) string {
	if len(h.Miners) == 0 {
		return "missing"
	}
	state := h.Miners[0].state()
	idle := state == "waiting for orders"
	switch {
	case speedingUp && !idle:
		return "speeding up"
	case idle && !speedingUp && h.Player != nil && h.Player.HydrogenCap.set() && h.Player.Hydrogen.f >= h.Player.HydrogenCap.f:
		return "storage full"
	case idle:
		return "ready"
	case state == "flying to unload":
		return "unloading"
	}
	return state
}

// alertMetrics adds what needs doing, for the dashboard's alerts row: a fail needs doing now, a warning needs a look.
// Each is 1 while it fires and 0 otherwise, and absent while its source says nothing: the strategic Miner's and
// artifact's come from the home document, the star as last seen, and the scan's from the service while it is up.
func alertMetrics(out *exposition, d *document, s *serviceState, now float64) {
	alert := func(name, level string, firing bool) {
		out.gauge("hades_alert", "1 while an alert fires: a fail needs doing now, a warning needs a look", flag(firing), "alert", name, "level", level)
	}
	if d != nil && d.Home != nil {
		if d.Home.Miners != nil {
			miner := d.Home.strategicMiner(d.Levers != nil && d.Levers.SpeedUp)
			out.gauge("hades_strategic_miner", "The strategic Miner, the scan counter's speed-up, as a code: "+codes(strategicMiner),
				integer(slices.Index(strategicMiner, miner)))
			alert("strategic_miner_missing", "fail", miner == "missing")
		}
		if artifact := d.Home.Strategic; artifact != nil {
			alert("strategic_artifact_missing", "fail", artifact.Where == "missing")
			alert("strategic_artifact_at_research_station", "fail", artifact.AtResearchStation)
		}
	}
	if !s.fresh(now) {
		return
	}
	for _, each := range [][2]string{{"counter_unreachable", "fail"}, {"crystals", "warn"}, {"roll_freeze", "warn"}} {
		firing := false
		for _, a := range s.Alerts {
			firing = firing || a.Name == each[0]
		}
		alert(each[0], each[1], firing)
	}
}

var leverMetrics = map[string]string{
	"brake": "hades_scan_brake_until_timestamp_seconds",
	"miner": "hades_scan_miner_until_timestamp_seconds",
}

// steeringMetrics adds the planned scan and the room to steer it; nothing with no scan planned. The finish comes from
// the service, or else from the home document's plan for the same counter.
func steeringMetrics(out *exposition, s *serviceState, d *document, now float64) {
	if !s.fresh(now) || s.Scan == nil {
		return
	}
	scan := s.Scan
	out.gauge("hades_scan_planned_counter", "The counter the scan under way plans to finish on", scan.Counter)
	finish := scan.Finish
	if !finish.present() && d != nil && d.NextScan != nil && d.NextScan.Planned != nil {
		if planned := d.NextScan.Planned; planned.Counter == scan.Counter && planned.Finish.set() {
			finish = fraction(planned.Finish.f / 1000)
		}
	}
	out.gauge("hades_scan_finish_timestamp_seconds", "When the scan under way finishes and reveals its hex, by the latest plan", finish)
	for i, crystals := range scan.Reach {
		offset := integer(i - len(scan.Reach)/2)
		if !crystals.present() {
			crystals = integer(-1)
		}
		out.gauge("hades_scan_reach", "Whether the scan can still finish on a counter near the planned one: -1 out of reach, 0 free, "+
			"-2 the store is short of the scan's cost, -3 a speed-up costs more crystals than are in store, -4 by the brake, -5 by the Miner, "+
			"else the crystals a speed-up takes", crystals, "offset", offset.String(), "counter", scan.Counter.plus(offset).String())
	}
	for _, l := range scan.Levers {
		if name := leverMetrics[l.Lever]; name != "" {
			out.gauge(name, "Until when the "+l.Lever+" can still bring a counter near the planned one at the finish, its action as a label",
				l.Until, "offset", l.Offset.String(), "counter", l.Counter.String(), l.Lever, l.How)
		}
	}
	room := func(lever, direction string, value num) {
		out.gauge("hades_scan_lever_room", "How many rolls a free lever can still move the counter at the finish from the planned one",
			value, "lever", lever, "direction", direction)
	}
	room("brake", "back", scan.Room.BrakeBack)
	room("brake", "forward", scan.Room.BrakeForward)
	room("miner", "forward", scan.Room.MinerForward)
	for _, row := range scan.Counters {
		labels := []string{"offset", row.Offset.String(), "counter", row.Counter.String()}
		out.gauge("hades_scan_counter_reached_timestamp_seconds",
			"When the star's counter reaches a counter near the planned one, by the latest plan", row.Reached, labels...)
		out.gauge("hades_scan_counter_until_timestamp_seconds",
			"When the next roll takes the counter on from it, by the latest plan", row.Until, labels...)
	}
	for i, window := range scan.Windows {
		out.gauge("hades_scan_phone_window_opens_timestamp_seconds",
			"When the phone can take the account and keep it a while, by the latest plan: now, or just after a roll", window.Opens, "window", strconv.Itoa(i))
		out.gauge("hades_scan_phone_window_closes_timestamp_seconds",
			"When the service takes the account back from the phone for the next roll or the finish, by the latest plan", window.Closes, "window", strconv.Itoa(i))
	}
}
