package main

import (
	"encoding/json"
	"strings"
	"testing"
)

func TestServiceCommands(t *testing.T) {
	for line, want := range map[string]string{
		"status":        `GET /api/status null`,
		"pause 2h":      `POST /api/pause {"minutes":120}`,
		"pause 90":      `POST /api/pause {"minutes":90}`,
		"resume":        `DELETE /api/pause null`,
		"mining off":    `POST /api/duties {"mining":false}`,
		"reserve 3":     `POST /api/duties {"reserve":3}`,
		"now shipments": `POST /api/force {"action":"shipments"}`,
		"quantum 30m":   `POST /api/quantum {"minutes":30}`,
		"quantum stop":  `DELETE /api/quantum null`,
		"scan cancel":   `DELETE /api/scan null`,
		"scan -hex 0":   `POST /api/scan {"allowPlanetArtifacts":false,"dryRun":false,"face":false,"hex":0,"maxCrystals":0,"mining":false,"smile":false,"wait":0}`,
		"scan -hex 5 -toward 6,7 -face smile -counter 0": `POST /api/scan {"allowPlanetArtifacts":false,"counter":0,"dryRun":false,"face":true,"hex":5,"maxCrystals":0,"mining":false,"smile":true,"toward":["6","7"],"wait":0}`,
	} {
		got, err := parse(strings.Fields(line))
		if err != nil {
			t.Errorf("%s: %v", line, err)
			continue
		}
		body, err := json.Marshal(got.body)
		if err != nil {
			t.Fatal(err)
		}
		if text := got.method + " " + got.path + " " + string(body); text != want {
			t.Errorf("%s:\n got %s\nwant %s", line, text, want)
		}
	}
	for _, line := range []string{"", "pause", "pause 0", "pause soon", "mining maybe", "scan", "scan -want x", "reserve -1", "nonsense on"} {
		if _, err := parse(strings.Fields(line)); err == nil {
			t.Errorf("%q was accepted", line)
		}
	}
}
