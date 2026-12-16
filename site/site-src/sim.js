// A star simulator page: the player's Battleship against every level of one star type, using SimEngine.
(function () {
  "use strict";
  const rootEl = document.getElementById("app-root");
  if (!rootEl || rootEl.dataset.app !== "sim" || !window.SIM_DATA) return;
  const { h, icon, titleCase } = window.WIKI_UI;
  const DATA = window.SIM_DATA;
  const C = DATA.constants;
  const engine = window.SimEngine.create(DATA);
  const TRIALS = DATA.trials;
  const LAST = DATA.rungs.length - 1;
  const DUEL = DATA.mode === "duel";
  // Bases keep their damage between attacks (Yellow and Quantum Stars), so a lost fight still counts towards one.
  const PERSISTENT = DATA.rungs.some((rung) => rung.persistent);
  // Red and Dark Red Star runs can deal with their covering Bombers three ways (BOMBER_TACTICS in build_site.py).
  const HAS_BOMBERS = DATA.rungs.some((rung) => rung.bomber && rung.bomber.max);
  const TACTICS = [["hunt", "Hunt them first"], ["dodge", "Dodge their rockets"], ["stand", "Stand and take them"]];
  // Red and Dark Red Star runs on the game's own maps use as many Battleships as the level allows.
  const SHIP_LIMIT = Math.max(0, ...DATA.rungs.filter((rung) => rung.maps).map((rung) => rung.shipLimit));
  // Quantum Stars: an attack can end in a retreat to refresh at the gate, and a team-mate can draw the base's fire.
  const QUANTUM_TACTICS = !!DATA.quantumJumpCost;
  const RETREATS = [[0, "Fight on"], [0.25, "Retreat at 25% hull"], [0.5, "Retreat at 50% hull"]];
  // The highest Red Star level a Battleship level usually reaches, used when My fleet has no Red Star Scanner level.
  const TYPICAL_RED_STAR = [1, 2, 9, 10, 12, 12, 12];
  // Options for engine.scenario(): the page's star tactics, then a loadout's module timing, then per-call extras.
  const play = (extra, timing) => ({ tactic: state.tactic, escort: state.escort, retreatAt: state.retreatAt, ...(timing || {}), ...(extra || {}) });
  const QUANTUM_RULE = DATA.rungs.some((rung) => rung.singleUse);
  const SLOT_TYPES = ["Weapon", "Shield", "Support", "Drone"];
  const SLOT_LABEL = { Weapon: "Weapon", Shield: "Shield", Support: "Combat", Drone: "Drone" };
  const tick = () => new Promise((resolve) => setTimeout(resolve, 0));
  // replaceChildren() takes nodes only; this accepts the nested arrays and nulls that h() accepts.
  const fill = (el, ...children) => el.replaceChildren(...children.flat(Infinity).filter((c) => c != null && c !== false));

  const saved = window.FleetStore.load();
  // The Red Star Scanner level from My fleet, which is the player's Red Star level; null when not set.
  const SCANNER = saved && saved.scanner ? saved.scanner : null;
  const redStarLevel = () => SCANNER || TYPICAL_RED_STAR[state.bs - 1];
  // Levels a saved scanner opens: a Red or Dark Red Star level needs the scanner at that level or higher.
  const opens = (rung) => !SCANNER || rung.level === undefined || rung.level <= SCANNER;
  const OPEN_LAST = DATA.rungs.reduce((last, rung, i) => (opens(rung) ? i : last), -1);
  const state = {
    bs: saved ? saved.battleship : 5,
    goal: "win",
    target: "auto",
    equip: null,
    recommendation: null,
    recommendedRows: null,
    rows: null,
    selected: null,
    pick: null,
    tactic: "hunt",
    retreatAt: 0,
    escort: false,
    timing: null,
    searching: false,
  };
  // The recommendation pipeline and the evaluation of the current loadout cancel independently: editing the
  // loadout while the recommended one is still being evaluated must not stop that evaluation.
  let recToken = 0;
  let evalToken = 0;
  let drag = null;

  // ---------------------------------------------------------------- fleet and loadout

  const levels = () => ({ ...(saved ? saved.modules : DATA.typical[String(state.bs)] || {}), WeakBattery: 1 });
  const owned = (key) => key === "WeakBattery" || (levels()[key] || 0) > 0;
  // Quantum level n needs the module at quantum.needs[n - 1] or higher.
  const quantumCap = (key) => DATA.modules[key].quantum.needs.filter((needed) => (levels()[key] || 0) >= needed).length;

  // The Dark and Light upgrades the player could run on a module, highest level first. Typical levels carry none.
  function quantumChoices(key) {
    const module = DATA.modules[key];
    const tracks = saved && saved.quantum ? saved.quantum[key] : null;
    if (!module || !module.quantum || !tracks) return [];
    const cap = quantumCap(key);
    return ["dark", "light"].map((kind) => [kind, Math.min(tracks[kind] || 0, cap)]).filter(([, level]) => level > 0).sort((a, b) => b[1] - a[1]);
  }
  const ctx = () => ({ bs: state.bs, levels: levels() });
  const slotCounts = () => DATA.battleship.slots[state.bs - 1];

  function equipFrom(loadout) {
    const counts = slotCounts();
    const pad = (items, n) => Array.from({ length: n }, (_, i) => items[i] || null);
    return {
      Weapon: [loadout.weapon && loadout.weapon !== "WeakBattery" ? loadout.weapon : null],
      Shield: pad(loadout.shield ? [loadout.shield] : [], counts.Shield || 0),
      Support: pad(loadout.supports || [], counts.Support || 0),
      Drone: pad(loadout.drones || [], counts.Drone || 0),
      quantum: { ...(loadout.quantum || {}) },
    };
  }

  // An empty weapon slot fights with the Weak Battery every Battleship starts with.
  function loadoutFrom(equip) {
    const loadout = {
      weapon: equip.Weapon[0] || "WeakBattery",
      shield: equip.Shield[0] || null,
      supports: equip.Support.filter(Boolean),
      drones: equip.Drone.filter(Boolean),
    };
    const fitted = [loadout.weapon, loadout.shield, ...loadout.supports, ...loadout.drones];
    loadout.quantum = Object.fromEntries(Object.entries(equip.quantum).filter(([key, choice]) => choice && fitted.includes(key)));
    return loadout;
  }

  const currentLoadout = () => loadoutFrom(state.equip);
  const sameLoadout = (a, b) => engine.loadoutKey(a) === engine.loadoutKey(b);

  // ---------------------------------------------------------------- formatting

  const num = (n) => Math.round(n).toLocaleString("en-NZ");
  const pct = (x) => `${Math.round(x * 100)}%`;
  function fmtTime(seconds) {
    const s = Math.round(seconds);
    const m = Math.floor(s / 60);
    const r = s % 60;
    if (!m) return `${r}s`;
    return r ? `${m}m ${r}s` : `${m}m`;
  }
  const secs = (s) => (s >= 1e9 ? null : `${Math.round(s * 10) / 10}s`);

  function describe(result, survive, index) {
    const maxHp = result.maxHp || DATA.battleship.hp[state.bs - 1];
    const hull = `${Math.round((result.hull / maxHp) * 100)}% hull left`;
    const targetHp = index === undefined ? 0 : DATA.rungs[index].targetHp;
    const base = targetHp && result.stationDealt > 0 ? `, base down to ${pct(Math.max(0, 1 - result.stationDealt / targetHp))}` : "";
    if (result.retreated) return `Retreated after ${fmtTime(result.seconds)} at ${Math.round((result.hull / maxHp) * 100)}% hull${base}`;
    if (!result.won) return result.hull > 0 && !survive ? `Not finished in time (${fmtTime(result.seconds)})${base}` : `Destroyed after ${fmtTime(result.seconds)}${base}`;
    if (survive && result.seconds >= C.survival) return `Alive after ${fmtTime(C.survival)}, ${hull}`;
    return `Wins in ${fmtTime(result.seconds)}, ${hull}`;
  }

  function moduleStats(key) {
    const module = DATA.modules[key];
    const p = engine.profile(key, levels()[key] || 1);
    const range = p.range ? ` Range ${num(p.range)}.` : "";
    if (module.slot === "Weapon") {
      if (p.kind === "ramp") return `${num(p.stages[0])} damage per second, ${num(p.stages[1])} after ${p.times[0]}s and ${num(p.stages[2])} after ${p.times[1]}s on the same target${p.beams > 1 ? `, ${p.beams} targets` : ""}.${range}`;
      if (p.kind === "projectile") return `${num(p.damage)} damage every ${secs(p.interval)}${p.area ? " to a group" : ""}.${range}`;
      if (p.kind === "barrage") return `${num(p.dps)} damage per second, plus ${num(p.add || 0)} for each other enemy.${range}`;
      return `${num(p.dps)} damage per second${p.area ? " to every enemy in range" : p.beams > 1 ? ` on up to ${p.beams} targets` : ""}.${range}`;
    }
    if (module.slot === "Shield") {
      if (key === "PassiveShield") return `${num(p.strength)} shield that refills after ${secs(p.regen_delay)} without damage.`;
      if (key === "AlphaShield") return `${p.through ? `Lets ${Math.round(p.through * 100)}% of damage through` : "Blocks all damage"} for ${secs(p.duration || p.delay)}, every ${secs(p.delay)}.`;
      const extra = key === "BlastShield" ? " Area damage only." : key === "MirrorShield" ? ` Reflects ${Math.round(p.mirror_pct * 100)}% as area damage.` : key === "ImpulseShield" ? " Its impulse damage only works while flying, so it does not count here." : "";
      return `${num(p.strength)} shield for ${secs(p.duration || p.delay)}, every ${secs(p.delay)}.${extra}`;
    }
    if (module.slot === "Drone") {
      const parts = [];
      if (p.dps) parts.push(`${num(p.dps)} damage per second`);
      if (p.taunt_hp) parts.push(`draws ${num(p.taunt_hp)} damage`);
      if (p.heal) parts.push(`heals ${num(p.heal)} when it expires`);
      parts.push(`lasts ${secs(p.lifetime)}, every ${secs(p.delay)}`);
      return `${parts.join(", ")}.`.replace(/^./, (c) => c.toUpperCase());
    }
    const cycle = secs(p.delay) ? (p.duration ? ` Lasts ${secs(p.duration)}, every ${secs(p.delay)}.` : ` Every ${secs(p.delay)}.`) : "";
    return `${module.summary || ""}${cycle}`;
  }

  const pctText = (x) => `${Math.round(x * 100)}%`;

  // What the fitted Dark or Light upgrade does in the fight model, from the numbers sim-engine.js uses.
  function quantumNote(key, choice) {
    if (!choice) return "";
    const [kind, level] = choice;
    const p = DATA.modules[key].quantum[kind][level - 1] || {};
    const repeat = QUANTUM_RULE ? " once per attack" : ` every ${secs(p.cooldown)}`;
    let effect = "no effect in this fight model";
    if (key === "Laser") {
      effect = kind === "dark" ? `+${pctText(p.damage_mod - 1)} added to your damage bonus for ${secs(p.duration)}${repeat}, from full charge`
        : `heals ${pctText(p.heal_pct)} of the beam's damage before bonuses for ${secs(p.duration)}${repeat}, from full charge`;
    } else if (key === "PlayerRocketLauncher") {
      effect = kind === "dark" ? `extra rockets add ${pctText(p.extra)} damage per volley` : "heals ships near the impact, and your Battleship always fires from further away";
    } else if (key === "OmegaShield") {
      effect = kind === "light" ? `+${pctText(p.hp_pct)} Battleship HP` : "weakens enemy ship shields, and no enemy in these fights has one";
    } else if (key === "Fortify") {
      effect = kind === "dark" ? `+${pctText(p.range_pct)} weapon range while Fortify is active` : `+${pctText(p.unity)} damage for your drones while Fortify is active, never for this Battleship's own weapon`;
    } else if (key === "DeltaRocket") {
      effect = kind === "dark" ? `+${pctText(p.damage_pct)} damage and +${pctText(p.speed_pct)} speed` : `+${pctText(p.speed_pct)} speed for all your projectiles`;
    } else if (key === "RocketDrone") {
      effect = kind === "dark" ? "disables enemy ship shields, and no enemy in these fights has one" : `+${pctText(p.hp_pct)} HP for every projectile your Battleship launches, so enemies take longer to shoot them down`;
    }
    return ` ${kind === "dark" ? "Dark" : "Light"} Q${level}: ${effect}.`;
  }

  // A module that works once per attack has no repeat cycle, so its "every Ns" wording is dropped.
  function moduleNote(key) {
    const stats = moduleStats(key);
    const quantum = quantumNote(key, state.equip.quantum[key]);
    if (!(QUANTUM_RULE && DATA.modules[key].once)) return stats + quantum;
    return `${stats.replace(/,? every [\d.]+s/g, "").replace(/ Every [\d.]+s\./g, "")} Works once per attack here.${quantum}`;
  }

  // ---------------------------------------------------------------- search and evaluation

  function setProgress(text) {
    progressEl.textContent = text || "";
    progressEl.hidden = !text;
  }

  const attackScore = (r) => (r.won ? [1, -r.seconds, r.hull] : [0, r.stationDealt, r.seconds]);

  async function recommend(cancelled) {
    const c = ctx();
    const opts = PERSISTENT ? { owned, quantumChoices, score: attackScore } : { owned, quantumChoices };
    // RED_STAR_SEARCH_PAIRS in build_site.py: whole-map runs need more weapon and shield pairs extended.
    if (SHIP_LIMIT) opts.keep = C.redStarSearchPairs;
    let win = null;
    if (DUEL || state.target !== "auto") {
      const index = state.target === "auto" ? state.bs - 1 : Number(state.target);
      setProgress(`Searching loadouts for ${DATA.rungs[index].label}...`);
      await tick();
      if (cancelled()) return null;
      const found = engine.bestLoadout(c, engine.scenario(index, play()), opts);
      win = { index, loadout: found.loadout, cleared: found.result.won };
    } else {
      for (let i = OPEN_LAST >= 0 ? OPEN_LAST : LAST; i >= 0; i -= 1) {
        setProgress(`Searching loadouts for ${DATA.rungs[i].label}...`);
        await tick();
        if (cancelled()) return null;
        const found = engine.bestLoadout(c, engine.scenario(i, play()), opts);
        if (found.result.won) {
          win = { index: i, loadout: found.loadout, cleared: true };
          break;
        }
      }
      if (!win) win = { index: 0, loadout: engine.bestLoadout(c, engine.scenario(0, play()), opts).loadout, cleared: false };
    }
    if (state.goal === "win") return { ...win, goal: "win" };
    const index = !DUEL && state.target === "auto" ? Math.min(win.cleared ? win.index + 1 : win.index, OPEN_LAST >= 0 ? OPEN_LAST : LAST) : win.index;
    setProgress(`Searching loadouts to survive ${DATA.rungs[index].label}...`);
    await tick();
    if (cancelled()) return null;
    const found = engine.bestLoadout(c, engine.scenario(index, play({ survive: true })), { owned, quantumChoices, score: engine.survivalScore, seeds: [win.loadout] });
    return { index, loadout: found.loadout, cleared: win.cleared, winIndex: win.index, goal: "survive" };
  }

  // Seeds depend only on the level and the run number, so every loadout meets the same draws and differences
  // between loadouts come from the loadouts.
  const seedFor = (index, trial) => (index + 1) * 100003 + trial * 7919;

  // Rounding guard: damage summed in half-second steps can land a hair under the base's HP.
  const attacksNeeded = (targetHp, perAttack) => (perAttack > 0 ? Math.max(1, Math.ceil(targetHp / perAttack - 1e-9)) : Infinity);
  const attacksText = (n) => (n === Infinity ? "No damage" : String(n));

  // The module timing that does best for one loadout at one level: when Teleport escapes, when EMP and Suspend first
  // go off, and when drones launch. Each choice is scored on TIMING_TRIALS randomised runs: wins, then speed, then
  // damage done to a base.
  const TIMING_TRIALS = 8;
  function timingChoices(loadout) {
    const has = (k) => loadout.supports.includes(k);
    const escapes = has("Teleport") ? [0.25, 0.4, 0.6] : [C.escapeHull];
    const controls = has("EMP") || has("Suspend") ? ["open", "hurt"] : ["open"];
    const drones = loadout.drones.length ? [["launch", C.dronesHurt], ["hurt", 0.3], ["hurt", 0.5], ["hurt", 0.7]] : [["launch", C.dronesHurt]];
    return escapes.flatMap((escapeHull) => controls.flatMap((control) => drones.map(([droneMode, hurtAt]) => ({ escapeHull, control, drones: droneMode, hurtAt }))));
  }

  // Where Destroyers come: standing off (or skimming) against fighting them where you are, and with Teleport fitted,
  // whether to Teleport on as the last one dies (DESTROYER_TACTICS in build_site.py).
  function destroyerChoices(loadout, index) {
    const rung = DATA.rungs[index];
    if (!rung.destroyer || !rung.destroyer.count) return [];
    const finishes = loadout.supports.includes("Teleport") ? [true, false] : [true];
    return ["standoff", "stay"].flatMap((destroyers) => finishes.map((teleFinish) => ({ destroyers, teleFinish })));
  }

  function timingScore(c, loadout, index, timing) {
    let wins = 0;
    let time = 0;
    let damage = 0;
    for (let t = 0; t < TIMING_TRIALS; t += 1) {
      const r = engine.fight(c, loadout, engine.scenario(index, play({ rng: engine.rng(seedFor(index, t)) }, timing)));
      if (r.won) {
        wins += 1;
        time += r.seconds;
      }
      damage += r.stationDealt || 0;
    }
    return [wins, wins ? -time / wins : -Infinity, damage];
  }

  // Red and Dark Red Star runs Teleport between sectors whenever Teleport is ready and reaches; keeping it for
  // escapes instead is the other choice (teleport_travel in build_site.py).
  function travelChoices(loadout, index) {
    return DATA.rungs[index].maps && loadout.supports.includes("Teleport") ? [{ teleportTravel: false }] : [];
  }

  // The module timing is searched first; the Destroyer tactics, then Teleport between sectors, are tried on top of
  // the best timing found.
  function bestTiming(loadout, index) {
    const c = ctx();
    let best = null;
    const consider = (timing) => {
      const score = timingScore(c, loadout, index, timing);
      if (!best || window.SimEngine.compareTuples(score, best.score) > 0) best = { timing, score };
    };
    timingChoices(loadout).forEach(consider);
    // The first Destroyer choice is the engine's default, so the score already found stands for it.
    const base = best.timing;
    const choices = destroyerChoices(loadout, index);
    if (choices.length) {
      best = { timing: { ...base, ...choices[0] }, score: best.score };
      choices.slice(1).forEach((choice) => consider({ ...base, ...choice }));
    }
    const settled = best.timing;
    travelChoices(loadout, index).forEach((choice) => consider({ ...settled, ...choice }));
    return best.timing;
  }

  function timingText(loadout, timing) {
    if (!timing) return "";
    const parts = [];
    if (loadout.supports.includes("Teleport")) parts.push(`Teleport below ${Math.round(timing.escapeHull * 100)}% hull`);
    if (loadout.supports.includes("Teleport") && timing.teleportTravel === false) parts.push("Teleport kept for escapes, not used between sectors");
    if (loadout.supports.includes("EMP") || loadout.supports.includes("Suspend")) parts.push(timing.control === "hurt" ? "EMP and Suspend from when first hurt, one at a time" : "EMP and Suspend from the start of the fight, one at a time");
    if (loadout.drones.length) {
      parts.push(timing.drones === "hurt" ? `Repair Drone and Decoy below ${Math.round(timing.hurtAt * 100)}% hull, other drones at once, only Decoy while a Hydra attacks`
        : "drones as soon as they are ready, only Decoy while a Hydra attacks");
    }
    if (timing.destroyers) {
      parts.push(timing.destroyers === "stay" ? "Destroyers fought where you are" : "stand off from Destroyers, or skim them");
      if (loadout.supports.includes("Teleport")) parts.push(timing.teleFinish ? "Teleport on as the last Destroyer dies" : "no Teleport finish");
    }
    return parts.length ? `Best timing found: ${parts.join(", ")}.` : "";
  }

  async function evaluate(loadout, cancelled, timing) {
    const c = ctx();
    const rows = [];
    for (let i = 0; i <= LAST; i += 1) {
      let wins = 0;
      let alive = 0;
      let winTime = 0;
      let baseDamage = 0;
      const targetHp = DATA.rungs[i].targetHp || 0;
      for (let t = 0; t < TRIALS; t += 1) {
        const won = engine.fight(c, loadout, engine.scenario(i, play({ rng: engine.rng(seedFor(i, t)) }, timing)));
        if (won.won) {
          wins += 1;
          winTime += won.seconds;
        }
        baseDamage += won.won ? targetHp : Math.min(targetHp, won.stationDealt);
        if (engine.fight(c, loadout, engine.scenario(i, play({ rng: engine.rng(seedFor(i, t)), survive: true }, timing))).won) alive += 1;
      }
      const perAttack = baseDamage / TRIALS;
      rows.push({
        win: wins / TRIALS, survive: alive / TRIALS, winTime: wins ? winTime / wins : null,
        perAttack, attacks: targetHp ? attacksNeeded(targetHp, perAttack) : null,
        fixed: engine.fight(c, loadout, engine.scenario(i, play(undefined, timing))), fixedSurvive: engine.fight(c, loadout, engine.scenario(i, play({ survive: true }, timing))),
      });
      if (i % 2 === 1) {
        await tick();
        if (cancelled()) return null;
      }
    }
    return rows;
  }

  async function refreshRecommendation() {
    const token = ++recToken;
    evalToken += 1;
    const cancelled = () => token !== recToken;
    state.searching = true;
    state.recommendation = null;
    state.recommendedRows = null;
    state.rows = null;
    state.pick = null;
    state.equip = equipFrom(state.equip ? currentLoadout() : { weapon: "WeakBattery" });
    renderAll();
    const recommendation = await recommend(cancelled);
    if (!recommendation || cancelled()) return;
    state.searching = false;
    setProgress("Working out the best timing...");
    await tick();
    if (cancelled()) return;
    recommendation.timing = bestTiming(recommendation.loadout, recommendation.index);
    state.recommendation = recommendation;
    state.timing = recommendation.timing;
    state.equip = equipFrom(recommendation.loadout);
    state.selected = recommendation.index;
    renderAll();
    setProgress("Running fights...");
    const rows = await evaluate(recommendation.loadout, cancelled, recommendation.timing);
    if (!rows || cancelled()) return;
    state.recommendedRows = rows;
    if (sameLoadout(currentLoadout(), recommendation.loadout)) {
      state.rows = rows;
      setProgress("");
    }
    renderResults();
  }

  async function refreshCurrent() {
    const token = ++evalToken;
    const loadout = currentLoadout();
    if (state.recommendation && sameLoadout(loadout, state.recommendation.loadout)) {
      // The recommendation pipeline fills these rows if its evaluation is still running.
      state.timing = state.recommendation.timing;
      state.rows = state.recommendedRows;
      if (state.rows) setProgress("");
      renderSetup();
      renderResults();
      return;
    }
    setProgress("Working out the best timing...");
    renderResults();
    await tick();
    if (token !== evalToken) return;
    state.timing = bestTiming(loadout, state.selected ?? 0);
    renderSetup();
    setProgress("Running fights...");
    const rows = await evaluate(loadout, () => token !== evalToken, state.timing);
    if (!rows || token !== evalToken) return;
    state.rows = rows;
    setProgress("");
    renderResults();
  }

  // ---------------------------------------------------------------- editing the loadout

  function changed() {
    state.pick = null;
    renderShip();
    renderTray();
    refreshCurrent();
  }

  function place(key, type, index, from) {
    if (state.searching) return;
    const slots = state.equip[type];
    const existing = slots.indexOf(key);
    if (from && from.type === type) {
      slots[from.index] = slots[index];
      slots[index] = key;
    } else {
      if (existing >= 0) slots[existing] = null;
      slots[index] = key;
    }
    if (!(key in state.equip.quantum)) state.equip.quantum[key] = quantumChoices(key)[0] || null;
    changed();
  }

  function setQuantum(key, choice) {
    if (state.searching) return;
    state.equip.quantum[key] = choice;
    changed();
  }

  function removeAt(type, index) {
    if (state.searching) return;
    state.equip[type][index] = null;
    changed();
  }

  function tapChip(key) {
    if (state.searching) return;
    const type = DATA.modules[key].slot;
    const slots = state.equip[type];
    if (!slots.length) return;
    const at = slots.indexOf(key);
    if (at >= 0) return removeAt(type, at);
    const free = slots.indexOf(null);
    if (free >= 0) return place(key, type, free, null);
    if (slots.length === 1) return place(key, type, 0, null);
    state.pick = state.pick === key ? null : key;
    renderShip();
    renderTray();
  }

  const activate = (handler) => (event) => {
    if (event.key === "Enter" || event.key === " ") {
      event.preventDefault();
      handler();
    }
  };

  // ---------------------------------------------------------------- rendering

  const setupEl = h("section", { class: "panel sim-setup" });
  const shipEl = h("section", { class: "panel sim-ship" });
  const trayEl = h("section", { class: "panel sim-tray" });
  const resultsEl = h("section", { class: "panel sim-results" });
  const detailEl = h("section", { class: "panel sim-detail" });
  const progressEl = h("p", { class: "sim-progress", role: "status", hidden: true });

  function renderSetup() {
    const bsSelect = h("select", { "aria-label": "Battleship level", onchange: (event) => { state.bs = Number(event.target.value); refreshRecommendation(); } },
      DATA.battleship.hp.map((_, i) => h("option", { value: String(i + 1) }, `Level ${i + 1}`)));
    bsSelect.value = String(state.bs);
    const goal = h("div", { class: "segmented", role: "group", "aria-label": "Goal" },
      [["win", "Clear the fight"], ["survive", `Survive ${fmtTime(C.survival)}`]].map(([value, label]) =>
        h("button", { type: "button", "aria-pressed": String(state.goal === value), onclick: () => { state.goal = value; refreshRecommendation(); } }, label)));
    const target = h("select", { "aria-label": "Recommend a loadout for", onchange: (event) => { state.target = event.target.value; refreshRecommendation(); } },
      h("option", { value: "auto" }, DUEL ? "A Battleship of my level" : state.goal === "win" ? "The highest level I can clear" : "The first level I cannot clear"),
      DATA.rungs.map((rung, i) => h("option", { value: String(i) }, rung.label)));
    target.value = state.target;
    const source = saved
      ? h("div", { class: "callout" }, h("b", {}, "Using My fleet"),
        h("p", {}, `Module levels come from My fleet (${Object.values(saved.modules).filter((l) => l > 0).length} modules owned, ${Object.keys(saved.quantum || {}).length} with Quantum upgrades). Your saved Battleship is level ${saved.battleship}${SCANNER ? `, and your Red Star Scanner level ${SCANNER}` : ""}. ${SCANNER && OPEN_LAST < 0 ? `That scanner level opens none of these levels, so every level is shown. ` : ""}`, h("a", { href: "fleet.html" }, "Edit My fleet")))
      : h("div", { class: "callout warning" }, h("b", {}, "No fleet saved"),
        h("p", {}, "This uses the typical module levels for the Battleship level you pick. ", h("a", { href: "fleet.html" }, "Set up My fleet"), " to use your own levels."));
    const rec = state.recommendation;
    let recText = "Searching for the recommended loadout...";
    if (rec) {
      const label = DATA.rungs[rec.index].label;
      if (rec.goal === "survive") recText = `Recommended to stay alive for ${fmtTime(C.survival)} against ${label}.`;
      else if (DUEL) recText = rec.cleared ? `Recommended against ${label}: it wins the fixed run.` : `Recommended against ${label}: nothing your fleet has wins the fixed run, and this comes closest.`;
      else if (rec.cleared) recText = state.target === "auto" ? `Recommended to clear ${label}, the highest level a loadout from your fleet clears in the fixed run.` : `Recommended to clear ${label}.`;
      else recText = PERSISTENT ? `No loadout from your fleet clears ${label} in the fixed run. This one takes the most off the base per attack.` : `No loadout from your fleet clears ${label} in the fixed run. This one comes closest.`;
    }
    fill(setupEl, h("h2", {}, "Your situation"), source,
      h("div", { class: "sim-controls" },
        h("label", {}, h("span", {}, "Battleship"), bsSelect),
        h("div", { class: "control" }, h("span", {}, "Goal"), goal),
        QUANTUM_TACTICS ? h("label", {}, h("span", {}, "When hull runs low"), (() => {
          const select = h("select", { "aria-label": "When hull runs low", onchange: (event) => { state.retreatAt = Number(event.target.value); refreshRecommendation(); } },
            RETREATS.map(([value, label]) => h("option", { value: String(value) }, label)));
          select.value = String(state.retreatAt);
          return select;
        })()) : null,
        QUANTUM_TACTICS ? h("div", { class: "control" }, h("span", {}, "Base's fire"), h("div", { class: "segmented", role: "group", "aria-label": "Who the base fires at" },
          [[false, "At you"], [true, "At a team-mate"]].map(([value, label]) => h("button", { type: "button", "aria-pressed": String(state.escort === value), onclick: () => { state.escort = value; refreshRecommendation(); } }, label)))) : null,
        HAS_BOMBERS ? h("div", { class: "control" }, h("span", {}, "Covering Bombers"), h("div", { class: "segmented", role: "group", "aria-label": "Covering Bombers" },
          TACTICS.map(([value, label]) => h("button", { type: "button", "aria-pressed": String(state.tactic === value), onclick: () => { state.tactic = value; refreshRecommendation(); } }, label)))) : null,
        h("label", {}, h("span", {}, "Recommend for"), target),
        h("button", { type: "button", class: "btn", onclick: () => { if (state.recommendation) { state.equip = equipFrom(state.recommendation.loadout); changed(); } } }, "Back to recommended")),
      h("p", { class: "note" }, recText),
      state.timing && state.equip ? h("p", { class: "note timing" }, timingText(currentLoadout(), state.timing)) : null);
  }

  function slotEl(type, index) {
    const key = state.equip[type][index];
    const accepts = (k) => k && DATA.modules[k] && DATA.modules[k].slot === type;
    const pickable = state.pick && accepts(state.pick);
    const classes = ["slot", key ? "filled" : "empty", pickable ? "pickable" : ""].join(" ");
    const shown = key || (type === "Weapon" ? "WeakBattery" : null);
    const module = shown ? DATA.modules[shown] : null;
    const el = h("div", {
      class: classes, role: "button", tabindex: "0",
      "aria-label": module ? `${SLOT_LABEL[type]} slot: ${module.name}` : `Empty ${SLOT_LABEL[type]} slot`,
      draggable: key ? "true" : null,
      onclick: () => { if (state.pick && accepts(state.pick)) place(state.pick, type, index, null); },
      onkeydown: activate(() => { if (state.pick && accepts(state.pick)) place(state.pick, type, index, null); }),
      ondragstart: (event) => {
        drag = { key, from: { type, index } };
        event.dataTransfer.setData("text/plain", key);
        event.dataTransfer.effectAllowed = "move";
      },
      ondragend: () => { drag = null; },
      ondragover: (event) => { if (drag && accepts(drag.key)) { event.preventDefault(); el.classList.add("over"); } },
      ondragleave: () => el.classList.remove("over"),
      ondrop: (event) => {
        event.preventDefault();
        el.classList.remove("over");
        if (drag && accepts(drag.key)) place(drag.key, type, index, drag.from);
      },
    },
    module ? icon(module.icon, "slot-icon") : h("div", { class: "slot-icon placeholder" }),
    h("div", { class: "slot-text" },
      module ? h("b", {}, module.name, h("span", { class: "lvl" }, `L${levels()[shown] || 1}`)) : h("b", { class: "muted" }, pickable ? "Tap to place here" : `Empty ${SLOT_LABEL[type].toLowerCase()} slot`),
      module ? h("span", { class: "note" }, key ? moduleNote(shown) : "Every Battleship has this when no weapon is fitted.") : null),
    key ? h("button", { type: "button", class: "slot-remove", "aria-label": `Remove ${module.name}`, onclick: (event) => { event.stopPropagation(); removeAt(type, index); } }, "×") : null,
    key ? quantumSwitch(key) : null);
    return el;
  }

  function shipHp() {
    const base = DATA.battleship.hp[state.bs - 1];
    const loadout = currentLoadout();
    const choice = loadout.shield === "OmegaShield" ? loadout.quantum.OmegaShield : null;
    return choice && choice[0] === "light" ? base * (1 + (DATA.modules.OmegaShield.quantum.light[choice[1] - 1].hp_pct || 0)) : base;
  }

  // The weapon's damage per second on one target, and with every damage bonus fitted active at once (the game adds them
  // to the Weapon Amplifier base as percentage points).
  function weaponDpsText() {
    const loadout = currentLoadout();
    const p = engine.profile(loadout.weapon, levels()[loadout.weapon] || 1);
    let dps = p.kind === "ramp" ? p.stages[2] * p.beams : p.kind === "projectile" ? p.damage / p.interval : p.kind === "dps" ? p.dps * p.beams : p.dps;
    const choice = loadout.quantum.PlayerRocketLauncher;
    if (loadout.weapon === "PlayerRocketLauncher" && choice && choice[0] === "dark") dps *= 1 + DATA.modules.PlayerRocketLauncher.quantum.dark[choice[1] - 1].extra;
    const has = (k) => loadout.supports.includes(k);
    const prof = (k) => engine.profile(k, levels()[k] || 1);
    const top = (has("DamageAmplifier") ? prof("DamageAmplifier").factor : 1) + (has("Solitude") && !state.escort ? prof("Solitude").pct : 0) + (has("Fortify") ? prof("Fortify").pct : 0);
    const charge = p.kind === "ramp" ? " at full charge" : "";
    return `Weapon: ${num(dps)} damage per second${charge}${top > 1 ? `, ${num(dps * top)} with every damage bonus active` : ""}`;
  }

  function quantumSwitch(key) {
    const choices = quantumChoices(key);
    if (!choices.length) return null;
    const current = state.equip.quantum[key] || null;
    const options = [[null, "Off"], ...choices.map((choice) => [choice, `${choice[0] === "dark" ? "Dark" : "Light"} Q${choice[1]}`])];
    return h("div", { class: "segmented quantum-switch", role: "group", "aria-label": "Quantum upgrade" },
      options.map(([choice, label]) => h("button", {
        type: "button", class: choice ? choice[0] : null,
        "aria-pressed": String(JSON.stringify(choice) === JSON.stringify(current)),
        onclick: (event) => { event.stopPropagation(); setQuantum(key, choice); },
      }, label)));
  }

  function renderShip() {
    const counts = slotCounts();
    const image = DATA.battleship.images[state.bs - 1];
    fill(shipEl, 
      h("h2", {}, "Your Battleship"),
      h("div", { class: "ship-head" }, icon(image, "ship-img"),
        h("div", {}, h("b", {}, `Level ${state.bs} Battleship`), h("span", { class: "note" }, `${num(shipHp())} HP${shipHp() > DATA.battleship.hp[state.bs - 1] ? " with Light Omega Shield" : ""}, speed ${num(DATA.battleship.speed)} in this star`),
          h("span", { class: "note" }, weaponDpsText()))),
      SLOT_TYPES.filter((type) => (type === "Weapon" ? 1 : counts[type] || 0) > 0).map((type) =>
        h("div", { class: "slot-group" }, h("h3", {}, `${SLOT_LABEL[type]} ${state.equip[type].length > 1 ? `(${state.equip[type].length} slots)` : ""}`),
          state.equip[type].map((_, i) => slotEl(type, i)))),
      SLOT_TYPES.some((t) => !(t === "Weapon" ? 1 : counts[t])) ? h("p", { class: "note" }, `A level ${state.bs} Battleship has no ${SLOT_TYPES.filter((t) => !(t === "Weapon" ? 1 : counts[t])).map((t) => SLOT_LABEL[t].toLowerCase()).join(" or ")} slot yet.`) : null);
  }

  function renderTray() {
    const inUse = new Set(Object.values(state.equip).flat().filter(Boolean));
    const groups = SLOT_TYPES.map((type) => {
      const keys = DATA.slots[type].filter((k) => k !== "WeakBattery" && owned(k));
      const fits = type === "Weapon" || (slotCounts()[type] || 0) > 0;
      return h("div", { class: "tray-group" }, h("h3", {}, SLOT_LABEL[type], fits ? null : h("span", { class: "note" }, " (no slot at this Battleship level)")),
        keys.length ? h("div", { class: "chips" }, keys.map((key) => {
          const module = DATA.modules[key];
          const classes = ["chip", inUse.has(key) ? "in-use" : "", state.pick === key ? "picked" : "", fits ? "" : "unusable"].join(" ");
          return h("div", {
            class: classes, role: "button", tabindex: fits ? "0" : "-1", draggable: fits ? "true" : "false", title: module.summary || module.name,
            "aria-pressed": String(inUse.has(key)), "aria-label": `${module.name} level ${levels()[key]}${inUse.has(key) ? ", fitted" : ""}`,
            onclick: () => { if (fits) tapChip(key); },
            onkeydown: activate(() => { if (fits) tapChip(key); }),
            ondragstart: (event) => {
              drag = { key, from: null };
              event.dataTransfer.setData("text/plain", key);
              event.dataTransfer.effectAllowed = "move";
            },
            ondragend: () => { drag = null; },
          }, icon(module.icon, ""), h("span", {}, module.name), h("span", { class: "lvl" }, `L${levels()[key]}`),
          quantumChoices(key).length ? h("span", { class: "q-badge", title: "Has Quantum upgrades in My fleet" }, "Q") : null);
        })) : h("p", { class: "note" }, "None owned."));
    });
    fill(trayEl, h("h2", {}, "Your modules"),
      h("p", { class: "note" }, state.searching ? "Finding the recommended loadout. You can change it once the search finishes."
        : state.pick ? `Pick a slot for ${DATA.modules[state.pick].name}.` : "Drag a module onto a slot, or tap it to fit it. Tap a fitted module to take it off."),
      groups);
  }

  // Dropping a fitted module back on the tray takes it off.
  trayEl.addEventListener("dragover", (event) => { if (drag && drag.from) event.preventDefault(); });
  trayEl.addEventListener("drop", (event) => {
    if (!drag || !drag.from) return;
    event.preventDefault();
    removeAt(drag.from.type, drag.from.index);
  });

  const bar = (value, cls) => h("div", { class: `chance ${cls}` }, h("div", { class: "chance-track" }, h("span", { style: `width:${Math.round(value * 100)}%` })), h("b", {}, pct(value)));

  function renderResults() {
    const rows = state.rows;
    const rec = state.recommendedRows;
    const head = h("h2", {}, DUEL ? "Chances against each Battleship level" : "Chances at each level");
    if (!rows) {
      fill(resultsEl, head, progressEl);
      renderDetail();
      return;
    }
    const cleared = rows.reduce((best, row, i) => (row.fixed.won ? i : best), -1);
    const showRec = rec && !sameLoadout(currentLoadout(), state.recommendation.loadout);
    const summary = cleared >= 0 ? `This loadout wins the fixed run up to ${DATA.rungs[cleared].label}.` : `This loadout does not win the fixed run at any level.`;
    const table = h("table", { class: "flat sim-table" },
      h("thead", {}, h("tr", {}, h("th", {}, "Level"), h("th", {}, "Win chance"), h("th", {}, `Survive ${fmtTime(C.survival)}`), h("th", { class: "wide" }, "Fixed run"),
        PERSISTENT ? h("th", {}, "Attacks needed") : null,
        QUANTUM_TACTICS ? h("th", {}, "Hydrogen") : null,
        showRec ? h("th", {}, "Recommended wins") : null)),
      h("tbody", {}, rows.map((row, i) => h("tr", {
        class: i === state.selected ? "selected" : null, tabindex: "0", "aria-selected": String(i === state.selected),
        onclick: () => { state.selected = i; renderResults(); },
        onkeydown: activate(() => { state.selected = i; renderResults(); }),
      },
      h("th", {}, DATA.rungs[i].label, opens(DATA.rungs[i]) ? null : h("span", { class: "note above-scanner" }, "Above your scanner")),
      h("td", {}, bar(row.win, "win")),
      h("td", {}, bar(row.survive, "survive")),
      h("td", { class: "wide" }, describe(row.fixed, false, i)),
      PERSISTENT ? h("td", { class: row.attacks > 1 ? "attacks more" : "attacks" }, attacksText(row.attacks)) : null,
      QUANTUM_TACTICS ? h("td", { class: "attacks" }, row.attacks === Infinity ? "" : num(row.attacks * DATA.quantumJumpCost[redStarLevel() - 1])) : null,
      showRec ? h("td", { class: rec[i].win > row.win ? "worse" : rec[i].win < row.win ? "better" : null }, pct(rec[i].win)) : null))));
    fill(resultsEl, head, h("p", { class: "note" }, summary), progressEl, h("div", { class: "table-wrap" }, table),
      h("p", { class: "note" }, `Each chance is the share of ${TRIALS} runs won. The fixed run is the one the loadout pages use: ${DATA.rungs.some((rung) => rung.maps) ? "the most typical map and the earliest Destroyers" : "the strongest guard group, 2-hex flights, the earliest Destroyers and the fewest Bombers"}. Select a row for the fight in detail.`),
      PERSISTENT ? h("p", { class: "note" }, `Attacks needed: a base keeps its damage between attacks, so a lost fight still wears it down. The count divides the base's HP and shield by the average damage one attack does to it, a won attack counting as the whole base. Each attack starts on full hull with every module ready${QUANTUM_RULE ? ", as after a Refresh at your gate" : ""}.${QUANTUM_TACTICS ? ` Hydrogen counts the jump in and every Refresh at your gate, each costing ${num(DATA.quantumJumpCost[redStarLevel() - 1])} for a Battleship at Red Star level ${redStarLevel()} (QSJumpCosts_B), ${SCANNER ? "your Red Star Scanner level from My fleet" : "typical for your Battleship level; set your Red Star Scanner level in My fleet to use your own"}. A destroyed Battleship also has to jump in again.` : ""}`) : null);
    renderDetail();
  }

  function shipList(keys) {
    const counts = new Map();
    for (const key of keys) counts.set(key, (counts.get(key) || 0) + 1);
    return h("div", { class: "enemy-list" }, [...counts].map(([key, n]) => {
      const enemy = typeof key === "string" ? DATA.enemies[key] : key;
      return h("div", { class: "enemy" }, icon(enemy.portrait, "") || h("div", { class: "enemy-placeholder" }), h("span", {}, `${n > 1 ? `${n} × ` : ""}${titleCase(enemy.name)}`), h("span", { class: "note" }, `${num(enemy.hp)} HP`));
    }));
  }

  function lineup(rung) {
    const parts = [];
    if (rung.maps) {
      const bomberSectors = (m) => m.sectors.filter((c) => c.ships.includes(rung.bomber.key)).length;
      const counts = rung.maps.map(bomberSectors).sort((a, b) => a - b);
      const top = Math.max(...rung.maps[0].sectors.map((c) => c.level));
      parts.push(h("p", { class: "note" }, `Played on ${rung.maps.length} maps from the game's own generator, with ${rung.shipLimit} Battleship${rung.shipLimit > 1 ? "s" : ""}, each alone in its sectors, before the supernova at ${fmtTime(rung.cap)}. ${rung.bomber.max ? `Bombers sit in ${counts[0]} to ${counts[counts.length - 1]} sectors; ` : ""}the most typical map, used for the fixed run, is below.`));
      const m = rung.maps[0];
      const bomberHere = m.sectors.filter((c) => c.ships.includes(rung.bomber.key) && c.level !== top);
      if (bomberHere.length && state.tactic === "hunt") {
        bomberHere.forEach((c, i) => parts.push(h("div", { class: "group" }, h("b", {}, `Bomber sector ${i + 1}${c.level > 0 ? ` (level ${c.level} planet)` : ""}`), shipList(c.ships))));
      }
      // Interceptors move between artifact sectors, so they are listed once below rather than in a sector.
      m.sectors.filter((c) => c.level === top).forEach((c, i) => parts.push(h("div", { class: "group" }, h("b", {}, `Artifact sector ${i + 1}, level ${top}`), shipList(c.ships.filter((k) => k !== rung.interceptor.key)))));
      const d = rung.destroyer;
      if (d.count) parts.push(h("div", { class: "group" }, h("b", {}, `Destroyers leave the star after ${fmtTime(C.reinforceMin)} to ${fmtTime(C.reinforceMax)}, one to each artifact sector, and destroy its planet in ${fmtTime(d.destroyTime)}`), shipList(Array(Math.min(d.count, rung.sectors)).fill(d.key))));
      const ic = rung.interceptor;
      if (ic.count) parts.push(h("div", { class: "group" }, h("b", {}, `Interceptors move between artifact sectors, staying ${fmtTime(ic.stay)} in each`), shipList(Array(ic.count).fill(ic.key))));
    } else if (rung.groups) {
      const hexes = rung.hexes[0] === rung.hexes[1] ? `${rung.hexes[0]}` : `${rung.hexes[0]} to ${rung.hexes[1]}`;
      parts.push(h("p", { class: "note" }, `${rung.sectors} artifact sector${rung.sectors > 1 ? "s" : ""}, fought one after another with a flight of ${hexes} hexes (${num(rung.hexDistance)} each) into each, before the supernova at ${fmtTime(rung.cap)}. Each sector is guarded by one of these groups:`));
      // Groups with the same ships are listed once; repeats in the data make that lineup more likely in a run.
      const lineups = new Map();
      for (const group of rung.groups) {
        const signature = group.ships.join("+");
        lineups.set(signature, { ships: group.ships, count: (lineups.get(signature)?.count || 0) + 1 });
      }
      [...lineups.values()].forEach((lineup, i) => {
        const share = rung.groups.length > 1 ? `, ${lineup.count} of ${rung.groups.length} groups` : "";
        parts.push(h("div", { class: "group" }, h("b", {}, `${i === 0 ? "Strongest lineup (fixed run)" : `Lineup ${i + 1}`}${share}`), shipList(lineup.ships)));
      });
      const b = rung.bomber;
      if (b.max) parts.push(h("div", { class: "group" }, h("b", {}, `Covering Bombers, ${b.min === b.max ? b.min : `${b.min} to ${b.max}`} per artifact sector, in the sector next door`), shipList([b.key])));
      const d = rung.destroyer;
      if (d.count) parts.push(h("div", { class: "group" }, h("b", {}, `Destroyers leave the star after ${fmtTime(C.reinforceMin)} to ${fmtTime(C.reinforceMax)}, one to each artifact sector, and destroy its planet in ${fmtTime(d.destroyTime)}`), shipList(Array(Math.min(d.count, rung.sectors)).fill(d.key))));
      const ic = rung.interceptor;
      if (ic.count) parts.push(h("div", { class: "group" }, h("b", {}, `Interceptors move between artifact sectors, staying ${fmtTime(ic.stay)} in each`), shipList(Array(ic.count).fill(ic.key))));
    } else if (rung.opponent) {
      const o = rung.opponent;
      const keys = [o.loadout.weapon, o.loadout.shield, ...o.loadout.supports, ...o.loadout.drones].filter(Boolean);
      parts.push(h("p", { class: "note" }, `A level ${o.bs} Battleship (${num(DATA.battleship.hp[o.bs - 1])} HP) with the strongest same-level loadout the loadout pages found:`),
        h("div", { class: "chips" }, keys.map((k) => h("div", { class: "chip static" }, icon(DATA.modules[k].icon, ""), h("span", {}, DATA.modules[k].name), h("span", { class: "lvl" }, `L${o.levels[k]}`)))),
        h("p", { class: "note" }, "It uses its weapon, shield, Fortify and Solitude. Its other modules are not modelled."));
    } else {
      parts.push(h("div", { class: "group" }, h("b", {}, "At the start"), shipList(rung.stages[0])));

    }
    return parts;
  }

  function fightCard(title, row, index) {
    return h("div", { class: "fight-card" }, h("h3", {}, title),
      h("dl", {},
        h("dt", {}, "Win chance"), h("dd", {}, pct(row.win)),
        h("dt", {}, "Average win time"), h("dd", {}, row.winTime ? fmtTime(row.winTime) : "No wins"),
        h("dt", {}, "Fixed run"), h("dd", {}, describe(row.fixed, false, index)),
        h("dt", {}, "Damage dealt"), h("dd", {}, num(row.fixed.dealt)),
        h("dt", {}, "Damage per second"), h("dd", {}, `${num(row.fixed.dealt / Math.max(row.fixed.seconds, 1))} over the whole run, flights included`),
        row.attacks !== null ? [h("dt", {}, "Base damage per attack"), h("dd", {}, `${num(row.perAttack)} of ${num(DATA.rungs[index].targetHp)} (average)`),
          h("dt", {}, "Attacks needed"), h("dd", {}, attacksText(row.attacks))] : null,
        h("dt", {}, `Survive ${fmtTime(C.survival)}`), h("dd", {}, `${pct(row.survive)} (fixed run: ${describe(row.fixedSurvive, true, index)})`)));
  }

  function renderDetail() {
    const i = state.selected;
    if (i === null || i === undefined) {
      fill(detailEl);
      detailEl.hidden = true;
      return;
    }
    detailEl.hidden = false;
    const rung = DATA.rungs[i];
    const cards = [];
    if (state.rows) cards.push(fightCard("Your loadout", state.rows[i], i));
    if (state.recommendedRows && state.rows !== state.recommendedRows) cards.push(fightCard("Recommended loadout", state.recommendedRows[i], i));
    fill(detailEl, h("h2", {}, `Fight detail: ${rung.label}`), h("div", { class: "fight-cards" }, cards), h("h3", { class: "subhead" }, "Enemies"), lineup(rung));
  }

  function renderAll() {
    renderSetup();
    renderShip();
    renderTray();
    renderResults();
  }

  fill(rootEl, setupEl, h("div", { class: "sim-grid" }, shipEl, trayEl), resultsEl, detailEl,
    h("details", { class: "panel sim-assumptions" }, h("summary", {}, "How the simulator works"),
      h("ul", { class: "bullets" }, DATA.assumptions.map((text) => h("li", {}, text)))));
  state.equip = equipFrom({ weapon: "WeakBattery" });
  renderAll();
  refreshRecommendation();
})();
