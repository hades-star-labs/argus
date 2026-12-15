package metrics

import (
	"bufio"
	"cmp"
	"maps"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"
)

var sessionName = regexp.MustCompile(`^session-(\d{8}-\d{6})(?:-(mine|scan|home))?(?:-\d+)?$`)

const sessionTime = "20060102-150405"

// stamp tells whether a file changed.
type stamp struct {
	modified time.Time
	size     int64
}

func stampOf(path string) (stamp, bool) {
	info, err := os.Stat(path)
	if err != nil || !info.Mode().IsRegular() {
		return stamp{}, false
	}
	return stamp{info.ModTime(), info.Size()}, true
}

// session is one login's recording, summed up from its index.tsv.
type session struct {
	stamp             stamp
	job               string
	start             int64
	seconds           float64
	messages          map[[2]string]int // sender, message class
	bytes             map[string]int    // by sender
	withheld, blocked int
}

// sessions sums up each session folder, reading one again only when its index changes.
type sessions struct {
	recordings string
	cache      map[string]session
}

func (s *sessions) all() []session {
	found := map[string]session{}
	folders, _ := filepath.Glob(filepath.Join(s.recordings, "session-*"))
	for _, folder := range folders {
		name := sessionName.FindStringSubmatch(filepath.Base(folder))
		index := filepath.Join(folder, "index.tsv")
		now, ok := stampOf(index)
		if name == nil || !ok {
			continue
		}
		if cached, ok := s.cache[folder]; ok && cached.stamp == now {
			found[folder] = cached
			continue
		}
		start, err := time.Parse(sessionTime, name[1])
		if err != nil {
			continue
		}
		found[folder] = readSession(index, session{stamp: now, job: cmp.Or(name[2], "record"), start: start.Unix()})
	}
	s.cache = found
	return slices.Collect(maps.Values(found))
}

func readSession(index string, s session) session {
	s.messages, s.bytes = map[[2]string]int{}, map[string]int{}
	file, err := os.Open(index) //nolint:gosec // found in the recordings folder
	if err != nil {
		return s
	}
	defer file.Close() //nolint:errcheck // only read
	lines := bufio.NewScanner(file)
	lines.Buffer(nil, 16<<20)
	for lines.Scan() {
		// seconds, sender, type, message class, bytes, file
		parts := strings.Split(lines.Text(), "\t")
		if len(parts) < 6 || strings.HasPrefix(parts[0], "#") {
			continue
		}
		at, err := strconv.ParseFloat(parts[0], 64)
		if err != nil {
			continue
		}
		size, err := strconv.Atoi(parts[4])
		if err != nil {
			continue
		}
		s.seconds = max(s.seconds, at)
		sender := parts[1]
		if strings.HasPrefix(sender, "blocked") {
			s.blocked++
			continue
		}
		s.messages[[2]string{sender, parts[3]}]++
		s.bytes[sender] += size
		if parts[5] == "(withheld)" {
			s.withheld++
		}
	}
	return s
}

func sessionMetrics(out *exposition, all []session) {
	// Summed in one order, so the totals' fractions come out the same every time.
	slices.SortFunc(all, func(a, b session) int { return cmp.Compare(a.start, b.start) })
	byJob := map[string][]session{}
	for _, job := range jobs {
		byJob[job] = nil
	}
	for _, s := range all {
		byJob[s.job] = append(byJob[s.job], s)
	}
	for _, job := range slices.Sorted(maps.Keys(byJob)) {
		connected, withheld, blocked := 0.0, 0, 0
		messages, sizes := map[[2]string]int{}, map[string]int{}
		for _, s := range byJob[job] {
			connected += s.seconds
			withheld += s.withheld
			blocked += s.blocked
			for key, n := range s.messages {
				messages[key] += n
			}
			for sender, n := range s.bytes {
				sizes[sender] += n
			}
		}
		out.gauge("hades_session_count", "Recorded sessions, by job", integer(len(byJob[job])), "watcher_job", job)
		out.gauge("hades_session_seconds", "Seconds connected across the recorded sessions, by job", tenths(connected), "watcher_job", job)
		out.gauge("hades_session_withheld_messages", "Messages the recorder listed but did not write (logins and keys)", integer(withheld), "watcher_job", job)
		out.gauge("hades_session_blocked_messages", "Outgoing messages the allow list dropped", integer(blocked), "watcher_job", job)
		for _, key := range sortedKeys(messages) {
			out.gauge("hades_session_messages", "Messages recorded, by job, sender and message class", integer(messages[key]),
				"watcher_job", job, "direction", key[0], "message", key[1])
		}
		for _, sender := range slices.Sorted(maps.Keys(sizes)) {
			out.gauge("hades_session_bytes", "Bytes recorded, by job and sender", integer(sizes[sender]), "watcher_job", job, "direction", sender)
		}
		if n := len(byJob[job]); n > 0 {
			latest := byJob[job][n-1]
			out.gauge("hades_session_last_start_timestamp_seconds", "When the job's latest session began", integer(latest.start), "watcher_job", job)
			out.gauge("hades_session_last_seconds", "How long the job's latest session was connected", tenths(latest.seconds), "watcher_job", job)
		}
	}
}
