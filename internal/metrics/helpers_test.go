package metrics

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// decode reads a document written out in a test.
func decode[T any](t *testing.T, text string) *T {
	t.Helper()
	v := new(T)
	if err := json.Unmarshal([]byte(text), v); err != nil {
		t.Fatalf("%v in %s", err, text)
	}
	return v
}

// served is what a set of metrics serves, checked line by line.
type served struct {
	t     *testing.T
	lines map[string]bool
	text  string
}

func serve(t *testing.T, add func(out *exposition)) served {
	out := newExposition()
	add(out)
	s := served{t, map[string]bool{}, out.text()}
	for _, line := range out.samples() {
		s.lines[line] = true
	}
	return s
}

func (s served) has(lines ...string) {
	s.t.Helper()
	for _, line := range lines {
		if !s.lines[line] {
			s.t.Errorf("no line %q in:\n%s", line, s.text)
		}
	}
}

func (s served) lacks(parts ...string) {
	s.t.Helper()
	for line := range s.lines {
		for _, part := range parts {
			if strings.Contains(line, part) {
				s.t.Errorf("%q is served", line)
			}
		}
	}
}

func write(t *testing.T, path string, lines ...string) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte(strings.Join(lines, "\n")+"\n"), 0o644); err != nil {
		t.Fatal(err)
	}
}

func appendText(t *testing.T, path, text string) {
	t.Helper()
	file, err := os.OpenFile(path, os.O_APPEND|os.O_WRONLY, 0)
	if err != nil {
		t.Fatal(err)
	}
	if _, err := file.WriteString(text); err != nil {
		t.Fatal(err)
	}
	if err := file.Close(); err != nil {
		t.Fatal(err)
	}
}

func unixMilli(t *testing.T, text string) int64 {
	t.Helper()
	when, err := time.Parse(logTime, text)
	if err != nil {
		t.Fatal(err)
	}
	return when.UnixMilli()
}

// kept is a store that keeps its points, and fails while told to.
type kept struct {
	points []string
	fail   error
}

func (k *kept) Add(_ context.Context, filled, point string) error {
	if k.fail != nil {
		return k.fail
	}
	k.points = append(k.points, strings.TrimSpace(filled+" "+point))
	return nil
}

func (k *kept) Finish(context.Context) error { return k.fail }

// with lists the points starting so.
func (k *kept) with(start string) []string {
	var found []string
	for _, point := range k.points {
		if strings.HasPrefix(point, start) {
			found = append(found, point)
		}
	}
	return found
}
