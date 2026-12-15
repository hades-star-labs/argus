// Package gamefiles turns the game's Android packages into the files the pilot runs on. The packages are kept under
// downloads/<build>/apks with their checksums; the library and data tables go to game/<build>/. The name index is
// written beside them by pipeline/name-index.
package gamefiles

import (
	"archive/zip"
	"bufio"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path"
	"path/filepath"
	"sort"
	"strings"
)

// Library is the game's NativeAOT library, as the arm64 split carries it.
const Library = "libHs.App.Android.so"

const (
	libraryEntry = "lib/arm64-v8a/" + Library
	tablesPrefix = "assets/LogicData/csv/"
	sumsFile     = "SHA256SUMS"
)

// Dirs are a build's folders in the cache.
type Dirs struct{ Cache, Build string }

// Packages is where the build's APKs are kept.
func (d Dirs) Packages() string { return filepath.Join(d.Cache, "downloads", d.Build, "apks") }

// Game is where the pilot's files for the build go.
func (d Dirs) Game() string { return filepath.Join(d.Cache, "game", d.Build) }

// Import copies the split APKs from source, a folder of APKs or an .xapk, .apks or .zip bundle, into the build's
// packages and writes their checksums. With an empty build, the bundle's manifest.json names it.
func Import(cache, build, source string) (Dirs, error) {
	staging, err := os.MkdirTemp(cache, "import-")
	if err != nil {
		return Dirs{}, err
	}
	defer func() { _ = os.RemoveAll(staging) }()
	version, err := collect(source, staging)
	if err != nil {
		return Dirs{}, err
	}
	if build == "" {
		build = version
	}
	if build == "" {
		return Dirs{}, errors.New("no build number: the source names none, so pass one")
	}
	if strings.ContainsAny(build, `/\`) || build == "." || build == ".." {
		return Dirs{}, fmt.Errorf("not a build number: %q", build)
	}
	d := Dirs{Cache: cache, Build: build}
	if _, err := os.Stat(d.Packages()); err == nil {
		return d, Verify(d)
	}
	if err := writeSums(staging); err != nil {
		return d, err
	}
	if err := os.MkdirAll(filepath.Dir(d.Packages()), 0o750); err != nil {
		return d, err
	}
	return d, os.Rename(staging, d.Packages())
}

// collect copies every APK in source into dir, and returns the build the bundle's manifest names, if any.
func collect(source, dir string) (string, error) {
	info, err := os.Stat(source)
	if err != nil {
		return "", err
	}
	if info.IsDir() {
		files, err := filepath.Glob(filepath.Join(source, "*.apk"))
		if err != nil {
			return "", err
		}
		if len(files) == 0 {
			return "", fmt.Errorf("no .apk files in %s", source)
		}
		for _, f := range files {
			in, err := os.Open(f) // #nosec G304 -- the user names the source
			if err != nil {
				return "", err
			}
			err = write(filepath.Join(dir, filepath.Base(f)), in)
			if err := errors.Join(err, in.Close()); err != nil {
				return "", err
			}
		}
		return "", nil
	}
	bundle, err := zip.OpenReader(source)
	if err != nil {
		return "", fmt.Errorf("%s is not an app bundle: %w", source, err)
	}
	defer func() { _ = bundle.Close() }()
	version, found := "", 0
	for _, f := range bundle.File {
		switch {
		case f.Name == "manifest.json":
			var manifest struct {
				VersionCode json.Number `json:"version_code"`
			}
			if err := readEntry(f, func(r io.Reader) error { return json.NewDecoder(r).Decode(&manifest) }); err != nil {
				return "", fmt.Errorf("manifest.json: %w", err)
			}
			version = manifest.VersionCode.String()
		case strings.HasSuffix(f.Name, ".apk"):
			found++
			name := filepath.Join(dir, path.Base(f.Name))
			if err := readEntry(f, func(r io.Reader) error { return write(name, r) }); err != nil {
				return "", err
			}
		}
	}
	if found == 0 {
		return "", fmt.Errorf("no .apk files in %s", source)
	}
	return version, nil
}

// Extract writes the library and the data tables from the build's packages, after checking them, to its game folder.
func Extract(d Dirs) error {
	if err := Verify(d); err != nil {
		return err
	}
	apks, err := filepath.Glob(filepath.Join(d.Packages(), "*.apk"))
	if err != nil {
		return err
	}
	tables := filepath.Join(d.Game(), "tables", "csv")
	if err := os.MkdirAll(tables, 0o750); err != nil {
		return err
	}
	library, count := false, 0
	for _, apk := range apks {
		archive, err := zip.OpenReader(apk)
		if err != nil {
			return fmt.Errorf("%s: %w", apk, err)
		}
		for _, f := range archive.File {
			var target string
			switch {
			case f.Name == libraryEntry:
				target, library = filepath.Join(d.Game(), Library), true
			case strings.HasPrefix(f.Name, tablesPrefix) && path.Ext(f.Name) == ".csv" && path.Dir(f.Name)+"/" == tablesPrefix:
				target = filepath.Join(tables, path.Base(f.Name))
				count++
			default:
				continue
			}
			if err := readEntry(f, func(r io.Reader) error { return write(target, r) }); err != nil {
				return errors.Join(err, archive.Close())
			}
		}
		if err := archive.Close(); err != nil {
			return err
		}
	}
	if !library {
		return fmt.Errorf("no %s in the packages of build %s: not a NativeAOT arm64 build", libraryEntry, d.Build)
	}
	if count == 0 {
		return fmt.Errorf("no data tables under %s in the packages of build %s", tablesPrefix, d.Build)
	}
	return nil
}

// Verify checks the build's packages against their checksums: every one listed, unchanged, and none besides.
func Verify(d Dirs) error {
	sums, err := os.Open(filepath.Join(d.Packages(), sumsFile))
	if err != nil {
		return err
	}
	defer func() { _ = sums.Close() }()
	listed := map[string]bool{}
	lines := bufio.NewScanner(sums)
	for lines.Scan() {
		want, name, ok := strings.Cut(lines.Text(), "  ")
		if !ok {
			return fmt.Errorf("%s: bad line %q", sumsFile, lines.Text())
		}
		got, err := sum(filepath.Join(d.Packages(), name))
		if err != nil {
			return err
		}
		if got != want {
			return fmt.Errorf("%s changed since it was fetched", name)
		}
		listed[name] = true
	}
	if err := lines.Err(); err != nil {
		return err
	}
	apks, err := filepath.Glob(filepath.Join(d.Packages(), "*.apk"))
	if err != nil {
		return err
	}
	for _, apk := range apks {
		if !listed[filepath.Base(apk)] {
			return fmt.Errorf("%s has no checksum in %s", filepath.Base(apk), sumsFile)
		}
	}
	return nil
}

func writeSums(dir string) error {
	apks, err := filepath.Glob(filepath.Join(dir, "*.apk"))
	if err != nil {
		return err
	}
	sort.Strings(apks)
	var lines strings.Builder
	for _, apk := range apks {
		s, err := sum(apk)
		if err != nil {
			return err
		}
		fmt.Fprintf(&lines, "%s  %s\n", s, filepath.Base(apk))
	}
	return os.WriteFile(filepath.Join(dir, sumsFile), []byte(lines.String()), 0o600)
}

func sum(file string) (string, error) {
	in, err := os.Open(file) // #nosec G304 -- paths inside the cache
	if err != nil {
		return "", err
	}
	defer func() { _ = in.Close() }()
	h := sha256.New()
	if _, err := io.Copy(h, in); err != nil {
		return "", err
	}
	return hex.EncodeToString(h.Sum(nil)), nil
}

func readEntry(f *zip.File, use func(io.Reader) error) error {
	in, err := f.Open()
	if err != nil {
		return err
	}
	return errors.Join(use(in), in.Close())
}

// write puts the content in place whole: an interrupted run leaves no half file under the final name.
func write(target string, in io.Reader) error {
	out, err := os.CreateTemp(filepath.Dir(target), ".partial-")
	if err != nil {
		return err
	}
	_, err = io.Copy(out, in)
	if err := errors.Join(err, out.Close()); err != nil {
		return errors.Join(err, os.Remove(out.Name()))
	}
	return os.Rename(out.Name(), target)
}
