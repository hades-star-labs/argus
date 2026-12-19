// Package viewer serves the star viewer: its page, scripts and art from the viewer folder, and the live documents
// the pilot and the service write. The overlay's buttons (POST /api/force and /api/order) and the star switch (POST
// /api/star) are passed to the service's API, which acts on them.
//
//	GET  /, /home.js, /home.css, /viewer.js, /viewer.css, /art.json, /font.ttf   the page's files
//	GET  /art/<name>.png, /planet/<name>.png, /tex/<name>.png                    its pictures
//	GET  /api/home[?file=&mtime=]   <out>/live/home.json: 204 when the page already has it, else the document with
//	                                X-Home-File and X-Home-Mtime; {"none": true} before there is one
//	GET  /api/qs[?file=&mtime=]     <out>/live/qs-view.json, the Quantum Star while the pilot is in it, the same way
//	GET  /api/qs-state[?file=&mtime=]  <out>/live/qs.json, the Quantum Star watch's minute document, the same way
//	GET  /api/service[?file=&mtime=]   <out>/live/service.json, the service's heartbeat, the same way
//	POST /api/force                 the pilot's own answer
//	POST /api/star                  the service's answer: the star the page shows, put in the game
//	POST /api/order                 the pilot's answer: a command clicked for, sent by the login under way
package viewer

import (
	"encoding/json"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
)

var files = map[string][2]string{
	"/":           {"home.html", "text/html"},
	"/home.js":    {"home.js", "text/javascript"},
	"/home.css":   {"home.css", "text/css"},
	"/viewer.js":  {"viewer.js", "text/javascript"},
	"/viewer.css": {"viewer.css", "text/css"},
	"/art.json":   {"art.json", "application/json"},
	"/font.ttf":   {"font.ttf", "font/ttf"},
}

var artName = regexp.MustCompile(`^[A-Za-z0-9 _().,'+-]+$`)

// Handler answers the viewer's requests. It is a plain handler, not a ServeMux, so a path is read as sent, percent
// signs undone, and never redirected to a cleaned one.
type Handler struct {
	Folder string       // the viewer's page and art
	Out    string       // the pilot's output folder, holding live/home.json
	Force  http.Handler // the service's API, for POST /api/force, /api/star and /api/order
}

func (h Handler) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	// A POST or PUT with no length that is not chunked is refused, and not acted on, as the pilot's listener does.
	if (r.Method == http.MethodPost || r.Method == http.MethodPut) && r.Header.Get("Content-Length") == "" &&
		len(r.TransferEncoding) == 0 {
		w.WriteHeader(http.StatusLengthRequired)
		return
	}
	path := r.URL.Path
	switch {
	case r.Method == http.MethodPost && (path == "/api/force" || path == "/api/star" || path == "/api/order"):
		h.Force.ServeHTTP(w, r)
	case path == "/api/home":
		h.live(w, r, "home.json")
	case path == "/api/qs":
		h.live(w, r, "qs-view.json")
	case path == "/api/qs-state":
		h.live(w, r, "qs.json")
	case path == "/api/service":
		h.live(w, r, "service.json")
	default:
		if known, ok := files[path]; ok {
			sendFile(w, filepath.Join(h.Folder, known[0]), known[1])
			return
		}
		for _, prefix := range []string{"/art/", "/planet/", "/tex/"} {
			if len(path) <= len(prefix)+4 || !strings.HasPrefix(path, prefix) || !strings.HasSuffix(path, ".png") {
				continue
			}
			name := path[len(prefix) : len(path)-4]
			if artName.MatchString(name) && !strings.Contains(name, "..") {
				sendFile(w, filepath.Join(h.Folder, strings.Trim(prefix, "/"), name+".png"), "image/png")
				return
			}
		}
		w.WriteHeader(http.StatusNotFound)
	}
}

func sendFile(w http.ResponseWriter, file, contentType string) {
	bytes, err := os.ReadFile(file) //nolint:gosec // a fixed name, or one the pattern above allows, in the viewer folder
	if err != nil {
		w.WriteHeader(http.StatusNotFound)
		return
	}
	w.Header().Set("Content-Type", contentType)
	_, _ = w.Write(bytes) //nolint:gosec // the viewer's own files, each with its fixed type
}

// Ticks is a time as .NET's DateTime.Ticks: 100 ns steps from 0001-01-01. The page sends the value back as it got it.
func Ticks(t time.Time) int64 { return t.UnixNano()/100 + 621_355_968_000_000_000 }

// live answers with one of the pilot's live documents.
func (h Handler) live(w http.ResponseWriter, r *http.Request, name string) {
	file := filepath.Join(h.Out, "live", name)
	info, err := os.Stat(file)
	if os.IsNotExist(err) {
		sendJSON(w, http.StatusOK, map[string]bool{"none": true})
		return
	}
	if err != nil {
		log.Printf("the viewer could not read the time of %s: %v", file, err)
		sendJSON(w, http.StatusInternalServerError, map[string]string{"error": "could not read the time of " + file})
		return
	}
	mtime := strconv.FormatInt(Ticks(info.ModTime()), 10)
	w.Header().Set("Cache-Control", "no-store")
	query := r.URL.Query()
	if query.Get("mtime") == mtime && query.Get("file") == name {
		w.WriteHeader(http.StatusNoContent)
		return
	}
	bytes, err := os.ReadFile(file) //nolint:gosec // the pilot's own output
	if err != nil {
		bytes = nil // gone between the two reads: an empty document, as the pilot's viewer gives
	}
	w.Header().Set("X-Home-File", name)
	w.Header().Set("X-Home-Mtime", mtime)
	w.Header().Set("Content-Type", "application/json")
	_, _ = w.Write(bytes)
}

// sendJSON answers as the service's API does: indented by two, never cached.
func sendJSON(w http.ResponseWriter, status int, body any) {
	text, _ := json.MarshalIndent(body, "", "  ")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_, _ = w.Write(text)
}
