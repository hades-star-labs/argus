package viewer

import (
	"bufio"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func serve(t *testing.T) (server *httptest.Server, out string, forced *[]string) {
	t.Helper()
	folder, out := t.TempDir(), t.TempDir()
	write(t, filepath.Join(folder, "home.html"), "<!doctype html><title>Home Star</title>")
	write(t, filepath.Join(folder, "art", "play.png"), "\x89PNG")
	forced = new([]string)
	pilot := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		body, _ := io.ReadAll(r.Body)
		*forced = append(*forced, string(body))
		w.WriteHeader(http.StatusAccepted)
		_, _ = w.Write([]byte(`{"note": "logging in now"}`))
	})
	server = httptest.NewServer(Handler{Folder: folder, Out: out, Force: pilot})
	t.Cleanup(server.Close)
	return server, out, forced
}

func write(t *testing.T, file, text string) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(file), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(file, []byte(text), 0o644); err != nil {
		t.Fatal(err)
	}
}

type answer struct {
	StatusCode int
	Header     http.Header
}

func get(t *testing.T, url string) (answer, string) {
	t.Helper()
	response, err := http.Get(url) //nolint:gosec,noctx // the test's own server
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = response.Body.Close() }()
	body, _ := io.ReadAll(response.Body)
	return answer{response.StatusCode, response.Header}, string(body)
}

// The viewer's page and its live document, 204 once the page has it, as the pilot's viewer answered.
func TestThePageAndTheLiveDocumentAnswer(t *testing.T) {
	server, out, _ := serve(t)
	if _, body := get(t, server.URL+"/"); !strings.Contains(body, "Home Star") {
		t.Errorf("the page is %q", body)
	}
	if response, _ := get(t, server.URL+"/art/play.png"); response.StatusCode != http.StatusOK ||
		response.Header.Get("Content-Type") != "image/png" {
		t.Errorf("a picture answers %d %s", response.StatusCode, response.Header.Get("Content-Type"))
	}
	if response, _ := get(t, server.URL+"/art/..%2Fhome.png"); response.StatusCode != http.StatusNotFound {
		t.Errorf("a name leaving the art folder answers %d", response.StatusCode)
	}
	if response, _ := get(t, server.URL+"/viewer.js"); response.StatusCode != http.StatusNotFound {
		t.Errorf("a known file that is missing answers %d", response.StatusCode)
	}
	if response, _ := get(t, server.URL+"/elsewhere"); response.StatusCode != http.StatusNotFound {
		t.Errorf("an unknown path answers %d", response.StatusCode)
	}
	if _, body := get(t, server.URL+"/api/home"); body != "{\n  \"none\": true\n}" {
		t.Errorf("before there is a document: %q", body)
	}
	write(t, filepath.Join(out, "live", "home.json"), `{"live":true}`)
	home, body := get(t, server.URL+"/api/home")
	mtime := home.Header.Get("X-Home-Mtime")
	if home.StatusCode != http.StatusOK || body != `{"live":true}` || home.Header.Get("X-Home-File") != "home.json" ||
		home.Header.Get("Cache-Control") != "no-store" || mtime == "" {
		t.Errorf("the live document: %d %q %v", home.StatusCode, body, home.Header)
	}
	if again, _ := get(t, server.URL+"/api/home?file=home.json&mtime="+mtime); again.StatusCode != http.StatusNoContent {
		t.Errorf("a page that has it is answered %d", again.StatusCode)
	}
}

// The Quantum Star's live document is answered as the home star's is.
func TestTheQuantumStarsDocumentAnswers(t *testing.T) {
	server, out, _ := serve(t)
	if _, body := get(t, server.URL+"/api/qs"); body != "{\n  \"none\": true\n}" {
		t.Errorf("before there is a document: %q", body)
	}
	write(t, filepath.Join(out, "live", "qs-view.json"), `{"live":true,"replay":{}}`)
	qs, body := get(t, server.URL+"/api/qs")
	if qs.StatusCode != http.StatusOK || body != `{"live":true,"replay":{}}` || qs.Header.Get("X-Home-File") != "qs-view.json" {
		t.Errorf("the Quantum Star's document: %d %q %v", qs.StatusCode, body, qs.Header)
	}
	if again, _ := get(t, server.URL+"/api/qs?file=qs-view.json&mtime="+qs.Header.Get("X-Home-Mtime")); again.StatusCode != http.StatusNoContent {
		t.Errorf("a page that has it is answered %d", again.StatusCode)
	}
}

// The Quantum Star watch's minute document and the service's heartbeat are answered the same way, for the panels.
func TestTheWatchsAndTheServicesDocumentsAnswer(t *testing.T) {
	server, out, _ := serve(t)
	for path, name := range map[string]string{"/api/qs-state": "qs.json", "/api/service": "service.json"} {
		if _, body := get(t, server.URL+path); body != "{\n  \"none\": true\n}" {
			t.Fatalf("%s before the document: %q", path, body)
		}
		write(t, filepath.Join(out, "live", name), `{"updated":1}`)
		answer, body := get(t, server.URL+path)
		if answer.StatusCode != http.StatusOK || body != `{"updated":1}` || answer.Header.Get("X-Home-File") != name {
			t.Fatalf("%s: %d %q %q", path, answer.StatusCode, body, answer.Header.Get("X-Home-File"))
		}
	}
}

// The overlay's buttons go to the pilot, whose answer comes back as it gave it.
func TestTheButtonsAreThePilotsToAnswer(t *testing.T) {
	server, _, forced := serve(t)
	response, err := http.Post(server.URL+"/api/force", "application/json", strings.NewReader(`{"action":"shipments"}`)) //nolint:noctx // test
	if err != nil {
		t.Fatal(err)
	}
	body, _ := io.ReadAll(response.Body)
	_ = response.Body.Close()
	if response.StatusCode != http.StatusAccepted || !strings.Contains(string(body), "logging in now") {
		t.Errorf("the pilot's answer came back as %d %q", response.StatusCode, body)
	}
	if len(*forced) != 1 || (*forced)[0] != `{"action":"shipments"}` {
		t.Errorf("the pilot was asked %q", *forced)
	}
}

// The star switch goes to the service as the buttons do.
func TestTheStarSwitchIsTheServicesToAnswer(t *testing.T) {
	server, _, forced := serve(t)
	response, err := http.Post(server.URL+"/api/star", "application/json", strings.NewReader(`{"star":"quantum"}`)) //nolint:noctx // test
	if err != nil {
		t.Fatal(err)
	}
	_ = response.Body.Close()
	if len(*forced) != 1 || (*forced)[0] != `{"star":"quantum"}` {
		t.Errorf("the service was asked %q", *forced)
	}
}

// A POST with no length is refused (411) and does nothing.
func TestAPostWithNoLengthIsRefused(t *testing.T) {
	server, _, forced := serve(t)
	connection, err := net.DialTimeout("tcp", strings.TrimPrefix(server.URL, "http://"), 5*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = connection.Close() }()
	_, _ = connection.Write([]byte("POST /api/force HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n"))
	status, _ := bufio.NewReader(connection).ReadString('\n')
	if !strings.HasPrefix(status, "HTTP/1.1 411") {
		t.Errorf("answered %q", status)
	}
	if len(*forced) != 0 {
		t.Errorf("the pilot was asked %q", *forced)
	}
}

func TestTicksAreDotNets(t *testing.T) {
	if got := Ticks(time.Date(2026, 12, 19, 0, 0, 0, 0, time.UTC)); got != 639_332_352_000_000_000 {
		t.Errorf("ticks %d", got)
	}
}
