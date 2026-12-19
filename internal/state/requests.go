// Package state keeps what the service has been asked, in <state>/service.json, read at start so a restarted service
// carries on. The file is the pilot's (common/service_state.cpp) and the C# service's before it: the same fields in
// the same order, indented by two spaces, times to the 100 ns with trailing zeros left out, and a value of the wrong
// type refused, which makes the whole file read as the defaults.
package state

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"math"
	"os"
	"time"
)

// DefaultReserve is how many asteroid sectors mining leaves for a scan unless asked otherwise.
const DefaultReserve = 2

// Scan is a scan as asked for.
type Scan struct {
	Hex                  int
	Want                 *string
	Toward               []string // nil: not given
	Wait                 int
	MaxCrystals          int
	Counter              *int
	Face                 bool
	Smile                bool // with Face, faces scored by smile
	AllowPlanetArtifacts bool
	Mining               bool // the Miner kept at work through the scan
	DryRun               bool
	Alongside            *int
	Candidates           int // a dry run's finishes to write; 0 for the pilot's own number
}

// Requests is everything asked of the service.
type Requests struct {
	Scan         *Scan
	Mining       bool
	Shipments    bool
	Drones       bool
	Research     bool
	Reserve      int
	PausedUntil  *time.Time
	NextVisit    *time.Time // when the next visit is due, so a restart keeps to the hour
	QuantumUntil *time.Time // watch the Quantum Star until then, with no home visits
	WhiteUntil   *time.Time // watch the corporation's White Star until then, watch-only
	FlareStart   *time.Time // the corporation's next or current flare-up, as last read
	FlareEnd     *time.Time
	FlareReadAt  *time.Time
}

// Defaults are the requests before anything is asked.
func Defaults() Requests {
	return Requests{Mining: true, Shipments: true, Drones: true, Research: true, Reserve: DefaultReserve}
}

// IsoFormat writes a time as the pilot does: UTC, to the 100 ns, trailing zeros of the fraction left out.
const IsoFormat = "2006-01-02T15:04:05.9999999Z"

// Iso writes t as the pilot does.
func Iso(t time.Time) string { return t.UTC().Truncate(100 * time.Nanosecond).Format(IsoFormat) }

// ordered is a JSON object written in the order its fields were added.
type ordered struct {
	keys   []string
	values []any
}

func (o *ordered) add(key string, value any) {
	o.keys = append(o.keys, key)
	o.values = append(o.values, value)
}

func (o ordered) MarshalJSON() ([]byte, error) {
	var b bytes.Buffer
	b.WriteByte('{')
	for i, key := range o.keys {
		if i > 0 {
			b.WriteByte(',')
		}
		name, _ := json.Marshal(key)
		value, err := marshal(o.values[i])
		if err != nil {
			return nil, err
		}
		b.Write(name)
		b.WriteByte(':')
		b.Write(value)
	}
	b.WriteByte('}')
	return b.Bytes(), nil
}

// marshal writes JSON without escaping <, > and &, as the pilot does not.
func marshal(value any) ([]byte, error) {
	var b bytes.Buffer
	encoder := json.NewEncoder(&b)
	encoder.SetEscapeHTML(false)
	if err := encoder.Encode(value); err != nil {
		return nil, err
	}
	return bytes.TrimSuffix(b.Bytes(), []byte("\n")), nil
}

// object is the scan as the pilot writes it.
func (s Scan) object() ordered {
	var o ordered
	o.add("hex", s.Hex)
	if s.Want != nil {
		o.add("want", *s.Want)
	}
	if s.Toward != nil {
		o.add("toward", s.Toward)
	}
	o.add("wait", s.Wait)
	o.add("maxCrystals", s.MaxCrystals)
	if s.Counter != nil {
		o.add("counter", *s.Counter)
	}
	o.add("face", s.Face)
	o.add("smile", s.Smile)
	o.add("allowPlanetArtifacts", s.AllowPlanetArtifacts)
	o.add("mining", s.Mining)
	o.add("dryRun", s.DryRun)
	if s.Alongside != nil {
		o.add("alongside", *s.Alongside)
	}
	if s.Candidates != 0 {
		o.add("candidates", s.Candidates)
	}
	return o
}

// MarshalJSON writes the scan as the pilot does.
func (s Scan) MarshalJSON() ([]byte, error) { return s.object().MarshalJSON() }

// MarshalJSON writes the requests as the pilot does, on one line; Text indents them as the file holds them.
func (r Requests) MarshalJSON() ([]byte, error) {
	var o ordered
	if r.Scan != nil {
		o.add("scan", r.Scan.object())
	}
	o.add("mining", r.Mining)
	o.add("shipments", r.Shipments)
	o.add("drones", r.Drones)
	o.add("research", r.Research)
	o.add("reserve", r.Reserve)
	for _, t := range []struct {
		name string
		at   *time.Time
	}{
		{"pausedUntil", r.PausedUntil},
		{"nextVisit", r.NextVisit},
		{"quantumUntil", r.QuantumUntil},
		{"whiteUntil", r.WhiteUntil},
		{"flareStart", r.FlareStart},
		{"flareEnd", r.FlareEnd},
		{"flareReadAt", r.FlareReadAt},
	} {
		if t.at != nil {
			o.add(t.name, Iso(*t.at))
		}
	}
	return o.MarshalJSON()
}

// Text is the requests as the file holds them: indented by two spaces.
func (r Requests) Text() ([]byte, error) {
	line, err := r.MarshalJSON()
	if err != nil {
		return nil, err
	}
	var b bytes.Buffer
	if err := json.Indent(&b, line, "", "  "); err != nil {
		return nil, err
	}
	return b.Bytes(), nil
}

// errWrong is a value of the wrong type for its field.
func errWrong(name string) error { return fmt.Errorf("%q has the wrong type", name) }

// The pilot's rules for each kind of value: a bool only from true or false, an int only from a whole number in range,
// a string only from a string; null only where the field may be left out.
func readBool(raw json.RawMessage, name string) (bool, error) {
	var b *bool
	if json.Unmarshal(raw, &b) != nil || b == nil {
		return false, errWrong(name)
	}
	return *b, nil
}

func readInt(raw json.RawMessage, name string) (int, error) {
	// A number, not a string holding one, which json.Number would take.
	if trimmed := bytes.TrimSpace(raw); len(trimmed) == 0 || (trimmed[0] != '-' && (trimmed[0] < '0' || trimmed[0] > '9')) {
		return 0, errWrong(name)
	}
	var n *json.Number
	decoder := json.NewDecoder(bytes.NewReader(raw))
	decoder.UseNumber()
	if decoder.Decode(&n) != nil || n == nil {
		return 0, errWrong(name)
	}
	whole, err := n.Int64()
	if err != nil || whole < math.MinInt32 || whole > math.MaxInt32 {
		return 0, errWrong(name)
	}
	return int(whole), nil
}

func isNull(raw json.RawMessage) bool { return string(bytes.TrimSpace(raw)) == "null" }

func readOptionalInt(raw json.RawMessage, name string) (*int, error) {
	if isNull(raw) {
		return nil, nil
	}
	n, err := readInt(raw, name)
	return &n, err
}

func readOptionalString(raw json.RawMessage, name string) (*string, error) {
	if isNull(raw) {
		return nil, nil
	}
	var s *string
	if json.Unmarshal(raw, &s) != nil || s == nil {
		return nil, errWrong(name)
	}
	return s, nil
}

func readOptionalTime(raw json.RawMessage, name string) (*time.Time, error) {
	text, err := readOptionalString(raw, name)
	if err != nil || text == nil {
		return nil, err
	}
	t, err := time.Parse(time.RFC3339Nano, *text)
	if err != nil {
		return nil, errWrong(name)
	}
	t = t.UTC()
	return &t, nil
}

func fields(raw json.RawMessage, what string) (map[string]json.RawMessage, error) {
	var m map[string]json.RawMessage
	if json.Unmarshal(raw, &m) != nil || m == nil {
		return nil, fmt.Errorf("%s are not an object", what)
	}
	return m, nil
}

// UnmarshalJSON reads a scan by the pilot's rules; fields it does not know are left alone.
func (s *Scan) UnmarshalJSON(raw []byte) error {
	m, err := fields(raw, "a scan's settings")
	if err != nil {
		return err
	}
	var read Scan
	var errs []error
	for name, value := range m {
		var err error
		switch name {
		case "hex":
			read.Hex, err = readInt(value, name)
		case "want":
			read.Want, err = readOptionalString(value, name)
		case "toward":
			read.Toward, err = readToward(value)
		case "wait":
			read.Wait, err = readInt(value, name)
		case "maxCrystals":
			read.MaxCrystals, err = readInt(value, name)
		case "counter":
			read.Counter, err = readOptionalInt(value, name)
		case "face":
			read.Face, err = readBool(value, name)
		case "smile":
			read.Smile, err = readBool(value, name)
		case "allowPlanetArtifacts":
			read.AllowPlanetArtifacts, err = readBool(value, name)
		case "mining":
			read.Mining, err = readBool(value, name)
		case "dryRun":
			read.DryRun, err = readBool(value, name)
		case "alongside":
			read.Alongside, err = readOptionalInt(value, name)
		case "candidates":
			read.Candidates, err = readInt(value, name)
		}
		errs = append(errs, err)
	}
	if err := errors.Join(errs...); err != nil {
		return err
	}
	*s = read
	return nil
}

// readToward reads the hexes or planet type to steer towards; a null in the list reads as an empty string.
func readToward(raw json.RawMessage) ([]string, error) {
	if isNull(raw) {
		return nil, nil
	}
	var items []*string
	if json.Unmarshal(raw, &items) != nil {
		return nil, errWrong("toward")
	}
	toward := make([]string, len(items))
	for i, item := range items {
		if item != nil {
			toward[i] = *item
		}
	}
	return toward, nil
}

// UnmarshalJSON reads requests by the pilot's rules, from the defaults; fields it does not know are left alone.
func (r *Requests) UnmarshalJSON(raw []byte) error {
	m, err := fields(raw, "the requests")
	if err != nil {
		return err
	}
	read := Defaults()
	var errs []error
	for name, value := range m {
		var err error
		switch name {
		case "scan":
			if !isNull(value) {
				read.Scan = new(Scan)
				err = read.Scan.UnmarshalJSON(value)
			}
		case "mining":
			read.Mining, err = readBool(value, name)
		case "shipments":
			read.Shipments, err = readBool(value, name)
		case "drones":
			read.Drones, err = readBool(value, name)
		case "research":
			read.Research, err = readBool(value, name)
		case "reserve":
			read.Reserve, err = readInt(value, name)
		case "pausedUntil":
			read.PausedUntil, err = readOptionalTime(value, name)
		case "nextVisit":
			read.NextVisit, err = readOptionalTime(value, name)
		case "quantumUntil":
			read.QuantumUntil, err = readOptionalTime(value, name)
		case "whiteUntil":
			read.WhiteUntil, err = readOptionalTime(value, name)
		case "flareStart":
			read.FlareStart, err = readOptionalTime(value, name)
		case "flareEnd":
			read.FlareEnd, err = readOptionalTime(value, name)
		case "flareReadAt":
			read.FlareReadAt, err = readOptionalTime(value, name)
		}
		errs = append(errs, err)
	}
	if err := errors.Join(errs...); err != nil {
		return err
	}
	*r = read
	return nil
}

// Load reads the file. One that is missing, damaged, holds null or a value of the wrong type gives the defaults, so a
// damaged file never keeps the service down.
func Load(path string) Requests {
	text, err := os.ReadFile(path) //nolint:gosec // the service's own state file
	if err != nil || isNull(text) {
		return Defaults()
	}
	var r Requests
	if r.UnmarshalJSON(text) != nil {
		return Defaults()
	}
	return r
}

// Save writes the file beside and moves it over, so a crash mid-write leaves the old one.
func (r Requests) Save(path string) error {
	text, err := r.Text()
	if err != nil {
		return err
	}
	temp := path + ".new"
	if err := os.WriteFile(temp, text, 0o644); err != nil { //nolint:gosec // read by the metrics too
		return err
	}
	return os.Rename(temp, path)
}
