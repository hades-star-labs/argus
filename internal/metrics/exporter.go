package metrics

import (
	"io"
	"log"
	"math"
	"net/http"
	"path/filepath"
	"sync"
	"time"
)

// homeFreshSeconds is how long live/home.json counts as current; the pilot writes it every second while in the star.
const homeFreshSeconds = 15

// Exporter serves the metrics as they are now, from the pilot's live files, log and recordings. The star's own series
// are served only while somebody is logged in: the server does not tick the star otherwise, so a chart shows a gap.
type Exporter struct {
	recordings string
	// now is the time described, the present unless a test or a comparison fixes it.
	now func() time.Time

	mu       sync.Mutex
	limits   asteroidLimits
	log      *logTotals
	sessions sessions
	forecast forecast
}

// NewExporter reads the recordings in a folder. A nil now is the present.
func NewExporter(recordings string, now func() time.Time) *Exporter {
	if now == nil {
		now = time.Now
	}
	return &Exporter{
		recordings: recordings, now: now,
		limits: asteroidLimits{recordings: recordings}, log: newLogTotals(filepath.Join(recordings, "watcher.log")),
		sessions: sessions{recordings: recordings}, forecast: forecast{recordings: recordings},
	}
}

// Text is the metrics in Prometheus's text format.
func (e *Exporter) Text() (string, error) {
	e.mu.Lock()
	defer e.mu.Unlock()
	began := time.Now()
	out := newExposition()
	home := readJSON[document](filepath.Join(e.recordings, "live", "home.json"))
	now := seconds(e.now())
	live := false
	if home != nil {
		live = home.Live && home.Home != nil && now-home.Updated.f/1000 < homeFreshSeconds
	}
	out.gauge("hades_home_live", "1 while the pilot is in the home star and its live file is fresh", flag(live))
	if home != nil {
		out.gauge("hades_home_file_age_seconds", "Seconds since the pilot last wrote its live file", tenths(now-home.Updated.f/1000))
	}
	if live {
		starMetrics(out, home, e.limits.get(), now)
	}
	service := readJSON[serviceState](filepath.Join(e.recordings, "live", "service.json"))
	now = seconds(e.now())
	serviceMetrics(out, service, now)
	alertMetrics(out, home, service, now)
	steeringMetrics(out, service, home, now)
	if err := e.log.update(nil); err != nil {
		return "", err
	}
	e.log.metrics(out, now)
	sessionMetrics(out, e.sessions.all())
	e.forecast.metrics(out, now)
	quantumLive(out, readJSON[liveStar](filepath.Join(e.recordings, "live", "qs.json")), now)
	for _, path := range flareFiles(e.recordings) {
		if f := readJSON[flare](path); f != nil && f.End.f+currentAfterEnd > now {
			f.metrics(out, math.Inf(1))
		}
	}
	out.gauge("hades_exporter_seconds", "Seconds the metrics took to work out", fraction(time.Since(began).Seconds()))
	return out.text(), nil
}

func (e *Exporter) ServeHTTP(w http.ResponseWriter, _ *http.Request) {
	text, err := e.Text()
	if err != nil {
		log.Printf("metrics: %v", err)
		http.Error(w, "the recordings could not be read", http.StatusInternalServerError)
		return
	}
	w.Header().Set("Content-Type", "text/plain; version=0.0.4; charset=utf-8")
	_, _ = io.WriteString(w, text)
}
