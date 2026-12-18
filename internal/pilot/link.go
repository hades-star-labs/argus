package pilot

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net"
	"os"
	"sync"
	"syscall"

	"github.com/hades-star-labs/argus/internal/api/oas"
)

// Protocol is the control link's protocol this service speaks (protocol/README.md).
const Protocol = 1

// Link is the service's end of the control link to the pilot: asks go out as JSON lines and their answers come back
// by id, while the pilot's events go to the function given.
type Link struct {
	conn    net.Conn
	onEvent func(Event)

	write sync.Mutex

	mu      sync.Mutex
	next    int64
	waiting map[int64]chan reply
	ended   error
}

// Event is something the pilot tells the service unasked: a line of its log, or how many lines it left out.
type Event struct {
	Kind  string `json:"event"`
	Line  string `json:"line,omitempty"`
	Lines int    `json:"lines,omitempty"`
}

// Refusal is an ask the pilot refused or failed, in its words.
type Refusal struct {
	Op, Text string
}

func (r *Refusal) Error() string { return fmt.Sprintf("the pilot refused %s: %s", r.Op, r.Text) }

// ErrLinkClosed is the answer to every ask once the link is closed.
var ErrLinkClosed = errors.New("the control link is closed")

// reply is an ask's end: the pilot's answer, its refusal, or the link's end.
type reply struct {
	answer  json.RawMessage
	refusal *string
	err     error
}

type message struct {
	ID     *int64          `json:"id"`
	Answer json.RawMessage `json:"answer"`
	Error  *string         `json:"error"`
	Event  string          `json:"event"`
}

// NewPair makes a socket pair: the service's Link on one end, the other for the pilot, to be passed to it among its
// files (Run's extra files) and named to it with --control.
func NewPair(onEvent func(Event)) (*Link, *os.File, error) {
	syscall.ForkLock.RLock()
	fds, err := syscall.Socketpair(syscall.AF_UNIX, syscall.SOCK_STREAM, 0)
	if err == nil {
		syscall.CloseOnExec(fds[0])
		syscall.CloseOnExec(fds[1])
	}
	syscall.ForkLock.RUnlock()
	if err != nil {
		return nil, nil, fmt.Errorf("no socket pair for the control link: %w", err)
	}
	ours := os.NewFile(uintptr(fds[0]), "control link")
	theirs := os.NewFile(uintptr(fds[1]), "the pilot's control link")
	conn, err := net.FileConn(ours)
	_ = ours.Close() // FileConn holds its own copy
	if err != nil {
		_ = theirs.Close()
		return nil, nil, err
	}
	return NewLink(conn, onEvent), theirs, nil
}

// NewLink reads the pilot's answers and events from conn until it closes.
func NewLink(conn net.Conn, onEvent func(Event)) *Link {
	l := &Link{conn: conn, onEvent: onEvent, waiting: map[int64]chan reply{}}
	go l.read()
	return l
}

func (l *Link) read() {
	lines := bufio.NewScanner(l.conn)
	lines.Buffer(make([]byte, 64*1024), 16*1024*1024)
	for lines.Scan() {
		var m message
		if err := json.Unmarshal(lines.Bytes(), &m); err != nil {
			continue // not the protocol's; nothing waits on it
		}
		if m.Event != "" {
			if l.onEvent != nil {
				var event Event
				if json.Unmarshal(lines.Bytes(), &event) == nil {
					l.onEvent(event)
				}
			}
			continue
		}
		if m.ID == nil {
			continue
		}
		l.mu.Lock()
		waiter := l.waiting[*m.ID]
		delete(l.waiting, *m.ID)
		l.mu.Unlock()
		if waiter == nil {
			continue
		}
		waiter <- reply{answer: m.Answer, refusal: m.Error}
	}
	ended := lines.Err()
	if ended == nil {
		ended = ErrLinkClosed
	}
	l.mu.Lock()
	l.ended = ended
	for id, waiter := range l.waiting {
		waiter <- reply{err: ended}
		delete(l.waiting, id)
	}
	l.mu.Unlock()
}

// Ask sends one ask, with args beside its op, and decodes its answer into answer unless that is nil.
func (l *Link) Ask(ctx context.Context, op string, args map[string]any, answer any) error {
	l.mu.Lock()
	if l.ended != nil {
		l.mu.Unlock()
		return l.ended
	}
	l.next++
	id := l.next
	waiter := make(chan reply, 1)
	l.waiting[id] = waiter
	l.mu.Unlock()
	ask := map[string]any{}
	for name, value := range args {
		ask[name] = value
	}
	ask["id"], ask["op"] = id, op
	line, err := json.Marshal(ask)
	if err == nil {
		l.write.Lock()
		_, err = l.conn.Write(append(line, '\n'))
		l.write.Unlock()
	}
	if err != nil {
		l.forget(id)
		return fmt.Errorf("the control link could not be written: %w", err)
	}
	select {
	case <-ctx.Done():
		l.forget(id)
		return ctx.Err()
	case got := <-waiter:
		if got.err != nil {
			return got.err
		}
		if got.refusal != nil {
			return &Refusal{Op: op, Text: *got.refusal}
		}
		if answer == nil {
			return nil
		}
		return json.Unmarshal(got.answer, answer)
	}
}

func (l *Link) forget(id int64) {
	l.mu.Lock()
	delete(l.waiting, id)
	l.mu.Unlock()
}

// Hello asks the pilot which protocol it speaks, and says so when it is not this service's.
func (l *Link) Hello(ctx context.Context) error {
	var hello struct {
		Protocol int `json:"protocol"`
	}
	if err := l.Ask(ctx, "hello", nil, &hello); err != nil {
		return err
	}
	if hello.Protocol != Protocol {
		return fmt.Errorf("the pilot speaks protocol %d, this service %d", hello.Protocol, Protocol)
	}
	return nil
}

// Status asks the pilot for the service's status, as the API gives it.
func (l *Link) Status(ctx context.Context) (*oas.Status, error) {
	var raw json.RawMessage
	if err := l.Ask(ctx, "status", nil, &raw); err != nil {
		return nil, err
	}
	status := new(oas.Status)
	if err := status.UnmarshalJSON(raw); err != nil {
		return nil, fmt.Errorf("the pilot's status does not read: %w", err)
	}
	return status, nil
}

// Close closes the service's end; asks waiting are answered with ErrLinkClosed or the read's error.
func (l *Link) Close() error { return l.conn.Close() }
