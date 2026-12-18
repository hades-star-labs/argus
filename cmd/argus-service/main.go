// Command argus-service is the service's container: it runs the pilot, serves the metrics, and keeps VictoriaMetrics'
// history filled in.
//
//	argus-service run [-viewer <folder>] -- <pilot> <arguments>
//	                                                  until the pilot ends, with its exit code. The pilot is given
//	                                                  the control link (protocol/README.md) as --control 3. Serves
//	                                                  the control API (api/openapi.yaml) on :7300, answered over
//	                                                  the link and by the pilot's own API on 127.0.0.1:7301 (the
//	                                                  pilot is to be given --api 7301); with -viewer, the home star
//	                                                  viewer on :7200
//	argus-service catch-up [-since <yyyy-mm-dd>] -- <pilot> fastforward <arguments>
//	                                                  records what is missing of the star's times away, then backfills
//
// ARGUS_VM is VictoriaMetrics' address; without it nothing is backfilled. ARGUS_METRICS_FROM is the recordings the
// metrics read, /captures unless set.
package main

import (
	"cmp"
	"context"
	"errors"
	"flag"
	"fmt"
	"log"
	"net/http"
	"net/http/httputil"
	"net/url"
	"os"
	"os/signal"
	"path/filepath"
	"runtime"
	"slices"
	"syscall"
	"time"

	"github.com/hades-star-labs/argus/internal/api"
	"github.com/hades-star-labs/argus/internal/metrics"
	"github.com/hades-star-labs/argus/internal/pilot"
	"github.com/hades-star-labs/argus/internal/viewer"
)

const (
	metricsAddress = ":9470"
	viewerAddress  = ":7200"
	apiAddress     = ":7300"
	pilotAPI       = "http://127.0.0.1:7301"
	linkWait       = 5 * time.Minute
	backfillEvery  = 10 * time.Minute
)

func main() {
	log.SetFlags(0)
	log.SetPrefix("argus-service: ")
	code, err := run(os.Args[1:])
	if err != nil {
		log.Print(err)
		code = max(code, 1)
	}
	os.Exit(code)
}

func run(args []string) (int, error) {
	split := slices.Index(args, "--")
	if split < 1 || split == len(args)-1 {
		return 2, errors.New("usage: argus-service run|catch-up [options] -- <pilot> <arguments>")
	}
	own, program := args[1:split], args[split+1:]
	recordings, vm := cmp.Or(os.Getenv("ARGUS_METRICS_FROM"), "/captures"), os.Getenv("ARGUS_VM")
	switch args[0] {
	case "run":
		flags := flag.NewFlagSet("run", flag.ContinueOnError)
		folder := flags.String("viewer", "", "the home star viewer's folder; none serves no viewer")
		if err := flags.Parse(own); err != nil {
			return 2, err
		}
		// The game's ticks are timed: the metrics leave it the other cores.
		runtime.GOMAXPROCS(1)
		link, theirs, err := pilot.NewPair(nil)
		if err != nil {
			return 1, err
		}
		go greet(link)
		go serveMetrics(recordings)
		go serveAPI(link)
		if *folder != "" {
			go serveViewer(*folder, recordings)
		}
		if vm != "" {
			go metrics.NewBackfill(recordings).Every(context.Background(), func() metrics.Store { return store(vm) }, backfillEvery)
		}
		return pilot.Run(append(slices.Clone(program), "--control", "3"), theirs)
	case "catch-up":
		flags := flag.NewFlagSet("catch-up", flag.ContinueOnError)
		since := flags.String("since", "", "only logins from this day on (yyyy-mm-dd)")
		if err := flags.Parse(own); err != nil {
			return 2, err
		}
		ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGTERM, syscall.SIGINT)
		defer stop()
		return 0, catchUp(ctx, recordings, vm, *since, program)
	}
	return 2, fmt.Errorf("no such command: %s", args[0])
}

// serveMetrics serves /metrics for good. The pilot goes on without it if it fails.
func serveMetrics(recordings string) {
	mux := http.NewServeMux()
	mux.Handle("GET /metrics", metrics.NewExporter(recordings, nil))
	server := http.Server{Addr: metricsAddress, Handler: mux, ReadHeaderTimeout: 10 * time.Second}
	log.Printf("no metrics: %v", server.ListenAndServe())
}

// greet checks the control link's protocol once the pilot is up, which takes a few seconds to load the game.
func greet(link *pilot.Link) {
	ctx, cancel := context.WithTimeout(context.Background(), linkWait)
	defer cancel()
	if err := link.Hello(ctx); err != nil {
		log.Printf("the control link: %v", err)
		return
	}
	log.Printf("the control link is up, protocol %d", pilot.Protocol)
}

// serveAPI serves the control API for good. The pilot goes on without it if it fails.
func serveAPI(link *pilot.Link) {
	// A scan's request waits for the login under way to end; the pilot answers at once, so a minute is ample.
	handler, err := api.NewServer(pilotAPI, &http.Client{Timeout: time.Minute}, link)
	if err != nil {
		log.Printf("no API: %v", err)
		return
	}
	server := http.Server{Addr: apiAddress, Handler: handler, ReadHeaderTimeout: 10 * time.Second}
	log.Printf("no API: %v", server.ListenAndServe())
}

// serveViewer serves the home star viewer for good. The pilot goes on without it if it fails.
func serveViewer(folder, out string) {
	api, _ := url.Parse(pilotAPI)
	handler := viewer.Handler{Folder: folder, Out: out, Force: httputil.NewSingleHostReverseProxy(api)}
	server := http.Server{Addr: viewerAddress, Handler: handler, ReadHeaderTimeout: 10 * time.Second}
	log.Printf("no viewer: %v", server.ListenAndServe())
}

func store(vm string) metrics.Store {
	return &metrics.VictoriaMetrics{URL: vm, Client: &http.Client{Timeout: 5 * time.Minute}}
}

func catchUp(ctx context.Context, recordings, vm, since string, program []string) error {
	var from time.Time
	if since != "" {
		var err error
		if from, err = time.Parse(time.DateOnly, since); err != nil {
			return err
		}
	}
	missing, err := pilot.MissingTimelines(recordings, from)
	if err != nil {
		return err
	}
	log.Printf("%d logins have no record of the time away before them", len(missing))
	kept := 0
	for _, folder := range missing {
		ok, err := pilot.FastForward(ctx, program, folder)
		if ctx.Err() != nil {
			return ctx.Err()
		}
		result := "nothing to keep"
		if ok {
			result = "recorded"
			kept++
		} else if err != nil {
			result = err.Error()
		}
		log.Printf("%s: %s", filepath.Base(folder), result)
	}
	log.Printf("%d recorded", kept)
	if vm == "" {
		return nil
	}
	report, err := metrics.NewBackfill(recordings).Run(ctx, store(vm))
	if err != nil {
		return err
	}
	log.Printf("backfill: %s", report)
	return nil
}
