package metrics

import (
	"compress/gzip"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
	"time"
)

// What fills the time between logins, as the label filled.
const (
	seen        = ""             // recorded, not filled in
	fastForward = "fast-forward" // the star through a time away, as the client fast-forwarded it at the next login
	estimate    = "estimate"     // credits and hydrogen at the hourly income
)

// Store takes points: lines of Prometheus text with a time in Unix milliseconds.
type Store interface {
	// Add stores a point, labelled with what filled it in, if anything did.
	Add(ctx context.Context, filled, point string) error
	// Finish stores what is left.
	Finish(ctx context.Context) error
}

// Backfill writes the metrics at the times they were recorded: the star as each login ended, the log's totals at each
// line that changed one, each flare-up's totals, and, between logins, the star as the client fast-forwarded it and
// credits and hydrogen by their income. A run sends what is new or changed since the one before; the first sends
// everything. The store keeps one sample per series and time, so sending one again changes nothing.
type Backfill struct {
	recordings string
	limits     asteroidLimits
	listings   map[string]listing
	sent       map[string]stamp
	endings    map[string]ending
	history    logHistory
}

// listing is what a session folder holds for the backfill, as of the folder's last change. The folders hold a file per
// message, so listing them all again for each run would take minutes.
type listing struct {
	changed     time.Time
	homes, away []string
}

// ending is the account as a login ended.
type ending struct {
	at     int64 // Unix ms
	player account
	until  int64 // the next login the estimate was sent up to, once it was
}

// NewBackfill reads the recordings in a folder.
func NewBackfill(recordings string) *Backfill {
	b := &Backfill{recordings: recordings, listings: map[string]listing{}}
	b.forget()
	return b
}

// forget makes the next run send everything.
func (b *Backfill) forget() {
	b.limits = asteroidLimits{recordings: b.recordings}
	b.sent, b.endings = map[string]stamp{}, map[string]ending{}
	b.history = newLogHistory(filepath.Join(b.recordings, "watcher.log"))
}

// Run sends what is new to the store and says what it sent. After a failure the next run sends everything.
func (b *Backfill) Run(ctx context.Context, store Store) (string, error) {
	report, err := b.run(ctx, store)
	if err != nil {
		b.forget()
	}
	return report, err
}

func (b *Backfill) run(ctx context.Context, store Store) (string, error) {
	began := time.Now()
	counts := map[string]int{}
	adder := func(what, filled string) func(string) error {
		return func(point string) error {
			counts[what]++
			return store.Add(ctx, filled, point)
		}
	}
	homeFiles, awayFiles, err := b.list()
	if err != nil {
		return "", err
	}
	homes, err := b.each(ctx, homeFiles, func(path string) error { return b.homePoints(path, adder("home", seen)) })
	if err != nil {
		return "", err
	}
	if err := b.history.points(adder("log", seen)); err != nil {
		return "", err
	}
	since := map[string]float64{}
	for _, f := range readFlares(flareFiles(b.recordings)) {
		since[f.Key] = f.Since
	}
	flares, err := b.each(ctx, flareFiles(b.recordings), func(path string) error { return flarePoints(path, since, adder("flare", seen)) })
	if err != nil {
		return "", err
	}
	away, err := b.each(ctx, awayFiles, func(path string) error { return b.awayPoints(path, adder("away", fastForward)) })
	if err != nil {
		return "", err
	}
	if err := b.estimatePoints(adder("estimate", estimate)); err != nil {
		return "", err
	}
	if err := store.Finish(ctx); err != nil {
		return "", err
	}
	return fmt.Sprintf("%d points from %d logins, %d from the log, %d from %d flare-ups, %d from %d times away, %d estimated; %.1f s",
		counts["home"], homes, counts["log"], counts["flare"], flares, counts["away"], away, counts["estimate"], time.Since(began).Seconds()), nil
}

// list finds the home documents and the records of times away in the session folders.
func (b *Backfill) list() (homes, away []string, err error) {
	folders, err := filepath.Glob(filepath.Join(b.recordings, "session-*"))
	if err != nil {
		return nil, nil, err
	}
	for _, folder := range folders {
		info, err := os.Stat(folder)
		if err != nil || !info.IsDir() {
			continue
		}
		known, ok := b.listings[folder]
		if !ok || !known.changed.Equal(info.ModTime()) {
			entries, err := os.ReadDir(folder)
			if err != nil {
				return nil, nil, err
			}
			known = listing{changed: info.ModTime()}
			for _, entry := range entries {
				name := entry.Name()
				switch {
				case strings.HasPrefix(name, "home-") && strings.HasSuffix(name, ".json"):
					known.homes = append(known.homes, filepath.Join(folder, name))
				case strings.HasPrefix(name, "fastforward-") && strings.HasSuffix(name, ".json.gz"):
					known.away = append(known.away, filepath.Join(folder, name))
				}
			}
			b.listings[folder] = known
		}
		homes, away = append(homes, known.homes...), append(away, known.away...)
	}
	return homes, away, nil
}

// each calls send for every file that is new or changed, and counts them.
func (b *Backfill) each(ctx context.Context, files []string, send func(path string) error) (int, error) {
	n := 0
	for _, path := range files {
		now, ok := stampOf(path)
		if !ok || b.sent[path] == now {
			continue
		}
		if err := ctx.Err(); err != nil {
			return n, err
		}
		if err := send(path); err != nil {
			return n, fmt.Errorf("%s: %w", path, err)
		}
		b.sent[path] = now
		n++
	}
	return n, nil
}

// homePoints is the star as a login ended.
func (b *Backfill) homePoints(path string, add func(string) error) error {
	d := readJSON[document](path)
	if d == nil || d.Home == nil || !d.Updated.set() {
		return nil
	}
	if d.Home.Player != nil && d.Home.Player.CreditsPerHour.present() {
		b.endings[path] = ending{at: int64(d.Updated.f), player: *d.Home.Player}
	}
	out := newExposition()
	out.gauge("hades_home_live", "", integer(1))
	starMetrics(out, d, b.limits.get(), d.Updated.f/1000)
	return addAll(out, int64(d.Updated.f), add)
}

func addAll(out *exposition, at int64, add func(string) error) error {
	for _, sample := range out.samples() {
		if err := add(fmt.Sprintf("%s %d", sample, at)); err != nil {
			return err
		}
	}
	return nil
}

// awayPoints is the star at each step kept of a time away.
func (b *Backfill) awayPoints(path string, add func(string) error) error {
	var timeline struct {
		Sectors json.RawMessage `json:"sectors"`
		States  []struct {
			At   num   `json:"at"` // Unix ms
			Home *home `json:"home"`
		} `json:"states"`
	}
	file, err := os.Open(path) //nolint:gosec // found in the recordings folder
	if err != nil {
		return err
	}
	defer file.Close() //nolint:errcheck // only read
	unpacked, err := gzip.NewReader(file)
	if err != nil {
		return nil // half written: its stamp changes when it is whole
	}
	if err := json.NewDecoder(unpacked).Decode(&timeline); err != nil {
		return nil
	}
	d := document{}
	if len(timeline.Sectors) > 0 {
		if err := json.Unmarshal(timeline.Sectors, &d.Replay.Sectors); err != nil {
			return err
		}
	}
	for _, state := range timeline.States {
		if state.Home == nil {
			continue
		}
		d.Home = state.Home
		d.Home.T = num{} // there is no replay of a time away
		out := newExposition()
		starMetrics(out, &d, b.limits.get(), state.At.f/1000)
		if err := addAll(out, state.At.i, add); err != nil {
			return err
		}
	}
	return nil
}

// homeLogin is the name of a login to the home star; the Quantum Star recorder's sessions have no job in their name.
var homeLogin = regexp.MustCompile(`^session-(\d{8}-\d{6})-(?:home|mine|scan)-`)

// arrivals is when each login to the home star began, in Unix milliseconds.
func (b *Backfill) arrivals() []int64 {
	var times []int64
	folders, _ := filepath.Glob(filepath.Join(b.recordings, "session-*"))
	for _, folder := range folders {
		if found := homeLogin.FindStringSubmatch(filepath.Base(folder)); found != nil {
			if when, err := time.Parse(sessionTime, found[1]); err == nil {
				times = append(times, when.UnixMilli())
			}
		}
	}
	slices.Sort(times)
	return times
}

// estimatePoints is credits and hydrogen from each login's end to the next login: each hourly payment adds the income up
// to the storage, and leaves a store already over it alone. A point at the login's end joins the estimate to what was
// seen. The time since the last login waits for the next.
func (b *Backfill) estimatePoints(add func(string) error) error {
	const hour = int64(3600 * 1000)
	starts := b.arrivals()
	pay := func(stored, income, most num) num {
		if stored.f >= most.f {
			return stored
		}
		if paid := stored.plus(income); paid.f < most.f {
			return paid
		}
		return most
	}
	for path, end := range b.endings {
		next, _ := slices.BinarySearch(starts, end.at+1)
		if next == len(starts) || end.until == starts[next] {
			continue
		}
		credits, hydrogen := end.player.Credits, end.player.Hydrogen
		send := func(at int64) error {
			return errors.Join(add(fmt.Sprintf("hades_player_credits %s %d", credits, at)), add(fmt.Sprintf("hades_player_hydrogen %s %d", hydrogen, at)))
		}
		if err := send(end.at); err != nil {
			return err
		}
		for due := end.at + int64(min(max(end.player.NextIncome.f, 0), 3600)*1000); due < starts[next]; due += hour {
			credits = pay(credits, end.player.CreditsPerHour, end.player.CreditCap)
			hydrogen = pay(hydrogen, end.player.HydrogenPerHour, end.player.HydrogenCap)
			if err := send(due); err != nil {
				return err
			}
		}
		end.until = starts[next]
		b.endings[path] = end
	}
	return nil
}

// flarePoints is a flare-up's totals at every minute one changed. since: when each flare-up before ended, by key.
func flarePoints(path string, since map[string]float64, add func(string) error) error {
	f := readJSON[flare](path)
	if f == nil {
		return nil
	}
	f.Since = since[f.Key]
	for _, moment := range f.moments() {
		out := newExposition()
		f.metrics(out, moment)
		if err := addAll(out, int64(moment*1000), add); err != nil {
			return err
		}
	}
	return nil
}

// logHistory gives a point for each series a log line changes, at that line's time.
type logHistory struct {
	totals   *logTotals
	previous map[string]string
}

func newLogHistory(path string) logHistory {
	return logHistory{newLogTotals(path), map[string]string{}}
}

func (h *logHistory) points(add func(string) error) error {
	if now, ok := stampOf(h.totals.path); ok && now.size < h.totals.offset {
		*h = newLogHistory(h.totals.path)
	}
	var failed error
	err := h.totals.update(func() {
		if failed != nil {
			return
		}
		out := newExposition()
		h.totals.metrics(out, float64(h.totals.last))
		at := h.totals.last * 1000
		for _, sample := range out.samples() {
			space := strings.LastIndexByte(sample, ' ')
			key, value := sample[:space], sample[space+1:]
			before, known := h.previous[key]
			if before == value {
				continue
			}
			// The old value held until this line. A point 1 ms before it puts the step inside the chart's bucket, as a
			// scrape would, where increase_prometheus can see it.
			if known {
				failed = add(fmt.Sprintf("%s %s %d", key, before, at-1))
			}
			h.previous[key] = value
			failed = errors.Join(failed, add(fmt.Sprintf("%s %d", sample, at)))
		}
	})
	return errors.Join(err, failed)
}

// The labels the scrape gives the exporter's series (metrics/scrape.yml), so the points join them.
const scrapeLabels = "extra_label=job%3Dhades-home&extra_label=instance%3Dexporter%3A9470"

// VictoriaMetrics imports points over its HTTP API.
type VictoriaMetrics struct {
	URL    string
	Client *http.Client
	batch  map[string][]string
}

// batchSize is the lines per request.
const batchSize = 5000

// Add implements Store.
func (v *VictoriaMetrics) Add(ctx context.Context, filled, point string) error {
	if v.batch == nil {
		v.batch = map[string][]string{}
	}
	v.batch[filled] = append(v.batch[filled], point)
	if len(v.batch[filled]) < batchSize {
		return nil
	}
	return v.send(ctx, filled)
}

// Finish implements Store. VictoriaMetrics caches query results for past times and does not drop them when older points
// arrive, so it is told to.
func (v *VictoriaMetrics) Finish(ctx context.Context) error {
	for filled := range v.batch {
		if err := v.send(ctx, filled); err != nil {
			return err
		}
	}
	return v.request(ctx, http.MethodGet, "/internal/resetRollupResultCache", "")
}

func (v *VictoriaMetrics) send(ctx context.Context, filled string) error {
	lines := v.batch[filled]
	v.batch[filled] = nil
	if len(lines) == 0 {
		return nil
	}
	path := "/api/v1/import/prometheus?" + scrapeLabels
	if filled != "" {
		path += "&extra_label=" + url.QueryEscape("filled="+filled)
	}
	return v.request(ctx, http.MethodPost, path, strings.Join(lines, "\n")+"\n")
}

func (v *VictoriaMetrics) request(ctx context.Context, method, path, body string) error {
	request, err := http.NewRequestWithContext(ctx, method, v.URL+path, strings.NewReader(body))
	if err != nil {
		return err
	}
	answer, err := v.Client.Do(request)
	if err != nil {
		return err
	}
	defer answer.Body.Close() //nolint:errcheck // nothing is lost
	if answer.StatusCode/100 != 2 {
		text, _ := io.ReadAll(io.LimitReader(answer.Body, 500))
		return fmt.Errorf("VictoriaMetrics answered %s: %s", answer.Status, text)
	}
	return nil
}

// Printer writes the points instead of storing them, what filled one in at its start.
type Printer struct{ To io.Writer }

// Add implements Store.
func (p Printer) Add(_ context.Context, filled, point string) error {
	if filled != "" {
		filled += " "
	}
	_, err := fmt.Fprintln(p.To, filled+point)
	return err
}

// Finish implements Store.
func (Printer) Finish(context.Context) error { return nil }

// Every runs the backfill now and then this far apart until the context ends. A run that fails, such as while
// VictoriaMetrics is down, is logged and made up for by the next.
func (b *Backfill) Every(ctx context.Context, store func() Store, interval time.Duration) {
	for {
		report, err := b.Run(ctx, store())
		if ctx.Err() != nil {
			return
		}
		if err != nil {
			log.Printf("backfill failed, trying again in %s: %v", interval, err)
		} else {
			log.Printf("backfill: %s", report)
		}
		select {
		case <-ctx.Done():
			return
		case <-time.After(interval):
		}
	}
}
