// Package pilot runs argus-pilot, the C++ program that plays the home account through the game's own library.
package pilot

import (
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"os/signal"
	"path/filepath"
	"regexp"
	"strings"
	"syscall"
	"time"
)

// Run starts the pilot and gives its exit code when it ends. SIGTERM and SIGINT are passed on, so it can leave the game
// cleanly; an unclean end delays the next login. The extra files are the pilot's descriptors 3 on, such as its end of
// the control link; they are closed here once it has them.
func Run(command []string, extra ...*os.File) (int, error) {
	signals := make(chan os.Signal, 4)
	signal.Notify(signals, syscall.SIGTERM, syscall.SIGINT)
	defer signal.Stop(signals)
	cmd := exec.Command(command[0], command[1:]...) //nolint:gosec // the image's own command line
	cmd.Stdout, cmd.Stderr = os.Stdout, os.Stderr
	cmd.ExtraFiles = extra
	err := cmd.Start()
	for _, file := range extra {
		_ = file.Close()
	}
	if err != nil {
		return 1, err
	}
	ended := make(chan error, 1)
	go func() { ended <- cmd.Wait() }()
	for {
		select {
		case s := <-signals:
			_ = cmd.Process.Signal(s) // fails only when it has just ended
		case err := <-ended:
			return exitCode(err)
		}
	}
}

// exitCode is a shell's: 128 and the signal's number for a program a signal ended.
func exitCode(err error) (int, error) {
	var exit *exec.ExitError
	if err == nil {
		return 0, nil
	}
	if !errors.As(err, &exit) {
		return 1, err
	}
	if status, ok := exit.Sys().(syscall.WaitStatus); ok && status.Signaled() {
		return 128 + int(status.Signal()), nil
	}
	return exit.ExitCode(), nil
}

var homeLogin = regexp.MustCompile(`^session-(\d{8}-\d{6})-(?:home|mine|scan)(?:-\d+)?$`)

// settled is how long a session folder is left alone after its last message, as it may be a login under way.
const settled = 10 * time.Minute

// MissingTimelines lists the home star logins since a time with no record of the star through the time away before them
// (fastforward-*.json.gz), oldest first.
func MissingTimelines(recordings string, since time.Time) ([]string, error) {
	folders, err := filepath.Glob(filepath.Join(recordings, "session-*"))
	if err != nil {
		return nil, err
	}
	var missing []string
	for _, folder := range folders {
		name := homeLogin.FindStringSubmatch(filepath.Base(folder))
		if name == nil {
			continue
		}
		began, err := time.Parse("20060102-150405", name[1])
		if err != nil || began.Before(since) {
			continue
		}
		index, err := os.Stat(filepath.Join(folder, "index.tsv"))
		if err != nil || time.Since(index.ModTime()) < settled {
			continue
		}
		if kept, _ := filepath.Glob(filepath.Join(folder, "fastforward-*.json.gz")); len(kept) == 0 {
			missing = append(missing, folder)
		}
	}
	return missing, nil
}

// FastForward has the game tick the star from the save a recorded login was sent up to that login, and reports whether
// a record of it was kept. Offline: it reads the recording and writes into its folder. The pilot keeps a record only
// when the star it arrives at has the checksums the client sent.
func FastForward(ctx context.Context, program []string, folder string) (bool, error) {
	ctx, cancel := context.WithTimeout(ctx, 10*time.Minute)
	defer cancel()
	arguments := append(append([]string{}, program[1:]...), "--in", folder)
	output, err := exec.CommandContext(ctx, program[0], arguments...).CombinedOutput() //nolint:gosec // the image's own command line
	kept, _ := filepath.Glob(filepath.Join(folder, "fastforward-*.json.gz"))
	if len(kept) > 0 {
		return true, nil
	}
	if err != nil {
		lines := strings.Split(strings.TrimSpace(string(output)), "\n")
		return false, fmt.Errorf("%w: %s", err, lines[len(lines)-1])
	}
	return false, nil
}

var whiteStarWatch = regexp.MustCompile(`^session-\d{8}-\d{6}-ws-\d+$`)

// LookAheadMinutes is how far past a White Star watch's recording its look ahead plays the star.
const LookAheadMinutes = 360

// LookAhead rebuilds the newest White Star watch's recording and plays the star on LookAheadMinutes with no new
// orders (fastforward --ahead), giving its report: the rebuild's checksums, each loss ahead by side, the ships by side
// at the end and the tallies. Offline, from the serve program's own pilot and game files.
func LookAhead(ctx context.Context, program []string, recordings string) ([]string, error) {
	folders, err := filepath.Glob(filepath.Join(recordings, "session-*-ws-*"))
	if err != nil {
		return nil, err
	}
	var newest string
	for _, folder := range folders {
		if whiteStarWatch.MatchString(filepath.Base(folder)) && filepath.Base(folder) > filepath.Base(newest) {
			newest = folder
		}
	}
	if newest == "" {
		return nil, errors.New("no White Star watch recorded")
	}
	ctx, cancel := context.WithTimeout(ctx, 15*time.Minute)
	defer cancel()
	arguments := []string{
		"fastforward", "--library", argument(program, "--library"), "--index", argument(program, "--index"),
		"--in", newest, "--ahead", fmt.Sprint(LookAheadMinutes),
	}
	output, err := exec.CommandContext(ctx, program[0], arguments...).CombinedOutput() //nolint:gosec // the image's own command line
	report := Report(string(output))
	if err != nil {
		if len(report) == 0 {
			lines := strings.Split(strings.TrimSpace(string(output)), "\n")
			return nil, fmt.Errorf("%w: %s", err, lines[len(lines)-1])
		}
		return report, fmt.Errorf("%s: %w", filepath.Base(newest), err)
	}
	return append([]string{filepath.Base(newest) + ", " + fmt.Sprint(LookAheadMinutes/60) + " h ahead"}, report...), nil
}

// Report keeps a look ahead's report lines from the pilot's output: the checksums, the losses ahead, the ships at the
// end and the tallies.
func Report(output string) []string {
	var kept []string
	for _, line := range strings.Split(output, "\n") {
		line = strings.TrimSpace(line)
		switch {
		case strings.HasPrefix(line, "client checksums:"), strings.HasPrefix(line, "ahead ") && strings.Contains(line, " lost "),
			strings.HasPrefix(line, "in the star at the end:"), strings.HasPrefix(line, "lost in all:"),
			strings.HasPrefix(line, "lost ahead:"):
			kept = append(kept, strings.Join(strings.Fields(line), " "))
		}
	}
	return kept
}

// argument is the value the program is given for a name, or "".
func argument(program []string, name string) string {
	for i := 0; i+1 < len(program); i++ {
		if program[i] == name {
			return program[i+1]
		}
	}
	return ""
}
