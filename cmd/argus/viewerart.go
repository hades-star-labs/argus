package main

import (
	"errors"

	"github.com/hades-star-labs/argus/internal/viewerart"
)

const viewerArtUsage = "       argus viewer-art <extracted game data> <folder>"

func viewerArt(args []string) error {
	if len(args) != 2 {
		return errors.New("usage:\n" + viewerArtUsage)
	}
	return viewerart.Write(args[0], args[1])
}
