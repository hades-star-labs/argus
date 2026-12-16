package viewerart

import (
	"encoding/json"
	"os"
	"path/filepath"
	"reflect"
	"testing"
)

func TestWrite(t *testing.T) {
	data, out := t.TempDir(), t.TempDir()
	for name, content := range map[string]string{
		"textassets/loc_strings_en.txt": "TID_A,\"Alpha, the first\"\nTID_D,Relay\n",
		"textassets/capital_ships.txt":  "Name,TID,OnDeathHealRange\nA,TID_A,\n,TID_A,90\nRepair,TID_NONE,250\n",
		"textassets/modules.txt": "Name,TID,Icon,SlotType,WeaponEffectType,ActivationType,AutoActivateHealth,QSMultiUse\n" +
			"Vengeance,TID_V,v_icon,Support,,,30,\nEMP,TID_E,,Support,projectile,Activated,,\n" +
			"Leap,TID_L,l_icon,Support,,Activated,,TRUE\nLaser,TID_D,z_icon,Weapon,beam,,,\n",
		"textassets/projectiles.txt":        "Name,Model\nRocket,Prefabs/Fast\nOther,Prefabs/Unknown\n",
		"textassets/spacebuildings.txt":     "Name,TID\nHub,TID_D\n",
		"models/models.json":                `{"ships":{"A":["a"]},"planets":{},"projectiles":{"Fast":["f"]}}`,
		"models/render.json":                `{"camera":60}`,
		"fonts/RobotoCondensed-Regular.ttf": "font",
		"sprites-web/l icon.png":            "image",
		"sprites-web/bad(name).png":         "image",
		"models/planets/water.png":          "image",
		"models/textures/star.png":          "image",
	} {
		path := filepath.Join(data, name)
		if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, []byte(content), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	if err := Write(data, out); err != nil {
		t.Fatal(err)
	}
	content, err := os.ReadFile(filepath.Join(out, "art.json"))
	if err != nil {
		t.Fatal(err)
	}
	var got, want any
	if err := json.Unmarshal(content, &got); err != nil {
		t.Fatal(err)
	}
	expected := `{"ships":{"A":["a"]},"planets":{},"rockets":{"Rocket":["f"]},"render":{"camera":60},
		"shipNames":{"A":"Alpha, the first","Repair":"Repair"},
		"moduleNames":{"Vengeance":"Vengeance","EMP":"EMP","Leap":"Leap","Laser":"Relay"},
		"buildingNames":{"Hub":"Relay"},"moduleIcons":{"Vengeance":"v_icon","Leap":"l_icon","Laser":"z_icon"},
		"weaponEffects":{"Laser":"beam"},"healRanges":{"Repair":250},"qsSingleUse":["EMP","Vengeance"]}`
	if err := json.Unmarshal([]byte(expected), &want); err != nil {
		t.Fatal(err)
	}
	if !reflect.DeepEqual(got, want) {
		t.Errorf("art.json:\n%s", content)
	}
	for name, there := range map[string]bool{"font.ttf": true, "art/l icon.png": true, "art/bad(name).png": false, "planet/water.png": true, "tex/star.png": true} {
		if _, err := os.Stat(filepath.Join(out, name)); (err == nil) != there {
			t.Errorf("%s: there %v, want %v", name, err == nil, there)
		}
	}
}
