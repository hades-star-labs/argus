package scheduler

import (
	"fmt"
	"sync"

	"github.com/hades-star-labs/argus/internal/pilot"
)

// linesKept is how many of the latest log lines are kept, as the pilot keeps its own.
const linesKept = 1000

// Lines is the log as the service has it: the pilot's lines, which come as events, numbered from 0 in the order they
// came, the latest linesKept kept.
type Lines struct {
	mu    sync.Mutex
	first int // the number of the first line kept
	lines []string
}

// NewLines is an empty log.
func NewLines() *Lines { return &Lines{} }

// Add adds a line.
func (l *Lines) Add(line string) {
	l.mu.Lock()
	defer l.mu.Unlock()
	l.lines = append(l.lines, line)
	if len(l.lines) > linesKept {
		drop := len(l.lines) - linesKept
		l.lines = append([]string(nil), l.lines[drop:]...)
		l.first += drop
	}
}

// Event takes the pilot's events: its log lines, and a line saying how many it left out.
func (l *Lines) Event(e pilot.Event) {
	switch e.Kind {
	case "log":
		l.Add(e.Line)
	case "dropped":
		l.Add(fmt.Sprintf("(%d lines of the pilot's log left out here)", e.Lines))
	}
}

// Count is the number the next line will have.
func (l *Lines) Count() int {
	l.mu.Lock()
	defer l.mu.Unlock()
	return l.first + len(l.lines)
}

// Since gives the number of the last line and the lines from number since on, as the pilot's log does.
func (l *Lines) Since(since int) (int, []string) {
	l.mu.Lock()
	defer l.mu.Unlock()
	from := min(max(since, l.first)-l.first, len(l.lines))
	return l.first + len(l.lines) - 1, append([]string{}, l.lines[from:]...)
}
