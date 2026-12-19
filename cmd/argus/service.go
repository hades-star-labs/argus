package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"net/http"
	"os"
	"strconv"
	"strings"
	"time"

	"github.com/hades-star-labs/argus/internal/client"
)

const serviceUsage = `usage: argus service [-api <address>] <command>
  status
  pause <minutes>[m|h]      start no login for that long
  resume                    end a pause, the one after repeated failures included
  mining|shipments|drones|research on|off
  reserve <n>               asteroid sectors mining leaves for a scan
  now mining|shipments|artifacts   do it now, logging in if needed
  quantum <minutes>[m|h]    watch the Quantum Star for that long, with no home visits
  quantum stop
  whitestar <minutes>[m|h]  watch the corporation's White Star for that long, watch-only
  whitestar stop
  scan -hex <n> [options]   ask for a scan (scan -help lists them)
  scan cancel               drop a scan not started yet
  wait-ready                return once the service can be restarted safely`

// call is one request to the API.
type call struct {
	method, path string
	body         any
}

func service(args []string) error {
	flags := flag.NewFlagSet("service", flag.ContinueOnError)
	api := flags.String("api", "http://127.0.0.1:7300", "the service's API")
	if err := flags.Parse(args); err != nil {
		return err
	}
	c := client.Client{Base: *api, HTTP: &http.Client{Timeout: 30 * time.Second}}
	if flags.Arg(0) == "wait-ready" && flags.NArg() == 1 {
		ctx, cancel := context.WithTimeout(context.Background(), 3*time.Hour)
		defer cancel()
		return c.WaitReady(ctx, 15*time.Second, func(reason string) { fmt.Println("waiting:", reason) })
	}
	request, err := parse(flags.Args())
	if err != nil {
		return err
	}
	answer, err := c.Do(context.Background(), request.method, request.path, request.body)
	if err != nil {
		return err
	}
	var pretty bytes.Buffer
	if err := json.Indent(&pretty, answer, "", "  "); err != nil {
		return err
	}
	fmt.Println(strings.TrimSpace(pretty.String()))
	return nil
}

// parse turns a command line into its request.
func parse(args []string) (call, error) {
	usage := errors.New(serviceUsage)
	if len(args) == 0 {
		return call{}, usage
	}
	if args[0] == "scan" && len(args) > 1 && args[1] != "cancel" {
		body, err := scanRequest(args[1:])
		return call{http.MethodPost, "/api/scan", body}, err
	}
	switch command := strings.Join(args, " "); command {
	case "status":
		return call{http.MethodGet, "/api/status", nil}, nil
	case "resume":
		return call{http.MethodDelete, "/api/pause", nil}, nil
	case "quantum stop":
		return call{http.MethodDelete, "/api/quantum", nil}, nil
	case "whitestar stop":
		return call{http.MethodDelete, "/api/whitestar", nil}, nil
	case "scan cancel":
		return call{http.MethodDelete, "/api/scan", nil}, nil
	}
	if len(args) != 2 {
		return call{}, usage
	}
	switch args[0] {
	case "pause", "quantum", "whitestar":
		minutes, err := minutes(args[1])
		return call{http.MethodPost, "/api/" + args[0], map[string]int{"minutes": minutes}}, err
	case "mining", "shipments", "drones", "research":
		if args[1] != "on" && args[1] != "off" {
			return call{}, usage
		}
		return call{http.MethodPost, "/api/duties", map[string]bool{args[0]: args[1] == "on"}}, nil
	case "reserve":
		n, err := strconv.ParseUint(args[1], 10, 16)
		return call{http.MethodPost, "/api/duties", map[string]uint64{"reserve": n}}, err
	case "now":
		return call{http.MethodPost, "/api/force", map[string]string{"action": args[1]}}, nil
	}
	return call{}, usage
}

// minutes reads 90, 90m or 2h.
func minutes(text string) (int, error) {
	unit := 1
	if strings.HasSuffix(text, "h") {
		unit = 60
	}
	n, err := strconv.ParseUint(strings.TrimRight(text, "mh"), 10, 16)
	if err != nil || n == 0 {
		return 0, fmt.Errorf("not a length of time: %q (say 90, 90m or 2h)", text)
	}
	return int(n) * unit, nil
}

// scanRequest reads a scan's options into the API's body; what is not given is left to the service.
func scanRequest(args []string) (map[string]any, error) {
	flags := flag.NewFlagSet("scan", flag.ContinueOnError)
	flags.SetOutput(os.Stderr)
	hex := flags.Int("hex", -1, "the hex to scan (required)")
	want := flags.String("want", "", "the planet type wanted, or empty")
	toward := flags.String("toward", "", "hexes to steer towards, separated by commas, or a planet type")
	wait := flags.Int("wait", 0, "minutes to wait")
	crystals := flags.Int("max-crystals", 0, "crystals it may spend")
	counter := flags.Int("counter", 0, "the counter to start at")
	face := flags.String("face", "", "yes or smile")
	mining := flags.Bool("mining", false, "keep mining during the scan")
	planetArtifacts := flags.Bool("allow-planet-artifacts", false, "allow artifacts from planets")
	dry := flags.Bool("dry-run", false, "plan it without starting it")
	alongside := flags.Int("alongside", 0, "the hex of a scan to run beside")
	candidates := flags.Int("candidates", 0, "how many of a dry run's best finishes to write (12 unless given)")
	if err := flags.Parse(args); err != nil {
		return nil, err
	}
	if *hex < 0 || flags.NArg() > 0 {
		return nil, errors.New("a scan needs -hex <n>, and takes options only")
	}
	if *face != "" && *face != "yes" && *face != "smile" {
		return nil, errors.New("-face is yes or smile")
	}
	body := map[string]any{
		"hex": *hex, "wait": *wait, "maxCrystals": *crystals, "face": *face != "", "smile": *face == "smile",
		"mining": *mining, "allowPlanetArtifacts": *planetArtifacts, "dryRun": *dry,
	}
	flags.Visit(func(f *flag.Flag) {
		switch f.Name {
		case "want":
			body["want"] = *want
		case "toward":
			body["toward"] = strings.Split(*toward, ",")
		case "counter":
			body["counter"] = *counter
		case "alongside":
			body["alongside"] = *alongside
		case "candidates":
			body["candidates"] = *candidates
		}
	})
	return body, nil
}
