package metrics

import (
	"compress/gzip"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

const account1 = `{"credits": 900, "creditCap": 1000, "hydrogen": 50, "hydrogenCap": 400, "creditsPerHour": 60, "hydrogenPerHour": 100, "nextIncomeSeconds": 600}`

func login(t *testing.T, recordings, name string, ended int64, player string) {
	t.Helper()
	write(t, filepath.Join(recordings, name, "index.tsv"))
	if ended != 0 {
		write(t, filepath.Join(recordings, name, "home-1.json"), fmt.Sprintf(`{"updated": %d, "home": {"player": %s}}`, ended, player))
	}
}

func runBackfill(t *testing.T, b *Backfill) *kept {
	t.Helper()
	store := &kept{}
	if _, err := b.Run(t.Context(), store); err != nil {
		t.Fatal(err)
	}
	return store
}

func TestCreditsAndHydrogenAreEstimatedAtEachHourlyPaymentUntilTheNextLogin(t *testing.T) {
	recordings, start := t.TempDir(), unixMilli(t, "2026-11-18 00:00:00")
	login(t, recordings, "session-20261118-000000-mine-1", start, account1)
	login(t, recordings, "session-20261118-030000-mine-2", 0, "")
	login(t, recordings, "session-20261118-020000-1", 0, "")
	store := runBackfill(t, NewBackfill(recordings))
	// The login's end, then payments at 10, 70 and 130 minutes; credits stop at the storage, and the Quantum Star
	// recorder's login at 2:00 does not end the estimate.
	minute := int64(60 * 1000)
	for resource, values := range map[string][4]int{"credits": {900, 960, 1000, 1000}, "hydrogen": {50, 150, 250, 350}} {
		var want []string
		for i, at := range []int64{0, 10, 70, 130} {
			want = append(want, fmt.Sprintf("estimate hades_player_%s %d %d", resource, values[i], start+at*minute))
		}
		if got := store.with("estimate hades_player_" + resource + " "); !slices.Equal(got, want) {
			t.Errorf("got %q\nwant %q", got, want)
		}
	}
}

func TestAStoreOverItsStorageIsLeftAlone(t *testing.T) {
	recordings := t.TempDir()
	login(t, recordings, "session-20261118-000000-mine-1", unixMilli(t, "2026-11-18 00:00:00"),
		`{"credits": 1200, "creditCap": 1000, "hydrogen": 0, "hydrogenCap": 0, "creditsPerHour": 60, "hydrogenPerHour": 0, "nextIncomeSeconds": 0}`)
	login(t, recordings, "session-20261118-020000-mine-2", 0, "")
	got := runBackfill(t, NewBackfill(recordings)).with("estimate hades_player_credits ")
	for _, point := range got {
		if strings.Fields(point)[2] != "1200" {
			t.Error(point)
		}
	}
	if len(got) < 2 {
		t.Errorf("%q", got)
	}
}

func TestTheTimeSinceTheLastLoginWaitsForTheNext(t *testing.T) {
	recordings := t.TempDir()
	login(t, recordings, "session-20261118-000000-mine-1", unixMilli(t, "2026-11-18 00:00:00"), account1)
	if got := runBackfill(t, NewBackfill(recordings)).with("estimate"); len(got) != 0 {
		t.Errorf("%q", got)
	}
}

func TestAChangeIsPrecededByTheOldValueOneMillisecondEarlier(t *testing.T) {
	recordings := t.TempDir()
	write(t, filepath.Join(recordings, "watcher.log"),
		"2026-11-14 03:00:00Z logged in",
		"2026-11-14 03:01:00Z as planned", // changes nothing, so adds nothing
		"2026-11-14 03:15:12Z LOCAL: a plan over its time",
		"2026-11-14 03:16:35Z LOCAL: planned shipments gone")
	const series = "hades_watcher_local_issues_total"
	second, third := unixMilli(t, "2026-11-14 03:15:12"), unixMilli(t, "2026-11-14 03:16:35")
	want := []string{
		fmt.Sprintf("%s 0 %d", series, unixMilli(t, "2026-11-14 03:00:00")),
		fmt.Sprintf("%s 0 %d", series, second-1), fmt.Sprintf("%s 1 %d", series, second),
		fmt.Sprintf("%s 1 %d", series, third-1), fmt.Sprintf("%s 2 %d", series, third),
	}
	if got := runBackfill(t, NewBackfill(recordings)).with(series); !slices.Equal(got, want) {
		t.Errorf("got %q\nwant %q", got, want)
	}
}

func TestTheStarThroughATimeAwayIsFilledIn(t *testing.T) {
	recordings := t.TempDir()
	path := filepath.Join(recordings, "session-20261118-000000-mine-1", "fastforward-5-1.json.gz")
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		t.Fatal(err)
	}
	file, err := os.Create(path)
	if err != nil {
		t.Fatal(err)
	}
	packed := gzip.NewWriter(file)
	if _, err := io.WriteString(packed, `{"sectors": [], "states": [{"at": 1000500, "home": {"counter": 7}}, {"at": 2000500, "home": {"counter": 9}}]}`); err != nil {
		t.Fatal(err)
	}
	if err := errors.Join(packed.Close(), file.Close()); err != nil {
		t.Fatal(err)
	}
	got := runBackfill(t, NewBackfill(recordings)).with("fast-forward hades_home_counter ")
	if want := []string{"fast-forward hades_home_counter 7 1000500", "fast-forward hades_home_counter 9 2000500"}; !slices.Equal(got, want) {
		t.Errorf("got %q\nwant %q", got, want)
	}
}

func TestARunSendsOnlyWhatIsNewUnlessTheOneBeforeFailed(t *testing.T) {
	recordings := t.TempDir()
	login(t, recordings, "session-20261118-000000-mine-1", unixMilli(t, "2026-11-18 00:30:00"), account1)
	write(t, filepath.Join(recordings, "watcher.log"), "2026-11-14 03:00:00Z logged in")
	b := NewBackfill(recordings)
	first := len(runBackfill(t, b).points)
	if again := runBackfill(t, b).points; first == 0 || len(again) != 0 {
		t.Errorf("%d points, then %d", first, len(again))
	}
	login(t, recordings, "session-20261119-000000-mine-2", unixMilli(t, "2026-11-19 00:30:00"), account1)
	if _, err := b.Run(t.Context(), &kept{fail: errors.New("down")}); err == nil {
		t.Fatal("a failing store gave no error")
	}
	if all := runBackfill(t, b).points; len(all) <= first {
		t.Errorf("%d points after a failure, want everything", len(all))
	}
}

func TestVictoriaMetricsTakesPointsInBatchesWithTheirLabels(t *testing.T) {
	lines := map[string]int{}
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		lines[r.URL.Path+" "+strings.Join(r.URL.Query()["extra_label"], " ")] += strings.Count(string(body), "\n")
		w.WriteHeader(http.StatusNoContent)
	}))
	defer server.Close()
	store := &VictoriaMetrics{URL: server.URL, Client: server.Client()}
	for range batchSize + 1 {
		if err := store.Add(t.Context(), estimate, "x 1 1"); err != nil {
			t.Fatal(err)
		}
	}
	if err := errors.Join(store.Add(t.Context(), seen, "x 1 1"), store.Finish(t.Context())); err != nil {
		t.Fatal(err)
	}
	const labels = "/api/v1/import/prometheus job=hades-home instance=exporter:9470"
	if lines[labels] != 1 || lines[labels+" filled=estimate"] != batchSize+1 {
		t.Errorf("%v", lines)
	}
}
