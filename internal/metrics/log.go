package metrics

import (
	"bytes"
	"cmp"
	"errors"
	"io"
	"io/fs"
	"maps"
	"os"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

const logTime = "2006-01-02 15:04:05"

// nextVisitGrace is how long after it was due an announced visit still counts, in seconds; one not made by then means
// the job stopped.
const nextVisitGrace = 20 * 60

var (
	// The reasons worth charting, served from zero so the first of each counts as an increase.
	knownDisconnects = []string{
		"out of sync with the server",
		"the account logged in on another device",
		"the server ends every login after 6 hours",
		"server maintenance",
		"no connection to the server",
	}
	rollCauses = []string{"shipment", "shipment, all full", "asteroid regrowth", "unexplained"}
	jobs       = []string{"mine", "scan", "home", "record"}

	// Until 21 November 2026 the log marked the project's own errors PROBLEM; since then it marks them LOCAL. Those are a
	// command the client refused or would not send, an effect its own checks did not see, a transport's run cut short.
	ownErrorsMarkedProblem = []string{
		"the client refused a command", "the client would not send", "no sign of", "the visit ended before seeing",
		"leaving with finished research", "no shipment drone appeared", "transport ", "the stop ", "no leg for ",
	}

	logLine        = regexp.MustCompile(`^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d)Z (.*)$`)
	rollLine       = regexp.MustCompile(`^roll: counter (\d+) -> (\d+): (.*)$`)
	counterLine    = regexp.MustCompile(`^(?:home star loaded: counter|leaving: counter|plan from counter) (\d+)`)
	ranLine        = regexp.MustCompile(`^the game ran (\w+)`)
	skippedLine    = regexp.MustCompile(`^PROBLEM: the game skipped (\w+)`)
	brakeLine      = regexp.MustCompile(`^the counter would be (\d+) past \d+ at the finish: braking`)
	scanSpeedUp    = regexp.MustCompile(`^speeding up the scan for (\d+) crystals`)
	legLine        = regexp.MustCompile(`^sending transport (\d+) to (.+?) for ([\d.]+) hydrogen(?:, delivering (.+))?$`)
	loadingLine    = regexp.MustCompile(`^transport (\d+) loading (.+?) at (.+)$`)
	unloadingLine  = regexp.MustCompile(`^transport (\d+) unloading (.+?) at (.+?) for a later run$`)
	shipmentPlan   = regexp.MustCompile(`^shipment plan: (\d+) shipments, (\d+) delivered for (\d+) credits, (\d+) left nearer their destination; (\d+) hydrogen(?:, \d+ transports?)?(?:; (\d+) wait for the next run)?`)
	surveyLine     = regexp.MustCompile(`^hydrogen (\d+) of (\d+); (\d+) asteroid(?: field)?s? holding (\d+) hydrogen; (\d+) Miner`)
	visitLine      = regexp.MustCompile(`^connecting; recording to \S*session-\d{8}-\d{6}(?:-(mine|scan|home))?(?:-\d+)?$`)
	nextVisitLine  = regexp.MustCompile(`^(?:next|first) visit in (\d+) min`)
	noticeLine     = regexp.MustCompile(`^game notice: (\w+)`)
	pushLine       = regexp.MustCompile(`^server info PushNotification (\w+)`)
	scanPlan       = regexp.MustCompile(`^planning the scan of hex (\d+) with the scanner in hex (\d+), for (\d+) credits`)
	starSizes      = regexp.MustCompile(`compressed size=(\d+) bytes, decompressed size=(\d+) bytes`)
	planParts      = []string{"shipments", "delivered", "credits", "staged", "hydrogen", "waiting for the next run"}
	planPartsHelp  = []string{"Shipments in the plans", "Shipments the plans deliver", "Credits the plans' deliveries pay", "Shipments the plans leave nearer their destination", "Hydrogen the plans cost"}
	surveyParts    = []string{"hydrogen stored", "hydrogen storage", "asteroid fields", "hydrogen in asteroid fields", "Miners"}
	commandResults = []string{"ran", "skipped", "not scheduled"}
)

type tally map[string]int

// logTotals is the running totals and last stated values of the pilot's log, read on from where the last read stopped.
// A shorter file starts them over.
type logTotals struct {
	path   string
	offset int64
	totals
}

type totals struct {
	lines, rolls, problems, localIssues, logins, phoneLogins                  int
	causes, commands, commandRuns, commandSkips                               tally
	disconnects, visits, notices, pushes                                      tally
	legs, legsDelivering, delivering, loaded, unloaded, runsOver, plans       int
	legHydrogen                                                               float64
	planned                                                                   [5]int
	lastPlan                                                                  []int
	programs, speedUpPrograms, minerStops, brakes, brakeRolls, brakesGivenUp  int
	scanSpeedUps, scanSpeedUpCrystals, minerIdleVisits, minerStays, scanPlans int
	starLoads                                                                 int
	lastStarSize                                                              []int
	survey                                                                    []int
	surveyAt, last                                                            int64
	counter, counterAt, nextVisit                                             num
}

func newLogTotals(path string) *logTotals {
	l := &logTotals{path: path}
	l.reset()
	return l
}

func (l *logTotals) reset() {
	l.offset = 0
	l.totals = totals{
		causes: tally{}, commands: tally{}, commandRuns: tally{}, commandSkips: tally{},
		disconnects: tally{}, visits: tally{}, notices: tally{}, pushes: tally{},
	}
}

// update reads the lines added since the last one, calling each, when given, after every line counted. A line still
// being written waits for the next update.
func (l *logTotals) update(each func()) error {
	file, err := os.Open(l.path)
	if errors.Is(err, fs.ErrNotExist) {
		l.reset()
		return nil
	}
	if err != nil {
		return err
	}
	defer file.Close() //nolint:errcheck // only read
	info, err := file.Stat()
	if err != nil {
		return err
	}
	if info.Size() < l.offset {
		l.reset()
	}
	if _, err := file.Seek(l.offset, io.SeekStart); err != nil {
		return err
	}
	data, err := io.ReadAll(file)
	if err != nil {
		return err
	}
	for {
		line, rest, whole := bytes.Cut(data, []byte("\n"))
		if !whole {
			return nil
		}
		l.offset += int64(len(line) + 1)
		data = rest
		if l.count(strings.ToValidUTF8(string(line), "\uFFFD")) && each != nil {
			each()
		}
	}
}

func atoi(text string) int {
	n, _ := strconv.Atoi(text)
	return n
}

// ids counts the shipments in a list of them.
func ids(text string) int {
	n := 0
	for part := range strings.SplitSeq(text, ", ") {
		if strings.TrimSpace(part) != "" {
			n++
		}
	}
	return n
}

// count takes in one line; false for one that is not an entry, such as the rest of a multi-line exception.
func (t *totals) count(raw string) bool {
	entry := logLine.FindStringSubmatch(raw)
	if entry == nil {
		return false
	}
	when, err := time.Parse(logTime, entry[1])
	if err != nil {
		return false
	}
	t.last = when.Unix()
	t.lines++
	text := entry[2]
	t.countTrouble(text)
	t.countCommands(text)
	t.countCounter(text)
	t.countVisits(text)
	t.countShipments(text)
	t.countLevers(text)
	if strings.HasPrefix(text, "Received solar system data") {
		t.starLoads++
		if found := starSizes.FindStringSubmatch(text); found != nil {
			t.lastStarSize = []int{atoi(found[1]), atoi(found[2])}
		}
	}
	return true
}

// countTrouble tells PROBLEM, trouble talking to the server or the client library, from LOCAL, the project's own errors.
func (t *totals) countTrouble(text string) {
	rest, marked := strings.CutPrefix(text, "PROBLEM: ")
	own := marked && slices.ContainsFunc(ownErrorsMarkedProblem, func(start string) bool { return strings.HasPrefix(rest, start) })
	switch {
	case own:
		t.localIssues++
	case strings.Contains(text, "PROBLEM:"):
		t.problems++
	case strings.HasPrefix(text, "LOCAL:"):
		t.localIssues++
	}
	if reason, ended := strings.CutPrefix(text, "connection ended ("); ended {
		reason, _, _ = strings.Cut(reason, ")")
		t.disconnects[reason]++
	} else if _, reason, ended := strings.Cut(text, "the server ended the login: "); ended {
		reason, _, _ = strings.Cut(reason, ";")
		t.disconnects[reason]++
	}
	if strings.HasPrefix(text, "the account was logged in on another device") {
		t.phoneLogins++
	}
}

func (t *totals) countCommands(text string) {
	switch {
	case strings.HasPrefix(text, "the game ran "):
		t.commands["ran"]++
	case strings.HasPrefix(text, "PROBLEM: the game skipped "):
		t.commands["skipped"]++
	case strings.HasPrefix(text, "PROBLEM: the server did not schedule "):
		t.commands["not scheduled"]++
	}
	for pattern, into := range map[*regexp.Regexp]tally{ranLine: t.commandRuns, skippedLine: t.commandSkips, noticeLine: t.notices, pushLine: t.pushes} {
		if found := pattern.FindStringSubmatch(text); found != nil {
			into[found[1]]++
		}
	}
}

func (t *totals) countCounter(text string) {
	if found := rollLine.FindStringSubmatch(text); found != nil {
		t.rolls += atoi(found[2]) - atoi(found[1])
		t.counter, t.counterAt = integer(atoi(found[2])), integer(t.last)
		for cause := range strings.SplitSeq(found[3], "; ") {
			switch {
			case strings.HasPrefix(cause, "shipment timer of") && strings.HasSuffix(cause, "(all full)"):
				t.causes["shipment, all full"]++
			case strings.HasPrefix(cause, "shipment timer of"):
				t.causes["shipment"]++
			case strings.HasPrefix(cause, "asteroid grown"), strings.HasPrefix(cause, "asteroid field grown"):
				t.causes["asteroid regrowth"]++
			default:
				t.causes["unexplained"]++
			}
		}
	}
	if found := counterLine.FindStringSubmatch(text); found != nil {
		t.counter, t.counterAt = integer(atoi(found[1])), integer(t.last)
	}
}

func (t *totals) countVisits(text string) {
	if text == "logged in" {
		t.logins++
	}
	if found := visitLine.FindStringSubmatch(text); found != nil {
		job := cmp.Or(found[1], "record")
		t.visits[job]++
		if job != "mine" {
			t.nextVisit = num{}
		}
	}
	if found := nextVisitLine.FindStringSubmatch(text); found != nil {
		t.nextVisit = integer(t.last + 60*int64(atoi(found[1])))
	}
	if found := surveyLine.FindStringSubmatch(text); found != nil {
		t.survey, t.surveyAt = numbers(found[1:]), t.last
	}
}

func numbers(texts []string) []int {
	out := make([]int, len(texts))
	for i, text := range texts {
		out[i] = atoi(text)
	}
	return out
}

func (t *totals) countShipments(text string) {
	if found := legLine.FindStringSubmatch(text); found != nil {
		t.legs++
		cost, _ := strconv.ParseFloat(found[3], 64)
		t.legHydrogen += cost
		if found[4] != "" {
			t.legsDelivering++
			t.delivering += ids(found[4])
		}
	}
	if found := loadingLine.FindStringSubmatch(text); found != nil {
		t.loaded += ids(found[2])
	}
	if found := unloadingLine.FindStringSubmatch(text); found != nil {
		t.unloaded += ids(found[2])
	}
	if text == "the shipment run is over" {
		t.runsOver++
	}
	if found := shipmentPlan.FindStringSubmatch(text); found != nil {
		t.plans++
		t.lastPlan = numbers(found[1:])
		for i := range t.planned {
			t.planned[i] += t.lastPlan[i]
		}
	}
}

// countLevers takes in mining programs, and what moves a scan's counter: the Miner, the artifact's brake, crystals.
func (t *totals) countLevers(text string) {
	switch {
	case strings.HasPrefix(text, "programming the Miner to mine "):
		t.programs++
	case strings.HasPrefix(text, "speed-up: programming the Miner to mine "):
		t.programs++
		t.speedUpPrograms++
	case strings.HasPrefix(text, "speed-up: stopping the Miner at "):
		t.minerStops++
	case strings.HasPrefix(text, "brake: ") && strings.HasSuffix(text, "giving the brake up"):
		t.brakesGivenUp++
	case strings.HasPrefix(text, "no asteroid holds hydrogen"), strings.HasPrefix(text, "no asteroid field holds hydrogen"):
		t.minerIdleVisits++
	case strings.HasPrefix(text, "staying while the Miner works"):
		t.minerStays++
	case scanPlan.MatchString(text):
		t.scanPlans++
	}
	if found := brakeLine.FindStringSubmatch(text); found != nil {
		t.brakes++
		t.brakeRolls += atoi(found[1])
	}
	if found := scanSpeedUp.FindStringSubmatch(text); found != nil {
		t.scanSpeedUps++
		t.scanSpeedUpCrystals += atoi(found[1])
	}
}

// metrics adds the totals as of now, in Unix seconds.
func (t *totals) metrics(out *exposition, now float64) {
	count := func(name, help string, value int, labels ...string) {
		out.counter("hades_watcher_"+name, help, integer(value), labels...)
	}
	each := func(name, help, label string, values tally, keys []string) {
		for _, key := range keys {
			count(name, help, values[key], label, key)
		}
	}
	count("log_lines_total", "Lines in the log", t.lines)
	count("rolls_total", "Rolls of the random counter the watch-only job saw", t.rolls)
	each("roll_causes_total", "Causes of the rolls the watch-only job saw", "cause", t.causes, rollCauses)
	out.gauge("hades_watcher_last_counter", "The last random counter the log states, kept while nobody is logged in", t.counter)
	out.gauge("hades_watcher_last_counter_timestamp_seconds", "When the log last stated the counter", t.counterAt)
	count("problems_total", "Log lines marked PROBLEM: trouble talking to the server or the client library", t.problems)
	count("local_issues_total", "Log lines marked LOCAL: the project's own errors, such as a command it built wrong or a shipment plan out of date", t.localIssues)
	count("logins_total", "Logins by any job", t.logins)
	count("phone_logins_total", "Times the account was found logged in on another device", t.phoneLogins)
	each("visits_total", "Connections the jobs made, by job", "watcher_job", t.visits, jobs)
	each("commands_total", "Commands the jobs sent, by what the game did with them", "outcome", t.commands, commandResults)
	each("command_runs_total", "Commands the game ran, by command", "command", t.commandRuns, slices.Sorted(maps.Keys(t.commandRuns)))
	each("command_skips_total", "Commands the game skipped as invalid, by command", "command", t.commandSkips, slices.Sorted(maps.Keys(t.commandSkips)))
	reasons := slices.Concat(knownDisconnects, slices.Collect(maps.Keys(t.disconnects)))
	slices.Sort(reasons)
	each("disconnects_total", "Connections the server ended, by reason", "reason", t.disconnects, slices.Compact(reasons))
	each("game_notices_total", "Notices the star sent the player, by notice", "notice", t.notices, slices.Sorted(maps.Keys(t.notices)))
	each("push_notifications_total", "Push notifications the server sent, by name", "notification", t.pushes, slices.Sorted(maps.Keys(t.pushes)))
	count("shipment_legs_total", "Legs the transports flew", t.legs)
	out.counter("hades_watcher_shipment_leg_hydrogen_total", "Hydrogen the transports' legs cost", fraction(t.legHydrogen))
	count("shipment_legs_delivering_total", "Legs that ended at a destination of shipments aboard", t.legsDelivering)
	count("shipments_delivering_total", "Shipments carried to their destination", t.delivering)
	count("shipments_loaded_total", "Shipments loaded onto transports", t.loaded)
	count("shipments_staged_total", "Shipments unloaded nearer their destination for a later run", t.unloaded)
	count("shipment_runs_total", "Shipment runs finished", t.runsOver)
	count("shipment_plans_total", "Shipment plans worked out", t.plans)
	for i, value := range t.planned {
		count("planned_"+planParts[i]+"_total", planPartsHelp[i], value)
	}
	for i, value := range t.lastPlan {
		out.gauge("hades_watcher_last_plan", "The latest shipment plan, by part", integer(value), "part", planParts[i])
	}
	count("miner_programs_total", "Mining programs given", t.programs)
	count("speedup_programs_total", "Mining programs a scan gave to speed the counter up (--mining yes)", t.speedUpPrograms)
	count("miner_stops_total", "Times a scan stopped the Miner once the counter needed no more rolls (--mining yes)", t.minerStops)
	count("brakes_total", "Brakes started: the strategic artifact parked to take rolls out of a running scan's counter", t.brakes)
	count("brake_rolls_total", "Rolls the brakes set out to take out", t.brakeRolls)
	count("brakes_given_up_total", "Brakes given up, such as the artifact not parked in time", t.brakesGivenUp)
	count("scan_speedups_total", "Crystal speed-ups of a scan", t.scanSpeedUps)
	count("scan_speedup_crystals_total", "Crystals the scans' speed-ups cost", t.scanSpeedUpCrystals)
	count("miner_idle_visits_total", "Visits where no asteroid held hydrogen", t.minerIdleVisits)
	count("miner_stays_total", "Visits that stayed while the Miner worked", t.minerStays)
	count("scan_plans_total", "Sector scan plans worked out", t.scanPlans)
	count("star_loads_total", "Stars the server sent", t.starLoads)
	for i, value := range t.lastStarSize {
		out.gauge("hades_watcher_last_star_bytes", "Size of the last star the server sent", integer(value), "form", []string{"compressed", "decompressed"}[i])
	}
	for i, value := range t.survey {
		out.gauge("hades_watcher_last_survey", "The mining job's last look at the star, by part", integer(value), "part", surveyParts[i])
	}
	if t.survey != nil {
		out.gauge("hades_watcher_last_survey_timestamp_seconds", "When the mining job last looked at the star", integer(t.surveyAt))
	}
	if t.nextVisit.present() && t.nextVisit.f > now-nextVisitGrace {
		out.gauge("hades_watcher_next_visit_timestamp_seconds", "When the mining job said its next visit is", t.nextVisit)
	}
	if t.lines > 0 {
		out.gauge("hades_watcher_log_last_timestamp_seconds", "Time of the latest log line", integer(t.last))
	}
}
