// Command argus is the project's command line.
//
//	argus game import [-build <n>] <folder of APKs | .xapk | .apks>
//	argus game extract -build <n>
//	argus service <command>
//	argus metrics show|backfill
//	argus scan <repository> <recordings>
//	argus viewer-art <extracted game data> <folder>
package main

import (
	"errors"
	"flag"
	"fmt"
	"os"

	"github.com/hades-star-labs/argus/internal/gamefiles"
)

func main() {
	if err := run(os.Args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, "argus:", err)
		os.Exit(1)
	}
}

func run(args []string) error {
	if len(args) > 0 && args[0] == "service" {
		return service(args[1:])
	}
	if len(args) > 0 && args[0] == "metrics" {
		return metricsCommand(args[1:])
	}
	if len(args) > 0 && args[0] == "scan" {
		return scanCommand(args[1:])
	}
	if len(args) > 0 && args[0] == "viewer-art" {
		return viewerArt(args[1:])
	}
	if len(args) < 2 || args[0] != "game" {
		return errors.New("usage: argus game import|extract [-cache <folder>] [-build <n>] [<source>]\n" + serviceUsage + "\n" + metricsUsage + "\n" + scanUsage + "\n" + viewerArtUsage)
	}
	flags := flag.NewFlagSet("game "+args[1], flag.ContinueOnError)
	cache := flags.String("cache", ".cache", "the cache folder")
	build := flags.String("build", "", "the build number (the package's version code)")
	if err := flags.Parse(args[2:]); err != nil {
		return err
	}
	switch args[1] {
	case "import":
		if flags.NArg() != 1 {
			return errors.New("import takes one source: a folder of APKs, or an .xapk or .apks file")
		}
		d, err := gamefiles.Import(*cache, *build, flags.Arg(0))
		if err != nil {
			return err
		}
		fmt.Printf("build %s: packages in %s\n", d.Build, d.Packages())
		return nil
	case "extract":
		if *build == "" {
			return errors.New("extract needs -build")
		}
		d := gamefiles.Dirs{Cache: *cache, Build: *build}
		if err := gamefiles.Extract(d); err != nil {
			return err
		}
		fmt.Printf("build %s: library and tables in %s\n", d.Build, d.Game())
		return nil
	}
	return fmt.Errorf("no such command: game %s", args[1])
}
