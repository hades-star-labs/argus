package api

import (
	"context"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/hades-star-labs/argus/internal/api/oas"
)

// statusText is a status as the pilot writes one: indented, times with seven decimals, nothing left out but what is
// unset.
const statusText = `{
  "activity": "scanning hex 28",
  "inGame": true,
  "holding": false,
  "duties": {"mining": true, "shipments": true, "drones": true, "research": true, "reserve": 2},
  "flare": {"start": "2026-12-28T10:58:44.196181Z", "end": "2026-12-29T10:58:44.196181Z", "readAt": null, "prep": false},
  "scan": {
    "settings": {"hex": 28, "wait": 2880, "maxCrystals": 0, "counter": 481770315, "face": true, "smile": true,
                 "allowPlanetArtifacts": false, "mining": true, "dryRun": false, "toward": ["26"]},
    "started": false,
    "planned": "SL4_2, no planet",
    "finishAt": "2026-12-21T09:39:10.6533389Z",
    "nextRollAt": "2026-12-18T22:09:13.253339Z",
    "rollsLeft": 1134
  },
  "log": ["one", "two"]
}`

type asked struct{ method, path, body string }

// pilot stands in for the pilot's API: its answers by method and path, and what it was asked.
func pilot(t *testing.T, answers map[string]func() (int, string)) (*httptest.Server, *[]asked) {
	t.Helper()
	seen := new([]asked)
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		*seen = append(*seen, asked{r.Method, r.URL.RequestURI(), string(body)})
		answer, ok := answers[r.Method+" "+r.URL.Path]
		status, text := http.StatusNotFound, `{"error": "no `+r.Method+" "+r.URL.Path+`"}`
		if ok {
			status, text = answer()
		}
		w.Header().Set("Content-Type", "application/json")
		w.WriteHeader(status)
		_, _ = io.WriteString(w, text)
	}))
	t.Cleanup(server.Close)
	return server, seen
}

func service(t *testing.T, pilotURL string) *httptest.Server {
	t.Helper()
	handler, err := NewServer(pilotURL, &http.Client{Timeout: 5 * time.Second}, nil)
	if err != nil {
		t.Fatal(err)
	}
	server := httptest.NewServer(handler)
	t.Cleanup(server.Close)
	return server
}

func send(t *testing.T, method, url, body string) (int, map[string]any) {
	t.Helper()
	request, err := http.NewRequestWithContext(context.Background(), method, url, strings.NewReader(body))
	if err != nil {
		t.Fatal(err)
	}
	if body != "" {
		request.Header.Set("Content-Type", "application/json")
	}
	response, err := http.DefaultClient.Do(request)
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = response.Body.Close() }()
	var answer map[string]any
	text, _ := io.ReadAll(response.Body)
	if len(text) > 0 {
		if err := json.Unmarshal(text, &answer); err != nil {
			t.Fatalf("%s %s answered %q", method, url, text)
		}
	}
	return response.StatusCode, answer
}

func TestTheStatusComesThroughWhole(t *testing.T) {
	stand, _ := pilot(t, map[string]func() (int, string){"GET /api/status": func() (int, string) { return 200, statusText }})
	code, answer := send(t, http.MethodGet, service(t, stand.URL).URL+"/api/status", "")
	if code != http.StatusOK {
		t.Fatalf("answered %d %v", code, answer)
	}
	var want map[string]any
	if err := json.Unmarshal([]byte(statusText), &want); err != nil {
		t.Fatal(err)
	}
	// Times come back as the same instants; the rest as given.
	for _, path := range [][]string{{"flare", "start"}, {"scan", "finishAt"}, {"scan", "nextRollAt"}} {
		got, wanted := at(answer, path), at(want, path)
		g, _ := time.Parse(time.RFC3339Nano, got.(string))
		w, _ := time.Parse(time.RFC3339Nano, wanted.(string))
		if !g.Equal(w) {
			t.Errorf("%v: %v, not %v", path, got, wanted)
		}
		set(answer, path, wanted)
	}
	gotText, _ := json.Marshal(answer)
	wantText, _ := json.Marshal(want)
	if string(gotText) != string(wantText) {
		t.Errorf("the status changed on the way:\n got %s\nwant %s", gotText, wantText)
	}
}

func at(m map[string]any, path []string) any {
	for _, key := range path[:len(path)-1] {
		m = m[key].(map[string]any)
	}
	return m[path[len(path)-1]]
}

func set(m map[string]any, path []string, value any) {
	for _, key := range path[:len(path)-1] {
		m = m[key].(map[string]any)
	}
	m[path[len(path)-1]] = value
}

// The pilot's refusals come back with its status and words; what was asked reaches it as asked.
func TestThePilotsAnswersComeBackAsItGaveThem(t *testing.T) {
	stand, seen := pilot(t, map[string]func() (int, string){
		"POST /api/scan":         func() (int, string) { return 409, `{"error": "a scan of hex 28 is asked for already"}` },
		"DELETE /api/scan":       func() (int, string) { return 404, `{"error": "no scan is asked for"}` },
		"POST /api/pause":        func() (int, string) { return 200, `{"pausedUntil": "2026-12-19T10:00:00Z", "endsEarly": true}` },
		"POST /api/force":        func() (int, string) { return 400, `{"error": "the action is mining, shipments or artifacts"}` },
		"POST /api/update-ready": func() (int, string) { return 200, `{"ready": false, "reason": "a run is flying"}` },
		"GET /api/log":           func() (int, string) { return 200, `{"last": 9, "lines": ["a", "b"]}` },
		"POST /api/duties":       func() (int, string) { return 500, `{"error": "the request body is not a JSON object"}` },
	})
	api := service(t, stand.URL).URL
	cases := []struct {
		method, path, body string
		code               int
		key, value         string
	}{
		{"POST", "/api/scan", `{"hex": 27}`, 409, "error", "a scan of hex 28 is asked for already"},
		{"DELETE", "/api/scan", "", 404, "error", "no scan is asked for"},
		{"POST", "/api/force", `{"action": "dance"}`, 400, "error", "the action is mining, shipments or artifacts"},
		{"POST", "/api/update-ready", "", 200, "reason", "a run is flying"},
		{"POST", "/api/duties", `{"mining": false}`, 500, "error", "the request body is not a JSON object"},
	}
	for _, c := range cases {
		code, answer := send(t, c.method, api+c.path, c.body)
		if code != c.code || answer[c.key] != c.value {
			t.Errorf("%s %s: %d %v", c.method, c.path, code, answer)
		}
	}
	if code, answer := send(t, "POST", api+"/api/pause", `{"minutes": 30}`); code != 200 || answer["endsEarly"] != true {
		t.Errorf("pause: %d %v", code, answer)
	}
	if code, answer := send(t, "GET", api+"/api/log?since=7", ""); code != 200 || answer["last"] != float64(9) {
		t.Errorf("log: %d %v", code, answer)
	}
	for _, a := range *seen {
		switch a.method + " " + a.path {
		case "POST /api/scan":
			if !strings.Contains(a.body, `"hex":27`) {
				t.Errorf("the scan reached the pilot as %q", a.body)
			}
		case "GET /api/log?since=7", "POST /api/update-ready", "DELETE /api/scan":
		case "POST /api/duties":
			if a.body != `{"mining":false}` {
				t.Errorf("the duties reached the pilot as %q", a.body)
			}
		}
	}
	if len(*seen) != 7 {
		t.Errorf("the pilot was asked %d times: %v", len(*seen), *seen)
	}
}

// What the API does not describe is answered as the pilot answered it, without asking the pilot.
func TestAnUnknownRequestIsRefusedHere(t *testing.T) {
	stand, seen := pilot(t, nil)
	api := service(t, stand.URL).URL
	if code, answer := send(t, "GET", api+"/api/elsewhere", ""); code != 404 || answer["error"] != "no GET /api/elsewhere" {
		t.Errorf("an unknown path: %d %v", code, answer)
	}
	if code, answer := send(t, "PUT", api+"/api/status", "{}"); code != 404 || answer["error"] != "no PUT /api/status" {
		t.Errorf("an unknown method: %d %v", code, answer)
	}
	if code, answer := send(t, "POST", api+"/api/scan", `{"hex": "twenty"}`); code != 400 || answer["error"] == nil {
		t.Errorf("a body that does not decode: %d %v", code, answer)
	}
	if len(*seen) != 0 {
		t.Errorf("the pilot was asked %v", *seen)
	}
}

func TestAPilotThatDoesNotAnswerIsSaid(t *testing.T) {
	stand, _ := pilot(t, nil)
	stand.Close()
	code, answer := send(t, "GET", service(t, stand.URL).URL+"/api/status", "")
	if code != http.StatusBadGateway || !strings.HasPrefix(answer["error"].(string), "the pilot did not answer") {
		t.Errorf("answered %d %v", code, answer)
	}
}

// The generated client reads the pilot's status as the pilot writes it.
func TestTheClientReadsThePilotsStatus(t *testing.T) {
	stand, _ := pilot(t, map[string]func() (int, string){"GET /api/status": func() (int, string) { return 200, statusText }})
	client, err := oas.NewClient(stand.URL)
	if err != nil {
		t.Fatal(err)
	}
	status, err := client.GetStatus(context.Background())
	if err != nil {
		t.Fatal(err)
	}
	if status.Scan.Value.Settings.Hex != 28 || status.Scan.Value.Settings.Counter.Value != 481770315 ||
		!status.Flare.Value.ReadAt.Null {
		t.Errorf("read %+v", status)
	}
}

type linkStatus struct{ status *oas.Status }

func (l linkStatus) Status(context.Context) (*oas.Status, error) { return l.status, nil }

// With the control link, the status comes over it, and the pilot's own API is not asked.
func TestTheStatusComesOverTheLinkWhenThereIsOne(t *testing.T) {
	stand, seen := pilot(t, nil)
	handler, err := NewServer(stand.URL, &http.Client{Timeout: 5 * time.Second},
		linkStatus{&oas.Status{Activity: "over the link", Log: []string{}}})
	if err != nil {
		t.Fatal(err)
	}
	server := httptest.NewServer(handler)
	defer server.Close()
	if code, answer := send(t, "GET", server.URL+"/api/status", ""); code != 200 || answer["activity"] != "over the link" {
		t.Errorf("answered %d %v", code, answer)
	}
	if len(*seen) != 0 {
		t.Errorf("the pilot's API was asked %v", *seen)
	}
}
