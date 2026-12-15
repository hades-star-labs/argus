package metrics

import (
	"cmp"
	"encoding/json"
	"maps"
	"path/filepath"
	"slices"
	"strings"
)

const (
	// liveFreshSeconds is how long live/qs.json counts as current; the watch writes it every minute.
	liveFreshSeconds = 180
	ticksPerSecond   = 20
	// gameEpoch is 2000-01-01Z, which the game's log timestamps count from.
	gameEpoch = 946684800
	// currentAfterEnd is how long after its end a file still counts as the flare-up under way.
	currentAfterEnd = 3600
)

type member struct {
	ID   num    `json:"id"`
	Name string `json:"name"`
}

func (m *member) UnmarshalJSON(data []byte) error {
	type plain member
	if len(data) == 0 || data[0] != '{' {
		*m = member{}
		return nil
	}
	return json.Unmarshal(data, (*plain)(m))
}

func (m *member) labels() []string {
	id := ""
	if m.ID.set() {
		id = m.ID.String()
	}
	return []string{"player", cmp.Or(m.Name, "player "+m.ID.String()), "player_id", id}
}

// key tells players apart by id, or by name when one has no id.
func (m *member) key() string {
	if m.ID.set() {
		return m.ID.String()
	}
	return "name " + m.Name
}

type base struct {
	Name         string  `json:"name"`
	HP           num     `json:"hp"`
	Shield       num     `json:"shield"`
	VulnerableTo *member `json:"vulnerableTo"`
}

func (b base) alive() bool { return b.HP.f > 0 || b.Shield.f > 0 }

type icePlanet struct {
	Max     num `json:"max"`
	Boosted num `json:"boosted"`
}

// star is a Quantum Star document.
type star struct {
	Timers struct {
		ToReveal    num `json:"ticksToReveal"`
		ToConceal   num `json:"ticksToConceal"`
		HoursRushed num `json:"hoursRushed"`
	} `json:"timers"`
	Counters struct {
		BasesDestroyed     num `json:"basesDestroyed"`
		ShipmentsCollected num `json:"shipmentsCollected"`
		MultiplierFP       num `json:"shipmentMultiplierFP"`
		TotalHydro         num `json:"lastTotalHydro"`
		CollectedHydro     num `json:"lastCollectedHydro"`
	} `json:"counters"`
	Gates []struct {
		Player  *member `json:"player"`
		Storage *struct {
			Max       num `json:"max"`
			Artifacts []struct {
				Quantum        bool `json:"quantum"`
				QuantumBoosted bool `json:"quantumBoosted"`
			} `json:"artifacts"`
		} `json:"storage"`
	} `json:"gates"`
	Players   []member       `json:"players"`
	Bases     []base         `json:"bases"`
	Cerberus  map[string]num `json:"cerberus"`
	IcePlanet *icePlanet     `json:"icePlanet"`
}

// flare is a flare-up's file (qs/flare-<yyyymmdd-hh>.json). Log is the star's log kept whole, past the game's 400
// entries; Events the kills, losses, jumps and refreshes seen; Damage the hit points per player id; Last the latest
// document. An older recording carries Source and Missing, naming what it lacks.
type flare struct {
	Key     string   `json:"flare"`
	Updated num      `json:"updated"` // Unix ms
	First   num      `json:"first"`   // Unix s, as End
	End     num      `json:"end"`
	Source  string   `json:"source"`
	Missing []string `json:"missing"`
	Log     []struct {
		Type   string  `json:"type"`
		Time   num     `json:"time"` // seconds since gameEpoch
		Player *member `json:"player"`
		Object num     `json:"object"`
	} `json:"log"`
	Events []struct {
		Kind  string  `json:"kind"`
		Time  num     `json:"time"` // Unix s
		Ship  string  `json:"ship"`
		Owner *member `json:"owner"`
		By    *member `json:"by"`
		Cost  num     `json:"cost"`
	} `json:"events"`
	Damage map[string]struct {
		ToCerberus num `json:"toCerberus"`
		ToBases    num `json:"toBases"`
		Received   num `json:"received"`
	} `json:"damage"`
	Last star `json:"last"`
}

func (f *flare) updated() float64 { return f.Updated.f / 1000 }

// members is every player the file names.
func (f *flare) members() map[string]*member {
	found := map[string]*member{}
	take := func(m *member) {
		if m != nil && (m.ID.set() || m.Name != "") {
			found[m.key()] = m
		}
	}
	for _, gate := range f.Last.Gates {
		take(gate.Player)
	}
	for _, b := range f.Last.Bases {
		take(b.VulnerableTo)
	}
	for _, entry := range f.Log {
		take(entry.Player)
	}
	for _, event := range f.Events {
		take(event.Owner)
		take(event.By)
	}
	return found
}

var flareHelp = map[string]string{
	"hades_qs_bases_destroyed_total":     "Quantum Bases destroyed, by the player the base was set against",
	"hades_qs_ice_boosts_total":          "Artifacts boosted on the Ice Planet",
	"hades_qs_artifacts_dropped_total":   "Artifacts dropped on another player's gate",
	"hades_qs_artifacts_picked_up_total": "Artifacts picked up from another player's gate",
	"hades_qs_fire_credits":              "Credits from the Fire Planet's shipment (the Credit Planet)",
	"hades_qs_rush_hours_total":          "Hours the player rushed the flare-up",
	"hades_qs_kills_total":               "Cerberus ships destroyed, credited to the player who damaged them last, by ship type",
	"hades_qs_losses_total":              "The player's Transports, Miners and Battleships destroyed (not drones), by ship type",
	"hades_qs_jumps_total":               "Ships jumped into the star (kind jump) or jumped again after a loss (kind refresh), by ship type",
	"hades_qs_jump_hydrogen_total":       "Hydrogen the jumps cost, at the player's own Red Star level (GetCorpStarJumpCostForShip)",
}

var logCounts = map[string]string{
	"QS_CerbBaseDestroyed":               "hades_qs_bases_destroyed_total",
	"QS_IcePlanetArtifactBoosted":        "hades_qs_ice_boosts_total",
	"QS_ArtifactDroppedOnOtherPlayer":    "hades_qs_artifacts_dropped_total",
	"QS_ArtifactPickedUpFromOtherPlayer": "hades_qs_artifacts_picked_up_total",
}

// metrics adds the flare-up's totals per player up to a moment in Unix seconds. At or after the file's last write that
// is all of it, with the damage and the latest document.
func (f *flare) metrics(out *exposition, upto float64) {
	flareLabels := func(labels ...string) []string { return append([]string{"flare", f.Key}, labels...) }
	out.gauge("hades_qs_flare_info", "1 for each flare-up recorded; source names an older recording", integer(1),
		flareLabels("source", cmp.Or(f.Source, "watch"), "missing", strings.Join(f.Missing, ", "))...)
	if f.First.set() && f.End.set() {
		out.gauge("hades_qs_flare_start_seconds", "When the flare-up began (Unix s)", f.End.plus(integer(-86400)), flareLabels()...)
		out.gauge("hades_qs_flare_end_seconds", "When the flare-up ended, or ends (Unix s)", f.End, flareLabels()...)
	}

	type series struct {
		name, kind, ship string
		player           string
	}
	counts := map[series]num{}
	names := map[string]*member{}
	bump := func(name string, m *member, amount num, kind, ship string) {
		if m == nil {
			return
		}
		names[m.key()] = m
		key := series{name, kind, ship, m.key()}
		counts[key] = counts[key].plus(amount)
	}
	one := integer(1)
	fire := map[string]bool{}
	for _, entry := range f.Log {
		if entry.Time.f+gameEpoch > upto {
			continue
		}
		if name := logCounts[entry.Type]; name != "" {
			bump(name, entry.Player, one, "", "")
		}
		switch entry.Type {
		case "QS_FirePlanetShipmentLoaded":
			// The credits are in the entry's object.
			bump("hades_qs_fire_credits", entry.Player, entry.Object, "", "")
			if entry.Player != nil {
				fire[entry.Player.key()] = true
			}
		case "QS_FlareupRushed":
			bump("hades_qs_rush_hours_total", entry.Player, entry.Object, "", "")
		}
	}
	for _, event := range f.Events {
		if event.Time.f > upto {
			continue
		}
		switch event.Kind {
		case "kill":
			bump("hades_qs_kills_total", event.By, one, "", event.Ship)
		case "loss":
			bump("hades_qs_losses_total", event.Owner, one, "", event.Ship)
		case "jump", "refresh":
			bump("hades_qs_jumps_total", event.Owner, one, event.Kind, event.Ship)
			if event.Cost.present() {
				bump("hades_qs_jump_hydrogen_total", event.Owner, event.Cost, "", "")
			}
		}
	}
	order := slices.SortedFunc(maps.Keys(counts), func(a, b series) int {
		return cmp.Or(cmp.Compare(a.name, b.name), cmp.Compare(a.kind, b.kind), cmp.Compare(a.player, b.player), cmp.Compare(a.ship, b.ship))
	})
	for _, key := range order {
		labels := flareLabels()
		if key.kind != "" {
			labels = append(labels, "kind", key.kind)
		}
		labels = append(labels, names[key.player].labels()...)
		if key.ship != "" {
			labels = append(labels, "ship", key.ship)
		}
		out.gauge(key.name, flareHelp[key.name], counts[key], labels...)
	}

	members := f.members()
	// The planet pays only after the corporation reaches its threshold, so before anyone has collected nobody is behind.
	if len(fire) > 0 {
		for _, key := range slices.Sorted(maps.Keys(members)) {
			out.gauge("hades_qs_fire_collected", "1 once the player has loaded the Fire Planet's credit shipment this flare-up",
				flag(fire[key]), flareLabels(members[key].labels()...)...)
		}
	}
	if upto < f.updated() {
		return
	}
	for _, id := range slices.Sorted(maps.Keys(f.Damage)) {
		who := members[id]
		if who == nil {
			who = &member{}
			_ = who.ID.UnmarshalJSON([]byte(id))
		}
		dealt := f.Damage[id]
		for _, each := range []struct {
			kind  string
			value num
		}{{"toCerberus", dealt.ToCerberus}, {"toBases", dealt.ToBases}, {"received", dealt.Received}} {
			// A kind the recording could not count is absent, not 0.
			out.gauge("hades_qs_damage_total", "Hit points dealt to Cerberus ships and bases, and taken from Cerberus, while the watch counted",
				each.value, flareLabels(append([]string{"kind", each.kind}, who.labels()...)...)...)
		}
	}
	for _, b := range f.Last.Bases {
		if b.VulnerableTo != nil {
			out.gauge("hades_qs_base_alive", "1 while the player's Quantum Base stands", flag(b.alive()),
				flareLabels(append([]string{"base", b.Name}, b.VulnerableTo.labels()...)...)...)
		}
	}
	if ice := f.Last.IcePlanet; ice != nil {
		out.gauge("hades_qs_ice_slots", "Ice Planet boosts: all, and used", ice.Max, flareLabels("kind", "max")...)
		out.gauge("hades_qs_ice_slots", "Ice Planet boosts: all, and used", ice.Boosted, flareLabels("kind", "used")...)
	}
}

// liveStar is live/qs.json.
type liveStar struct {
	Updated num  `json:"updated"` // Unix ms
	State   star `json:"state"`
}

// quantumLive adds the star as the watch last saw it, while its live file is fresh.
func quantumLive(out *exposition, live *liveStar, now float64) {
	fresh := live != nil && now-live.Updated.f/1000 < liveFreshSeconds
	out.gauge("hades_qs_live", "1 while the watch is in the Quantum Star and its live file is fresh", flag(fresh))
	if !fresh {
		return
	}
	s, written := &live.State, live.Updated.f/1000
	active := s.Timers.ToConceal.f > 0
	if active {
		out.gauge("hades_qs_flare_ends_at", "When the flare-up under way ends (Unix s)", rounded(written+s.Timers.ToConceal.f/ticksPerSecond))
	} else {
		out.gauge("hades_qs_flare_starts_at", "When the next flare-up starts (Unix s)", rounded(written+s.Timers.ToReveal.f/ticksPerSecond))
	}
	out.gauge("hades_qs_flare_active", "1 while a flare-up is under way", flag(active))
	out.gauge("hades_qs_hours_rushed", "Hours the coming flare-up has been rushed", s.Timers.HoursRushed)
	out.gauge("hades_qs_bases_destroyed_lifetime", "Quantum Bases the corporation has destroyed in this star", s.Counters.BasesDestroyed)
	out.gauge("hades_qs_shipments_collected", "Shipments collected in the last flare-up", s.Counters.ShipmentsCollected)
	out.gauge("hades_qs_shipment_multiplier", "The star's shipment value multiplier", s.Counters.MultiplierFP.over(integer(1000000)))
	out.gauge("hades_qs_hydro_total", "Hydrogen the last flare-up offered", s.Counters.TotalHydro)
	out.gauge("hades_qs_hydro_collected", "Hydrogen collected in the last flare-up", s.Counters.CollectedHydro)
	out.gauge("hades_qs_players_present", "Players in the star now", integer(len(s.Players)))
	for _, ship := range slices.Sorted(maps.Keys(s.Cerberus)) {
		out.gauge("hades_qs_cerberus_alive", "Cerberus ships in the star now, by type", s.Cerberus[ship], "ship", ship)
	}
	standing := 0
	for _, b := range s.Bases {
		if b.alive() {
			standing++
		}
	}
	out.gauge("hades_qs_bases_remaining", "Quantum Bases standing now", integer(standing))
	for _, gate := range s.Gates {
		if gate.Player == nil || gate.Storage == nil {
			continue
		}
		out.gauge("hades_qs_gate_capacity", "Artifacts a player's link gate holds at most", gate.Storage.Max, gate.Player.labels()...)
		ice, quantum, plain := 0, 0, 0
		for _, artifact := range gate.Storage.Artifacts {
			switch {
			case artifact.QuantumBoosted:
				ice++
			case artifact.Quantum:
				quantum++
			default:
				plain++
			}
		}
		for _, each := range []struct {
			state string
			count int
		}{{"ice", ice}, {"quantum", quantum}, {"plain", plain}} {
			out.gauge("hades_qs_gate_artifacts", "Artifacts on a player's link gate: ice (boosted on the Ice Planet), quantum, plain",
				integer(each.count), append([]string{"state", each.state}, gate.Player.labels()...)...)
		}
	}
	if s.IcePlanet != nil {
		out.gauge("hades_qs_ice_slots_now", "Ice Planet boosts used now, of hades_qs_ice_slots_max", s.IcePlanet.Boosted)
		out.gauge("hades_qs_ice_slots_max", "Ice Planet boosts in all", s.IcePlanet.Max)
	}
}

func flareFiles(recordings string) []string {
	files, _ := filepath.Glob(filepath.Join(recordings, "qs", "flare-*.json"))
	return files
}

// moments lists when something in the flare-up changed, to the end of each minute, and its file's last write.
func (f *flare) moments() []float64 {
	var all []float64
	add := func(at float64) {
		if end := float64(int64(at)/60*60 + 59); end < f.updated() {
			all = append(all, end)
		}
	}
	for _, entry := range f.Log {
		add(entry.Time.f + gameEpoch)
	}
	for _, event := range f.Events {
		add(event.Time.f)
	}
	slices.Sort(all)
	return append(slices.Compact(all), f.updated())
}
