package pilot

import (
	"os"
	"path/filepath"
	"syscall"
	"testing"
	"time"
)

func TestRunGivesThePilotsExitCode(t *testing.T) {
	for script, want := range map[string]int{"exit 0": 0, "exit 3": 3, "kill -9 $$": 137} {
		if got, err := Run([]string{"/bin/sh", "-c", script}); got != want || err != nil {
			t.Errorf("%q: %d, %v; want %d", script, got, err, want)
		}
	}
	if _, err := Run([]string{"/nonexistent"}); err == nil {
		t.Error("a missing program gave no error")
	}
}

func TestRunPassesTheStopOnAndWaitsForACleanEnd(t *testing.T) {
	ready := filepath.Join(t.TempDir(), "ready")
	go func() {
		for {
			if _, err := os.Stat(ready); err == nil {
				_ = syscall.Kill(os.Getpid(), syscall.SIGTERM)
				return
			}
			time.Sleep(10 * time.Millisecond)
		}
	}()
	script := `trap 'sleep 0.2; exit 7' TERM; touch ` + ready + `; while :; do sleep 0.05; done`
	if got, err := Run([]string{"/bin/sh", "-c", script}); got != 7 || err != nil {
		t.Errorf("%d, %v; want the exit code of the pilot's own ending, 7", got, err)
	}
}

func TestMissingTimelines(t *testing.T) {
	recordings := t.TempDir()
	login := func(name string, age time.Duration, files ...string) {
		for _, file := range append(files, "index.tsv") {
			path := filepath.Join(recordings, name, file)
			if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(path, nil, 0o644); err != nil {
				t.Fatal(err)
			}
			when := time.Now().Add(-age)
			if err := os.Chtimes(path, when, when); err != nil {
				t.Fatal(err)
			}
		}
	}
	login("session-20261201-000000-mine-1", time.Hour)
	login("session-20261202-000000-mine-2", time.Hour)
	login("session-20261203-000000-mine-3", time.Hour, "fastforward-5-1.json.gz")
	login("session-20261204-000000-1", time.Hour)        // the Quantum Star's
	login("session-20261205-000000-home-4", time.Minute) // may be under way
	got, err := MissingTimelines(recordings, time.Date(2026, 12, 2, 0, 0, 0, 0, time.UTC))
	if err != nil || len(got) != 1 || filepath.Base(got[0]) != "session-20261202-000000-mine-2" {
		t.Errorf("%v, %v; want only mine-2", got, err)
	}
}
