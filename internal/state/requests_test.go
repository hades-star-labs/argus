package state

import (
	"os"
	"path/filepath"
	"slices"
	"testing"
	"time"
)

var now = time.Date(2026, 11, 18, 0, 0, 0, 0, time.UTC)

// As the pilot's RequestsSurviveARestartAndADamagedFileGivesTheDefaults.
func TestRequestsSurviveARestartAndADamagedFileGivesTheDefaults(t *testing.T) {
	path := filepath.Join(t.TempDir(), "service.json")
	asked := Defaults()
	asked.Scan = &Scan{Hex: 26, Toward: []string{"26"}, Face: true, Smile: true, MaxCrystals: 10, Mining: true}
	asked.Mining = false
	asked.PausedUntil = &now
	if err := asked.Save(path); err != nil {
		t.Fatal(err)
	}
	read := Load(path)
	if read.Scan == nil || read.Scan.Hex != 26 || !slices.Equal(read.Scan.Toward, []string{"26"}) || !read.Scan.Face ||
		!read.Scan.Smile || !read.Scan.Mining {
		t.Errorf("the scan read back as %+v", read.Scan)
	}
	if read.Mining || !read.Shipments || read.PausedUntil == nil || !read.PausedUntil.Equal(now) {
		t.Errorf("read back as %+v", read)
	}
	if err := os.WriteFile(path, []byte("{ not json"), 0o600); err != nil {
		t.Fatal(err)
	}
	if fallback := Load(path); fallback.Scan != nil || !fallback.Mining {
		t.Errorf("a damaged file read as %+v", fallback)
	}
}

// As the pilot's ADryRunsCandidateCountIsKeptAndLeftOutWhenNotGiven.
func TestADryRunsCandidateCountIsKeptAndLeftOutWhenNotGiven(t *testing.T) {
	scan := Scan{Hex: 28}
	text, _ := scan.MarshalJSON()
	if string(text) != `{"hex":28,"wait":0,"maxCrystals":0,"face":false,"smile":false,"allowPlanetArtifacts":false,"mining":false,"dryRun":false}` {
		t.Errorf("written as %s", text)
	}
	scan.Candidates = 30
	text, _ = scan.MarshalJSON()
	var read Scan
	if err := read.UnmarshalJSON(text); err != nil || read.Candidates != 30 {
		t.Errorf("read back as %+v, %v", read, err)
	}
}

// As the pilot's TheCSharpServicesFileCarriesOver: the C# service's own file reads as it wrote it, and is written back
// the same, byte for byte.
func TestTheCSharpServicesFileCarriesOver(t *testing.T) {
	const written = `{
  "scan": {
    "hex": 26,
    "toward": [
      "26"
    ],
    "wait": 0,
    "maxCrystals": 10,
    "face": true,
    "smile": false,
    "allowPlanetArtifacts": false,
    "mining": true,
    "dryRun": false
  },
  "mining": true,
  "shipments": true,
  "drones": true,
  "research": true,
  "reserve": 2,
  "pausedUntil": "2026-11-30T06:59:34.6647905Z",
  "nextVisit": "2026-12-07T21:22:28Z"
}`
	var read Requests
	if err := read.UnmarshalJSON([]byte(written)); err != nil {
		t.Fatal(err)
	}
	if Iso(*read.PausedUntil) != "2026-11-30T06:59:34.6647905Z" {
		t.Errorf("paused until %s", Iso(*read.PausedUntil))
	}
	text, err := read.Text()
	if err != nil || string(text) != written {
		t.Errorf("written back as\n%s\n%v", text, err)
	}
}

// A value of the wrong type, null for a field that cannot be left out, or a number out of range, makes the whole file
// read as the defaults, as the pilot reads it.
func TestAValueOfTheWrongTypeGivesTheDefaults(t *testing.T) {
	for _, text := range []string{
		`{"mining": false, "shipments": null}`,
		`{"mining": false, "reserve": 1.5}`,
		`{"mining": false, "reserve": 3000000000}`,
		`{"mining": false, "pausedUntil": "soon"}`,
		`{"mining": false, "scan": {"hex": "26"}}`,
		`[1]`,
		`null`,
	} {
		path := filepath.Join(t.TempDir(), "service.json")
		if err := os.WriteFile(path, []byte(text), 0o600); err != nil {
			t.Fatal(err)
		}
		if read := Load(path); !read.Mining || read.Scan != nil {
			t.Errorf("%s read as %+v", text, read)
		}
	}
	// Null where a field may be left out, a null in the list of hexes, and fields not known, are fine.
	var read Requests
	if err := read.UnmarshalJSON([]byte(`{"mining": false, "pausedUntil": null, "scan": {"hex": 3, "toward": ["4", null], "counter": null}, "other": 1}`)); err != nil {
		t.Fatal(err)
	}
	if read.Mining || read.PausedUntil != nil || !slices.Equal(read.Scan.Toward, []string{"4", ""}) || read.Scan.Counter != nil {
		t.Errorf("read as %+v %+v", read, read.Scan)
	}
}
