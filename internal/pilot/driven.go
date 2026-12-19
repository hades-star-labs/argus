package pilot

import (
	"context"
	"encoding/json"
	"time"

	"github.com/hades-star-labs/argus/internal/state"
)

// The pilot's operations (protocol/README.md), as the scheduler asks them.

// Ended is how a piece of work ended: how its login ended (Reason, its words, and whether it ended for good), and what
// the work says beside.
type Ended struct {
	Reason  *int   `json:"reason"`
	Why     string `json:"why"`
	Refusal bool   `json:"refusal"`
	Reload  bool   `json:"reload"` // the server sent newer data tables: log in again at once

	// A scan's stretch.
	Result      int  `json:"result"`
	Revealed    bool `json:"revealed"`
	Interrupted bool `json:"interrupted"` // ended because the service asked (stop)

	// The Quantum Star watch.
	FlareOver bool       `json:"flareOver"`
	Timers    *[2]int    `json:"timers"` // ticksToReveal, ticksToConceal
	TimersAt  *time.Time `json:"timersAt"`
}

// TakenByPhone says whether the login ended because the account logged in on another device.
func (e Ended) TakenByPhone() bool { return e.Reason != nil && *e.Reason == 103 }

// ScanProgress is a scan's progress as the pilot keeps it across logins.
type ScanProgress struct {
	Started  bool        `json:"started"`
	Revealed bool        `json:"revealed"`
	Planned  *string     `json:"planned"`
	RollsAt  []time.Time `json:"rollsAt"`
	FinishAt *time.Time  `json:"finishAt"`
	ActionAt *time.Time  `json:"actionAt"` // the next planned start or action
	Brake    *struct {
		ParkBy   time.Time `json:"parkBy"`
		PickupAt time.Time `json:"pickupAt"`
	} `json:"brake"`
}

// Progress is what the scheduler reads to decide.
type Progress struct {
	InGame   bool            `json:"inGame"`
	Flying   bool            `json:"flying"` // a shipment run in the air
	Scan     *ScanProgress   `json:"scan"`
	Alerts   json.RawMessage `json:"alerts"`
	Steering json.RawMessage `json:"steering"`
}

// Duties are the duty switches as the service holds them.
type Duties struct {
	Mining    bool `json:"mining"`
	Shipments bool `json:"shipments"`
	Drones    bool `json:"drones"`
	Research  bool `json:"research"`
	Reserve   int  `json:"reserve"`
}

// Visit logs in once, works as a mining visit does, and logs out.
func (l *Link) Visit(ctx context.Context, number int, mining, shipments, prep bool) (Ended, error) {
	var ended Ended
	err := l.Ask(ctx, "visit", map[string]any{"number": number, "mining": mining, "shipments": shipments, "prep": prep}, &ended)
	return ended, err
}

// Scan runs one stretch of the scan asked for: from logging in until it is over or the login is taken.
func (l *Link) Scan(ctx context.Context, settings state.Scan, shipments bool) (Ended, error) {
	var ended Ended
	err := l.Ask(ctx, "scan", map[string]any{"settings": settings, "shipments": shipments}, &ended)
	return ended, err
}

// Watch watches the Quantum Star until then, or with peek, only reads its flare-up timers.
func (l *Link) Watch(ctx context.Context, number int, until time.Time, peek bool) (Ended, error) {
	var ended Ended
	err := l.Ask(ctx, "watch", map[string]any{"number": number, "until": state.Iso(until), "peek": peek}, &ended)
	return ended, err
}

// WatchWhiteStar watches the corporation's White Star, watch-only, until then.
func (l *Link) WatchWhiteStar(ctx context.Context, number int, until time.Time) (Ended, error) {
	var ended Ended
	err := l.Ask(ctx, "watch", map[string]any{"number": number, "until": state.Iso(until), "white": true}, &ended)
	return ended, err
}

// Stop ends the work under way, if any; it says whether there was.
func (l *Link) Stop(ctx context.Context) (bool, error) {
	var answer struct {
		Stopping bool `json:"stopping"`
	}
	err := l.Ask(ctx, "stop", nil, &answer)
	return answer.Stopping, err
}

// Progress reads whether the pilot is in the game, a run is flying, and the scan's progress.
func (l *Link) Progress(ctx context.Context) (Progress, error) {
	var progress Progress
	err := l.Ask(ctx, "progress", nil, &progress)
	return progress, err
}

// SetDuties gives the pilot the duty switches.
func (l *Link) SetDuties(ctx context.Context, d Duties) error {
	return l.Ask(ctx, "duties", map[string]any{
		"mining": d.Mining, "shipments": d.Shipments, "drones": d.Drones, "research": d.Research, "reserve": d.Reserve,
	}, nil)
}

// Force asks for a duty now while logged in; the answer is the pilot's note.
func (l *Link) Force(ctx context.Context, action string) (string, error) {
	var answer struct {
		Note string `json:"note"`
	}
	err := l.Ask(ctx, "force", map[string]any{"action": action}, &answer)
	return answer.Note, err
}

// Order is a command the user clicked for in the viewer (the control link's "order"); ids absent are left out.
type Order struct {
	Kind   string `json:"kind"`
	Star   string `json:"star,omitempty"`
	Ship   int    `json:"ship"`
	To     *int   `json:"to,omitempty"`
	Gate   *int   `json:"gate,omitempty"`
	Load   *int   `json:"load,omitempty"`
	Unload *int   `json:"unload,omitempty"`
	Holder *int   `json:"holder,omitempty"`
	Job    *int   `json:"job,omitempty"`
}

// Order has the login under way send the order's command; the answer is the pilot's note, a refusal the reason.
func (l *Link) Order(ctx context.Context, order Order) (string, error) {
	var answer struct {
		Note string `json:"note"`
	}
	err := l.Ask(ctx, "order", map[string]any{"order": order}, &answer)
	return answer.Note, err
}

// Note puts a line into the pilot's log.
func (l *Link) Note(ctx context.Context, line string) error {
	return l.Ask(ctx, "note", map[string]any{"line": line}, nil)
}

// ScanEnd tells the pilot the scan is over, kept for its alerts, or cancelled.
func (l *Link) ScanEnd(ctx context.Context, kept bool) error {
	return l.Ask(ctx, "scan-end", map[string]any{"kept": kept}, nil)
}
