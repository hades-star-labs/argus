package scheduler

import (
	"slices"
	"testing"
	"time"
)

// The pilot's service tests (engine/tests/service_tests.cpp), case for case.

var now = time.Date(2026, 11, 18, 0, 0, 0, 0, time.UTC)

func at(minutes float64) time.Time { return now.Add(time.Duration(minutes * float64(time.Minute))) }

func ptr(t time.Time) *time.Time { return &t }

func same(t *testing.T, what string, got, want time.Time) {
	t.Helper()
	if !got.Equal(want) {
		t.Errorf("%s: %s, not %s", what, got.Format(time.RFC3339), want.Format(time.RFC3339))
	}
}

func TestAScanTakesTheLoginBackFiveMinutesBeforeTheNextRollOrFifteenBeforeTheFinish(t *testing.T) {
	rolls := []time.Time{at(-3), at(40), at(90)}
	same(t, "next roll", ScanReturn(rolls, ptr(at(180)), now, nil), at(35))
	same(t, "the finish first", ScanReturn(nil, ptr(at(60)), now, nil), at(45))
	same(t, "a lead already past", ScanReturn([]time.Time{at(2)}, ptr(at(180)), now, nil), now)
	same(t, "a start before the roll", ScanReturn(rolls, ptr(at(180)), now, ptr(at(20))), at(15))
	same(t, "a start past", ScanReturn(rolls, ptr(at(180)), now, ptr(at(-20))), at(35))
	same(t, "nothing known", ScanReturn(nil, nil, now, nil), now.Add(NoPlanReturn))
}

func TestThePhonesWindowsCloseWhenTheServiceWouldComeBack(t *testing.T) {
	points := []time.Time{at(-3), at(40), at(48), at(90)}
	windows := PhoneWindows(points, ptr(at(180)), now, 10*time.Minute)
	want := []Window{{now, at(35)}, {at(48), at(85)}, {at(90), at(165)}}
	if !slices.EqualFunc(windows, want, func(a, b Window) bool { return a.Opens.Equal(b.Opens) && a.Closes.Equal(b.Closes) }) {
		t.Errorf("windows %v", windows)
	}
	for _, w := range windows {
		same(t, "closes", ScanReturn(points, ptr(at(180)), w.Opens, nil), w.Closes)
	}
	if len(PhoneWindows(points, nil, now, 10*time.Minute)) != 0 || len(PhoneWindows(nil, ptr(at(10)), now, 0)) != 0 {
		t.Error("a window without a finish, or opening within 15 minutes of it")
	}
}

func TestAPauseEndsEarlyOnlyDuringAScan(t *testing.T) {
	rolls := []time.Time{at(20)}
	same(t, "scanning", PauseEnd(at(30), true, rolls, ptr(at(120)), now, nil), at(15))
	same(t, "not scanning", PauseEnd(at(30), false, rolls, ptr(at(120)), now, nil), at(30))
	same(t, "a short pause", PauseEnd(at(10), true, rolls, ptr(at(120)), now, nil), at(10))
}

func TestAVisitComesSoonerWhenResearchFinishes(t *testing.T) {
	same(t, "research first", NextVisit(now, time.Hour, ptr(at(25))), at(25))
	same(t, "research later", NextVisit(now, time.Hour, ptr(at(90))), at(60))
	same(t, "research past", NextVisit(now, time.Hour, ptr(at(-5))), at(60))
	same(t, "no research", NextVisit(now, time.Hour, nil), at(60))
}

func TestTheNextLoginIsThePlannedOneAfterAnyPauseAndNoneWhileIdleOrLoggedIn(t *testing.T) {
	planned, none := at(40), time.Time{}
	same(t, "planned", *NextLogin(false, false, false, none, nil, planned, now), planned)
	same(t, "after a pause", *NextLogin(false, false, false, none, ptr(at(90)), planned, now), at(90))
	same(t, "a short pause", *NextLogin(false, false, false, none, ptr(at(10)), planned, now), planned)
	same(t, "holding", *NextLogin(false, false, true, at(10), nil, planned, now), at(10))
	if NextLogin(true, false, false, none, nil, planned, now) != nil || NextLogin(false, true, false, none, nil, planned, now) != nil {
		t.Error("a next login while idle or logged in")
	}
}

func TestARestartIsSafeWithNoRollWithinTenMinutes(t *testing.T) {
	if !SafeToRestart([]time.Time{at(11), at(-1)}, now) || SafeToRestart([]time.Time{at(9)}, now) || !SafeToRestart(nil, now) {
		t.Error("wrong")
	}
}

// The flare-up rules, which the pilot's tests reach only through the loop: at the edges each comment names.
func TestTheFlareUpsSchedule(t *testing.T) {
	start, end := at(600), at(600+24*60)
	read := at(-60)
	same(t, "none read: now", *FlarePeekDue(nil, nil, nil, now), now)
	same(t, "over 36 h away: 12 h on", *FlarePeekDue(ptr(at(40*60)), ptr(at(64*60)), ptr(read), now), read.Add(12*time.Hour))
	same(t, "within 36 h: 3 h on", *FlarePeekDue(ptr(start), ptr(end), ptr(read), now), read.Add(3*time.Hour))
	same(t, "within 6 h: 1 h on, now when past", *FlarePeekDue(ptr(at(300)), ptr(at(300+1440)), ptr(at(-120)), now), now)
	if FlarePeekDue(ptr(at(-10)), ptr(at(100)), ptr(read), now) != nil {
		t.Error("a read during the flare-up")
	}
	same(t, "after it ended: now", *FlarePeekDue(ptr(at(-1500)), ptr(at(-60)), ptr(read), now), now)

	s, e := FlareFromTimers(20*60, 0, now)
	same(t, "the next starts", s, at(1))
	same(t, "and lasts a day", e, at(1+1440))
	s, e = FlareFromTimers(0, 20*120, now)
	same(t, "one under way ends", e, at(2))
	same(t, "and began a day before", s, at(2-1440))

	if !InFlarePrep(ptr(at(120)), now) || InFlarePrep(ptr(at(121)), now) || InFlarePrep(ptr(at(5)), now) || InFlarePrep(nil, now) {
		t.Error("prep")
	}
	if !FlareWatchDue(ptr(at(5)), ptr(at(100)), now) || FlareWatchDue(ptr(at(6)), ptr(at(100)), now) || FlareWatchDue(ptr(at(-100)), ptr(at(0)), now) {
		t.Error("watch due")
	}
	same(t, "regular first", FlareNextVisit(at(30), ptr(at(600)), now), at(30))
	same(t, "the last visit", FlareNextVisit(at(60), ptr(at(90)), now), at(45))
	same(t, "never after the watch", FlareNextVisit(at(60), ptr(at(40)), now), at(35))
	same(t, "no flare-up", FlareNextVisit(at(60), nil, now), at(60))
}
