package scheduler

import (
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/hades-star-labs/argus/internal/api/oas"
	"github.com/hades-star-labs/argus/internal/pilot"
	"github.com/hades-star-labs/argus/internal/state"
)

// standIn is a driven pilot: each piece of work is reported on calls and answered by the test through answers.
type standIn struct {
	mu           sync.Mutex
	calls        chan string
	answers      chan pilot.Ended
	progress     pilot.Progress
	duties       []pilot.Duties
	stops        int
	scanEnds     []bool
	notes        []string
	forced       []string
	orders       []pilot.Order
	watches      []bool // peek, per watch
	whiteWatches []time.Time
	until        []time.Time
	visits       []bool // prep, per visit
}

func newStandIn() *standIn {
	return &standIn{calls: make(chan string, 16), answers: make(chan pilot.Ended, 16)}
}

func (p *standIn) work(name string) (pilot.Ended, error) {
	p.calls <- name
	return <-p.answers, nil
}

func (p *standIn) Visit(_ context.Context, _ int, _, _, prep bool) (pilot.Ended, error) {
	p.mu.Lock()
	p.visits = append(p.visits, prep)
	p.mu.Unlock()
	return p.work("visit")
}

func (p *standIn) Scan(context.Context, state.Scan, bool) (pilot.Ended, error) { return p.work("scan") }

func (p *standIn) Watch(_ context.Context, _ int, until time.Time, peek bool) (pilot.Ended, error) {
	p.mu.Lock()
	p.watches = append(p.watches, peek)
	p.until = append(p.until, until)
	p.mu.Unlock()
	return p.work("watch")
}

func (p *standIn) WatchWhiteStar(_ context.Context, _ int, until time.Time) (pilot.Ended, error) {
	p.mu.Lock()
	p.whiteWatches = append(p.whiteWatches, until)
	p.mu.Unlock()
	return p.work("whitestar")
}

func (p *standIn) Stop(context.Context) (bool, error) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.stops++
	return true, nil
}

func (p *standIn) Progress(context.Context) (pilot.Progress, error) {
	p.mu.Lock()
	defer p.mu.Unlock()
	return p.progress, nil
}

func (p *standIn) SetDuties(_ context.Context, d pilot.Duties) error {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.duties = append(p.duties, d)
	return nil
}

func (p *standIn) Order(_ context.Context, order pilot.Order) (string, error) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.orders = append(p.orders, order)
	if order.Ship != 61171 {
		return "", &pilot.Refusal{Op: "order", Text: "no ship of the account's by that id in this star"}
	}
	return "moving Transport 61171", nil
}

func (p *standIn) Force(_ context.Context, action string) (string, error) {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.forced = append(p.forced, action)
	if action == "artifacts" {
		return "", &pilot.Refusal{Op: "force", Text: "shipments are switched off"}
	}
	return "a shipment check now", nil
}

func (p *standIn) Note(_ context.Context, line string) error {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.notes = append(p.notes, line)
	return nil
}

func (p *standIn) ScanEnd(_ context.Context, kept bool) error {
	p.mu.Lock()
	defer p.mu.Unlock()
	p.scanEnds = append(p.scanEnds, kept)
	return nil
}

func (p *standIn) noted(part string) bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	for _, line := range p.notes {
		if strings.Contains(line, part) {
			return true
		}
	}
	return false
}

// service is a service on a new state folder holding requests and a login.info, so it is not idle.
func service(t *testing.T, requests state.Requests) (*Service, *standIn, string) {
	t.Helper()
	dir := t.TempDir()
	if err := requests.Save(filepath.Join(dir, "service.json")); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(dir, "login.info"), nil, 0o600); err != nil {
		t.Fatal(err)
	}
	p := newStandIn()
	return New(p, dir, t.TempDir(), false, false), p, dir
}

func run(t *testing.T, s *Service) {
	t.Helper()
	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() { s.Run(ctx); close(done) }()
	t.Cleanup(func() {
		cancel()
		select {
		case <-done:
		case <-time.After(5 * time.Second):
			t.Error("the loop did not end")
		}
	})
}

func expect(t *testing.T, p *standIn, want string) {
	t.Helper()
	select {
	case got := <-p.calls:
		if got != want {
			t.Fatalf("the pilot was asked for a %s, not a %s", got, want)
		}
	case <-time.After(5 * time.Second):
		t.Fatalf("no %s was asked for", want)
	}
}

func eventually(t *testing.T, what string, ok func() bool) {
	t.Helper()
	for deadline := time.Now().Add(5 * time.Second); time.Now().Before(deadline); time.Sleep(10 * time.Millisecond) {
		if ok() {
			return
		}
	}
	t.Fatalf("never: %s", what)
}

func saved(dir string) state.Requests { return state.Load(filepath.Join(dir, "service.json")) }

// quiet is the requests with the next flare-up two days off and its timers just read, so nothing comes of it.
func quiet(r state.Requests) state.Requests {
	start, end := time.Now().Add(48*time.Hour), time.Now().Add(72*time.Hour)
	r.FlareStart, r.FlareEnd, r.FlareReadAt = &start, &end, past()
	return r
}

// near says whether two times are the same as service.json keeps them, to a tenth of a microsecond.
func near(a, b time.Time) bool { return a.Sub(b).Abs() < 100*time.Nanosecond }

func past() *time.Time {
	t := time.Now().Add(-time.Minute)
	return &t
}

func TestAVisitIsMadeWhenDueAndTheNextPlannedAnHourOn(t *testing.T) {
	asked := quiet(state.Defaults())
	asked.NextVisit = past()
	s, p, dir := service(t, asked)
	run(t, s)
	expect(t, p, "visit")
	p.answers <- pilot.Ended{Why: "no reason given"}
	eventually(t, "the next visit is planned", func() bool { return p.noted("next visit at ") })
	next := saved(dir).NextVisit
	if next == nil || next.Before(time.Now().Add(59*time.Minute)) || next.After(time.Now().Add(71*time.Minute)) {
		t.Errorf("the next visit is at %v", next)
	}
	if !p.noted("service: visiting") {
		t.Errorf("notes %v", p.notes)
	}
}

func TestAScanTakenByThePhoneComesBackBeforeItsNextRoll(t *testing.T) {
	asked := state.Defaults()
	asked.Scan = &state.Scan{Hex: 28}
	asked.NextVisit = past()
	s, p, dir := service(t, asked)
	roll := time.Now().Add(40 * time.Minute)
	p.progress = pilot.Progress{Scan: &pilot.ScanProgress{RollsAt: []time.Time{roll}}}
	run(t, s)
	expect(t, p, "scan")
	reason := 103
	p.answers <- pilot.Ended{Reason: &reason, Why: "the account logged in on another device"}
	eventually(t, "it comes back for the roll", func() bool { return p.noted("the phone has the account") })
	if next := saved(dir).NextVisit; next == nil || !near(*next, roll.Add(-RollLead)) {
		t.Errorf("back at %v, not %v", next, roll.Add(-RollLead))
	}
	if saved(dir).Scan == nil {
		t.Error("the scan was dropped")
	}
}

func TestARevealedScanIsOverAndVisitsGoOn(t *testing.T) {
	asked := quiet(state.Defaults())
	asked.Scan = &state.Scan{Hex: 28}
	asked.NextVisit = past()
	s, p, dir := service(t, asked)
	run(t, s)
	expect(t, p, "scan")
	p.answers <- pilot.Ended{Revealed: true, Result: 0}
	expect(t, p, "visit")
	if saved(dir).Scan != nil || !p.noted("the scan of hex 28 is over (result 0)") {
		t.Errorf("the scan is %+v; notes %v", saved(dir).Scan, p.notes)
	}
	p.mu.Lock()
	if len(p.scanEnds) != 1 || !p.scanEnds[0] {
		t.Errorf("scan ends %v", p.scanEnds)
	}
	p.mu.Unlock()
	p.answers <- pilot.Ended{}
}

// A scan whose stretch ended before the scan started (its login landed in another star) is kept and tried again a
// minute on, three times, before it is given up.
func TestAScanThatEndedBeforeItStartedIsTriedAgain(t *testing.T) {
	asked := quiet(state.Defaults())
	asked.Scan = &state.Scan{Hex: 28}
	asked.NextVisit = past()
	s, p, dir := service(t, asked)
	run(t, s)
	expect(t, p, "scan")
	p.answers <- pilot.Ended{Result: 1}
	eventually(t, "it tries again", func() bool { return p.noted("the scan of hex 28 ended before it started (result 1)") })
	if saved(dir).Scan == nil {
		t.Error("the scan was dropped")
	}
	if next := saved(dir).NextVisit; next == nil || next.Sub(time.Now().Add(time.Minute)).Abs() > time.Second {
		t.Errorf("back at %v", next)
	}
	if s.scanRetries != 1 {
		t.Errorf("%d tries", s.scanRetries)
	}
}

func TestAPauseStartsNoLogin(t *testing.T) {
	asked := state.Defaults()
	asked.NextVisit = past()
	later := time.Now().Add(time.Hour)
	asked.PausedUntil = &later
	s, p, _ := service(t, asked)
	run(t, s)
	eventually(t, "paused", func() bool { return p.noted("service: paused until ") })
	select {
	case call := <-p.calls:
		t.Errorf("a %s while paused", call)
	case <-time.After(200 * time.Millisecond):
	}
}

func TestARunThatEndedUncleanPausesTheNext(t *testing.T) {
	asked := state.Defaults()
	asked.NextVisit = past()
	s, p, dir := service(t, asked)
	if err := os.WriteFile(filepath.Join(dir, "service.running"), []byte("1\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	run(t, s)
	eventually(t, "paused", func() bool { return p.noted("no clean stop (1 in a day): no login for 30 minutes") })
	paused := saved(dir).PausedUntil
	if paused == nil || paused.Before(time.Now().Add(29*time.Minute)) {
		t.Errorf("paused until %v", paused)
	}
	if _, err := os.Stat(filepath.Join(dir, "abnormal-ends.tsv")); err != nil {
		t.Error(err)
	}
	s.Stopped()
	if _, err := os.Stat(filepath.Join(dir, "service.running")); !os.IsNotExist(err) {
		t.Errorf("the marker is still there: %v", err)
	}
}

func TestTheFlareUpsTimersAreReadThenItIsWatched(t *testing.T) {
	asked := state.Defaults()
	asked.NextVisit = past()
	s, p, dir := service(t, asked)
	run(t, s)
	expect(t, p, "watch") // no flare-up known: its timers are read first
	read := time.Now()
	p.answers <- pilot.Ended{Timers: &[2]int{20 * 60, 0}, TimersAt: &read} // the next begins in a minute
	expect(t, p, "watch")                                                  // within FlareWatchLead of the start: watched
	r := saved(dir)
	if r.FlareStart == nil || r.QuantumUntil == nil || !near(*r.QuantumUntil, r.FlareEnd.Add(FlareWatchMargin)) {
		t.Errorf("requests %+v", r)
	}
	p.mu.Lock()
	if len(p.watches) != 2 || !p.watches[0] || p.watches[1] || !near(p.until[1], *r.QuantumUntil) {
		t.Errorf("watches %v until %v", p.watches, p.until)
	}
	p.mu.Unlock()
	p.answers <- pilot.Ended{FlareOver: true}
	expect(t, p, "watch") // the next flare-up's timers are read afresh
	if r := saved(dir); r.QuantumUntil != nil || r.FlareStart != nil {
		t.Errorf("after the flare-up %+v", r)
	}
	p.answers <- pilot.Ended{Why: "server error"}
}

func TestAPauseDuringAVisitEndsIt(t *testing.T) {
	asked := quiet(state.Defaults())
	asked.NextVisit = past()
	s, p, _ := service(t, asked)
	run(t, s)
	expect(t, p, "visit")
	if _, err := s.Pause(context.Background(), oas.NewOptMinutes(oas.Minutes{Minutes: oas.NewOptInt(30)})); err != nil {
		t.Fatal(err)
	}
	p.mu.Lock()
	stops := p.stops
	p.mu.Unlock()
	if stops != 1 {
		t.Errorf("%d stops", stops)
	}
	p.answers <- pilot.Ended{Interrupted: true}
}

// The API, as the pilot's TheApiAndTheViewerAnswer checks it: a scan asked for, refused twice over, cancelled; a pause;
// the duties; the buttons; a restart's readiness.
func TestTheApiAnswers(t *testing.T) {
	s, p, dir := service(t, state.Defaults())
	ctx := context.Background()
	s.start()
	if status, _ := s.GetStatus(ctx); !status.Duties.Mining {
		t.Error("no duties")
	}
	if res, _ := s.AskScan(ctx, &oas.ScanSettings{Hex: 40}); !is(res, 400) {
		t.Errorf("hex 40: %#v", res)
	}
	if res, _ := s.AskScan(ctx, &oas.ScanSettings{Hex: 26, Toward: []string{"26"}, Face: oas.NewOptBool(true), DryRun: oas.NewOptBool(true)}); is(res, 0) {
		t.Errorf("hex 26: %#v", res)
	}
	if r := saved(dir); r.Scan == nil || r.Scan.Hex != 26 || !r.Scan.DryRun || r.Scan.Toward[0] != "26" {
		t.Errorf("saved %+v", r.Scan)
	}
	if res, _ := s.AskScan(ctx, &oas.ScanSettings{Hex: 27}); !is(res, 409) {
		t.Errorf("a second scan: %#v", res)
	}
	if res, _ := s.CancelScan(ctx); is(res, 0) || saved(dir).Scan != nil {
		t.Errorf("cancel: %#v", res)
	}
	if res, _ := s.CancelScan(ctx); !is(res, 404) {
		t.Errorf("cancel again: %#v", res)
	}

	res, _ := s.Pause(ctx, oas.NewOptMinutes(oas.Minutes{Minutes: oas.NewOptInt(30)}))
	paused, ok := res.(*oas.Paused)
	if !ok || paused.PausedUntil.Before(time.Now().Add(29*time.Minute)) || paused.PausedUntil.After(time.Now().Add(31*time.Minute)) {
		t.Errorf("pause: %#v", res)
	}
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("shipments")}); !is(res, 409) {
		t.Errorf("a button while paused: %#v", res)
	}
	if _, _ = s.Resume(ctx); saved(dir).PausedUntil != nil {
		t.Error("still paused")
	}
	if res, _ := s.Pause(ctx, oas.OptMinutes{}); !is(res, 400) {
		t.Errorf("a pause of nothing: %#v", res)
	}

	if _, _ = s.SetDuties(ctx, oas.NewOptDutiesChange(oas.DutiesChange{Mining: oas.NewOptBool(false)})); saved(dir).Mining || !saved(dir).Shipments {
		t.Errorf("duties %+v", saved(dir))
	}
	p.mu.Lock()
	if last := p.duties[len(p.duties)-1]; last.Mining || !last.Shipments {
		t.Errorf("the pilot's duties %+v", last)
	}
	p.mu.Unlock()

	// The overlay's buttons: logged out, they log in now; mining is refused during a scan.
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("dance")}); !is(res, 400) {
		t.Errorf("dance: %#v", res)
	}
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("shipments")}); !noted(res, "logging in now") {
		t.Errorf("shipments: %#v", res)
	}
	if next := saved(dir).NextVisit; next == nil || next.After(time.Now()) || next.Before(time.Now().Add(-time.Minute)) {
		t.Errorf("the next visit is at %v", next)
	}
	_, _ = s.AskScan(ctx, &oas.ScanSettings{Hex: 26})
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("mining")}); !is(res, 409) {
		t.Errorf("mining in a scan: %#v", res)
	}
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("artifacts")}); !noted(res, "logging in now") {
		t.Errorf("artifacts: %#v", res)
	}
	_, _ = s.CancelScan(ctx)
	_, _ = s.AskScan(ctx, &oas.ScanSettings{Hex: 26, Mining: oas.NewOptBool(true)})
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("mining")}); !is(res, 409) ||
		!strings.Contains(res.(*oas.ForceConflict).Response.Error, "keeps the Miner at work itself") {
		t.Errorf("mining in a scan that mines: %#v", res)
	}
	// Once started in the game, a scan cannot be cancelled.
	p.mu.Lock()
	p.progress = pilot.Progress{Scan: &pilot.ScanProgress{Started: true}}
	p.mu.Unlock()
	if res, _ := s.CancelScan(ctx); !is(res, 409) {
		t.Errorf("cancelling a started scan: %#v", res)
	}
	p.mu.Lock()
	p.progress = pilot.Progress{}
	p.mu.Unlock()
	_, _ = s.CancelScan(ctx)

	// Logged in, the buttons are the pilot's to answer, its refusal a conflict.
	s.mu.Lock()
	s.inGame = true
	s.mu.Unlock()
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("shipments")}); !noted(res, "a shipment check now") {
		t.Errorf("shipments in the game: %#v", res)
	}
	if res, _ := s.Force(ctx, &oas.ForceAction{Action: oas.NewOptString("artifacts")}); !is(res, 409) {
		t.Errorf("artifacts with shipments off: %#v", res)
	}
	s.mu.Lock()
	s.inGame = false
	s.mu.Unlock()

	// A login due (the cancelled scan asked for one now) is a visit about to start: not ready.
	if ready, _ := s.UpdateReady(ctx); ready.Ready || s.holding {
		t.Errorf("ready with a login due: %+v", ready)
	}
	s.mu.Lock()
	s.nextLogin = time.Now().Add(30 * time.Minute)
	s.mu.Unlock()
	if ready, _ := s.UpdateReady(ctx); !ready.Ready || !s.holding {
		t.Errorf("not ready with nothing due: %+v", ready)
	}
	p.mu.Lock()
	p.progress = pilot.Progress{Flying: true}
	p.mu.Unlock()
	if ready, _ := s.UpdateReady(ctx); ready.Ready || ready.Reason.Or("") != "a run is flying" {
		t.Errorf("ready with a run flying: %+v", ready)
	}

	// The log comes from the pilot's events.
	s.Log.Event(pilot.Event{Kind: "log", Line: "one"})
	s.Log.Event(pilot.Event{Kind: "dropped", Lines: 3})
	if lines, _ := s.GetLog(ctx, oas.GetLogParams{Since: oas.NewOptInt(0)}); lines.Last != 1 || len(lines.Lines) != 2 {
		t.Errorf("log %+v", lines)
	}
}

// is says whether an answer is a refusal with that status; 0 for a refusal of any.
func is(answer any, status int) bool {
	var code int
	switch a := answer.(type) {
	case *oas.ErrorStatusCode:
		code = a.StatusCode
	case *oas.AskScanBadRequest:
		code = a.StatusCode
	case *oas.AskScanConflict:
		code = a.StatusCode
	case *oas.CancelScanNotFound:
		code = a.StatusCode
	case *oas.CancelScanConflict:
		code = a.StatusCode
	case *oas.ForceBadRequest:
		code = a.StatusCode
	case *oas.ForceConflict:
		code = a.StatusCode
	case *oas.ShowStarBadRequest:
		code = a.StatusCode
	case *oas.OrderConflict:
		code = a.StatusCode
	case *oas.ShowStarConflict:
		code = a.StatusCode
	default:
		return false
	}
	return status == 0 || code == status
}

// notedFirst says whether the answer is a note beginning with the words given.
func notedFirst(answer any, words string) bool {
	n, ok := answer.(*oas.Note)
	return ok && strings.HasPrefix(n.Note, words)
}

func noted(answer any, note string) bool {
	n, ok := answer.(*oas.Note)
	return ok && n.Note == note
}

// The viewer's orders go to the login under way, which answers them; logged out or paused, they are refused.
func TestTheViewersOrdersGoToTheLoginUnderWay(t *testing.T) {
	s, p, _ := service(t, state.Defaults())
	ctx := context.Background()
	move := &oas.Order{Kind: oas.OrderKindMove, Star: oas.NewOptOrderStar(oas.OrderStarQuantum), Ship: 61171, To: oas.NewOptInt(65)}
	if res, _ := s.Order(ctx, move); !is(res, 409) {
		t.Errorf("logged out: %#v", res)
	}
	s.mu.Lock()
	s.inGame = true
	s.mu.Unlock()
	if res, _ := s.Order(ctx, move); !noted(res, "moving Transport 61171") {
		t.Errorf("a move: %#v", res)
	}
	other := &oas.Order{Kind: oas.OrderKindGate, Ship: 7, Gate: oas.NewOptInt(65), Load: oas.NewOptInt(5655)}
	if res, _ := s.Order(ctx, other); !is(res, 409) ||
		res.(*oas.OrderConflict).Response.Error != "no ship of the account's by that id in this star" {
		t.Errorf("another's ship: %#v", res)
	}
	p.mu.Lock()
	if len(p.orders) != 2 || p.orders[0].Star != "quantum" || p.orders[0].To == nil || *p.orders[0].To != 65 ||
		p.orders[0].Gate != nil || p.orders[1].Load == nil || *p.orders[1].Load != 5655 {
		t.Errorf("the pilot's orders %+v", p.orders)
	}
	p.mu.Unlock()
	_, _ = s.Pause(ctx, oas.NewOptMinutes(oas.Minutes{Minutes: oas.NewOptInt(30)}))
	if res, _ := s.Order(ctx, move); !is(res, 409) {
		t.Errorf("paused: %#v", res)
	}
	s.mu.Lock()
	s.inGame = false
	s.mu.Unlock()
}

// What the API does not describe is refused before the service sees it: {"error": ...}, with its status.
func TestAnUnknownRequestIsRefused(t *testing.T) {
	s, _, _ := service(t, state.Defaults())
	handler, err := s.Handler()
	if err != nil {
		t.Fatal(err)
	}
	server := httptest.NewServer(handler)
	t.Cleanup(server.Close)
	send := func(method, path, body string) (int, string) {
		request, _ := http.NewRequest(method, server.URL+path, strings.NewReader(body))
		request.Header.Set("Content-Type", "application/json")
		response, err := http.DefaultClient.Do(request)
		if err != nil {
			t.Fatal(err)
		}
		defer func() { _ = response.Body.Close() }()
		var answer struct {
			Error string `json:"error"`
		}
		_ = json.NewDecoder(response.Body).Decode(&answer)
		return response.StatusCode, answer.Error
	}
	if code, text := send("GET", "/api/elsewhere", ""); code != 404 || text != "no GET /api/elsewhere" {
		t.Errorf("an unknown path: %d %q", code, text)
	}
	if code, text := send("PUT", "/api/status", "{}"); code != 404 || text != "no PUT /api/status" {
		t.Errorf("an unknown method: %d %q", code, text)
	}
	if code, text := send("POST", "/api/scan", `{"hex": "twenty"}`); code != 400 || text == "" {
		t.Errorf("a body that does not decode: %d %q", code, text)
	}
}

// The viewer's switch: the Quantum Star is watched for ViewerWatch and kept by asking again, never cut short; home ends
// the watch and visits at once. A scan not started gives way; one started keeps the game home. A flare-up's watch keeps
// it in the Quantum Star, a pause keeps it out.
func TestTheViewersSwitchPutsItsStarInTheGame(t *testing.T) {
	ctx := context.Background()
	quantum := &oas.StarChoice{Star: oas.StarChoiceStarQuantum}
	home := &oas.StarChoice{Star: oas.StarChoiceStarHome}

	s, _, dir := service(t, quiet(state.Defaults()))
	s.start()
	if res, _ := s.ShowStar(ctx, home); !noted(res, "the game is with the home star") {
		t.Errorf("home with no watch: %#v", res)
	}
	if res, _ := s.ShowStar(ctx, quantum); !noted(res, "opening the Quantum Star; a visit under way finishes first") {
		t.Errorf("the Quantum Star: %#v", res)
	}
	first := saved(dir).QuantumUntil
	if first == nil || first.Before(time.Now().Add(ViewerWatch-time.Minute)) || first.After(time.Now().Add(ViewerWatch)) {
		t.Fatalf("watched until %v", first)
	}
	if res, _ := s.ShowStar(ctx, quantum); !notedFirst(res, "in the Quantum Star until") {
		t.Errorf("asked again: %#v", res)
	}
	if again := saved(dir).QuantumUntil; again == nil || again.Before(*first) {
		t.Errorf("asked again, watched until %v", again)
	}
	if res, _ := s.ShowStar(ctx, home); !noted(res, "leaving the Quantum Star and visiting home") || saved(dir).QuantumUntil != nil {
		t.Errorf("home: %#v", res)
	}
	if next := saved(dir).NextVisit; next == nil || next.After(time.Now()) {
		t.Errorf("no visit now: %v", next)
	}

	// A longer watch is kept as it is.
	long := time.Now().Add(5 * time.Hour)
	s.change(func(r *state.Requests) { r.QuantumUntil = &long }, false)
	if res, _ := s.ShowStar(ctx, quantum); !notedFirst(res, "in the Quantum Star until") {
		t.Errorf("under a longer watch: %#v", res)
	}
	if kept := saved(dir).QuantumUntil; kept == nil || !near(*kept, long) {
		t.Errorf("the longer watch became %v", kept)
	}

	// A flare-up's watch stays.
	start, end := time.Now().Add(-time.Hour), time.Now().Add(23*time.Hour)
	s.change(func(r *state.Requests) { r.FlareStart, r.FlareEnd = &start, &end }, false)
	if res, _ := s.ShowStar(ctx, home); !is(res, 409) || saved(dir).QuantumUntil == nil {
		t.Errorf("home in a flare-up: %#v", res)
	}

	// A scan not started gives way: its login ends, and home gives the account back to it.
	scanning := quiet(state.Defaults())
	scanning.Scan = &state.Scan{Hex: 28}
	s, p, dir := service(t, scanning)
	s.start()
	if res, _ := s.ShowStar(ctx, quantum); !notedFirst(res, "leaving the home star for the Quantum Star") || saved(dir).QuantumUntil == nil {
		t.Errorf("the Quantum Star before the scanner starts: %#v", res)
	}
	if res, _ := s.ShowStar(ctx, home); !noted(res, "leaving the Quantum Star; the scan of hex 28 logs in again") || saved(dir).QuantumUntil != nil {
		t.Errorf("home during the scan's run-up: %#v", res)
	}

	// Once the scanner has started, the game stays home.
	p.mu.Lock()
	p.progress = pilot.Progress{Scan: &pilot.ScanProgress{Started: true}}
	p.mu.Unlock()
	if res, _ := s.ShowStar(ctx, quantum); !is(res, 409) || saved(dir).QuantumUntil != nil ||
		!strings.Contains(res.(*oas.ShowStarConflict).Response.Error, "the scanner has started the scan of hex 28") {
		t.Errorf("the Quantum Star with the scanner started: %#v", res)
	}

	// A pause keeps it out.
	paused := quiet(state.Defaults())
	until := time.Now().Add(time.Hour)
	paused.PausedUntil = &until
	s, _, _ = service(t, paused)
	s.start()
	if res, _ := s.ShowStar(ctx, quantum); !is(res, 409) {
		t.Errorf("the Quantum Star while paused: %#v", res)
	}
}

// Asked for during a scan's run-up, the Quantum Star is watched in place of the scan, and the scan logs in again after.
func TestAScanNotStartedGivesWayToTheViewersQuantumStar(t *testing.T) {
	scanning := quiet(state.Defaults())
	scanning.Scan = &state.Scan{Hex: 28}
	scanning.NextVisit = past()
	s, p, _ := service(t, scanning)
	// The scan, when it logs in again, comes back for a roll 40 minutes away once the phone has the account.
	p.progress = pilot.Progress{Scan: &pilot.ScanProgress{RollsAt: []time.Time{time.Now().Add(40 * time.Minute)}}}
	run(t, s)
	expect(t, p, "scan")
	if res, _ := s.ShowStar(context.Background(), &oas.StarChoice{Star: oas.StarChoiceStarQuantum}); !notedFirst(res, "leaving the home star") {
		t.Fatalf("the Quantum Star: %#v", res)
	}
	eventually(t, "the scan's login asked to end", func() bool { p.mu.Lock(); defer p.mu.Unlock(); return p.stops > 0 })
	p.answers <- pilot.Ended{Interrupted: true}
	expect(t, p, "watch")
	if res, _ := s.ShowStar(context.Background(), &oas.StarChoice{Star: oas.StarChoiceStarHome}); !notedFirst(res, "leaving the Quantum Star") {
		t.Fatalf("home: %#v", res)
	}
	p.answers <- pilot.Ended{Interrupted: true}
	expect(t, p, "scan")
	reason := 103
	p.answers <- pilot.Ended{Reason: &reason, Why: "the account logged in on another device"}
	eventually(t, "the scan waits for its roll", func() bool { return p.noted("the phone has the account") })
}

func TestAWhiteStarWatchComesBeforeAScanNotStarted(t *testing.T) {
	scanning := quiet(state.Defaults())
	scanning.Scan = &state.Scan{Hex: 28}
	scanning.NextVisit = past()
	s, p, _ := service(t, scanning)
	p.progress = pilot.Progress{Scan: &pilot.ScanProgress{RollsAt: []time.Time{time.Now().Add(40 * time.Minute)}}}
	run(t, s)
	expect(t, p, "scan")
	if _, err := s.WatchWhiteStar(context.Background(), oas.NewOptMinutes(oas.Minutes{Minutes: oas.NewOptInt(15)})); err != nil {
		t.Fatal(err)
	}
	eventually(t, "the scan's login asked to end", func() bool { p.mu.Lock(); defer p.mu.Unlock(); return p.stops > 0 })
	p.answers <- pilot.Ended{Interrupted: true}
	expect(t, p, "whitestar")
	p.mu.Lock()
	until := p.whiteWatches[0]
	p.mu.Unlock()
	if gap := time.Until(until) - 15*time.Minute; gap > time.Second || gap < -time.Second {
		t.Fatalf("watched until %v", until)
	}
	if _, err := s.EndWhiteStarWatch(context.Background()); err != nil {
		t.Fatal(err)
	}
	p.answers <- pilot.Ended{Interrupted: true}
	expect(t, p, "scan")
	reason := 103
	p.answers <- pilot.Ended{Reason: &reason, Why: "the account logged in on another device"}
	eventually(t, "the scan waits for its roll", func() bool { return p.noted("the phone has the account") })
}

func TestAWhiteStarWatchEndsWithALookAhead(t *testing.T) {
	requests := quiet(state.Defaults())
	until := time.Now().Add(15 * time.Minute)
	requests.WhiteUntil = &until
	s, p, _ := service(t, requests)
	s.LookAhead = func(context.Context) ([]string, error) {
		return []string{"lost ahead: ours: 1 destroyed"}, nil
	}
	run(t, s)
	expect(t, p, "whitestar")
	p.answers <- pilot.Ended{Interrupted: true}
	eventually(t, "the look ahead was logged", func() bool {
		return p.noted("White Star look-ahead: lost ahead: ours: 1 destroyed")
	})
	// The watch's time is not up, so the loop has gone back to it meanwhile; the phone taking the account holds it.
	expect(t, p, "whitestar")
	reason := 103
	p.answers <- pilot.Ended{Reason: &reason, Why: "the account logged in on another device"}
}

func TestAWhiteStarWatchWaitsForAStartedScanWithoutEndingItsLogin(t *testing.T) {
	scanning := quiet(state.Defaults())
	scanning.Scan = &state.Scan{Hex: 28}
	scanning.NextVisit = past()
	s, p, _ := service(t, scanning)
	p.progress = pilot.Progress{Scan: &pilot.ScanProgress{Started: true, RollsAt: []time.Time{time.Now().Add(4 * time.Minute)}}}
	run(t, s)
	expect(t, p, "scan")
	if _, err := s.WatchWhiteStar(context.Background(), oas.NewOptMinutes(oas.Minutes{Minutes: oas.NewOptInt(15)})); err != nil {
		t.Fatal(err)
	}
	eventually(t, "the watch was noted as waiting", func() bool { return p.noted("waits for the running scan") })
	p.mu.Lock()
	stops := p.stops
	p.mu.Unlock()
	if stops != 0 {
		t.Fatalf("the scan's login was asked to end %d times", stops)
	}
	reason := 103
	p.answers <- pilot.Ended{Reason: &reason, Why: "the account logged in on another device"}
}
