package scheduler

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"time"

	"github.com/ogen-go/ogen/ogenerrors"

	"github.com/hades-star-labs/argus/internal/api/oas"
	"github.com/hades-star-labs/argus/internal/pilot"
	"github.com/hades-star-labs/argus/internal/state"
)

// The service answers the control API (api/openapi.yaml), through the server ogen generates from that file (package
// oas, `make api-gen`), asking the pilot only for what is in the game.

var _ oas.Handler = (*Service)(nil)

// Handler is the control API's server.
func (s *Service) Handler() (http.Handler, error) {
	return oas.NewServer(s,
		oas.WithErrorHandler(writeError),
		oas.WithNotFound(nowhere),
		oas.WithMethodNotAllowed(func(w http.ResponseWriter, r *http.Request, _ string) { nowhere(w, r) }),
	)
}

// Refusals and failures are answered {"error": "..."}.
func sendError(w http.ResponseWriter, status int, text string) {
	body, _ := json.MarshalIndent(oas.Error{Error: text}, "", "  ")
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_, _ = w.Write(body)
}

// writeError answers a request refused before it was read, such as a body that does not decode.
func writeError(_ context.Context, w http.ResponseWriter, _ *http.Request, err error) {
	sendError(w, ogenerrors.ErrorCode(err), err.Error())
}

// nowhere answers a path or method the API does not have.
func nowhere(w http.ResponseWriter, r *http.Request) {
	sendError(w, http.StatusNotFound, "no "+r.Method+" "+r.URL.Path)
}

func refused(status int, text string) *oas.ErrorStatusCode {
	return &oas.ErrorStatusCode{StatusCode: status, Response: oas.Error{Error: text}}
}

// NewError answers a request that failed: one refused before it was read, or the pilot not answering.
func (s *Service) NewError(_ context.Context, err error) *oas.ErrorStatusCode {
	var given *oas.ErrorStatusCode
	if errors.As(err, &given) {
		return given
	}
	var undecoded ogenerrors.Error
	if errors.As(err, &undecoded) {
		return refused(ogenerrors.ErrorCode(err), err.Error())
	}
	return refused(http.StatusBadGateway, "the pilot did not answer: "+err.Error())
}

func optTime(t *time.Time) oas.OptDateTime {
	if t == nil {
		return oas.OptDateTime{}
	}
	return oas.NewOptDateTime(*t)
}

func optString(s *string) oas.OptString {
	if s == nil {
		return oas.OptString{}
	}
	return oas.NewOptString(*s)
}

func optInt(n *int) oas.OptInt {
	if n == nil {
		return oas.OptInt{}
	}
	return oas.NewOptInt(*n)
}

func scanSettings(s state.Scan) oas.ScanSettings {
	settings := oas.ScanSettings{
		Hex: s.Hex, Want: optString(s.Want), Toward: s.Toward, Wait: oas.NewOptInt(s.Wait),
		MaxCrystals: oas.NewOptInt(s.MaxCrystals), Face: oas.NewOptBool(s.Face), Smile: oas.NewOptBool(s.Smile),
		AllowPlanetArtifacts: oas.NewOptBool(s.AllowPlanetArtifacts), Mining: oas.NewOptBool(s.Mining),
		DryRun: oas.NewOptBool(s.DryRun), Alongside: optInt(s.Alongside),
	}
	if s.Counter != nil {
		settings.Counter = oas.NewOptInt64(int64(*s.Counter))
	}
	if s.Candidates != 0 {
		settings.Candidates = oas.NewOptInt(s.Candidates)
	}
	return settings
}

func fromSettings(s *oas.ScanSettings) state.Scan {
	scan := state.Scan{
		Hex: s.Hex, Toward: s.Toward, Wait: s.Wait.Or(0), MaxCrystals: s.MaxCrystals.Or(0), Face: s.Face.Or(false),
		Smile: s.Smile.Or(false), AllowPlanetArtifacts: s.AllowPlanetArtifacts.Or(false), Mining: s.Mining.Or(false),
		DryRun: s.DryRun.Or(false), Candidates: s.Candidates.Or(0),
	}
	if v, ok := s.Want.Get(); ok {
		scan.Want = &v
	}
	if v, ok := s.Counter.Get(); ok {
		n := int(v)
		scan.Counter = &n
	}
	if v, ok := s.Alongside.Get(); ok {
		scan.Alongside = &v
	}
	return scan
}

// Status is the service's status, its scan's progress read from the pilot.
func (s *Service) Status() *oas.Status {
	progress := s.readProgress()
	s.mu.Lock()
	defer s.mu.Unlock()
	now, r := s.now(), s.requests
	status := &oas.Status{
		Activity: s.activity, InGame: s.inGame, Holding: s.holding,
		Duties:      oas.Duties{Mining: r.Mining, Shipments: r.Shipments, Drones: r.Drones, Research: r.Research, Reserve: r.Reserve},
		PausedUntil: optTime(r.PausedUntil), QuantumUntil: optTime(r.QuantumUntil),
	}
	if s.nextLogin.After(now) {
		status.NextLogin = oas.NewOptDateTime(s.nextLogin)
	}
	if r.FlareStart != nil && r.FlareEnd != nil {
		flare := oas.Flare{Start: *r.FlareStart, End: *r.FlareEnd, Prep: InFlarePrep(r.FlareStart, now)}
		if r.FlareReadAt != nil {
			flare.ReadAt = oas.NewNilDateTime(*r.FlareReadAt)
		} else {
			flare.ReadAt.SetToNull()
		}
		status.Flare = oas.NewOptFlare(flare)
	}
	if r.Scan != nil {
		shown := oas.ScanStatus{Settings: scanSettings(*r.Scan)}
		if p := progress.Scan; p != nil {
			shown.Started = p.Started
			shown.Planned = optString(p.Planned)
			shown.FinishAt = optTime(p.FinishAt)
			var next *time.Time
			for _, roll := range p.RollsAt {
				if !roll.After(now) {
					continue
				}
				shown.RollsLeft++
				if next == nil || roll.Before(*next) {
					next = &roll
				}
			}
			shown.NextRollAt = optTime(next)
		}
		status.Scan = oas.NewOptScanStatus(shown)
	}
	_, status.Log = s.Log.Since(s.Log.Count() - statusLines)
	return status
}

// GetStatus answers GET /api/status.
func (s *Service) GetStatus(context.Context) (*oas.Status, error) { return s.Status(), nil }

// AskScan answers POST /api/scan: the login under way ends, so the scan's starts now.
func (s *Service) AskScan(_ context.Context, req *oas.ScanSettings) (oas.AskScanRes, error) {
	if req.Hex < 1 || req.Hex > 36 {
		return (*oas.AskScanBadRequest)(refused(400, fmt.Sprintf("hex %d is not in a home star (1 to 36)", req.Hex))), nil
	}
	s.mu.Lock()
	asked := s.requests.Scan
	s.mu.Unlock()
	if asked != nil {
		return (*oas.AskScanConflict)(refused(409, fmt.Sprintf("a scan of hex %d is asked for already", asked.Hex))), nil
	}
	settings := fromSettings(req)
	s.endScan(false)
	s.loginAt(s.now())
	s.change(func(r *state.Requests) { r.Scan = &settings }, true)
	dry := ""
	if settings.DryRun {
		dry = " (dry run)"
	}
	s.line(fmt.Sprintf("service: a scan of hex %d was asked for%s", settings.Hex, dry))
	return s.Status(), nil
}

// CancelScan answers DELETE /api/scan: refused once the scan has started in the game, which cannot stop it.
func (s *Service) CancelScan(context.Context) (oas.CancelScanRes, error) {
	s.mu.Lock()
	asked := s.requests.Scan
	s.mu.Unlock()
	if asked == nil {
		return (*oas.CancelScanNotFound)(refused(404, "no scan is asked for")), nil
	}
	if progress := s.readProgress(); progress.Scan != nil && progress.Scan.Started {
		return (*oas.CancelScanConflict)(refused(409, fmt.Sprintf("the scan of hex %d has started in the game, which cannot stop it", asked.Hex))), nil
	}
	s.endScan(false)
	s.loginAt(s.now())
	s.change(func(r *state.Requests) { r.Scan = nil }, true)
	s.line("service: the scan was cancelled before it started")
	return s.Status(), nil
}

// SetDuties answers POST /api/duties: a duty left out keeps its setting.
func (s *Service) SetDuties(_ context.Context, req oas.OptDutiesChange) (*oas.Status, error) {
	change := req.Or(oas.DutiesChange{})
	s.change(func(r *state.Requests) {
		r.Mining = change.Mining.Or(r.Mining)
		r.Shipments = change.Shipments.Or(r.Shipments)
		r.Drones = change.Drones.Or(r.Drones)
		r.Research = change.Research.Or(r.Research)
		r.Reserve = max(0, change.Reserve.Or(r.Reserve))
	}, false)
	s.line("service: duties " + s.dutiesText())
	return s.Status(), nil
}

func (s *Service) dutiesText() string {
	s.mu.Lock()
	defer s.mu.Unlock()
	onOff := func(on bool) string {
		if on {
			return "on"
		}
		return "off"
	}
	r := s.requests
	sectors := "sectors"
	if r.Reserve == 1 {
		sectors = "sector"
	}
	return fmt.Sprintf("mining %s, shipments %s, drones %s, research %s, %d %s kept for speed-ups",
		onOff(r.Mining), onOff(r.Shipments), onOff(r.Drones), onOff(r.Research), r.Reserve, sectors)
}

// Pause answers POST /api/pause: during a scan the pause ends early, in time for its next roll.
func (s *Service) Pause(_ context.Context, req oas.OptMinutes) (oas.PauseRes, error) {
	minutes := req.Or(oas.Minutes{}).Minutes.Or(0)
	if minutes <= 0 {
		return refused(400, "a pause takes a number of minutes above 0"), nil
	}
	now := s.now()
	asked := now.Add(time.Duration(minutes) * time.Minute)
	progress := s.readProgress()
	s.mu.Lock()
	scanning := s.requests.Scan != nil && progress.Scan != nil
	s.mu.Unlock()
	until := asked
	if scanning {
		until = PauseEnd(asked, true, progress.Scan.RollsAt, progress.Scan.FinishAt, now, progress.Scan.ActionAt)
	}
	s.change(func(r *state.Requests) { r.PausedUntil = &until }, true)
	early := ""
	if until.Before(asked) {
		early = " (early, for the scan's next roll)"
	}
	s.line("service: paused until " + hourMinute(until) + "Z" + early)
	return &oas.Paused{PausedUntil: until, EndsEarly: until.Before(asked)}, nil
}

// Resume answers DELETE /api/pause.
func (s *Service) Resume(context.Context) (*oas.Status, error) {
	s.change(func(r *state.Requests) { r.PausedUntil = nil }, false)
	s.line("service: the pause was ended")
	return s.Status(), nil
}

// WatchQuantumStar answers POST /api/quantum: watch it for so many minutes from now; a visit under way finishes
// first.
func (s *Service) WatchQuantumStar(_ context.Context, req oas.OptMinutes) (oas.WatchQuantumStarRes, error) {
	minutes := req.Or(oas.Minutes{}).Minutes.Or(0)
	if minutes <= 0 {
		return refused(400, "a Quantum Star watch takes a number of minutes above 0"), nil
	}
	until := s.now().Add(time.Duration(minutes) * time.Minute)
	s.change(func(r *state.Requests) { r.QuantumUntil = &until }, false)
	s.loginAt(s.now())
	s.line("service: watching the Quantum Star until " + hourMinute(until) + "Z")
	return s.Status(), nil
}

// WatchWhiteStar answers POST /api/whitestar: watch the corporation's White Star, watch-only, for so many minutes from
// now.
func (s *Service) WatchWhiteStar(_ context.Context, req oas.OptMinutes) (oas.WatchWhiteStarRes, error) {
	minutes := req.Or(oas.Minutes{}).Minutes.Or(0)
	if minutes <= 0 {
		return refused(400, "a White Star watch takes a number of minutes above 0"), nil
	}
	until := s.now().Add(time.Duration(minutes) * time.Minute)
	// A started scan keeps the account: the watch waits for it rather than ending its login.
	s.mu.Lock()
	scanning := s.requests.Scan != nil
	s.mu.Unlock()
	if scanning && s.scanStarted() {
		s.change(func(r *state.Requests) { r.WhiteUntil = &until }, false)
		s.line("service: a White Star watch until " + hourMinute(until) + "Z waits for the running scan, which keeps the account")
		return s.Status(), nil
	}
	s.change(func(r *state.Requests) { r.WhiteUntil = &until }, true)
	s.loginAt(s.now())
	s.line("service: watching the White Star until " + hourMinute(until) + "Z")
	return s.Status(), nil
}

// EndWhiteStarWatch answers DELETE /api/whitestar.
func (s *Service) EndWhiteStarWatch(context.Context) (*oas.Status, error) {
	s.change(func(r *state.Requests) { r.WhiteUntil = nil }, true)
	s.loginAt(s.now())
	s.line("service: the White Star watch was ended")
	return s.Status(), nil
}

// EndQuantumWatch answers DELETE /api/quantum.
func (s *Service) EndQuantumWatch(context.Context) (*oas.Status, error) {
	s.change(func(r *state.Requests) { r.QuantumUntil = nil }, true)
	s.loginAt(s.now())
	s.line("service: the Quantum Star watch was ended")
	return s.Status(), nil
}

// UpdateReady answers POST /api/update-ready: whether a restart now would miss nothing, no visit under way or due
// outside a scan, no roll within UpdateMargin and no run flying. When ready, the service starts no login until the
// restart comes, or for holdLongest at most.
func (s *Service) UpdateReady(context.Context) (*oas.Readiness, error) {
	progress := s.readProgress()
	now := s.now()
	s.mu.Lock()
	var rolls []time.Time
	if s.requests.Scan != nil && progress.Scan != nil {
		rolls = append(rolls, progress.Scan.RollsAt...)
		// A brake's park and pickup count as rolls here: a restart then could miss them.
		if b := progress.Scan.Brake; b != nil {
			rolls = append(rolls, b.ParkBy, b.PickupAt)
		}
	}
	// Outside a scan a login is a visit of a minute or two, cut short by a restart; one is due when the next login has
	// come, such as straight after a button asks for one.
	visiting := !s.idle && s.requests.Scan == nil && (s.inGame || !s.nextLogin.After(now))
	s.mu.Unlock()
	not := func(reason string) (*oas.Readiness, error) {
		return &oas.Readiness{Ready: false, Reason: oas.NewOptString(reason)}, nil
	}
	switch {
	case visiting:
		return not("a visit is under way or due")
	case !SafeToRestart(rolls, now):
		return not("a planned roll is less than 10 minutes away")
	case progress.Flying:
		return not("a run is flying")
	}
	s.mu.Lock()
	s.holdUntil, s.holding = now.Add(holdLongest), true
	s.mu.Unlock()
	s.poke()
	s.line("service: ready for an update; starting no login for 10 minutes")
	return &oas.Readiness{Ready: true}, nil
}

// Force answers POST /api/force, the overlay's buttons: logged out, a login now, whose visit does all three; logged
// in, the shipment duty's check or artifact trip at once. Mining is refused during a scan, and everything while
// paused.
func (s *Service) Force(_ context.Context, req *oas.ForceAction) (oas.ForceRes, error) {
	action := req.Action.Or("")
	if action != "mining" && action != "shipments" && action != "artifacts" {
		return (*oas.ForceBadRequest)(refused(400, "the action is mining, shipments or artifacts")), nil
	}
	s.mu.Lock()
	r, inGame, now := s.requests, s.inGame, s.now()
	s.mu.Unlock()
	if r.PausedUntil != nil && r.PausedUntil.After(now) {
		return (*oas.ForceConflict)(refused(409, "paused until "+hourMinute(*r.PausedUntil)+"Z; resume first")), nil
	}
	if action == "mining" && r.Scan != nil {
		if r.Scan.Mining {
			return (*oas.ForceConflict)(refused(409, fmt.Sprintf("a scan of hex %d is under way and keeps the Miner at work itself", r.Scan.Hex))), nil
		}
		return (*oas.ForceConflict)(refused(409, fmt.Sprintf("a scan of hex %d is under way: no mining, since a mined field rolls the counter when it grows back; a scan asked for with --mining yes mines through it", r.Scan.Hex))), nil
	}
	var answer string
	if !inGame {
		s.loginAt(now)
		answer = "logging in now"
	} else {
		ctx, cancel := context.WithTimeout(context.Background(), quickly)
		defer cancel()
		note, err := s.pilot.Force(ctx, action)
		var no *pilot.Refusal
		if errors.As(err, &no) {
			return (*oas.ForceConflict)(refused(409, no.Text)), nil
		}
		if err != nil {
			return nil, err
		}
		answer = note
	}
	s.poke()
	s.line("service: " + action + " asked for: " + answer)
	return &oas.Note{Note: answer}, nil
}

// orderWait is how long an order may take: the pilot waits up to 10 s for the login's next step to send it.
const orderWait = 15 * time.Second

// Order answers POST /api/order: a command the user clicked for in the viewer, which the login under way sends, past the
// pilot's gate for that one command. Refused while logged out, since the order is for the star the page shows, and
// while paused.
func (s *Service) Order(_ context.Context, req *oas.Order) (oas.OrderRes, error) {
	s.mu.Lock()
	r, inGame, now := s.requests, s.inGame, s.now()
	s.mu.Unlock()
	if r.PausedUntil != nil && r.PausedUntil.After(now) {
		return (*oas.OrderConflict)(refused(409, "paused until "+hourMinute(*r.PausedUntil)+"Z; resume first")), nil
	}
	if !inGame {
		return (*oas.OrderConflict)(refused(409, "not logged in: the star shown is a recording until the service logs in")), nil
	}
	order := pilot.Order{Kind: string(req.Kind), Star: string(req.Star.Or("")), Ship: req.Ship}
	fields := []struct {
		from oas.OptInt
		to   **int
	}{
		{req.To, &order.To},
		{req.Gate, &order.Gate},
		{req.Load, &order.Load},
		{req.Unload, &order.Unload},
		{req.Holder, &order.Holder},
		{req.Job, &order.Job},
	}
	for _, field := range fields {
		if v, ok := field.from.Get(); ok {
			*field.to = &v
		}
	}
	ctx, cancel := context.WithTimeout(context.Background(), orderWait)
	defer cancel()
	note, err := s.pilot.Order(ctx, order)
	var no *pilot.Refusal
	if errors.As(err, &no) {
		s.line("service: viewer order refused: " + no.Text)
		return (*oas.OrderConflict)(refused(409, no.Text)), nil
	}
	if err != nil {
		return nil, err
	}
	s.line("service: viewer order: " + note)
	return &oas.Note{Note: note}, nil
}

// ViewerWatch is how long the viewer's Quantum Star keeps the game in the star after its last ask; the page asks again
// well before then while it shows the star, so the watch ends soon after the page is closed.
const ViewerWatch = 30 * time.Minute

// ShowStar answers POST /api/star: the viewer's switch, putting the star it shows in the game. The Quantum Star is
// watched until ViewerWatch from now, never less than already asked for; home ends the watch and visits home now, or
// gives the account back to a scan. A scan whose scanner has not started gives way: its login ends and it logs in again
// after the watch. Once the scanner has started the game stays in the home star until the reveal (the scan job reads the
// client's current star as the home star), and a flare-up's watch keeps it in the Quantum Star.
func (s *Service) ShowStar(_ context.Context, req *oas.StarChoice) (oas.ShowStarRes, error) {
	s.mu.Lock()
	r, now := s.requests, s.now()
	s.mu.Unlock()
	if r.PausedUntil != nil && r.PausedUntil.After(now) {
		return (*oas.ShowStarConflict)(refused(409, "paused until "+hourMinute(*r.PausedUntil)+"Z; resume first")), nil
	}
	switch req.Star {
	case oas.StarChoiceStarQuantum:
		if r.Scan != nil && s.scanStarted() {
			return (*oas.ShowStarConflict)(refused(409, fmt.Sprintf("the scanner has started the scan of hex %d, "+
				"which keeps the game in the home star until the reveal", r.Scan.Hex))), nil
		}
		until := now.Add(ViewerWatch)
		if r.QuantumUntil != nil && r.QuantumUntil.After(until) {
			return &oas.Note{Note: "in the Quantum Star until " + dayHourMinute(*r.QuantumUntil) + "Z"}, nil
		}
		first := r.QuantumUntil == nil || !r.QuantumUntil.After(now)
		// A scan's login gives way at once; a visit is short and finishes first.
		s.change(func(r *state.Requests) { r.QuantumUntil = &until }, first && r.Scan != nil)
		if !first {
			return &oas.Note{Note: "in the Quantum Star until " + hourMinute(until) + "Z"}, nil
		}
		s.loginAt(now)
		if r.Scan != nil {
			s.line(fmt.Sprintf("service: the viewer shows the Quantum Star; the scan of hex %d, not started, "+
				"gives way until %sZ", r.Scan.Hex, hourMinute(until)))
			return &oas.Note{Note: "leaving the home star for the Quantum Star; the scan logs in again when you switch back"}, nil
		}
		s.line("service: the viewer shows the Quantum Star; watching it until " + hourMinute(until) + "Z")
		return &oas.Note{Note: "opening the Quantum Star; a visit under way finishes first"}, nil
	case oas.StarChoiceStarHome:
		if FlareWatchDue(r.FlareStart, r.FlareEnd, now) && r.Scan == nil {
			return (*oas.ShowStarConflict)(refused(409, "a flare-up is under way: the game stays in the Quantum "+
				"Star until "+dayHourMinute(*r.FlareEnd)+"Z")), nil
		}
		if r.QuantumUntil == nil {
			return &oas.Note{Note: "the game is with the home star"}, nil
		}
		s.change(func(r *state.Requests) { r.QuantumUntil = nil }, true)
		s.loginAt(now)
		s.line("service: the viewer shows the home star; the Quantum Star watch was ended")
		if r.Scan != nil {
			return &oas.Note{Note: fmt.Sprintf("leaving the Quantum Star; the scan of hex %d logs in again", r.Scan.Hex)}, nil
		}
		return &oas.Note{Note: "leaving the Quantum Star and visiting home"}, nil
	}
	return (*oas.ShowStarBadRequest)(refused(400, "the star is home or quantum")), nil
}

// GetLog answers GET /api/log: the lines from a number on; without one, the last 50.
func (s *Service) GetLog(_ context.Context, params oas.GetLogParams) (*oas.LogLines, error) {
	last, lines := s.Log.Since(params.Since.Or(s.Log.Count() - 50))
	return &oas.LogLines{Last: last, Lines: lines}, nil
}
