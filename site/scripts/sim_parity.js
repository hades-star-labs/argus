// Replays the cases sim_parity.py wrote through site-src/sim-engine.js and reports every disagreement.
// Usage: node sim_parity.js <work_dir>. Exits 1 if any fight or search differs from Python.
"use strict";
const fs = require("fs");
const path = require("path");
const { create } = require(path.join(__dirname, "..", "site-src", "sim-engine.js"));

const workDir = process.argv[2];
const { cases, searches } = JSON.parse(fs.readFileSync(path.join(workDir, "parity.json"), "utf8"));
const engines = {};
const engineFor = (star) => (engines[star] ||= create(JSON.parse(fs.readFileSync(path.join(workDir, `sim-${star}.json`), "utf8"))));
const close = (a, b) => Math.abs(a - b) <= 1e-6 * Math.max(1, Math.abs(a), Math.abs(b));

let badFights = 0;
for (const c of cases) {
  const engine = engineFor(c.star);
  const got = engine.fight({ bs: c.bs, levels: c.levels }, c.loadout, engine.scenario(c.rung, {
    survive: c.survive, tactic: c.tactic, drones: c.drones, escort: c.escort, retreatAt: c.retreatAt, control: c.control, escapeHull: c.escapeHull,
    destroyers: c.destroyers ?? undefined, teleFinish: c.teleFinish ?? undefined, standoffRoll: c.standoffRoll ?? undefined, orbitPhase: c.orbitPhase ?? undefined,
    ships: c.fleet ?? undefined, teleportTravel: c.teleportTravel ?? undefined,
  }));
  const [won, seconds, hull, dealt, stationDealt] = c.expect;
  if (got.won !== won || !close(got.seconds, seconds) || !close(got.hull, hull) || !close(got.dealt, dealt) || !close(got.stationDealt, stationDealt)) {
    badFights += 1;
    if (badFights <= 10) console.log("fight differs", c.star, c.tactic, `bs${c.bs}`, `rung ${c.rung}`, c.survive ? "survive" : "win", JSON.stringify(c.loadout), "python", JSON.stringify(c.expect), "js", JSON.stringify(got));
  }
}

let badSearches = 0;
for (const c of searches) {
  const engine = engineFor(c.star);
  const owned = new Set(c.owned);
  const found = engine.bestLoadout({ bs: c.bs, levels: c.levels }, engine.scenario(c.rung, { survive: c.survive }),
    { owned: (key) => owned.has(key), score: c.survive ? engine.survivalScore : engine.fightScore });
  const slots = (l) => JSON.stringify([l.weapon, l.shield, l.supports, l.drones]);
  if (slots(found.loadout) !== slots(c.expect)) {
    badSearches += 1;
    console.log("search differs", c.star, `bs${c.bs}`, `rung ${c.rung}`, c.survive ? "survive" : "win", "python", JSON.stringify(c.expect), "js", JSON.stringify(found.loadout));
  }
}

console.log(`fights: ${cases.length - badFights}/${cases.length} match; searches: ${searches.length - badSearches}/${searches.length} match`);
process.exit(badFights || badSearches ? 1 : 0);
