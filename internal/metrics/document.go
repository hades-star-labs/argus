package metrics

// document is the home star as the pilot writes it, live (live/home.json) and at each login's end
// (session-*/home-*.json). Only what is charted is read.
type document struct {
	Live     bool   `json:"live"`
	Updated  num    `json:"updated"` // Unix ms
	Status   []cell `json:"status"`
	Home     *home  `json:"home"`
	Replay   replay `json:"replay"`
	NextScan *struct {
		Planned *struct {
			Counter num `json:"counter"`
			Finish  num `json:"finish"` // Unix ms
		} `json:"planned"`
	} `json:"nextScan"`
	Levers *struct {
		SpeedUp bool `json:"speedUp"`
	} `json:"levers"`
}

type home struct {
	T         num        `json:"t"`
	Counter   num        `json:"counter"`
	Player    *account   `json:"player"`
	Sectors   [][]cell   `json:"sectors"` // q, r, hex, state, "type, planet, extras"
	Buildings []building `json:"buildings"`
	Anomaly   []num      `json:"anomaly"` // x, y
	Planets   []planet   `json:"planets"`
	Moons     []moon     `json:"moons"`
	Asteroids [][]num    `json:"asteroids"` // id, hydrogen
	Miners    []miner    `json:"miners"`
	Cargo     [][]num    `json:"cargo"` // ship, slots used, slots, shipments
	Strategic *struct {
		Where             string `json:"where"`
		AtResearchStation bool   `json:"atResearchStation"`
	} `json:"strategic"`
}

type account struct {
	Credits         num `json:"credits"`
	CreditCap       num `json:"creditCap"`
	Hydrogen        num `json:"hydrogen"`
	HydrogenCap     num `json:"hydrogenCap"`
	Crystals        num `json:"crystals"`
	Level           num `json:"level"`
	XP              num `json:"xp"`
	Ships           num `json:"ships"`
	ShipSlots       num `json:"shipSlots"`
	CreditsPerHour  num `json:"creditsPerHour"`
	HydrogenPerHour num `json:"hydrogenPerHour"`
	NextIncome      num `json:"nextIncomeSeconds"`
}

type building struct {
	Name         string `json:"name"`
	Level        num    `json:"level"`
	Hex          num    `json:"hex"`
	Construction []num  `json:"construction"` // seconds left, seconds in all, level
	Scan         []num  `json:"scan"`         // hex, seconds left, seconds in all
	Working      bool   `json:"working"`
	Shipments    []num  `json:"shipments"` // waiting, most, crystal, blocked
	Research     *struct {
		Slots num `json:"slots"`
		// state, seconds left, Red Star level, module type, credit reward, research time
		Items [][]cell `json:"items"`
	} `json:"research"`
}

type planet struct {
	ID        num    `json:"id"`
	Name      string `json:"name"`
	Level     num    `json:"level"`
	Owned     bool   `json:"owned"`
	Hex       num    `json:"hex"`
	Shipments []num  `json:"shipments"`
}

type moon struct {
	ID        num   `json:"id"`
	X         num   `json:"x"`
	Y         num   `json:"y"`
	Size      num   `json:"size"`
	Planet    num   `json:"planet"`
	Period    num   `json:"period"`
	Shipments []num `json:"shipments"`
}

type miner struct {
	ID       num    `json:"id"`
	Text     string `json:"text"`
	Program  []cell `json:"program"`
	Busy     bool   `json:"busy"`
	Hydrogen []num  `json:"hydrogen"` // aboard, hold
}

type replay struct {
	Sectors []struct {
		Q num `json:"q"`
		R num `json:"r"`
		X num `json:"x"`
		Y num `json:"y"`
	} `json:"sectors"`
	Statics []struct {
		ID   num    `json:"id"`
		Kind string `json:"kind"`
		X    num    `json:"x"`
		Y    num    `json:"y"`
	} `json:"statics"`
	Players []struct {
		Kind string `json:"kind"`
	} `json:"players"`
	Ships map[string]struct {
		Name    string `json:"name"`
		Level   num    `json:"level"`
		Owner   num    `json:"owner"`
		MaxHP   num    `json:"maxHp"`
		Modules []cell `json:"modules"`
	} `json:"ships"`
	Frames []struct {
		Ships [][]num `json:"ships"` // id, x, y, hit points
	} `json:"frames"`
}
