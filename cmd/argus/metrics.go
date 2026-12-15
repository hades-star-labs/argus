package main

import (
	"bufio"
	"context"
	"errors"
	"flag"
	"fmt"
	"net/http"
	"os"
	"time"

	"github.com/hades-star-labs/argus/internal/metrics"
)

const metricsUsage = `usage: argus metrics show|backfill [-recordings <folder>] [options]
  show [-at <Unix seconds>]           the metrics as the service serves them
  backfill [-vm <address>] [-print]   send the recorded history to VictoriaMetrics, or print it`

func metricsCommand(args []string) error {
	if len(args) == 0 {
		return errors.New(metricsUsage)
	}
	flags := flag.NewFlagSet("metrics "+args[0], flag.ContinueOnError)
	recordings := flags.String("recordings", "/captures", "the recordings folder")
	at := flags.Float64("at", 0, "the time to describe, in Unix seconds; the present by default")
	vm := flags.String("vm", "http://127.0.0.1:8430", "VictoriaMetrics' address")
	printed := flags.Bool("print", false, "print the points instead of sending them")
	if err := flags.Parse(args[1:]); err != nil {
		return err
	}
	if _, err := os.Stat(*recordings); err != nil {
		return err
	}
	switch args[0] {
	case "show":
		now := time.Now
		if *at != 0 {
			now = func() time.Time { return time.UnixMilli(int64(*at * 1000)) }
		}
		text, err := metrics.NewExporter(*recordings, now).Text()
		if err != nil {
			return err
		}
		fmt.Print(text)
		return nil
	case "backfill":
		lines := bufio.NewWriterSize(os.Stdout, 1<<20)
		var store metrics.Store = metrics.Printer{To: lines}
		if !*printed {
			store = &metrics.VictoriaMetrics{URL: *vm, Client: &http.Client{Timeout: 5 * time.Minute}}
		}
		report, err := metrics.NewBackfill(*recordings).Run(context.Background(), store)
		if err != nil {
			return err
		}
		fmt.Fprintln(os.Stderr, "backfill:", report)
		return lines.Flush()
	}
	return errors.New(metricsUsage)
}
