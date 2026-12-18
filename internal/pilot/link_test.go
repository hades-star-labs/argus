package pilot

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"net"
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"
)

type sample struct {
	Ask    map[string]any  `json:"ask"`
	Answer json.RawMessage `json:"answer"`
}

func readSample(t *testing.T, name string) json.RawMessage {
	t.Helper()
	text, err := os.ReadFile(filepath.Join("..", "..", "protocol", "samples", name+".json"))
	if err != nil {
		t.Fatal(err)
	}
	return text
}

// standIn answers asks on conn from the protocol's samples, by op, under the ask's own id.
func standIn(t *testing.T, conn net.Conn) {
	t.Helper()
	answers := map[string]map[string]any{}
	for _, name := range []string{"hello", "status", "stop", "unknown"} {
		var s sample
		if err := json.Unmarshal(readSample(t, name), &s); err != nil {
			t.Fatal(err)
		}
		var answer map[string]any
		if err := json.Unmarshal(s.Answer, &answer); err != nil {
			t.Fatal(err)
		}
		answers[s.Ask["op"].(string)] = answer
	}
	go func() {
		lines := bufio.NewScanner(conn)
		for lines.Scan() {
			var ask map[string]any
			if json.Unmarshal(lines.Bytes(), &ask) != nil {
				continue
			}
			answer := map[string]any{}
			for key, value := range answers[ask["op"].(string)] {
				answer[key] = value
			}
			if len(answer) == 0 {
				answer = map[string]any{"error": "no operation " + ask["op"].(string)}
			}
			answer["id"] = ask["id"]
			line, _ := json.Marshal(answer)
			if _, err := conn.Write(append(line, '\n')); err != nil {
				return
			}
		}
	}()
}

func pair(t *testing.T, onEvent func(Event)) (*Link, net.Conn) {
	t.Helper()
	ours, theirs := net.Pipe()
	link := NewLink(ours, onEvent)
	t.Cleanup(func() { _ = link.Close(); _ = theirs.Close() })
	return link, theirs
}

func TestTheSamplesAnswerAsTheySay(t *testing.T) {
	link, theirs := pair(t, nil)
	standIn(t, theirs)
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	if err := link.Hello(ctx); err != nil {
		t.Errorf("hello: %v", err)
	}
	status, err := link.Status(ctx)
	if err != nil || status.Activity != "idle: never logs in" || status.Duties.Reserve != 2 || len(status.Log) != 1 {
		t.Errorf("status: %+v, %v", status, err)
	}
	var stop struct {
		Stopping bool `json:"stopping"`
	}
	if err := link.Ask(ctx, "stop", nil, &stop); err != nil || !stop.Stopping {
		t.Errorf("stop: %+v, %v", stop, err)
	}
	var refusal *Refusal
	if err := link.Ask(ctx, "dance", nil, nil); !errors.As(err, &refusal) || refusal.Text != "no operation dance" {
		t.Errorf("an unknown op: %v", err)
	}
}

// Answers are matched to their asks by id, however they come.
func TestAnswersFindTheirAsks(t *testing.T) {
	link, theirs := pair(t, nil)
	go func() {
		lines := bufio.NewScanner(theirs)
		var ids []any
		for len(ids) < 2 && lines.Scan() {
			var ask map[string]any
			_ = json.Unmarshal(lines.Bytes(), &ask)
			ids = append(ids, ask["id"])
		}
		for i := len(ids) - 1; i >= 0; i-- {
			line, _ := json.Marshal(map[string]any{"id": ids[i], "answer": map[string]any{"n": ids[i]}})
			_, _ = theirs.Write(append(line, '\n'))
		}
	}()
	var wait sync.WaitGroup
	got := make([]float64, 2)
	for i := range 2 {
		wait.Add(1)
		go func() {
			defer wait.Done()
			var answer struct{ N float64 }
			if err := link.Ask(context.Background(), "status", nil, &answer); err != nil {
				t.Error(err)
			}
			got[i] = answer.N
		}()
		time.Sleep(20 * time.Millisecond) // the first ask is id 1
	}
	wait.Wait()
	if got[0] != 1 || got[1] != 2 {
		t.Errorf("answers %v", got)
	}
}

func TestEventsReachTheService(t *testing.T) {
	events := make(chan Event, 2)
	_, theirs := pair(t, func(e Event) { events <- e })
	for _, name := range []string{"log-event", "dropped-event"} {
		line := readSample(t, name)
		var compact map[string]any
		_ = json.Unmarshal(line, &compact)
		text, _ := json.Marshal(compact)
		if _, err := theirs.Write(append(text, '\n')); err != nil {
			t.Fatal(err)
		}
	}
	if e := <-events; e.Kind != "log" || e.Line != "2026-12-19 09:00:00Z service: idle: never logs in" {
		t.Errorf("log event %+v", e)
	}
	if e := <-events; e.Kind != "dropped" || e.Lines != 12 {
		t.Errorf("dropped event %+v", e)
	}
}

// An ask waiting when the pilot goes is answered with the link's end, and so is every ask after.
func TestAClosedLinkAnswersEveryAsk(t *testing.T) {
	link, theirs := pair(t, nil)
	go func() {
		_, _ = bufio.NewReader(theirs).ReadString('\n')
		_ = theirs.Close()
	}()
	if err := link.Ask(context.Background(), "status", nil, nil); !errors.Is(err, ErrLinkClosed) {
		t.Errorf("the waiting ask: %v", err)
	}
	if err := link.Ask(context.Background(), "status", nil, nil); !errors.Is(err, ErrLinkClosed) {
		t.Errorf("an ask after: %v", err)
	}
}

// The pair's other end is a real descriptor the pilot reads and writes.
func TestThePairConnects(t *testing.T) {
	link, theirs, err := NewPair(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = link.Close() }()
	conn, err := net.FileConn(theirs)
	_ = theirs.Close()
	if err != nil {
		t.Fatal(err)
	}
	defer func() { _ = conn.Close() }()
	standIn(t, conn)
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	if err := link.Hello(ctx); err != nil {
		t.Error(err)
	}
}
