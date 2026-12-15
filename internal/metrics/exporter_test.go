package metrics

import (
	"net/http/httptest"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestTheExporterServesTheRecordings(t *testing.T) {
	recordings, now := t.TempDir(), time.Unix(1797400000, 0)
	write(t, filepath.Join(recordings, "live", "home.json"), `{"live": true, "updated": 1797399990000, "home": {"counter": 7}}`)
	write(t, filepath.Join(recordings, "live", "service.json"), `{"updated": 1797399990, "inGame": true}`)
	write(t, filepath.Join(recordings, "session-20261118-000000-mine-1", "index.tsv"),
		"seconds\tsender\ttype\tclass\tbytes\tfile", "1.5\tserver\t1\tHello\t100\t1.bin", "2.25\tclient\t2\tLogin\t10\t(withheld)", "3\tblocked client\t3\tOther\t5\t")
	write(t, filepath.Join(recordings, "fulltest", "forecast.txt"), "written 2026-12-16", "-- Window A: 12-17 00:00:00 to 23:59:59Z, the star loaded at 00:00:10.5Z",
		"after the fast-forward: H1 100, H2 90", "  12-17 00:01:00.25Z (subtick 5): x counter 1 -> 3", "the H2 server's logout is about 02:00:00Z")
	exporter := NewExporter(recordings, func() time.Time { return now })
	get := func() string {
		answer := httptest.NewRecorder()
		exporter.ServeHTTP(answer, httptest.NewRequest("GET", "/metrics", nil))
		return answer.Body.String()
	}
	has := func(text string, lines ...string) {
		t.Helper()
		for _, line := range lines {
			if !strings.Contains(text, "\n"+line+"\n") {
				t.Errorf("no line %q in:\n%s", line, text)
			}
		}
	}
	has(get(), "hades_home_live 1", "hades_home_counter 7", "hades_service_up 1",
		`hades_session_seconds{watcher_job="mine"} 3.0`, `hades_session_withheld_messages{watcher_job="mine"} 1`,
		`hades_session_blocked_messages{watcher_job="mine"} 1`, `hades_session_bytes{watcher_job="mine",direction="server"} 100`)
	// Minutes later the live files are stale: the star's series stop. The forecast serves inside its window alone.
	now = time.Date(2026, 12, 17, 0, 2, 0, 0, time.UTC)
	text := get()
	has(text, "hades_home_live 0", "hades_service_up 0", `hades_forecast_counter{rule="full planets roll",window="A"} 102`,
		`hades_forecast_counter{rule="full planets skip",window="A"} 92`)
	if strings.Contains(text, "hades_home_counter") {
		t.Error("a stale star is served")
	}
	now = now.Add(3 * time.Hour)
	if text := get(); strings.Contains(text, "full planets skip") || !strings.Contains(text, "full planets roll") {
		t.Error("only the rule that skips ends at the logout")
	}
}
