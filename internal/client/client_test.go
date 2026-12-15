package client

import (
	"context"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func TestWaitReadyWaitsForASafeMoment(t *testing.T) {
	asked := 0
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodPost || r.URL.Path != "/api/update-ready" {
			t.Errorf("%s %s", r.Method, r.URL.Path)
		}
		asked++
		answer := `{"ready": false, "reason": "a run is flying"}`
		if asked == 3 {
			answer = `{"ready": true}`
		}
		_, _ = io.WriteString(w, answer)
	}))
	defer server.Close()
	var reasons []string
	c := Client{Base: server.URL, HTTP: server.Client()}
	err := c.WaitReady(context.Background(), time.Millisecond, func(r string) { reasons = append(reasons, r) })
	if err != nil {
		t.Fatal(err)
	}
	if asked != 3 || len(reasons) != 1 || reasons[0] != "a run is flying" {
		t.Errorf("asked %d times, reasons %v", asked, reasons)
	}
}

func TestARefusalCarriesTheServicesWords(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusConflict)
		_, _ = io.WriteString(w, `{"error": "paused until 12:00Z"}`)
	}))
	defer server.Close()
	_, err := Client{Base: server.URL, HTTP: server.Client()}.Do(context.Background(), http.MethodPost, "/api/force", nil)
	if err == nil || !strings.Contains(err.Error(), "paused until 12:00Z") {
		t.Errorf("err = %v", err)
	}
}
