// Package api serves the service's control API, as api/openapi.yaml describes it, through the server ogen generates
// from that file (package oas, `make api-gen`). The pilot still holds the service's state: each operation is passed to
// the pilot's own API through the generated client, and its answer, a refusal included, comes back as it gave it.
package api

import (
	"context"
	"encoding/json"
	"errors"
	"net/http"

	"github.com/ogen-go/ogen/ogenerrors"

	"github.com/hades-star-labs/argus/internal/api/oas"
)

// Pilot answers each operation by asking the pilot: the status over the control link when there is one
// (internal/pilot), the rest through the pilot's own API.
type Pilot struct {
	Client *oas.Client
	Link   StatusSource
}

// StatusSource gives the service's status, as the control link does.
type StatusSource interface {
	Status(ctx context.Context) (*oas.Status, error)
}

var _ oas.Handler = Pilot{}

// NewServer serves the API, answering with the pilot's API at pilotURL and, unless it is nil, the control link.
func NewServer(pilotURL string, client *http.Client, link StatusSource) (http.Handler, error) {
	pilot, err := oas.NewClient(pilotURL, oas.WithClient(client))
	if err != nil {
		return nil, err
	}
	return oas.NewServer(Pilot{Client: pilot, Link: link},
		oas.WithErrorHandler(WriteError),
		oas.WithNotFound(Nowhere),
		oas.WithMethodNotAllowed(func(w http.ResponseWriter, r *http.Request, _ string) { Nowhere(w, r) }),
	)
}

// Refusals and failures are answered as the pilot answers them: {"error": "..."}.
func sendError(w http.ResponseWriter, status int, text string) {
	body, _ := json.MarshalIndent(oas.Error{Error: text}, "", "  ")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_, _ = w.Write(body)
}

// WriteError answers a request the server refused before the pilot saw it, such as a body that does not decode.
func WriteError(_ context.Context, w http.ResponseWriter, _ *http.Request, err error) {
	sendError(w, ogenerrors.ErrorCode(err), err.Error())
}

// Nowhere answers a path or method the API does not have.
func Nowhere(w http.ResponseWriter, r *http.Request) {
	sendError(w, http.StatusNotFound, "no "+r.Method+" "+r.URL.Path)
}

// NewError is the answer when the pilot gave none the API describes, or none at all.
func (Pilot) NewError(_ context.Context, err error) *oas.ErrorStatusCode {
	var given *oas.ErrorStatusCode
	if errors.As(err, &given) {
		return given
	}
	// Refused here, such as a body that does not decode, before the pilot was asked.
	var refused ogenerrors.Error
	if errors.As(err, &refused) {
		return &oas.ErrorStatusCode{StatusCode: ogenerrors.ErrorCode(err), Response: oas.Error{Error: err.Error()}}
	}
	return &oas.ErrorStatusCode{
		StatusCode: http.StatusBadGateway,
		Response:   oas.Error{Error: "the pilot did not answer: " + err.Error()},
	}
}

// GetStatus asks the pilot for the service's status.
func (p Pilot) GetStatus(ctx context.Context) (*oas.Status, error) {
	if p.Link != nil {
		return p.Link.Status(ctx)
	}
	return p.Client.GetStatus(ctx)
}

// AskScan asks the pilot for a scan.
func (p Pilot) AskScan(ctx context.Context, req *oas.ScanSettings) (oas.AskScanRes, error) {
	return p.Client.AskScan(ctx, req)
}

// CancelScan asks the pilot for the scan to be cancelled.
func (p Pilot) CancelScan(ctx context.Context) (oas.CancelScanRes, error) {
	return p.Client.CancelScan(ctx)
}

// SetDuties asks the pilot for duties switched on or off.
func (p Pilot) SetDuties(ctx context.Context, req oas.OptDutiesChange) (*oas.Status, error) {
	return p.Client.SetDuties(ctx, req)
}

// Pause asks the pilot for a pause.
func (p Pilot) Pause(ctx context.Context, req oas.OptMinutes) (oas.PauseRes, error) {
	return p.Client.Pause(ctx, req)
}

// Resume asks the pilot for the pause to end.
func (p Pilot) Resume(ctx context.Context) (*oas.Status, error) {
	return p.Client.Resume(ctx)
}

// WatchQuantumStar asks the pilot for a Quantum Star watch.
func (p Pilot) WatchQuantumStar(ctx context.Context, req oas.OptMinutes) (oas.WatchQuantumStarRes, error) {
	return p.Client.WatchQuantumStar(ctx, req)
}

// EndQuantumWatch asks the pilot for the Quantum Star watch to end.
func (p Pilot) EndQuantumWatch(ctx context.Context) (*oas.Status, error) {
	return p.Client.EndQuantumWatch(ctx)
}

// UpdateReady asks the pilot for whether a restart now would miss nothing.
func (p Pilot) UpdateReady(ctx context.Context) (*oas.Readiness, error) {
	return p.Client.UpdateReady(ctx)
}

// Force asks the pilot for a duty now.
func (p Pilot) Force(ctx context.Context, req *oas.ForceAction) (oas.ForceRes, error) {
	return p.Client.Force(ctx, req)
}

// GetLog asks the pilot for the log's lines.
func (p Pilot) GetLog(ctx context.Context, params oas.GetLogParams) (*oas.LogLines, error) {
	return p.Client.GetLog(ctx, params)
}
