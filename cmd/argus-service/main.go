// Command argus-service is the service's container: it runs the pilot, serves the metrics, and keeps VictoriaMetrics'
// history filled in.
//
//	argus-service run -- <pilot> <arguments>          until the pilot ends, with its exit code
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
	"os"
	"os/signal"
	"path/filepath"
	"runtime"
	"slices"
	"syscall"
	"time"

	"github.com/hades-star-labs/argus/internal/metrics"
	"github.com/hades-star-labs/argus/internal/pilot"
)

const (
	metricsAddress = ":9470"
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
		// The game's ticks are timed: the metrics leave it the other cores.
		runtime.GOMAXPROCS(1)
		go serveMetrics(recordings)
		if vm != "" {
			go metrics.NewBackfill(recordings).Every(context.Background(), func() metrics.Store { return store(vm) }, backfillEvery)
		}
		return pilot.Run(program)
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
