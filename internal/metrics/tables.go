package metrics

import (
	"bufio"
	"encoding/csv"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

// asteroidLimits gives each sector type's most asteroids, from the newest data tables the pilot kept, read again when
// they change.
type asteroidLimits struct {
	recordings string
	source     string
	stamp      stamp
	limits     map[string]int
}

func (a *asteroidLimits) get() map[string]int {
	tables, _ := filepath.Glob(filepath.Join(a.recordings, "tables", "*", "csv", "yellow_star_sectors.csv"))
	newest, when := "", stamp{}
	for _, path := range tables {
		if s, ok := stampOf(path); ok && (newest == "" || !s.modified.Before(when.modified)) {
			newest, when = path, s
		}
	}
	if newest == "" {
		return nil
	}
	if newest != a.source || when != a.stamp {
		if limits, err := readLimits(newest); err == nil {
			a.source, a.stamp, a.limits = newest, when, limits
		}
	}
	return a.limits
}

func readLimits(path string) (map[string]int, error) {
	file, err := os.Open(path) //nolint:gosec // found in the recordings folder
	if err != nil {
		return nil, err
	}
	defer file.Close() //nolint:errcheck // only read
	reader := csv.NewReader(file)
	reader.FieldsPerRecord = -1
	rows, err := reader.ReadAll()
	if err != nil || len(rows) == 0 {
		return nil, err
	}
	name, most := slices.Index(rows[0], "Name"), slices.Index(rows[0], "AsteroidsMax")
	limits := map[string]int{}
	for _, row := range rows[1:] {
		if name >= 0 && most >= 0 && len(row) > max(name, most) && row[name] != "" {
			limits[row[name]] = atoi(row[most])
		}
	}
	return limits, nil
}

// forecast is the full-planet test's forecast (fulltest/forecast.txt): for each login window, the counter the pilot
// should see under each rule. It is served only while a window runs, so each rule's line draws beside the live counter.
// Under "full planets skip" the server ends the login soon after a full planet's firing, and that line ends there.
type forecast struct {
	recordings string
	stamp      stamp
	windows    []window
}

type window struct {
	name, date        string // date is month-day
	loaded, end       float64
	skipEnds          num
	started           bool
	rolling, skipping int
	rolls             []roll
}

type roll struct {
	at   float64
	step int
}

var (
	forecastWindow  = regexp.MustCompile(`^-- Window (\w+): (\d\d-\d\d) (\d\d:\d\d:\d\d) to (\d\d:\d\d:\d\d)Z, the star loaded at (\d\d:\d\d:[\d.]+)Z`)
	forecastAfter   = regexp.MustCompile(`^after the fast-forward:\s+H1 (\d+), H2 (\d+)`)
	forecastRoll    = regexp.MustCompile(`^\s+(\d\d-\d\d) (\d\d:\d\d:[\d.]+)Z \(subtick \d+\): .*counter (\d+) -> (\d+)`)
	forecastLogout  = regexp.MustCompile(`the H2 server's logout is about (\d\d:\d\d:\d\d)Z`)
	forecastWritten = regexp.MustCompile(`written (\d{4})-`)
)

func (f *forecast) load() {
	path := filepath.Join(f.recordings, "fulltest", "forecast.txt")
	now, ok := stampOf(path)
	if !ok {
		f.windows = nil
		return
	}
	if now == f.stamp {
		return
	}
	file, err := os.Open(path) //nolint:gosec // a fixed name in the recordings folder
	if err != nil {
		return
	}
	defer file.Close() //nolint:errcheck // only read
	f.stamp, f.windows = now, nil
	year := strconv.Itoa(time.Now().UTC().Year())
	at := func(date, clock string) float64 {
		when, _ := time.Parse("2006-01-02 15:04:05", year+"-"+date+" "+clock) // a fraction after the seconds is read too
		return seconds(when)
	}
	inWindow := false
	for lines := bufio.NewScanner(file); lines.Scan(); {
		line := lines.Text()
		if found := forecastWritten.FindStringSubmatch(line); found != nil {
			year = found[1]
		}
		if found := forecastWindow.FindStringSubmatch(line); found != nil {
			f.windows = append(f.windows, window{name: found[1], date: found[2], end: at(found[2], found[4]), loaded: at(found[2], found[5])})
			inWindow = true
		} else if strings.HasPrefix(line, "-- ") {
			inWindow = false
		}
		if !inWindow {
			continue
		}
		w := &f.windows[len(f.windows)-1]
		if found := forecastAfter.FindStringSubmatch(line); found != nil {
			w.started, w.rolling, w.skipping = true, atoi(found[1]), atoi(found[2])
		} else if found := forecastRoll.FindStringSubmatch(line); found != nil {
			w.rolls = append(w.rolls, roll{at(found[1], found[2]), atoi(found[4]) - atoi(found[3])})
		} else if found := forecastLogout.FindStringSubmatch(line); found != nil {
			w.skipEnds = fraction(at(w.date, found[1]))
		}
	}
}

func (f *forecast) metrics(out *exposition, now float64) {
	f.load()
	for _, w := range f.windows {
		if !w.started || now < w.loaded || now >= w.end {
			continue
		}
		rolled := 0
		for _, r := range w.rolls {
			if r.at <= now {
				rolled += r.step
			}
		}
		add := func(rule string, counter int) {
			out.gauge("hades_forecast_counter", "The counter the full-planet test's forecast expects now, by rule",
				integer(counter+rolled), "rule", rule, "window", w.name)
		}
		add("full planets roll", w.rolling)
		if !w.skipEnds.present() || now < w.skipEnds.f {
			add("full planets skip", w.skipping)
		}
	}
}
