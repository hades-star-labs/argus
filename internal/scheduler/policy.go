// Package scheduler decides when the service holds the account, and drives the pilot through the control link to do
// the work: visits, a scan's stretches, the Quantum Star watch and the reads of its flare-up timers.
package scheduler

import (
	"slices"
	"time"
)

// When the service holds the account, as functions of the clock (the pilot's policy, common/service_state.hpp).
const (
	RollLead     = 5 * time.Minute
	RevealLead   = 15 * time.Minute
	UpdateMargin = 10 * time.Minute
	// NoPlanReturn is how soon the service comes back during a scan with no roll, start or finish known, such as one
	// taken before its first plan.
	NoPlanReturn = 15 * time.Minute

	// FlareLength is a flare-up's length. Before one the home star is left empty, then the service watches the Quantum
	// Star through it with no home visits.
	FlareLength = 24 * time.Hour
	// FlarePrepLead is how long before the start home visits give the Miner no new program.
	FlarePrepLead = 120 * time.Minute
	// FlareLastVisit is how long before the start the last home visit starts at latest, so waiting shipments go and the
	// transports are idle.
	FlareLastVisit = 45 * time.Minute
	// FlareWatchLead is how long before the start the watch begins, to be in the star when it reveals.
	FlareWatchLead = 5 * time.Minute
	// FlareWatchMargin is how long past the end the watch may run, in case the timer read was early.
	FlareWatchMargin = 15 * time.Minute

	ticksPerSecond = 20
)

// ScanReturn is when the service comes back during a scan with the account taken (by the phone, or a pause): 5 minutes
// before the next planned roll or the planned start, or 15 before the finish, whichever comes first; now, when that is
// already past; NoPlanReturn from now with none of them known.
func ScanReturn(rollsAt []time.Time, finishAt *time.Time, now time.Time, startAt *time.Time) time.Time {
	var back *time.Time
	earlier := func(t time.Time) {
		if back == nil || t.Before(*back) {
			back = &t
		}
	}
	if finishAt != nil {
		earlier(finishAt.Add(-RevealLead))
	}
	if startAt != nil && startAt.After(now) {
		earlier(startAt.Add(-RollLead))
	}
	var next *time.Time
	for _, roll := range rollsAt {
		if roll.After(now) && (next == nil || roll.Before(*next)) {
			next = &roll
		}
	}
	if next != nil {
		earlier(next.Add(-RollLead))
	}
	if back == nil {
		return now.Add(NoPlanReturn)
	}
	if back.Before(now) {
		return now
	}
	return *back
}

// Window is a stretch when the phone can hold the account.
type Window struct{ Opens, Closes time.Time }

// PhoneWindows are the stretches from now to the finish when the phone can hold the account for at least shortest: one
// opening now and one just after each planned roll or action, each closing when ScanReturn would bring the service
// back.
func PhoneWindows(points []time.Time, finishAt *time.Time, now time.Time, shortest time.Duration) []Window {
	var ahead []time.Time
	for _, point := range points {
		if point.After(now) && !slices.ContainsFunc(ahead, point.Equal) {
			ahead = append(ahead, point)
		}
	}
	slices.SortFunc(ahead, func(a, b time.Time) int { return a.Compare(b) })
	var windows []Window
	if finishAt == nil {
		return windows
	}
	for _, opens := range append([]time.Time{now}, ahead...) {
		if !opens.Before(finishAt.Add(-RevealLead)) {
			continue
		}
		closes := ScanReturn(ahead, finishAt, opens, nil)
		if closes.Sub(opens) >= shortest {
			windows = append(windows, Window{opens, closes})
		}
	}
	return windows
}

// PauseEnd is when a pause asked for until `until` ends: then, or during a scan in time for the next roll or the
// finish.
func PauseEnd(until time.Time, scanning bool, rollsAt []time.Time, finishAt *time.Time, now time.Time, startAt *time.Time) time.Time {
	if !scanning {
		return until
	}
	if back := ScanReturn(rollsAt, finishAt, now, startAt); back.Before(until) {
		return back
	}
	return until
}

// NextVisit is the next visit outside a scan: the regular one, or sooner when research finishes, so it is collected
// and an artifact waiting on a transport can take the slot.
func NextVisit(now time.Time, regular time.Duration, researchDone *time.Time) time.Time {
	next := now.Add(regular)
	if researchDone != nil && researchDone.After(now) && researchDone.Before(next) {
		return *researchDone
	}
	return next
}

// SafeToRestart says whether a restart now would miss nothing: no planned roll within UpdateMargin.
func SafeToRestart(rollsAt []time.Time, now time.Time) bool {
	return !slices.ContainsFunc(rollsAt, func(roll time.Time) bool { return roll.After(now) && roll.Sub(now) < UpdateMargin })
}

// NextLogin is when the service next logs in, as its loop takes it: never while idle or logged in; at the end of an
// update's hold; after a pause, at the later of its end and the planned login; otherwise at the planned login.
func NextLogin(idle, inGame, holding bool, holdUntil time.Time, pausedUntil *time.Time, planned, now time.Time) *time.Time {
	switch {
	case idle || inGame:
		return nil
	case holding:
		return &holdUntil
	case pausedUntil != nil && pausedUntil.After(now) && pausedUntil.After(planned):
		return pausedUntil
	}
	return &planned
}

// FlarePeekDue is when the Quantum Star's timers should be read again: now with none read, or none read since the last
// flare-up ended; while it is under way, never (the watch reads them); otherwise 12 h after the last read while the
// start is over 36 h away, 3 h within 36 h, 1 h within 6 h, since players can rush the start earlier.
func FlarePeekDue(start, end, readAt *time.Time, now time.Time) *time.Time {
	if start == nil || end == nil || readAt == nil || !end.After(now) {
		return &now
	}
	if !start.After(now) {
		return nil
	}
	away := start.Sub(now)
	every := time.Hour
	switch {
	case away > 36*time.Hour:
		every = 12 * time.Hour
	case away > 6*time.Hour:
		every = 3 * time.Hour
	}
	due := readAt.Add(every)
	if due.Before(now) {
		return &now
	}
	return &due
}

// FlareFromTimers is the flare-up as its timers read: one under way (ticksToConceal above 0) ends then and began a day
// before; otherwise the next begins at ticksToReveal and lasts FlareLength.
func FlareFromTimers(ticksToReveal, ticksToConceal int, now time.Time) (start, end time.Time) {
	after := func(ticks int) time.Duration {
		return time.Duration(float64(ticks) / ticksPerSecond * float64(time.Second))
	}
	if ticksToConceal > 0 {
		end = now.Add(after(ticksToConceal))
		return end.Add(-FlareLength), end
	}
	start = now.Add(after(ticksToReveal))
	return start, start.Add(FlareLength)
}

// InFlarePrep says whether now is within FlarePrepLead of the start and before the watch begins.
func InFlarePrep(start *time.Time, now time.Time) bool {
	return start != nil && !now.Before(start.Add(-FlarePrepLead)) && now.Before(start.Add(-FlareWatchLead))
}

// FlareWatchDue says whether now is from FlareWatchLead before the start to the end.
func FlareWatchDue(start, end *time.Time, now time.Time) bool {
	return start != nil && end != nil && !now.Before(start.Add(-FlareWatchLead)) && now.Before(*end)
}

// FlareNextVisit is the next home visit in the run-up: the regular one, or FlareLastVisit before the start when that
// comes first and is still ahead; never later than the watch's start.
func FlareNextVisit(regular time.Time, start *time.Time, now time.Time) time.Time {
	if start == nil || !start.After(now) {
		return regular
	}
	last, watch, next := start.Add(-FlareLastVisit), start.Add(-FlareWatchLead), regular
	if last.After(now) && last.Before(next) {
		next = last
	}
	if next.After(watch) {
		next = watch
	}
	return next
}
