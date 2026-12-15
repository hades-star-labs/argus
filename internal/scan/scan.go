// Package scan looks for what must never be in the repository: other players' names, and keys and tokens.
package scan

import (
	"encoding/json"
	"fmt"
	"io/fs"
	"maps"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"
)

// allowed are names that are also the project's own words: the home account, the game's faction, the computer.
var allowed = []string{"Argus", "Cerberus", "Mac"}

// secrets are the shapes of Google API keys, GitHub tokens and private keys.
var secrets = regexp.MustCompile(`AIza[0-9A-Za-z_\-]{35}|gh[pousr]_[0-9A-Za-z]{36}|github_pat_[0-9A-Za-z_]{50,}|-----BEGIN [A-Z ]*PRIVATE KEY-----`)

// named tells whether a document's text at a key, inside a parent's key, is a player's or corporation's name.
func named(key, parent string) bool {
	switch key {
	case "playername", "alliancename", "corpname", "corporationname", "ownername":
		return true
	case "name":
		for _, owner := range []string{"player", "member", "owner", "alliance", "corp"} {
			if strings.Contains(parent, owner) {
				return true
			}
		}
	}
	return false
}

func collect(value any, parent string, into map[string]bool) {
	switch value := value.(type) {
	case map[string]any:
		for key, inner := range value {
			key = strings.ToLower(key)
			if name, ok := inner.(string); ok && named(key, parent) && len(strings.TrimSpace(name)) >= 3 && !slices.Contains(allowed, name) {
				into[name] = true
			}
			collect(inner, key, into)
		}
	case []any:
		for _, inner := range value {
			collect(inner, parent, into)
		}
	}
}

// Names gathers the players' and corporations' names in a folder's JSON documents.
func Names(folders ...string) ([]string, error) {
	found := map[string]bool{}
	for _, folder := range folders {
		err := filepath.WalkDir(folder, func(path string, entry fs.DirEntry, err error) error {
			if err != nil || entry.IsDir() || filepath.Ext(path) != ".json" {
				return err
			}
			data, err := os.ReadFile(path) //nolint:gosec // the recordings' own files
			if err != nil {
				return err
			}
			var document any
			if json.Unmarshal(data, &document) == nil { // one being written is not whole
				collect(document, "", found)
			}
			return nil
		})
		if err != nil {
			return nil, err
		}
	}
	return slices.Sorted(maps.Keys(found)), nil
}

// Files looks through a folder for the names and secrets and describes each hit, giving a name by its number only.
func Files(root string, names []string, skip ...string) ([]string, error) {
	// Longest first, so a name that holds another is found whole.
	ordered := slices.SortedFunc(slices.Values(names), func(a, b string) int { return len(b) - len(a) })
	quoted := make([]string, len(ordered))
	for i, name := range ordered {
		quoted[i] = regexp.QuoteMeta(name)
	}
	pattern, err := regexp.Compile(`(?:^|[^\pL\pN_])(` + strings.Join(quoted, "|") + `)(?:$|[^\pL\pN_])`)
	if err != nil {
		return nil, err
	}
	var hits []string
	err = filepath.WalkDir(root, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if entry.IsDir() {
			if path != root && slices.Contains(skip, entry.Name()) {
				return filepath.SkipDir
			}
			return nil
		}
		if !entry.Type().IsRegular() {
			return nil
		}
		data, err := os.ReadFile(path) //nolint:gosec // the repository's own files
		if err != nil {
			return err
		}
		for number, line := range strings.Split(string(data), "\n") {
			if secrets.MatchString(line) {
				hits = append(hits, fmt.Sprintf("%s:%d: a key or token", path, number+1))
			}
			if found := pattern.FindStringSubmatch(line); len(names) > 0 && found != nil {
				hits = append(hits, fmt.Sprintf("%s:%d: player %d", path, number+1, slices.Index(names, found[1])+1))
			}
		}
		return nil
	})
	return hits, err
}
