// Package client talks to the running service's HTTP API (api/openapi.yaml) through the client ogen generates from it
// (internal/api/oas), so a request the API does not describe is never sent.
package client

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"strconv"
	"strings"
	"time"

	"github.com/hades-star-labs/argus/internal/api/oas"
)

// Client reaches the service at Base, such as http://127.0.0.1:7300.
type Client struct {
	Base string
	HTTP *http.Client
}

// Do sends one request, its body given as JSON when it is not nil, by the API operation of its method and path, and
// returns the answer's JSON. An answer that is not a success is an error carrying the service's own words.
func (c Client) Do(ctx context.Context, method, path string, body any) (json.RawMessage, error) {
	api, err := oas.NewClient(strings.TrimSuffix(c.Base, "/"), oas.WithClient(&http.Client{
		Transport: jsonAnswers{c.HTTP.Transport}, Timeout: c.HTTP.Timeout,
	}))
	if err != nil {
		return nil, err
	}
	content := []byte("null")
	if body != nil {
		if content, err = json.Marshal(body); err != nil {
			return nil, err
		}
	}
	answer, err := send(ctx, api, method, path, content)
	var refused *oas.ErrorStatusCode
	switch {
	case errors.As(err, &refused):
		return nil, refusal(refused)
	case err != nil:
		return nil, fmt.Errorf("the service does not answer at %s: %w", c.Base, err)
	}
	if refused := refusalOf(answer); refused != nil {
		return nil, refusal(refused)
	}
	return json.Marshal(answer)
}

// jsonAnswers takes every answer as JSON, which the service's are, whatever type it names.
type jsonAnswers struct{ next http.RoundTripper }

func (j jsonAnswers) RoundTrip(request *http.Request) (*http.Response, error) {
	next := j.next
	if next == nil {
		next = http.DefaultTransport
	}
	response, err := next.RoundTrip(request)
	if err == nil && !strings.HasPrefix(response.Header.Get("Content-Type"), "application/json") {
		response.Header.Set("Content-Type", "application/json")
	}
	return response, err
}

func refusal(e *oas.ErrorStatusCode) error {
	return fmt.Errorf("%d %s: %s", e.StatusCode, http.StatusText(e.StatusCode), e.Response.Error)
}

// refusalOf is the refusal an operation's answer is, if it is one.
func refusalOf(answer any) *oas.ErrorStatusCode {
	switch a := answer.(type) {
	case *oas.AskScanBadRequest:
		return (*oas.ErrorStatusCode)(a)
	case *oas.AskScanConflict:
		return (*oas.ErrorStatusCode)(a)
	case *oas.CancelScanNotFound:
		return (*oas.ErrorStatusCode)(a)
	case *oas.CancelScanConflict:
		return (*oas.ErrorStatusCode)(a)
	case *oas.ErrorStatusCode:
		return a
	case *oas.ForceBadRequest:
		return (*oas.ErrorStatusCode)(a)
	case *oas.ForceConflict:
		return (*oas.ErrorStatusCode)(a)
	}
	return nil
}

// decoded reads a request's body into the operation's type; null leaves it empty.
func decoded[T any, P interface {
	*T
	UnmarshalJSON([]byte) error
}](content []byte) (*T, bool, error) {
	value := new(T)
	if string(content) == "null" {
		return value, false, nil
	}
	return value, true, P(value).UnmarshalJSON(content)
}

func send(ctx context.Context, api *oas.Client, method, path string, content []byte) (any, error) {
	where, err := url.Parse(path)
	if err != nil {
		return nil, err
	}
	switch method + " " + where.Path {
	case "GET /api/status":
		return api.GetStatus(ctx)
	case "POST /api/scan":
		settings, _, err := decoded[oas.ScanSettings](content)
		if err != nil {
			return nil, err
		}
		return api.AskScan(ctx, settings)
	case "DELETE /api/scan":
		return api.CancelScan(ctx)
	case "POST /api/duties":
		change, given, err := decoded[oas.DutiesChange](content)
		if err != nil {
			return nil, err
		}
		return api.SetDuties(ctx, oas.OptDutiesChange{Value: *change, Set: given})
	case "POST /api/pause", "POST /api/quantum", "POST /api/whitestar":
		minutes, given, err := decoded[oas.Minutes](content)
		if err != nil {
			return nil, err
		}
		switch where.Path {
		case "/api/pause":
			return api.Pause(ctx, oas.OptMinutes{Value: *minutes, Set: given})
		case "/api/whitestar":
			return api.WatchWhiteStar(ctx, oas.OptMinutes{Value: *minutes, Set: given})
		}
		return api.WatchQuantumStar(ctx, oas.OptMinutes{Value: *minutes, Set: given})
	case "DELETE /api/pause":
		return api.Resume(ctx)
	case "DELETE /api/quantum":
		return api.EndQuantumWatch(ctx)
	case "DELETE /api/whitestar":
		return api.EndWhiteStarWatch(ctx)
	case "POST /api/update-ready":
		return api.UpdateReady(ctx)
	case "POST /api/force":
		action, _, err := decoded[oas.ForceAction](content)
		if err != nil {
			return nil, err
		}
		return api.Force(ctx, action)
	case "GET /api/log":
		var params oas.GetLogParams
		if since := where.Query().Get("since"); since != "" {
			n, err := strconv.Atoi(since)
			if err != nil {
				return nil, fmt.Errorf("since is not a line number: %q", since)
			}
			params.Since = oas.NewOptInt(n)
		}
		return api.GetLog(ctx, params)
	}
	return nil, fmt.Errorf("the API has no %s %s", method, path)
}

// WaitReady asks until the service says it can be restarted: no visit under way or due, no planned roll close, no
// shipment flying. The service then starts no login for 10 minutes. report gets each new reason for waiting.
func (c Client) WaitReady(ctx context.Context, every time.Duration, report func(string)) error {
	last := ""
	for {
		answer, err := c.Do(ctx, http.MethodPost, "/api/update-ready", nil)
		if err != nil {
			return err
		}
		var ready oas.Readiness
		if err := ready.UnmarshalJSON(answer); err != nil {
			return err
		}
		if ready.Ready {
			return nil
		}
		if reason := ready.Reason.Or(""); reason != last {
			last = reason
			report(last)
		}
		select {
		case <-ctx.Done():
			return fmt.Errorf("no safe moment: %w", ctx.Err())
		case <-time.After(every):
		}
	}
}
