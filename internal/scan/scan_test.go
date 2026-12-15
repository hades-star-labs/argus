package scan

import (
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

func TestScan(t *testing.T) {
	recordings, root := t.TempDir(), t.TempDir()
	write := func(path, text string) {
		t.Helper()
		if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, []byte(text), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	write(filepath.Join(recordings, "a.json"), `{"players": [{"id": 1, "name": "Zed"}, {"name": "Zed (2)"}, {"name": "Argus"}], "planets": [{"name": "Lava"}], "ownerName": "Yolanda"}`)
	write(filepath.Join(recordings, "half.json"), `{"players": [`)
	names, err := Names(recordings)
	if want := []string{"Yolanda", "Zed", "Zed (2)"}; err != nil || !slices.Equal(names, want) {
		t.Fatalf("%q, %v; want %q", names, err, want)
	}
	write(filepath.Join(root, "clean.txt"), "Zedd and Argus on Lava")
	write(filepath.Join(root, "docs", "bad.txt"), "fine\nmet Zed today\nand Zed (2).\nAIza"+strings.Repeat("x", 35))
	write(filepath.Join(root, ".cache", "skipped.txt"), "Zed")
	hits, err := Files(root, names, ".cache")
	bad := filepath.Join(root, "docs", "bad.txt")
	if want := []string{bad + ":2: player 2", bad + ":3: player 3", bad + ":4: a key or token"}; err != nil || !slices.Equal(hits, want) {
		t.Errorf("%q, %v; want %q", hits, err, want)
	}
}
