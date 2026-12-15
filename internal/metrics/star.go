package metrics

import (
	"cmp"
	"fmt"
	"maps"
	"math"
	"slices"
	"strconv"
	"strings"
)

const explored = 2

var sectorStates = []string{"hidden", "scannable", "explored"}

// at gives a row's entry, absent past its end.
func at(row []num, i int) num {
	if i < len(row) {
		return row[i]
	}
	return num{}
}

func cellAt(row []cell, i int) cell {
	if i < len(row) {
		return row[i]
	}
	return cell{}
}

// geometry places objects that carry only a position: hexes by axial cell, and the sector centres.
type geometry struct {
	rows         [][]cell
	hexes        map[[2]num]num
	replay       *replay
	starX, starY float64
}

func newGeometry(h *home, r *replay) *geometry {
	g := &geometry{rows: h.Sectors, hexes: map[[2]num]num{}, replay: r}
	for _, row := range h.Sectors {
		g.hexes[[2]num{cellAt(row, 0).num, cellAt(row, 1).num}] = cellAt(row, 2).num
	}
	for _, item := range r.Statics {
		if item.Kind == "Star" {
			g.starX, g.starY = item.X.f, item.Y.f
			break
		}
	}
	return g
}

// hexAt is the hex with the nearest centre, absent when the document has no centres.
func (g *geometry) hexAt(x, y num) num {
	best := math.Inf(1)
	var hex num
	for _, c := range g.replay.Sectors {
		if d := (c.X.f-x.f)*(c.X.f-x.f) + (c.Y.f-y.f)*(c.Y.f-y.f); d < best {
			best, hex = d, g.hexes[[2]num{c.Q, c.R}]
		}
	}
	return hex
}

func (g *geometry) fromStar(x, y num) num { return rounded(math.Hypot(x.f-g.starX, y.f-g.starY)) }

// starMetrics adds the star's series from a home document; now is the time it describes, in Unix seconds. limits gives
// each sector type's most asteroids.
func starMetrics(out *exposition, d *document, limits map[string]int, now float64) {
	h := d.Home
	g := newGeometry(h, &d.Replay)
	out.gauge("hades_home_counter", "The home star's random counter (LogicSolarSystem.m_planetGenerationSeed)", h.Counter)
	out.gauge("hades_home_replay_seconds", "Seconds of the pilot's replay of this login so far", h.T)
	if h.Player != nil {
		playerMetrics(out, h.Player)
	}
	sectorMetrics(out, g)
	holderMetrics(out, h, g)
	asteroidMetrics(out, h, g, limits)
	minerMetrics(out, h.Miners)
	shipMetrics(out, h, g)
	buildingMetrics(out, h.Buildings)
	researchMetrics(out, h.Buildings, now)
	out.gauge("hades_home_anomaly", "1 when the Blue Star anomaly is in the star", flag(len(h.Anomaly) > 0))
	if len(h.Anomaly) == 2 {
		x, y := h.Anomaly[0], h.Anomaly[1]
		out.gauge("hades_home_anomaly_distance_from_star", "The Blue Star anomaly's distance from the star", g.fromStar(x, y))
		out.gauge("hades_home_anomaly_hex", "The hex the Blue Star anomaly is in", g.hexAt(x, y))
	}
	out.gauge("hades_home_statuses", "Status lines in the live file", integer(len(d.Status)))
}

func playerMetrics(out *exposition, p *account) {
	out.gauge("hades_player_credits", "Credits stored", p.Credits)
	out.gauge("hades_player_credit_cap", "Credit storage", p.CreditCap)
	out.gauge("hades_player_hydrogen", "Hydrogen stored", p.Hydrogen)
	out.gauge("hades_player_hydrogen_cap", "Hydrogen storage", p.HydrogenCap)
	out.gauge("hades_player_crystals", "Crystals", p.Crystals)
	out.gauge("hades_player_level", "Player level", p.Level)
	out.gauge("hades_player_xp", "Progress through the player level, 0 to 1", p.XP)
	out.gauge("hades_player_ships", "Fleet slots used", p.Ships)
	out.gauge("hades_player_ship_slots", "Fleet slots", p.ShipSlots)
	out.gauge("hades_player_credit_fill_ratio", "Credits stored over credit storage", p.Credits.over(p.CreditCap))
	out.gauge("hades_player_hydrogen_fill_ratio", "Hydrogen stored over hydrogen storage", p.Hydrogen.over(p.HydrogenCap))
}

func sectorMetrics(out *exposition, g *geometry) {
	states := map[string]int{}
	names := slices.Clone(sectorStates)
	for _, row := range g.rows {
		state, hex := cellAt(row, 3).num, cellAt(row, 2).num
		name := state.String()
		if state.i >= 0 && int(state.i) < len(sectorStates) {
			name = sectorStates[state.i]
		} else if !slices.Contains(names, name) {
			names = append(names, name)
		}
		states[name]++
		if state.i != explored {
			continue
		}
		// The star's own hex (number 0) has no sector type.
		parts := []string{"star"}
		if hex.set() {
			parts = strings.Split(cellAt(row, 4).text, ",")
			for i := range parts {
				parts[i] = strings.TrimSpace(parts[i])
			}
		}
		planets, extras := "", ""
		if len(parts) > 1 {
			planets, extras = parts[1], strings.Join(parts[2:], ", ")
		}
		out.gauge("hades_sector_info", "One per explored hex, labelled with what it is", integer(1),
			"hex", hex.String(), "type", parts[0], "planets", planets, "extras", extras)
	}
	for _, name := range names {
		out.gauge("hades_home_hexes", "Hexes by state, the star's own included", integer(states[name]), "state", name)
	}
}

// holder is a planet, moon or building with shipments waiting.
type holder struct {
	name, kind string
	hex        num
	shipments  []num
}

func place(name string, hex num) string { return fmt.Sprintf("%s hex %s", name, hex) }

func holderMetrics(out *exposition, h *home, g *geometry) {
	var holders []holder
	planets := map[num]planet{}
	for _, p := range h.Planets {
		planets[p.ID] = p
		name := place(p.Name, p.Hex)
		if p.Owned {
			out.gauge("hades_planet_level", "Planet level", p.Level, "planet", name)
		}
		out.gauge("hades_planet_owned", "1 for a colonised planet", flag(p.Owned), "planet", name)
		if len(p.Shipments) > 0 {
			holders = append(holders, holder{name, "planet", p.Hex, p.Shipments})
		}
	}
	// A planet's moons are numbered in the order of their ids.
	moons := slices.SortedFunc(slices.Values(h.Moons), func(a, b moon) int { return cmp.Compare(a.ID.i, b.ID.i) })
	numbers := map[num]int{}
	for _, m := range moons {
		numbers[m.Planet]++
		owner, hex := "planet "+m.Planet.String(), g.hexAt(m.X, m.Y)
		if p, ok := planets[m.Planet]; ok {
			owner, hex = place(p.Name, p.Hex), p.Hex
		}
		name := fmt.Sprintf("moon %d of %s", numbers[m.Planet], owner)
		out.gauge("hades_moon_orbit_seconds", "A moon's orbit period", m.Period, "moon", name)
		out.gauge("hades_moon_size", "A moon's size", m.Size, "moon", name)
		if len(m.Shipments) > 0 {
			holders = append(holders, holder{name, "moon", hex, m.Shipments})
		}
	}
	for _, b := range h.Buildings {
		if len(b.Shipments) > 0 {
			holders = append(holders, holder{place(b.Name, b.Hex), "building", b.Hex, b.Shipments})
		}
	}
	var waiting, slots, crystals, blocked num
	full := 0
	for _, each := range holders {
		labels := []string{"holder", each.name, "kind", each.kind, "hex", each.hex.String()}
		count, most, crystal, stuck := at(each.shipments, 0), at(each.shipments, 1), at(each.shipments, 2), at(each.shipments, 3)
		isFull := most.set() && count.f >= most.f
		out.gauge("hades_holder_shipments", "Shipments waiting at a planet, moon or building", count, labels...)
		out.gauge("hades_holder_shipments_max", "Most shipments the holder takes", most, labels...)
		out.gauge("hades_holder_fill_ratio", "Shipments waiting over the most the holder takes", count.over(most), labels...)
		out.gauge("hades_holder_full", "1 when the holder is full", flag(isFull), labels...)
		out.gauge("hades_holder_crystal_shipments", "Crystal shipments waiting at the holder", crystal, labels...)
		out.gauge("hades_holder_blocked_shipments", "Shipments at the holder the player cannot take now", stuck, labels...)
		waiting, slots, crystals, blocked = waiting.plus(count), slots.plus(most), crystals.plus(crystal), blocked.plus(stuck)
		if isFull {
			full++
		}
	}
	out.gauge("hades_home_holders", "Planets, moons and buildings holding shipments", integer(len(holders)))
	out.gauge("hades_home_holders_full", "Holders that are full", integer(full))
	out.gauge("hades_home_shipments_waiting", "Shipments waiting in the star", waiting.or0())
	out.gauge("hades_home_shipment_slots", "Shipment slots in the star", slots.or0())
	out.gauge("hades_home_crystal_shipments", "Crystal shipments waiting in the star", crystals.or0())
	out.gauge("hades_home_blocked_shipments", "Shipments in the star the player cannot take now", blocked.or0())
}

// asteroidMetrics adds the asteroids per explored hex, against the sector type's most (yellow_star_sectors AsteroidsMax).
func asteroidMetrics(out *exposition, h *home, g *geometry, limits map[string]int) {
	positions := map[num][2]num{}
	for _, item := range g.replay.Statics {
		if item.Kind == "AsteroidField" {
			positions[item.ID] = [2]num{item.X, item.Y}
		}
	}
	type held struct {
		count    int
		hydrogen num
	}
	fields := map[num]held{}
	count, total := 0, integer(0)
	for _, row := range h.Asteroids {
		id, hydrogen := at(row, 0), at(row, 1)
		where, ok := positions[id]
		if !ok {
			continue
		}
		hex := g.hexAt(where[0], where[1])
		in := fields[hex]
		fields[hex] = held{in.count + 1, in.hydrogen.plus(hydrogen)}
		count, total = count+1, total.plus(hydrogen)
		labels := []string{"field", "field " + id.String(), "hex", hex.String()}
		out.gauge("hades_asteroid_field_hydrogen", "Hydrogen in one asteroid for the player", hydrogen, labels...)
		out.gauge("hades_asteroid_field_distance_from_star", "An asteroid's distance from the star", g.fromStar(where[0], where[1]), labels...)
	}
	room := 0
	for _, row := range g.rows {
		hex, most := cellAt(row, 2).num, 0
		if cellAt(row, 3).i == explored {
			name, _, _ := strings.Cut(cellAt(row, 4).text, ",")
			most = limits[name]
		}
		in, grown := fields[hex]
		if most <= 0 && !grown {
			continue
		}
		label := hex.String()
		out.gauge("hades_sector_asteroid_fields", "Asteroid fields in an explored hex", integer(in.count), "hex", label)
		out.gauge("hades_sector_asteroid_fields_max", "Most asteroids the hex's sector type grows", integer(most), "hex", label)
		out.gauge("hades_sector_asteroid_full", "1 when the hex holds its most asteroids, so its regrowth timer does not roll",
			flag(most != 0 && in.count >= most), "hex", label)
		out.gauge("hades_sector_asteroid_hydrogen", "Hydrogen in the hex's asteroids for the player", in.hydrogen.or0(), "hex", label)
		room += max(most-in.count, 0)
	}
	out.gauge("hades_home_asteroid_fields", "Asteroid fields in the star", integer(count))
	out.gauge("hades_home_asteroid_hydrogen", "Hydrogen in the star's asteroids for the player", total)
	out.gauge("hades_home_asteroid_room", "Asteroid fields the star's explored hexes can still grow", integer(room))
}

// minerStates is what a Miner can be doing, in the order of hades_miner_state_code.
var minerStates = []string{"waiting for orders", "mining", "flying to a field", "flying to unload", "other"}

// state reads what a Miner is doing from the document's description of it.
func (m miner) state() string {
	for i, mark := range []string{"waiting for orders", ": mining ", "on its way to an asteroid", "on its way to unload"} {
		if strings.Contains(m.Text, mark) {
			return minerStates[i]
		}
	}
	return "other"
}

// codes lists names with their numbers, for a help text.
func codes(names []string) string {
	parts := make([]string, len(names))
	for i, name := range names {
		parts[i] = fmt.Sprintf("%d %s", i, name)
	}
	return strings.Join(parts, ", ")
}

func minerMetrics(out *exposition, miners []miner) {
	for _, m := range miners {
		name, state := "Miner "+m.ID.String(), m.state()
		out.gauge("hades_miner_hydrogen", "Hydrogen aboard a Miner", at(m.Hydrogen, 0), "miner", name)
		out.gauge("hades_miner_hold", "A Miner's hydrogen hold", at(m.Hydrogen, 1), "miner", name)
		out.gauge("hades_miner_busy", "1 while a Miner mines or flies", flag(m.Busy), "miner", name)
		out.gauge("hades_miner_program_hexes", "Hexes in a Miner's mining program", integer(len(m.Program)), "miner", name)
		for code, each := range minerStates {
			out.gauge("hades_miner_state", "1 for what a Miner is doing", flag(state == each), "state", each, "miner", name)
			if state == each {
				out.gauge("hades_miner_state_code", "What a Miner is doing, as a code: "+codes(minerStates), integer(code), "miner", name)
			}
		}
	}
}

// shipMetrics adds the ships, from the replay: their type and owner, and the latest frame's position and hit points.
func shipMetrics(out *exposition, h *home, g *geometry) {
	r := g.replay
	rows := map[int64][]num{}
	if len(r.Frames) > 0 {
		for _, row := range r.Frames[len(r.Frames)-1].Ships {
			rows[at(row, 0).i] = row
		}
	}
	cargo := map[int64][]num{}
	for _, row := range h.Cargo {
		cargo[at(row, 0).i] = row
	}
	kinds := map[[2]string]int{}
	for _, key := range slices.Sorted(maps.Keys(r.Ships)) {
		ship := r.Ships[key]
		id, err := strconv.ParseInt(key, 10, 64)
		if err != nil {
			continue
		}
		owner := "other"
		if ship.Owner.kind == whole && ship.Owner.i >= 0 && int(ship.Owner.i) < len(r.Players) {
			owner = r.Players[ship.Owner.i].Kind
		}
		if owner == "me" {
			owner = "account"
		}
		kind := cmp.Or(ship.Name, "ship")
		kinds[[2]string{kind, owner}]++
		row := rows[id]
		if row == nil {
			continue
		}
		labels := []string{"ship", kind + " " + key, "type", kind, "owner", owner}
		// Miners and transports carry a placeholder of 1 hit point; only ships that can be hurt are charted.
		if ship.MaxHP.f > 1 {
			out.gauge("hades_ship_hp", "A ship's hit points", at(row, 3), labels...)
			out.gauge("hades_ship_hp_max", "A ship's most hit points", ship.MaxHP, labels...)
		}
		out.gauge("hades_ship_level", "A ship's level", ship.Level, labels...)
		out.gauge("hades_ship_modules", "Modules fitted to a ship", integer(len(ship.Modules)), labels...)
		out.gauge("hades_ship_hex", "The hex a ship is in", g.hexAt(at(row, 1), at(row, 2)), labels...)
		out.gauge("hades_ship_distance_from_star", "A ship's distance from the star", g.fromStar(at(row, 1), at(row, 2)), labels...)
		if hold := cargo[id]; hold != nil {
			out.gauge("hades_ship_cargo_used", "Cargo slots in use on one of the account's ships", at(hold, 1), labels...)
			out.gauge("hades_ship_cargo_slots", "Cargo slots on one of the account's ships", at(hold, 2), labels...)
			out.gauge("hades_ship_shipments", "Shipments aboard one of the account's ships", at(hold, 3), labels...)
		}
	}
	for _, key := range sortedKeys(kinds) {
		out.gauge("hades_home_ships", "Ships in the star by type and owner", integer(kinds[key]), "type", key[0], "owner", key[1])
	}
}

// sortedKeys lists a map's pair keys in order.
func sortedKeys[V any](m map[[2]string]V) [][2]string {
	return slices.SortedFunc(maps.Keys(m), func(a, b [2]string) int { return slices.Compare(a[:], b[:]) })
}

// progress is how far a timer is, 0 to 1.
func progress(left, total num) num {
	if !total.set() {
		return num{}
	}
	return fraction(1 - left.f/total.f)
}

func buildingMetrics(out *exposition, buildings []building) {
	working := 0
	for _, b := range buildings {
		name := place(b.Name, b.Hex)
		labels := []string{"building", name, "type", b.Name, "hex", b.Hex.String()}
		out.gauge("hades_building_level", "Building level", b.Level, labels...)
		out.gauge("hades_building_working", "1 while a building scans or researches", flag(b.Working), labels...)
		if b.Working {
			working++
		}
		if len(b.Construction) == 3 {
			left, total, level := b.Construction[0], b.Construction[1], b.Construction[2]
			out.gauge("hades_building_construction_seconds_left", "Seconds until a building's construction or upgrade ends", left, labels...)
			out.gauge("hades_building_construction_progress", "How far a construction or upgrade is, 0 to 1", progress(left, total), labels...)
			out.gauge("hades_building_construction_level", "The level a construction or upgrade finishes at", level, labels...)
		}
		if len(b.Scan) == 3 {
			left, total := b.Scan[1], b.Scan[2]
			scan := []string{"scanner", name, "hex", b.Scan[0].String()}
			out.gauge("hades_scan_seconds_left", "Seconds until a sector scan finishes", left, scan...)
			out.gauge("hades_scan_seconds_total", "A sector scan's length in seconds", total, scan...)
			out.gauge("hades_scan_progress", "How far a sector scan is, 0 to 1", progress(left, total), scan...)
		}
	}
	out.gauge("hades_home_buildings", "Buildings in the star", integer(len(buildings)))
	out.gauge("hades_home_buildings_working", "Buildings scanning or researching", integer(working))
}

var researchStates = []string{"queued", "under research", "ready to collect"}

// researchMetrics adds each research station's slots and artifacts.
func researchMetrics(out *exposition, buildings []building, now float64) {
	type group struct{ state, level, module string }
	for _, b := range buildings {
		if b.Research == nil {
			continue
		}
		station, items, slots := place(b.Name, b.Hex), b.Research.Items, b.Research.Slots.or0()
		counts := make([]int, len(researchStates))
		groups := map[group]int{}
		queue, current, ready := integer(0), integer(0), integer(0)
		for _, item := range items {
			code, left := cellAt(item, 0).i, cellAt(item, 1).num
			name := cellAt(item, 0).String()
			if code >= 0 && int(code) < len(researchStates) {
				name = researchStates[code]
				counts[code]++
			}
			groups[group{name, cellAt(item, 2).String(), cmp.Or(cellAt(item, 3).text, "unknown")}]++
			queue = queue.plus(left)
			switch code {
			case 1:
				current = left
			case 2:
				ready = ready.plus(cellAt(item, 4).num)
			}
		}
		free := slots.plus(integer(-len(items)))
		out.gauge("hades_research_slots", "Research slots at a station", slots, "station", station)
		out.gauge("hades_research_free_slots", "Research slots with no artifact", free, "station", station)
		out.gauge("hades_research_full", "1 when a station has no free slot for another artifact", flag(free.f <= 0), "station", station)
		for code, count := range counts {
			out.gauge("hades_research_artifacts", "Artifacts at a station, by state", integer(count), "station", station, "state", researchStates[code])
		}
		order := slices.SortedFunc(maps.Keys(groups), func(a, b group) int {
			return cmp.Or(cmp.Compare(a.state, b.state), cmp.Compare(a.level, b.level), cmp.Compare(a.module, b.module))
		})
		for _, key := range order {
			out.gauge("hades_research_artifacts_by_kind", "Artifacts at a station, by state, Red Star level and module type",
				integer(groups[key]), "station", station, "state", key.state, "level", key.level, "module", key.module)
		}
		out.gauge("hades_research_seconds_left", "Seconds until the artifact under research is done", current, "station", station)
		out.gauge("hades_research_queue_seconds", "Seconds until every artifact at the station is researched, one at a time", queue, "station", station)
		out.gauge("hades_research_done_timestamp_seconds", "When every artifact at the station will be researched", rounded(now+queue.f), "station", station)
		out.gauge("hades_research_ready_credits", "Credit rewards of the artifacts ready to collect", ready, "station", station)
	}
}
