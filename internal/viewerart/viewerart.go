// Package viewerart writes the game art the home star viewer draws with: art.json (names, icons and how the client
// draws its map), the game's font, and the images. All of it derives from the game and stays out of git.
package viewerart

import (
	"encoding/csv"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strconv"
	"strings"
)

// The images by the folder the viewer asks for them under, with where the extracted ones are.
var imageFolders = map[string]string{
	"art":    "sprites-web",
	"planet": filepath.Join("models", "planets"),
	"tex":    filepath.Join("models", "textures"),
}

// The names the viewer's server answers for.
var imageName = regexp.MustCompile(`^[A-Za-z0-9_ -]+\.png$`)

// Write fills folder out from the extracted game data in folder data (site/README.md lists its contents).
func Write(data, out string) error {
	document, err := art(data)
	if err != nil {
		return err
	}
	encoded, err := json.Marshal(document)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(out, 0o750); err != nil {
		return err
	}
	if err := os.WriteFile(filepath.Join(out, "art.json"), encoded, 0o600); err != nil {
		return err
	}
	if err := copyFile(filepath.Join(data, "fonts", "RobotoCondensed-Regular.ttf"), filepath.Join(out, "font.ttf")); err != nil {
		return err
	}
	for name, source := range imageFolders {
		if err := copyImages(filepath.Join(data, source), filepath.Join(out, name)); err != nil {
			return err
		}
	}
	return nil
}

func copyImages(from, to string) error {
	entries, err := os.ReadDir(from)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(to, 0o750); err != nil {
		return err
	}
	for _, entry := range entries {
		if !imageName.MatchString(entry.Name()) {
			continue
		}
		if err := copyFile(filepath.Join(from, entry.Name()), filepath.Join(to, entry.Name())); err != nil {
			return err
		}
	}
	return nil
}

func copyFile(from, to string) error {
	content, err := os.ReadFile(from) //nolint:gosec // in the folder the caller named
	if err != nil {
		return err
	}
	return os.WriteFile(to, content, 0o600) //nolint:gosec // in the folder the caller named
}

// art is the document the viewer loads as art.json.
func art(data string) (map[string]any, error) {
	text, err := localised(filepath.Join(data, "textassets", "loc_strings_en.txt"))
	if err != nil {
		return nil, err
	}
	tables := map[string][]map[string]string{}
	for _, name := range []string{"capital_ships", "modules", "projectiles", "spacebuildings"} {
		if tables[name], err = entities(filepath.Join(data, "textassets", name+".txt")); err != nil {
			return nil, err
		}
	}
	var models struct {
		Ships       json.RawMessage            `json:"ships"`
		Planets     json.RawMessage            `json:"planets"`
		Projectiles map[string]json.RawMessage `json:"projectiles"`
	}
	if err := readJSON(filepath.Join(data, "models", "models.json"), &models); err != nil {
		return nil, err
	}
	var render json.RawMessage
	if err := readJSON(filepath.Join(data, "models", "render.json"), &render); err != nil {
		return nil, err
	}

	names := func(table string) map[string]string {
		shown := map[string]string{}
		for _, row := range tables[table] {
			shown[row["Name"]] = row["Name"]
			if name, ok := text[row["TID"]]; ok {
				shown[row["Name"]] = name
			}
		}
		return shown
	}
	icons, weapons := map[string]string{}, map[string]string{}
	singleUse := []string{}
	for _, row := range tables["modules"] {
		if row["Icon"] != "" {
			icons[row["Name"]] = row["Icon"]
		}
		// Weapon slot modules only: a support module such as EMPRocket carries the effect of the rocket it fires.
		if row["SlotType"] == "Weapon" && row["WeaponEffectType"] != "" {
			weapons[row["Name"]] = row["WeaponEffectType"]
		}
		if spentInQuantumStar(row) {
			singleUse = append(singleUse, row["Name"])
		}
	}
	sort.Strings(singleUse)
	// The range round a drone that heals as it dies: the Repair Drone's ring.
	heals := map[string]float64{}
	for _, row := range tables["capital_ships"] {
		if reach := number(row["OnDeathHealRange"]); reach > 0 {
			heals[row["Name"]] = reach
		}
	}
	rockets := map[string]json.RawMessage{}
	for _, row := range tables["projectiles"] {
		model := row["Model"][strings.LastIndex(row["Model"], "/")+1:]
		if sprites, ok := models.Projectiles[model]; ok {
			rockets[row["Name"]] = sprites
		}
	}
	return map[string]any{
		"ships": models.Ships, "planets": models.Planets, "rockets": rockets, "render": render,
		"shipNames": names("capital_ships"), "moduleNames": names("modules"), "buildingNames": names("spacebuildings"),
		"moduleIcons": icons, "weaponEffects": weapons, "healRanges": heals, "qsSingleUse": singleUse,
	}, nil
}

// spentInQuantumStar says whether a module, once used in a Quantum Star, waits for Refresh at a gate: each one without
// QSMultiUse that is activated, or that its ship starts at a hull threshold (Vengeance).
func spentInQuantumStar(row map[string]string) bool {
	if row["ActivationType"] != "Activated" && number(row["AutoActivateHealth"]) <= 0 {
		return false
	}
	switch strings.ToLower(strings.TrimSpace(row["QSMultiUse"])) {
	case "", "0", "false":
		return true
	}
	return false
}

func number(cell string) float64 {
	value, err := strconv.ParseFloat(strings.TrimSpace(cell), 64)
	if err != nil {
		return 0
	}
	return value
}

func readJSON(path string, into any) error {
	content, err := os.ReadFile(path) //nolint:gosec // in the folder the caller named
	if err != nil {
		return err
	}
	if err := json.Unmarshal(content, into); err != nil {
		return fmt.Errorf("%s: %w", path, err)
	}
	return nil
}

// entities returns a game table's first row for each entity. The rows under it with an empty Name are its further
// levels.
func entities(path string) ([]map[string]string, error) {
	records, err := readCSV(path)
	if err != nil {
		return nil, err
	}
	if len(records) == 0 {
		return nil, fmt.Errorf("%s: empty table", path)
	}
	var found []map[string]string
	for _, record := range records[1:] {
		row := map[string]string{}
		for i, column := range records[0] {
			if i < len(record) {
				row[column] = record[i]
			}
		}
		if row["Name"] != "" {
			found = append(found, row)
		}
	}
	return found, nil
}

// localised reads the game's strings: an id and its text a row.
func localised(path string) (map[string]string, error) {
	records, err := readCSV(path)
	if err != nil {
		return nil, err
	}
	text := map[string]string{}
	for _, record := range records {
		if len(record) >= 2 {
			text[record[0]] = record[1]
		}
	}
	return text, nil
}

func readCSV(path string) (records [][]string, err error) {
	file, err := os.Open(path) //nolint:gosec // in the folder the caller named
	if err != nil {
		return nil, err
	}
	defer func() { err = errors.Join(err, file.Close()) }()
	reader := csv.NewReader(file)
	reader.FieldsPerRecord = -1
	reader.LazyQuotes = true
	for {
		record, err := reader.Read()
		if errors.Is(err, io.EOF) {
			return records, nil
		}
		if err != nil {
			return nil, fmt.Errorf("%s: %w", path, err)
		}
		records = append(records, record)
	}
}
