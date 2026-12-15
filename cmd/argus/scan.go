package main

import (
	"errors"
	"fmt"

	"github.com/hades-star-labs/argus/internal/scan"
)

const scanUsage = `usage: argus scan <repository> <folder of recordings>...   look for players' names, keys and tokens`

func scanCommand(args []string) error {
	if len(args) < 2 {
		return errors.New(scanUsage)
	}
	names, err := scan.Names(args[1:]...)
	if err != nil {
		return err
	}
	if len(names) == 0 {
		return errors.New("the recordings gave no names to look for")
	}
	hits, err := scan.Files(args[0], names, ".git", ".cache", "data")
	if err != nil {
		return err
	}
	for _, hit := range hits {
		fmt.Println(hit)
	}
	if len(hits) > 0 {
		return fmt.Errorf("%d lines hold a player's name, a key or a token", len(hits))
	}
	fmt.Printf("scan: none of %d names, no key or token\n", len(names))
	return nil
}
