package gamefiles

import (
	"archive/zip"
	"os"
	"path/filepath"
	"testing"
)

func archive(t *testing.T, file string, entries map[string]string) {
	t.Helper()
	out, err := os.Create(file)
	if err != nil {
		t.Fatal(err)
	}
	w := zip.NewWriter(out)
	for name, content := range entries {
		e, err := w.Create(name)
		if err != nil {
			t.Fatal(err)
		}
		if _, err := e.Write([]byte(content)); err != nil {
			t.Fatal(err)
		}
	}
	if err := w.Close(); err != nil {
		t.Fatal(err)
	}
	if err := out.Close(); err != nil {
		t.Fatal(err)
	}
}

func read(t *testing.T, file string) string {
	t.Helper()
	data, err := os.ReadFile(file)
	if err != nil {
		t.Fatal(err)
	}
	return string(data)
}

func packages(t *testing.T) string {
	t.Helper()
	dir := t.TempDir()
	archive(t, filepath.Join(dir, "base.apk"), map[string]string{
		"assets/LogicData/csv/stars.csv": "stars", "assets/content/text/other.csv": "no",
	})
	archive(t, filepath.Join(dir, "split_config.arm64_v8a.apk"), map[string]string{libraryEntry: "library"})
	return dir
}

func TestImportFolderThenExtract(t *testing.T) {
	d, err := Import(t.TempDir(), "7", packages(t))
	if err != nil {
		t.Fatal(err)
	}
	if err := Extract(d); err != nil {
		t.Fatal(err)
	}
	if got := read(t, filepath.Join(d.Game(), Library)); got != "library" {
		t.Errorf("library = %q", got)
	}
	tables, err := os.ReadDir(filepath.Join(d.Game(), "tables", "csv"))
	if err != nil {
		t.Fatal(err)
	}
	if len(tables) != 1 || tables[0].Name() != "stars.csv" {
		t.Errorf("tables = %v", tables)
	}
}

func TestImportBundleTakesTheBuildFromItsManifest(t *testing.T) {
	source := packages(t)
	bundle := filepath.Join(t.TempDir(), "game.xapk")
	archive(t, bundle, map[string]string{
		"manifest.json":              `{"version_code": "66253"}`,
		"base.apk":                   read(t, filepath.Join(source, "base.apk")),
		"split_config.arm64_v8a.apk": read(t, filepath.Join(source, "split_config.arm64_v8a.apk")),
	})
	d, err := Import(t.TempDir(), "", bundle)
	if err != nil {
		t.Fatal(err)
	}
	if d.Build != "66253" {
		t.Errorf("build = %q", d.Build)
	}
	if err := Extract(d); err != nil {
		t.Fatal(err)
	}
}

func TestChangedPackageIsRefused(t *testing.T) {
	d, err := Import(t.TempDir(), "7", packages(t))
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(filepath.Join(d.Packages(), "base.apk"), []byte("changed"), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := Extract(d); err == nil {
		t.Error("a changed package was extracted")
	}
}

func TestBuildWithoutTheLibraryIsRefused(t *testing.T) {
	dir := t.TempDir()
	archive(t, filepath.Join(dir, "base.apk"), map[string]string{"assets/LogicData/csv/stars.csv": "stars"})
	d, err := Import(t.TempDir(), "7", dir)
	if err != nil {
		t.Fatal(err)
	}
	if err := Extract(d); err == nil {
		t.Error("a build without the library was extracted")
	}
}

func TestNoBuildNumber(t *testing.T) {
	if _, err := Import(t.TempDir(), "", packages(t)); err == nil {
		t.Error("imported without a build number")
	}
	if _, err := Import(t.TempDir(), "../x", packages(t)); err == nil {
		t.Error("imported a build number with a path in it")
	}
}
