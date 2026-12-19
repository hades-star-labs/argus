package scheduler

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"math/rand/v2"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/hades-star-labs/argus/internal/pilot"
	"github.com/hades-star-labs/argus/internal/state"
)

// Pilot is the driven pilot (internal/pilot's Link), as the scheduler asks it.
type Pilot interface {
	Visit(ctx context.Context, number int, mining, shipments, prep bool) (pilot.Ended, error)
	Scan(ctx context.Context, settings state.Scan, shipments bool) (pilot.Ended, error)
	Watch(ctx context.Context, number int, until time.Time, peek bool) (pilot.Ended, error)
	WatchWhiteStar(ctx context.Context, number int, until time.Time) (pilot.Ended, error)
	Stop(ctx context.Context) (bool, error)
	Progress(ctx context.Context) (pilot.Progress, error)
	SetDuties(ctx context.Context, d pilot.Duties) error
	Force(ctx context.Context, action string) (string, error)
	Order(ctx context.Context, order pilot.Order) (string, error)
	Note(ctx context.Context, line string) error
	ScanEnd(ctx context.Context, kept bool) error
}

const (
	visitEvery         = 60 * time.Minute
	visitJitter        = 10 * time.Minute
	heartbeatEvery     = 15 * time.Second
	peekLimit          = 5 * time.Minute  // a read of the flare-up's timers takes at most this long
	peekRetry          = 60 * time.Minute // and after one that failed, the next comes no sooner
	holdLongest        = 10 * time.Minute // an update's hold lapses after this
	quickly            = 5 * time.Second  // for an ask that is answered at once
	abnormalPause      = 30 * time.Minute
	scanRetriesAllowed = 3 // tries again for a scan whose stretch ended before it started
	abnormalsAllowed   = 3
	abnormalHalt       = 30 * 24 * time.Hour
	statusLines        = 15
)

// clock is the time as the service keeps it: in UTC, to the tenth of a microsecond service.json keeps.
func clock() time.Time { return time.Now().UTC().Truncate(100 * time.Nanosecond) }

// Service is the long-running service: it keeps the
// requests, decides when to log in, and has the pilot do each piece of work.
type Service struct {
	pilot    Pilot
	stateDir string // <state>: service.json, service.running, abnormal-ends.tsv
	out      string // the recordings: live/home.json, live/service.json
	dryRun   bool
	now      func() time.Time
	Log      *Lines
	// LookAhead, when set, plays the last White Star watch's recording on with no new orders and gives its report's
	// lines (pilot.LookAhead). It runs once a watch ends, beside the loop, which it never holds up.
	LookAhead func(ctx context.Context) ([]string, error)

	scanRetries int // tries again for the scan asked for, its stretches having ended before it started (runScan)

	mu        sync.Mutex
	requests  state.Requests
	nextLogin time.Time
	activity  string
	inGame    bool
	working   bool // a piece of work is under way
	holding   bool
	holdUntil time.Time
	idle      bool
	progress  pilot.Progress // as last read
	wake      chan struct{}
	number    int
}

// New is the service on a state folder and the recordings, driving the pilot.
func New(p Pilot, stateDir, out string, dryRun, idle bool) *Service {
	return &Service{
		pilot: p, stateDir: stateDir, out: out, dryRun: dryRun, idle: idle, now: clock, Log: NewLines(),
		activity: "starting", wake: make(chan struct{}, 1),
	}
}

func (s *Service) path() string { return filepath.Join(s.stateDir, "service.json") }

// line writes a line into the pilot's log, which comes back to the service's own as an event; with no pilot to take
// it, the service keeps and prints it itself.
func (s *Service) line(text string) {
	ctx, cancel := context.WithTimeout(context.Background(), quickly)
	defer cancel()
	if err := s.pilot.Note(ctx, text); err != nil {
		stamped := time.Now().UTC().Format("2006-01-02 15:04:05Z") + " " + text
		s.Log.Add(stamped)
		log.Print(stamped)
	}
}

func hourMinute(t time.Time) string { return t.UTC().Format("15:04") }

func dayHourMinute(t time.Time) string { return t.UTC().Format("Mon 15:04") }

func (s *Service) setActivity(text string) {
	s.mu.Lock()
	changed := s.activity != text
	s.activity = text
	s.mu.Unlock()
	if changed {
		s.line("service: " + text)
	}
}

// loginAt sets the next login, kept in service.json as well, so a restarted service logs in when this one would have.
func (s *Service) loginAt(when time.Time) {
	s.mu.Lock()
	s.nextLogin = when
	s.requests.NextVisit = &when
	err := s.requests.Save(s.path())
	s.mu.Unlock()
	if err != nil {
		s.line("LOCAL: the requests were not saved: " + err.Error())
	}
}

// change changes the requests, saves them, gives the pilot the duty switches and wakes the loop; with interrupt, the
// login under way ends too.
func (s *Service) change(edit func(r *state.Requests), interrupt bool) {
	s.mu.Lock()
	edit(&s.requests)
	err := s.requests.Save(s.path())
	duties := s.duties()
	working := s.working
	s.mu.Unlock()
	if err != nil {
		s.line("LOCAL: the requests were not saved: " + err.Error())
	}
	ctx, cancel := context.WithTimeout(context.Background(), quickly)
	defer cancel()
	_ = s.pilot.SetDuties(ctx, duties)
	if interrupt && working {
		_, _ = s.pilot.Stop(ctx)
	}
	s.poke()
}

// duties are the switches as asked; called with the lock held.
func (s *Service) duties() pilot.Duties {
	r := s.requests
	return pilot.Duties{Mining: r.Mining, Shipments: r.Shipments, Drones: r.Drones, Research: r.Research, Reserve: r.Reserve}
}

func (s *Service) poke() {
	select {
	case s.wake <- struct{}{}:
	default:
	}
}

// wait waits until the time comes (none: for good), the service stops, or something changes.
func (s *Service) wait(ctx context.Context, until *time.Time) {
	var timer <-chan time.Time
	if until != nil {
		t := time.NewTimer(max(until.Sub(s.now()), 0))
		defer t.Stop()
		timer = t.C
	}
	select {
	case <-ctx.Done():
	case <-timer:
	case <-s.wake:
	}
}

// work runs one piece of work, the service in the game meanwhile, and reads the progress after.
func (s *Service) work(do func(ctx context.Context) (pilot.Ended, error)) (pilot.Ended, error) {
	s.mu.Lock()
	s.inGame, s.working = true, true
	s.number++
	s.mu.Unlock()
	// Work ends when it is over, or when the pilot goes; a stop of the service ends the pilot first.
	ended, err := do(context.Background())
	s.mu.Lock()
	s.inGame, s.working = false, false
	s.mu.Unlock()
	s.readProgress()
	return ended, err
}

func (s *Service) readProgress() pilot.Progress {
	ctx, cancel := context.WithTimeout(context.Background(), quickly)
	defer cancel()
	progress, err := s.pilot.Progress(ctx)
	s.mu.Lock()
	defer s.mu.Unlock()
	if err == nil {
		s.progress = progress
	}
	return s.progress
}

// start reads the requests, gives the pilot its duties, and pauses after a run that ended with no clean stop.
func (s *Service) start() {
	requests := state.Load(s.path())
	now := s.now()
	s.mu.Lock()
	s.requests = requests
	s.nextLogin = now
	if requests.NextVisit != nil && requests.NextVisit.After(now) {
		s.nextLogin = *requests.NextVisit
	}
	s.mu.Unlock()
	if until := s.pauseAfterAbnormalEnd(now); until != nil {
		s.change(func(r *state.Requests) {
			if r.PausedUntil == nil || r.PausedUntil.Before(*until) {
				r.PausedUntil = until
			}
		}, true)
	} else {
		s.change(func(*state.Requests) {}, false)
	}
	marker := strconv.FormatInt(now.Unix(), 10) + "\n"
	if err := os.WriteFile(filepath.Join(s.stateDir, "service.running"), []byte(marker), 0o644); err != nil { //nolint:gosec // read by people
		s.line("LOCAL: " + err.Error())
	}
	if !s.idle {
		if _, err := os.Stat(filepath.Join(s.stateDir, "login.info")); err != nil {
			s.line(filepath.Join(s.stateDir, "login.info") + " is missing: link an account first; staying idle")
			s.mu.Lock()
			s.idle = true
			s.mu.Unlock()
		}
	}
}

// pauseAfterAbnormalEnd: a run that ended with no clean stop leaves service.running behind. The service then waits
// abnormalPause before logging in, so a login does not follow a login straight away, and after abnormalsAllowed such
// ends in a day it pauses for abnormalHalt, until the pause is ended by hand. Each end is a line in abnormal-ends.tsv.
func (s *Service) pauseAfterAbnormalEnd(now time.Time) *time.Time {
	if _, err := os.Stat(filepath.Join(s.stateDir, "service.running")); err != nil {
		return nil
	}
	endsPath := filepath.Join(s.stateDir, "abnormal-ends.tsv")
	ends, _ := os.ReadFile(endsPath) //nolint:gosec // the service's own state
	ends = append(ends, []byte(strconv.FormatInt(now.Unix(), 10)+"\n")...)
	if err := os.WriteFile(endsPath, ends, 0o644); err != nil { //nolint:gosec // read by people
		s.line("LOCAL: " + err.Error())
	}
	inADay := 0
	for _, field := range strings.Fields(string(ends)) {
		if at, err := strconv.ParseInt(field, 10, 64); err == nil && at > now.Unix()-24*3600 {
			inADay++
		}
	}
	if inADay >= abnormalsAllowed {
		s.line(fmt.Sprintf("service: the last run ended with no clean stop, %d times in a day: logging in no more "+
			"(DELETE /api/pause to go on; %s)", inADay, endsPath))
		until := now.Add(abnormalHalt)
		return &until
	}
	s.line(fmt.Sprintf("service: the last run ended with no clean stop (%d in a day): no login for %d minutes",
		inADay, int(abnormalPause.Minutes())))
	until := now.Add(abnormalPause)
	return &until
}

// Stopped marks a clean stop: the next start does not count it as an abnormal end.
func (s *Service) Stopped() {
	s.line("the service is stopping")
	_ = os.Remove(filepath.Join(s.stateDir, "service.running"))
}

// Run is the service's loop, until ctx ends.
func (s *Service) Run(ctx context.Context) {
	s.start()
	var beating sync.WaitGroup
	beating.Go(func() { s.heartbeat(ctx) })
	defer beating.Wait()
	var peekRetryAt time.Time
	tablesReloads := 0
	scanFlareWarned := false
	for ctx.Err() == nil {
		now := s.now()
		s.mu.Lock()
		asked, planned, idle := s.requests, s.nextLogin, s.idle
		if s.holding && !now.Before(s.holdUntil) {
			s.holding = false
			s.mu.Unlock()
			s.line("service: no update came; carrying on")
			s.mu.Lock()
		}
		holding, holdUntil := s.holding, s.holdUntil
		s.mu.Unlock()

		if idle || holding {
			if idle {
				s.setActivity("idle: never logs in")
				s.wait(ctx, nil)
			} else {
				s.setActivity("holding for an update")
				s.wait(ctx, &holdUntil)
			}
			continue
		}
		if asked.PausedUntil != nil && asked.PausedUntil.After(now) {
			paused := *asked.PausedUntil
			s.setActivity("paused until " + hourMinute(paused) + "Z")
			s.wait(ctx, &paused)
			if !s.now().Before(paused) {
				s.change(func(r *state.Requests) { r.PausedUntil = nil }, false)
				s.line("the pause is over")
			}
			continue
		}
		// A White Star watch comes before a scan whose scanner has not started, and before the rest; a started scan
		// keeps the account.
		if asked.WhiteUntil != nil && !asked.WhiteUntil.After(now) {
			s.change(func(r *state.Requests) { r.WhiteUntil = nil }, false)
			s.line("the White Star watch's time is up")
			s.loginAt(now)
			continue
		}
		if asked.WhiteUntil != nil && (asked.Scan == nil || !s.scanStarted()) {
			s.whiteWatch(ctx, *asked.WhiteUntil)
			continue
		}
		// The viewer's Quantum Star comes before a scan whose scanner has not started: the scan logs in again when the
		// watch is over, and plans afresh from the counter as it is then.
		if asked.Scan != nil && asked.QuantumUntil != nil && asked.QuantumUntil.After(now) && !s.scanStarted() {
			s.watch(ctx, *asked.QuantumUntil)
			continue
		}
		if asked.Scan != nil {
			if FlareWatchDue(asked.FlareStart, asked.FlareEnd, now) && !scanFlareWarned {
				s.line(fmt.Sprintf("PROBLEM: a flare-up is under way but the scan of hex %d comes first; the Quantum "+
					"Star is not watched until it is over", asked.Scan.Hex))
				scanFlareWarned = true
			}
			if now.Before(planned) {
				s.setActivity(fmt.Sprintf("scan of hex %d: back in at %sZ", asked.Scan.Hex, hourMinute(planned)))
				s.wait(ctx, &planned)
				continue
			}
			s.runScan(ctx, asked)
			continue
		}
		// The flare-up's schedule: read its timers, then watch it from just before its start (a scan comes first).
		if asked.QuantumUntil == nil {
			due := FlarePeekDue(asked.FlareStart, asked.FlareEnd, asked.FlareReadAt, now)
			if due != nil && !due.After(now) && !now.Before(peekRetryAt) {
				peekRetryAt = s.peek(ctx, now, peekRetryAt)
				continue
			}
			if FlareWatchDue(asked.FlareStart, asked.FlareEnd, now) {
				until := asked.FlareEnd.Add(FlareWatchMargin)
				s.change(func(r *state.Requests) { r.QuantumUntil = &until }, false)
				s.line(fmt.Sprintf("flare-up: it begins at %sZ; watching the Quantum Star until %sZ, with no home visits",
					hourMinute(*asked.FlareStart), dayHourMinute(until)))
				s.loginAt(now)
				continue
			}
		}
		if asked.QuantumUntil != nil && !asked.QuantumUntil.After(now) {
			s.change(func(r *state.Requests) { r.QuantumUntil = nil }, false)
			s.line("the Quantum Star watch's time is up")
			s.loginAt(now)
			continue
		}
		if asked.QuantumUntil != nil {
			if now.Before(planned) {
				s.setActivity("Quantum Star watch: back in at " + hourMinute(planned) + "Z")
				s.wait(ctx, &planned)
				continue
			}
			s.watch(ctx, *asked.QuantumUntil)
			continue
		}
		if now.Before(planned) {
			// Woken sooner for a read of the flare-up's timers, or the watch's start.
			wake := planned
			if due := FlarePeekDue(asked.FlareStart, asked.FlareEnd, asked.FlareReadAt, now); due != nil {
				at := *due
				if peekRetryAt.After(at) {
					at = peekRetryAt
				}
				if at.Before(wake) {
					wake = at
				}
			}
			if asked.FlareStart != nil {
				if watch := asked.FlareStart.Add(-FlareWatchLead); watch.After(now) && watch.Before(wake) {
					wake = watch
				}
			}
			s.setActivity("next visit at " + hourMinute(planned) + "Z")
			s.wait(ctx, &wake)
			continue
		}
		if s.visit(ctx, asked, now, &tablesReloads) {
			continue
		}
	}
}

// runScan runs one stretch of the scan, then decides what comes next.
func (s *Service) runScan(ctx context.Context, asked state.Requests) {
	settings := *asked.Scan
	dry := ""
	if settings.DryRun {
		dry = " (dry run)"
	}
	s.setActivity(fmt.Sprintf("scanning hex %d%s", settings.Hex, dry))
	ended, err := s.work(func(ctx context.Context) (pilot.Ended, error) {
		return s.pilot.Scan(ctx, settings, asked.Shipments)
	})
	if ctx.Err() != nil {
		return
	}
	if err != nil {
		s.failed("scan", err)
		return
	}
	if ended.TakenByPhone() {
		back := s.scanReturn()
		s.loginAt(back)
		s.line("the phone has the account; logging in again at " + hourMinute(back) + "Z for the scan")
		return
	}
	// A pause or a change of request; the loop decides what comes next.
	if ended.Interrupted {
		return
	}
	// A scan that had not started when its stretch ended (the client away from its home star, say) is tried again a
	// minute on, a few times, before it is given up.
	if !ended.Revealed && !s.scanStarted() && s.scanRetries < scanRetriesAllowed {
		s.scanRetries++
		back := s.now().Add(time.Minute)
		s.loginAt(back)
		s.line(fmt.Sprintf("the scan of hex %d ended before it started (result %d); trying again at %sZ (%d of %d)",
			settings.Hex, ended.Result, hourMinute(back), s.scanRetries, scanRetriesAllowed))
		return
	}
	s.scanRetries = 0
	if ended.Revealed {
		s.line(fmt.Sprintf("the scan of hex %d is over (result %d)", settings.Hex, ended.Result))
	} else {
		s.line(fmt.Sprintf("the scan of hex %d ended without a reveal (result %d)", settings.Hex, ended.Result))
	}
	s.change(func(r *state.Requests) { r.Scan = nil }, false)
	s.endScan(true)
	s.loginAt(s.now())
}

// failed: work the pilot could not do, or a pilot gone. The next try comes a minute on.
func (s *Service) failed(what string, err error) {
	if errors.Is(err, pilot.ErrLinkClosed) {
		time.Sleep(time.Second) // the pilot is gone, stopped or failed; the service ends with it
		return
	}
	s.line(fmt.Sprintf("LOCAL: the %s failed: %v", what, err))
	s.loginAt(s.now().Add(time.Minute))
}

func (s *Service) endScan(kept bool) {
	ctx, cancel := context.WithTimeout(context.Background(), quickly)
	defer cancel()
	_ = s.pilot.ScanEnd(ctx, kept)
}

// scanStarted says whether the scan's scanner has started, as the pilot last said.
func (s *Service) scanStarted() bool {
	progress := s.readProgress()
	return progress.Scan != nil && progress.Scan.Started
}

// scanReturn is when the service comes back for the scan, from its progress as now read.
func (s *Service) scanReturn() time.Time {
	progress, now := s.readProgress(), s.now()
	if progress.Scan == nil {
		return ScanReturn(nil, nil, now, nil)
	}
	return ScanReturn(progress.Scan.RollsAt, progress.Scan.FinishAt, now, progress.Scan.ActionAt)
}

// peek reads the flare-up's timers; it gives the time before which no other read is tried.
func (s *Service) peek(ctx context.Context, now, peekRetryAt time.Time) time.Time {
	s.setActivity("reading the Quantum Star's flare-up timers")
	ended, err := s.work(func(ctx context.Context) (pilot.Ended, error) {
		return s.pilot.Watch(ctx, s.number, now.Add(peekLimit), true)
	})
	if ctx.Err() != nil {
		return peekRetryAt
	}
	if err != nil {
		s.failed("read of the flare-up's timers", err)
		return s.now().Add(peekRetry)
	}
	if ended.Reload {
		return peekRetryAt
	}
	if ended.Timers != nil && ended.TimersAt != nil {
		start, end := FlareFromTimers(ended.Timers[0], ended.Timers[1], *ended.TimersAt)
		readAt := *ended.TimersAt
		s.change(func(r *state.Requests) { r.FlareStart, r.FlareEnd, r.FlareReadAt = &start, &end, &readAt }, false)
		s.line(fmt.Sprintf("flare-up: %sZ to %sZ, as read now", dayHourMinute(start), dayHourMinute(end)))
	} else {
		peekRetryAt = s.now().Add(peekRetry)
		s.line(fmt.Sprintf("flare-up: the timers could not be read (%s); trying again at %sZ", ended.Why, hourMinute(peekRetryAt)))
	}
	if ended.TakenByPhone() {
		s.loginAt(s.now().Add(10 * time.Minute))
		peekRetryAt = s.now().Add(10 * time.Minute)
	}
	return peekRetryAt
}

// watch watches the Quantum Star until then.
func (s *Service) watch(ctx context.Context, until time.Time) {
	s.setActivity("watching the Quantum Star until " + hourMinute(until) + "Z")
	ended, err := s.work(func(ctx context.Context) (pilot.Ended, error) {
		return s.pilot.Watch(ctx, s.number, until, false)
	})
	if ctx.Err() != nil {
		return
	}
	if err != nil {
		s.failed("Quantum Star watch", err)
		return
	}
	if ended.Reload {
		s.line("connecting again with the server's data tables")
		return
	}
	if ended.FlareOver {
		// The next flare-up's timers are read afresh.
		s.change(func(r *state.Requests) {
			r.QuantumUntil, r.FlareStart, r.FlareEnd, r.FlareReadAt = nil, nil, nil, nil
		}, false)
		s.line("the flare-up is over; home visits resume")
		s.loginAt(s.now())
		return
	}
	if ended.Reason != nil {
		// The phone has the account (103), or the connection failed: try again later.
		back := s.now().Add(time.Minute)
		switch {
		case ended.Refusal:
			back = s.now().Add(60 * time.Minute)
		case ended.TakenByPhone():
			back = s.now().Add(10 * time.Minute)
		}
		s.loginAt(back)
		s.line(fmt.Sprintf("the Quantum Star watch lost its connection (%s); back at %sZ", ended.Why, hourMinute(back)))
	}
}

// whiteWatch watches the corporation's White Star, watch-only, until then.
func (s *Service) whiteWatch(ctx context.Context, until time.Time) {
	s.setActivity("watching the White Star until " + hourMinute(until) + "Z")
	ended, err := s.work(func(ctx context.Context) (pilot.Ended, error) {
		return s.pilot.WatchWhiteStar(ctx, s.number, until)
	})
	if ctx.Err() != nil {
		return
	}
	if err != nil {
		s.failed("White Star watch", err)
		return
	}
	if s.LookAhead != nil {
		go s.lookAhead(ctx)
	}
	if ended.Reason != nil && !ended.Reload {
		back := s.now().Add(time.Minute)
		if ended.TakenByPhone() {
			back = s.now().Add(10 * time.Minute)
		}
		s.loginAt(back)
		s.line(fmt.Sprintf("the White Star watch lost its connection (%s); back at %sZ", ended.Why, hourMinute(back)))
	}
}

// lookAhead logs the look ahead at the White Star just watched.
func (s *Service) lookAhead(ctx context.Context) {
	lines, err := s.LookAhead(ctx)
	if ctx.Err() != nil {
		return
	}
	if err != nil {
		s.line("White Star look-ahead: none (" + err.Error() + ")")
		return
	}
	for _, line := range lines {
		s.line("White Star look-ahead: " + line)
	}
}

// visit makes one home visit and plans the next; it says whether the loop goes straight on.
func (s *Service) visit(ctx context.Context, asked state.Requests, now time.Time, tablesReloads *int) bool {
	// In the run-up to a flare-up, no new Miner program: the home star is left idle for it.
	prep := InFlarePrep(asked.FlareStart, now)
	if prep {
		s.setActivity("visiting (flare-up prep: no new Miner programs)")
	} else {
		s.setActivity("visiting")
	}
	ended, err := s.work(func(ctx context.Context) (pilot.Ended, error) {
		return s.pilot.Visit(ctx, s.number, asked.Mining, asked.Shipments, prep)
	})
	if ctx.Err() != nil {
		return true
	}
	if err != nil {
		s.failed("visit", err)
		return true
	}
	// The server sent data tables newer than the client's: log in again at once with them, twice in a row at most.
	if ended.Reason == nil && ended.Reload && *tablesReloads < 2 {
		*tablesReloads++
		s.line("connecting again with the server's data tables")
		s.loginAt(s.now())
		return true
	}
	*tablesReloads = 0
	if ended.Refusal {
		s.line("PROBLEM: the visit ended for good (" + ended.Why + "); the service stays up and tries again in an hour")
	}
	regular := visitEvery + time.Duration(rand.Float64()*float64(visitJitter)) //nolint:gosec // jitter, not secrets
	next := NextVisit(s.now(), regular, ResearchDone(s.out))
	s.mu.Lock()
	next = FlareNextVisit(next, s.requests.FlareStart, s.now())
	// A request that came during the visit (a scan or a Quantum Star watch) wants the login now.
	scanAsked := s.requests.Scan != nil || s.requests.QuantumUntil != nil
	s.mu.Unlock()
	if !scanAsked {
		s.loginAt(next)
		other := ""
		if ended.TakenByPhone() {
			other = " (the account was logged in on another device)"
		}
		s.line("next visit at " + hourMinute(next) + "Z" + other)
	}
	return false
}

// ResearchDone is when the research under way finishes, from the last home document (a research row is [state,
// seconds left, ...] with state 1 under research), or none.
func ResearchDone(out string) *time.Time {
	text, err := os.ReadFile(filepath.Join(out, "live", "home.json")) //nolint:gosec // the pilot's own output
	if err != nil {
		return nil
	}
	var document struct {
		Updated int64 `json:"updated"`
		Home    struct {
			Buildings []struct {
				Research *struct {
					Items [][]json.Number `json:"items"`
				} `json:"research"`
			} `json:"buildings"`
		} `json:"home"`
	}
	if json.Unmarshal(text, &document) != nil {
		return nil
	}
	written := time.UnixMilli(document.Updated).UTC()
	var done *time.Time
	for _, building := range document.Home.Buildings {
		if building.Research == nil {
			continue
		}
		for _, item := range building.Research.Items {
			if len(item) < 2 || item[0].String() != "1" {
				continue
			}
			seconds, err := item[1].Int64()
			if err != nil {
				continue
			}
			at := written.Add(time.Duration(seconds) * time.Second)
			if done == nil || at.Before(*done) {
				done = &at
			}
		}
	}
	return done
}

// heartbeat writes the service's state for the metrics exporter, <out>/live/service.json, every heartbeatEvery: when
// it was written and when the service next logs in (Unix seconds; the login null while logged in or never), whether
// it is logged in, what it is doing, and the scan's alerts and steering. A file not rewritten for a while means the
// service is down.
func (s *Service) heartbeat(ctx context.Context) {
	failed := false
	for ctx.Err() == nil {
		progress := s.readProgress()
		if err := s.writeHeartbeat(progress); err != nil && !failed {
			s.line("LOCAL: the service state for the metrics was not written: " + err.Error())
			failed = true
		} else if err == nil {
			failed = false
		}
		select {
		case <-ctx.Done():
		case <-time.After(heartbeatEvery):
		}
	}
}

func unixOrNull(t *time.Time) any {
	if t == nil {
		return nil
	}
	return t.Unix()
}

func (s *Service) writeHeartbeat(progress pilot.Progress) error {
	s.mu.Lock()
	now := s.now()
	r := s.requests
	next := NextLogin(s.idle, s.inGame, s.holding, s.holdUntil, r.PausedUntil, s.nextLogin, now)
	alerts, steering := progress.Alerts, progress.Steering
	if len(alerts) == 0 {
		alerts = json.RawMessage("[]")
	}
	if len(steering) == 0 {
		steering = json.RawMessage("null")
	}
	beat := struct {
		Updated      int64           `json:"updated"`
		InGame       bool            `json:"inGame"`
		Activity     string          `json:"activity"`
		NextLogin    any             `json:"nextLogin"`
		Alerts       json.RawMessage `json:"alerts"`
		Scan         json.RawMessage `json:"scan"`
		FlareStart   any             `json:"flareStart"`
		FlareEnd     any             `json:"flareEnd"`
		FlarePrep    bool            `json:"flarePrep"`
		QuantumUntil any             `json:"quantumUntil"`
	}{
		now.Unix(), s.inGame, s.activity, unixOrNull(next), alerts, steering,
		unixOrNull(r.FlareStart), unixOrNull(r.FlareEnd), InFlarePrep(r.FlareStart, now), unixOrNull(r.QuantumUntil),
	}
	s.mu.Unlock()
	text, err := json.Marshal(beat)
	if err != nil {
		return err
	}
	path := filepath.Join(s.out, "live", "service.json")
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil { //nolint:gosec // served to the metrics
		return err
	}
	if err := os.WriteFile(path+".partial", text, 0o644); err != nil { //nolint:gosec // read by the metrics
		return err
	}
	return os.Rename(path+".partial", path)
}
