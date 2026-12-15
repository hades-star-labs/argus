// Package client talks to the running service's HTTP API.
package client

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"strings"
	"time"
)

// Client reaches the service at Base, such as http://127.0.0.1:7300.
type Client struct {
	Base string
	HTTP *http.Client
}

// Do sends one request, with body as JSON when it is not nil, and returns the answer's JSON. An answer that is not a
// success is an error carrying the service's own words.
func (c Client) Do(ctx context.Context, method, path string, body any) (json.RawMessage, error) {
	var content []byte
	if body != nil {
		var err error
		if content, err = json.Marshal(body); err != nil {
			return nil, err
		}
	}
	// Never nil: the service answers 411 to a POST without a length.
	request, err := http.NewRequestWithContext(ctx, method, strings.TrimSuffix(c.Base, "/")+path, bytes.NewReader(content))
	if err != nil {
		return nil, err
	}
	request.Header.Set("Content-Type", "application/json")
	response, err := c.HTTP.Do(request)
	if err != nil {
		return nil, fmt.Errorf("the service does not answer at %s: %w", c.Base, err)
	}
	answer, err := io.ReadAll(response.Body)
	if err := errors.Join(err, response.Body.Close()); err != nil {
		return nil, err
	}
	if response.StatusCode/100 != 2 {
		return nil, fmt.Errorf("%s: %s", response.Status, bytes.TrimSpace(answer))
	}
	return answer, nil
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
		var ready struct {
			Ready  bool   `json:"ready"`
			Reason string `json:"reason"`
		}
		if err := json.Unmarshal(answer, &ready); err != nil {
			return err
		}
		if ready.Ready {
			return nil
		}
		if ready.Reason != last {
			last = ready.Reason
			report(last)
		}
		select {
		case <-ctx.Done():
			return fmt.Errorf("no safe moment: %w", ctx.Err())
		case <-time.After(every):
		}
	}
}
