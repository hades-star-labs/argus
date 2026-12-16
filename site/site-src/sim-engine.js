// The fight model from build_site.py (fight(), best_loadout() and the scoring functions), run in the browser.
// Module and enemy stats arrive precomputed in SIM_DATA, so this file holds only the fight loop and the search.
// Python and this file must stay in step: the parity check (README.md) compares them fight by fight.
(function (root) {
  "use strict";

  function mulberry32(seed) {
    let a = seed >>> 0;
    return function () {
      a = (a + 0x6d2b79f5) >>> 0;
      let t = a;
      t = Math.imul(t ^ (t >>> 15), t | 1);
      t ^= t + Math.imul(t ^ (t >>> 7), t | 61);
      return ((t ^ (t >>> 14)) >>> 0) / 4294967296;
    };
  }

  const rampDps = (stages, times, seconds) => (seconds < times[0] ? stages[0] : seconds < times[1] ? stages[1] : stages[2]);

  // Python's round() rounds halves to even; survival scores compare rounded hull, so ties must break the same way.
  function pyRound(x) {
    const r = Math.round(x);
    return Math.abs(x % 1) === 0.5 && r % 2 !== 0 ? r - 1 : r;
  }

  function compareTuples(a, b) {
    for (let i = 0; i < Math.max(a.length, b.length); i += 1) {
      if (a[i] !== b[i]) return a[i] > b[i] ? 1 : -1;
    }
    return 0;
  }

  // Python's max(): the first element with the highest key wins ties.
  function maxBy(items, key) {
    let best = null;
    let bestKey = null;
    for (const item of items) {
      const k = key(item);
      if (best === null || (Array.isArray(k) ? compareTuples(k, bestKey) > 0 : k > bestKey)) {
        best = item;
        bestKey = k;
      }
    }
    return best;
  }

  // Wins rank by time, then hull left; lost fights by the damage they dealt, the progress made, then time lasted.
  const fightScore = (r) => (r.won ? [1, -r.seconds, r.hull] : [0, r.dealt, r.seconds]);

  function survivalScore(r, survivalTime) {
    if (!r.won) return [0, r.seconds, r.dealt, 0];
    const finished = r.seconds < survivalTime;
    return [1, pyRound(r.hull), finished ? 1 : 0, finished ? -r.seconds : r.dealt];
  }

  class Shield {
    constructor(profile, singleUse) {
      Object.assign(this, profile);
      this.singleUse = !!singleUse;
      this.pool = this.key === "PassiveShield" ? this.strength : 0;
      this.activeUntil = -1;
      this.nextActivation = 0;
      this.lastHit = -999;
      this.reflect = 0;
    }

    // `hold` keeps an activated shield from going off this step (Alpha Shield waits while EMP holds the enemies).
    update(now, step, hold = false) {
      if (this.key === "PassiveShield") {
        if (now - this.lastHit >= this.regen_delay) this.pool = Math.min(this.strength, this.pool + this.regen_rate * step);
        return;
      }
      if (now >= this.nextActivation && !hold) {
        this.activeUntil = now + (this.duration || this.delay);
        this.nextActivation = this.singleUse ? Infinity : now + Math.max(this.delay, step);
        if (this.key !== "AlphaShield") this.pool = this.strength;
      }
      if (now >= this.activeUntil && this.key !== "AlphaShield") this.pool = 0;
    }

    // Alpha Shield lets `through` of the damage past while active: none outside Quantum Stars, QSAlphaShieldPct in them.
    absorb(now, amount, area) {
      this.lastHit = now;
      if (this.key === "AlphaShield") return now < this.activeUntil ? amount * this.through : amount;
      if (this.key === "BlastShield" && !area) return amount;
      const taken = Math.min(this.pool, amount);
      this.pool -= taken;
      if (this.key === "MirrorShield") this.reflect += taken;
      return amount - taken;
    }
  }

  function create(data) {
    const C = data.constants;
    const ROCKETS = ["DeltaRocket", "OmegaRocket", "RemoteBomb"];
    let uidCounter = 0;

    function profile(key, level) {
      const module = data.modules[key];
      if (!module) return null;
      const lv = Math.max(1, Math.min(module.max, level || 1));
      return module.profiles[lv - 1];
    }

    // Combat numbers of one Dark or Light Quantum upgrade level; {} where the fight model has no effect for it.
    function quantumProfile(key, kind, level) {
      const module = data.modules[key];
      if (!module || !module.quantum || !(level >= 1)) return {};
      const levels = module.quantum[kind];
      return levels[Math.min(level, levels.length) - 1] || {};
    }

    function fromShip(key) {
      const t = data.enemies[key];
      return { ...t, weapons: t.weapons.map((w) => ({ ...w })), period: t.period ? { ...t.period } : null, orbit: t.orbit ? { ...t.orbit } : null, uid: uidCounter++ };
    }

    // STANDOFF_CHANCE in build_site.py at a weapon range, interpolated between the measured ranges.
    function standoffChance(range) {
      const points = C.standoff;
      if (range <= points[0][0]) return 0;
      for (let i = 1; i < points.length; i += 1) {
        const [low, lowShare] = points[i - 1];
        const [high, highShare] = points[i];
        if (range <= high) return lowShare + (highShare - lowShare) * (range - low) / (high - low);
      }
      return points[points.length - 1][1];
    }

    // Activated modules work once per attack in a Quantum Star; data.modules[key].once marks them.
    const onceIn = (quantumRule, key) => quantumRule && !!(data.modules[key] && data.modules[key].once);

    // Solitude, plus Fortify while it is active, as a fraction the game adds to the damage modifier.
    function bonusFn(supports, levelOf, quantumRule, solitudeOn = true) {
      const fortify = supports.includes("Fortify") ? profile("Fortify", levelOf("Fortify")) : null;
      const fortifyOnce = onceIn(quantumRule, "Fortify");
      const solitude = supports.includes("Solitude") && solitudeOn ? profile("Solitude", levelOf("Solitude")).pct : 0;
      return (now) => {
        let extra = solitude;
        if (fortify && now >= 0 && (fortifyOnce ? now < fortify.duration : now % fortify.delay < fortify.duration)) extra += fortify.pct;
        return extra;
      };
    }

    // A covering Bomber out of reach: its rocket, how often it fires and how far the rocket flies.
    function gunProfile(key) {
      const t = data.enemies[key];
      const w = t.weapons.find((x) => x.kind === "projectile");
      return { damage: w.damage, interval: w.interval, speed: w.speed, area: w.area, ignore_barrier: w.ignore_barrier, distance: t.range, hp: w.hp };
    }

    // The other Battleship in White and Blue Star duels. `start` delays its first shot.
    function opponentUnit(opponent, start) {
      const levelOf = (k) => opponent.levels[k] || 1;
      const loadout = opponent.loadout;
      const w = profile(loadout.weapon, levelOf(loadout.weapon));
      const unit = {
        name: "Enemy Battleship", key: "EnemyBattleship", hp: data.battleship.hp[opponent.bs - 1], mobile: true, orbits: false, orbit: null, station: false,
        speed: data.battleship.speed, weapons: [], range: w.range, blast: null, ally_shield: 0, pool: 0, spawns: [], period: null,
        guard: "", emp_resist: 0, shield: loadout.shield ? new Shield(profile(loadout.shield, levelOf(loadout.shield))) : null,
        bonus: bonusFn(loadout.supports || [], levelOf), distance: w.range, rest: w.range, start: start || 0, uid: uidCounter++,
      };
      if (w.kind === "ramp") unit.weapons.push({ kind: "ramp", stages: w.stages, times: w.times, beams: w.beams });
      else if (w.kind === "projectile") unit.weapons.push({ kind: "projectile", damage: w.damage, interval: w.interval, next: start || 0, speed: w.speed, hp: w.hp, ignore_barrier: !!w.ignore_barrier, area: !w.single });
      else unit.weapons.push({ kind: "dps", dps: w.dps, add: w.add || 0, slots: w.beams, pulse: w.kind === "pulse" });
      return unit;
    }

    function fresh(spec) {
      if (typeof spec === "string") return fromShip(spec);
      if (spec.opponent) return opponentUnit(spec.opponent, spec.start);
      return { ...spec, weapons: spec.weapons.map((w) => ({ ...w })), period: spec.period ? { ...spec.period } : null, orbit: spec.orbit ? { ...spec.orbit } : null, uid: uidCounter++ };
    }

    function enemyDpsAgainst(unit, now, dronesOut) {
      let total = 0;
      for (const w of unit.weapons) {
        if (w.kind === "dps") total += w.dps + (w.add || 0) * dronesOut;
        else if (w.kind === "ramp") total += rampDps(w.stages, w.times, now - (w.ramp_from ?? unit.engaged ?? now));
        else total += w.damage / w.interval;
      }
      return total;
    }

    // ctx: {bs, levels: {moduleKey: level}}. loadout: {weapon, shield, supports, drones, quantum}.
    // scenario: {stages, legs, hex, cap, survive, singleUse, arrivals, visitors, artillery}, as fight() in build_site.py
    // documents. Returns {won, seconds, hull, dealt, stationDealt}; `won` means "still alive" for a survival scenario.
    // stationDealt is the damage done to bases, which keep it between attacks.
    // Several Battleships at once (fight_fleet in build_site.py): each part of scenario.ships is one ship's own run on
    // the same clock. Won if every ship wins; the time is the slowest ship's, the hull the lowest any ship has left.
    // With a map (redRun), the parts run twice: the first run gives when sectors were cleared and Bombers killed, and
    // the second adds the covering Bombers and the crossed guards that depend on them (fleet_second_pass in build_site.py).
    function fightFleet(ctx, loadout, scenario) {
      const { ships, map, ...shared } = scenario;
      let results = ships.map((part) => fight(ctx, loadout, { ...shared, ...part }));
      if (map) {
        const second = fleetSecondPass(map, ships, results, scenario.hex || 0, data.battleship.speed);
        if (second !== null) results = second.map((part) => fight(ctx, loadout, { ...shared, ...part }));
      }
      return {
        won: results.every((r) => r.won), retreated: results.some((r) => r.retreated), seconds: Math.max(...results.map((r) => r.seconds)),
        hull: Math.min(...results.map((r) => r.hull)), dealt: results.reduce((a, r) => a + r.dealt, 0),
        stationDealt: results.reduce((a, r) => a + r.stationDealt, 0), maxHp: results[0].maxHp,
      };
    }

    const hexApart = (a, b) => (Math.abs(a[0] - b[0]) + Math.abs(a[0] + a[1] - b[0] - b[1]) + Math.abs(a[1] - b[1])) / 2;
    // LogicHexGridMap.AdjacentCellIndices, in the game's order.
    const HEX_DIRECTIONS = [[0, 1], [1, 0], [1, -1], [0, -1], [-1, 0], [-1, 1]];
    const cellKey = (c) => `${c[0]},${c[1]}`;

    // Every way from one hex cell to another in `length` steps through `grid` (a Set of cellKey), as the cells
    // passed on the way, found in HEX_DIRECTIONS order (hex_routes in build_site.py).
    function hexRoutes(start, end, length, grid) {
      const found = [];
      const walk = (at, path) => {
        const left = length - path.length;
        if (left === 0) {
          if (at[0] === end[0] && at[1] === end[1]) found.push(path.slice(0, -1));
          return;
        }
        for (const [dq, dr] of HEX_DIRECTIONS) {
          const cell = [at[0] + dq, at[1] + dr];
          if (grid.has(cellKey(cell)) && cellKey(cell) !== cellKey(start) && !path.some((c) => c[0] === cell[0] && c[1] === cell[1])
              && hexApart(cell, end) <= left - 1) walk(cell, path.concat([cell]));
        }
      };
      walk(start, []);
      return found;
    }

    // What fightFleet adds to each ship's part from a first run of all of them, or null when it adds nothing
    // (fleet_second_pass in build_site.py documents the rules). `firsts` holds each part's first result.
    function fleetSecondPass(starMap, parts, firsts, hexStep, speed) {
      const { sectors, bomber, interceptor } = starMap;
      const byCell = new Map(sectors.map((sector) => [cellKey([sector.q, sector.r]), sector]));
      const radius = Math.max(...sectors.map((c) => Math.max(Math.abs(c.q), Math.abs(c.r), Math.abs(c.q + c.r))),
        Math.max(Math.abs(starMap.entry[0]), Math.abs(starMap.entry[1]), Math.abs(starMap.entry[0] + starMap.entry[1])));
      const grid = new Set();
      for (let q = -radius; q <= radius; q += 1) for (let r = -radius; r <= radius; r += 1) if (Math.abs(q + r) <= radius) grid.add(cellKey([q, r]));
      const cleared = new Map();
      const killed = new Map();
      const presence = [];
      parts.forEach((part, number) => {
        const first = firsts[number];
        first.stages.forEach(([start, end], index) => {
          const cell = part.cells[index];
          presence.push([number, cell, start, end === null ? first.seconds : end]);
          if (end !== null) cleared.set(cellKey(cell), Math.min(cleared.has(cellKey(cell)) ? cleared.get(cellKey(cell)) : Infinity, end));
        });
        const deaths = new Map();
        for (const [index, when] of first.hunted) {
          if (!deaths.has(index)) deaths.set(index, []);
          deaths.get(index).push(when);
        }
        for (const [index, times] of deaths) times.forEach((when, j) => killed.set(`${cellKey(part.cells[index])}#${j}`, when));
      });
      const guards = (cell) => (byCell.has(cellKey(cell)) ? byCell.get(cellKey(cell)).ships.filter((k) => k !== bomber && k !== interceptor) : []);
      const weight = (cell) => guards(cell).reduce((a, k) => a + data.enemies[k].hp, 0);
      const route = (start, end, leave) => {
        const hexes = hexApart(start, end);
        if (hexes <= 1) return null;
        const guarded = (cell) => guards(cell).length > 0 && (cleared.has(cellKey(cell)) ? cleared.get(cellKey(cell)) : Infinity) > leave;
        const shortest = hexRoutes(start, end, hexes, grid);
        if (shortest.some((way) => !way.some(guarded))) return null;
        if (hexRoutes(start, end, hexes + 1, grid).some((way) => !way.some(guarded))) return { distance: (hexes + 1) * hexStep, cross: [] };
        const cost = (way) => way.filter(guarded).reduce((a, cell) => a + weight(cell), 0);
        let way = shortest[0];
        for (const other of shortest.slice(1)) if (cost(other) < cost(way)) way = other;
        const cross = [];
        way.forEach((cell, j) => { if (guarded(cell)) cross.push({ at: (j + 1) * hexStep / speed - C.crossExposure / 2, guards: guards(cell) }); });
        return { distance: hexes * hexStep, cross };
      };
      const covering = (number, here) => {
        const guns = [];
        if (starMap.tactic === "dodge") return guns;
        sectors.forEach((sector, i) => {
          const cell = [sector.q, sector.r];
          if (hexApart(cell, here) !== 1) return;
          const busy = presence.filter(([who, place]) => who !== number && (cellKey(place) === cellKey(cell) || (who < number && hexApart(place, cell) === 1)))
            .map(([, , start, end]) => [start, end]);
          const count = sector.ships.filter((k) => k === bomber).length;
          for (let j = 0; j < count; j += 1) {
            const key = `${cellKey(cell)}#${j}`;
            guns.push({ key: bomber, offset: starMap.offsets[i][j], until: killed.has(key) ? killed.get(key) : Infinity, busy, distance: hexStep });
          }
        });
        return guns;
      };
      let adds = false;
      const second = parts.map((part, number) => {
        const first = firsts[number];
        const routes = [];
        const artillery = [];
        let at = starMap.entry;
        part.cells.forEach((cell, index) => {
          const ended = index > 0 && index <= first.stages.length ? first.stages[index - 1][1] : null;
          routes.push(route(at, cell, index === 0 ? 0 : (ended === null ? Infinity : ended)));
          artillery.push(covering(number, cell));
          adds = adds || routes[routes.length - 1] !== null || artillery[artillery.length - 1].length > 0;
          at = cell;
        });
        return { ...part, routes, artillery };
      });
      return adds ? second : null;
    }

    // One Red or Dark Red Star on an exported map, cleared by `ships` Battleships at once (red_run in build_site.py).
    // `leaves` gives each Destroyer's departure from the star, in the order the game's AI picks their planets, and
    // `offset()` how long each Bomber waits before its first rocket at a ship next door.
    function redRun(rung, starMap, ships, tactic, leaves, offset) {
      const bomber = rung.bomber.key;
      const interceptor = rung.interceptor.key;
      const sectors = starMap.sectors;
      const top = Math.max(0, ...sectors.map((c) => c.level));
      const tops = sectors.filter((c) => top > 0 && c.level === top);
      const routes = Array.from({ length: ships }, () => ({ at: starMap.entry, load: 0, sectors: [] }));
      const weight = (c) => c.ships.filter((k) => k !== interceptor).reduce((a, k) => a + data.enemies[k].hp, 0);
      const deal = (list) => {
        const pool = list.slice();
        while (pool.length) {
          for (const route of routes.slice().sort((a, b) => a.load - b.load)) {
            if (!pool.length) break;
            const sector = pool.reduce((best, c) => (hexApart(route.at, [c.q, c.r]) < hexApart(route.at, [best.q, best.r]) ? c : best));
            pool.splice(pool.indexOf(sector), 1);
            route.sectors.push(sector);
            route.at = [sector.q, sector.r];
            route.load += weight(sector);
          }
        }
      };
      if (tactic === "hunt") deal(sectors.filter((c) => c.ships.includes(bomber) && !tops.includes(c)));
      deal(tops);
      const targeted = sectors.filter((c) => c.level > 0).sort((a, b) => b.index - a.index).slice(0, rung.destroyer.count);
      const d = rung.destroyer;
      const parts = [];
      routes.forEach((route, number) => {
        if (!route.sectors.length) return;
        const part = { stages: [], legs: [], visitors: [], cells: [] };
        let at = starMap.entry;
        let firstTop = true;
        for (const sector of route.sectors) {
          const here = [sector.q, sector.r];
          part.cells.push(here);
          part.stages.push(sector.ships.filter((k) => k !== interceptor).map((k) => (k === bomber ? { hunt: k } : k)));
          part.legs.push(hexApart(at, here) * rung.hexDistance);
          at = here;
          const group = [];
          const target = targeted.indexOf(sector);
          if (target >= 0) {
            const arrive = leaves[target] + C.depart + hexApart([0, 0], here) * rung.hexDistance / d.speed;
            group.push({ key: d.key, at: arrive, stay: null, deadline: arrive + d.destroyTime });
          }
          if (tops.includes(sector) && firstTop) {
            firstTop = false;
            for (let k = 0; k < rung.interceptor.count; k += 1) if (k % ships === number) group.push({ key: interceptor, at: 0, stay: rung.interceptor.stay, deadline: null });
          }
          part.visitors.push(group);
        }
        parts.push(part);
      });
      const offsets = sectors.map((c) => c.ships.filter((k) => k === bomber).map(() => offset()));
      return {
        ships: parts, hex: rung.hexDistance, hunt_from: rung.edge, teleport_travel: true,
        map: { entry: starMap.entry, sectors, bomber, interceptor, tactic, offsets },
      };
    }

    function fight(ctx, loadout, scenario) {
      if (scenario.ships) return fightFleet(ctx, loadout, scenario);
      const step = C.step;
      const stages = scenario.stages.slice();
      const totalStages = stages.length;
      const visitors = (scenario.visitors || []).map((group) => group.map((v) => ({ ...v })));
      const artillery = scenario.artillery || [];
      const cap = scenario.cap ?? C.cap;
      const survive = !!scenario.survive;
      const quantumRule = !!scenario.singleUse;
      const hexDistance = scenario.hex || 0;
      const legs = scenario.legs || [];
      const routes = scenario.routes || [];
      const teleportTravel = !!scenario.teleport_travel;
      const saveModules = !!scenario.save_modules;
      // Non-turret drones other than a Decoy never launch while an enemy gains damage from extra targets (AddDPSPerTarget,
      // the Hydras), because every such drone in the sector adds to that damage. "launch" sends the others out as soon
      // as they are ready, "hurt" holds Repair Drone and Decoy until hull falls below hurtAt.
      const droneTactic = scenario.drones || "launch";
      // escort: a team-mate's ship draws the bases' fire, and as a second Battleship in the sector it turns Solitude off.
      const escorted = !!scenario.escort;
      // retreat_at: the attack ends, alive, once hull falls below this share; the ship flies back to refresh.
      const retreatAt = scenario.retreat_at || 0;
      // Tactics the simulator searches; fight() in build_site.py documents them.
      const escapeHull = scenario.escape_hull ?? C.escapeHull;
      const controlTactic = scenario.control || "open";
      const hurtAt = scenario.hurt_at ?? C.dronesHurt;
      const basesOnly = !!scenario.objective_bases;
      const huntFrom = scenario.hunt_from || 0;
      // Destroyer tactics, the Teleport finish and the Storms' place on their lap; fight() in build_site.py documents them.
      const destroyerTactic = scenario.destroyers || "standoff";
      const teleFinish = scenario.tele_finish ?? true;
      const standoffRoll = scenario.standoff_roll ?? 0.5;
      const orbitPhase = scenario.orbit_phase ?? 0.5;
      const [skimFirst, skimWindow, skimPeriod] = C.skim;
      const spent = (key) => onceIn(quantumRule, key);
      const again = (key, now, delay) => (spent(key) ? Infinity : now + delay);
      const lv = (key) => ctx.levels[key] || 1;
      const P = (key) => profile(key, lv(key));
      const supports = loadout.supports || [];
      const has = (key) => supports.includes(key);
      let dealt = 0;
      let stationDealt = 0;
      const stageLog = [];
      const huntedLog = [];

      const fitted = [loadout.weapon, loadout.shield, ...supports, ...(loadout.drones || [])].filter(Boolean);
      const quantum = {};
      for (const [key, choice] of Object.entries(loadout.quantum || {})) {
        if (choice && fitted.includes(key)) quantum[key] = [choice[0], quantumProfile(key, choice[0], choice[1])];
      }
      const q = (key, kind) => {
        const entry = quantum[key];
        return entry && entry[0] === kind && Object.keys(entry[1]).length ? entry[1] : null;
      };
      const ownProjectileSpeed = 1 + ((q("DeltaRocket", "light") || {}).speed_pct || 0);
      const ownProjectileHp = 1 + ((q("RocketDrone", "light") || {}).hp_pct || 0);
      const unity = (q("Fortify", "light") || {}).unity || 0;
      const fortifyDark = q("Fortify", "dark");
      const weapon = { ...P(loadout.weapon) };
      if (q("PlayerRocketLauncher", "dark")) weapon.damage *= 1 + q("PlayerRocketLauncher", "dark").extra;
      if (weapon.kind === "projectile") {
        weapon.speed *= ownProjectileSpeed;
        weapon.hp *= ownProjectileHp;
      }
      const laserQ = loadout.weapon === "Laser" && quantum.Laser && Object.keys(quantum.Laser[1]).length
        ? { ...quantum.Laser[1], kind: quantum.Laser[0], ready: 0, until: -1 } : null;
      const shield = loadout.shield ? new Shield(P(loadout.shield), spent(loadout.shield)) : null;
      const bonus = bonusFn(supports, lv, quantumRule, !escorted);
      let hp = data.battleship.hp[ctx.bs - 1] * (1 + ((q("OmegaShield", "light") || {}).hp_pct || 0));
      const maxHp = hp;
      const emp = has("EMP") ? P("EMP") : null;
      const suspend = has("Suspend") ? P("Suspend") : null;
      const rockets = ROCKETS.filter(has).map((key) => ({ ...P(key), key, next: 0 }));
      for (const rocket of rockets) {
        rocket.speed *= ownProjectileSpeed;
        rocket.hp *= ownProjectileHp;
        if (rocket.key === "DeltaRocket" && q("DeltaRocket", "dark")) {
          rocket.damage *= 1 + q("DeltaRocket", "dark").damage_pct;
          rocket.speed *= 1 + q("DeltaRocket", "dark").speed_pct;
        }
      }
      const vengeance = has("Vengeance") ? { ...P("Vengeance"), armedAt: null, ready: 0 } : null;
      const drones = (loadout.drones || []).map((key) => ({ ...P(key), next: 0, until: -1, hp_left: 0, start: 0, active: false }));
      let impacts = [];
      let incoming = [];
      const timed = (key) => (has(key) ? { ...P(key), ready: 0, fireAt: null, once: spent(key) } : null);
      const destiny = timed("Destiny");
      const teleport = timed("Teleport");
      const leap = timed("Leap");
      const barrier = timed("Barrier");
      const fortifyCfg = timed("Fortify");
      const bond = has("Bond") ? { ...timed("Bond"), until: -1, unit: null } : null;
      const amp = timed("DamageAmplifier");
      const ownSpeed = data.battleship.speed;
      let awayUntil = -1;
      const transits = [];
      let now = 0;
      const reaches = (index) => {
        const hexes = hexDistance ? Math.max(1, pyRound(legs[index] / hexDistance)) : 1;
        return C.teleportReach[Math.min(hexes, C.teleportReach.length) - 1] * legs[index] <= teleport.radius;
      };
      const canJump = (index) => teleportTravel && teleport !== null && teleport.fireAt === null && now >= teleport.ready && reaches(index);
      // When the Battleship reaches stage `index`'s fight, leaving now: after Teleport's prep with `jump`, else after
      // the flight, through the guards of any sector its route crosses (depart() in build_site.py).
      const depart = (index, jump) => {
        if (index >= legs.length) return now;
        if (jump) {
          teleport.ready = again("Teleport", now, teleport.delay);
          return now + teleport.prep;
        }
        const route = index < routes.length && routes[index] ? routes[index] : null;
        const start = now + C.playerDepart;
        for (const crossing of route ? route.cross : []) transits.push({ at: start + crossing.at, until: start + crossing.at + C.crossExposure, guards: crossing.guards });
        return start + Math.max(0, (route ? route.distance : legs[index]) - weapon.range) / ownSpeed;
      };
      // Saved modules include Teleport, so the first flight is flown.
      const jumpedFirst = !survive && !saveModules && legs.length > 0 && canJump(0);
      const engageAt = survive ? 0 : depart(0, jumpedFirst);
      // Activated modules start their cycles at the first engagement, or at the first guard fight when saved.
      const startModules = (at) => {
        if (shield) shield.nextActivation = at;
        for (const timer of drones.concat(rockets)) timer.next = at;
        for (const cfg of [destiny, teleport, leap, bond]) if (cfg) cfg.ready = at;
        return at;
      };
      let modulesAt = startModules(saveModules ? Infinity : engageAt);
      if (jumpedFirst) teleport.ready = again("Teleport", 0, teleport.delay);
      let controlAt = Infinity;

      let enemies = [];
      let guns = [];
      let stageIndex = -1;
      let nextStageAt = engageAt;
      const pending = (scenario.arrivals || []).slice().sort((a, b) => a[0] - b[0]);
      let target = null;
      let rampTarget = null;
      let rampSeconds = 0;
      let nextShot = 0;
      let holdUntil = 0;
      // When the weapon may fire again after shooting down a projectile (Battery and Barrage pause after losing a target).
      let pauses = [];
      let finishAt = null;
      // Pulse's timer runs all the time, so a fight can start anywhere in its cycle; pulsePhase is how far through.
      let nextPulse = engageAt + (weapon.interval || 0) * (scenario.pulsePhase ?? 0.5);
      let mirrorNext = engageAt + 2;
      now = 0;
      let rangeNow = weapon.range;
      // Set each step; the helpers above read them.
      let away = false;
      let attackingStation = false;
      let dronesOut = 0;

      // Guards stay in their own sector, so after a jump the Battleship flies back to them.
      const returnTime = () => {
        if (hexDistance) return C.playerDepart + hexDistance / ownSpeed;
        const speeds = enemies.filter((e) => e.mobile && e.speed > 0).map((e) => e.speed);
        return speeds.length ? C.sector / (speeds.reduce((a, b) => a + b, 0) / speeds.length) : C.sector / ownSpeed;
      };
      const inWindow = (cfg) => {
        const since = now - modulesAt;
        if (cfg === null || cfg.duration <= 0 || since < 0) return false;
        return cfg.once ? since < cfg.duration : since % cfg.delay < cfg.duration;
      };
      // A Destroyer flies to the planet and docks beside you, unless the tactic keeps you out of its blast.
      const dockDestroyer = (unit) => {
        const radius = unit.blast[1];
        if (destroyerTactic === "stay") unit.rest = C.docked;
        else if (standoffRoll < standoffChance(weapon.range)) unit.rest = (radius + weapon.range) / 2;
        else {
          unit.rest = weapon.range;
          unit.skimFrom = now + skimFirst;
        }
      };
      const placed = (unit, start) => {
        if (unit.blast) dockDestroyer(unit);
        if (unit.mobile) unit.distance = Math.max(unit.rest, start);
        return unit;
      };
      // A skimmed Destroyer is within reach only while you pass it.
      const inReach = (unit) => {
        if (unit.skimFrom === undefined) return true;
        const since = now - unit.skimFrom;
        return since >= 0 && since % skimPeriod < skimWindow;
      };
      // How far a circling Storm is from you. You wait on its orbit, so the distance is a chord of that circle.
      const orbitDistance = (unit) => 2 * unit.orbit.radius * Math.abs(Math.sin(Math.PI * (unit.orbit.start + (now - unit.orbit.t0) / unit.orbit.period)));
      const weaponRange = () => (fortifyDark && inWindow(fortifyCfg) ? weapon.range * (1 + fortifyDark.range_pct) : weapon.range);
      // The Battleship stops at its weapon range from a base.
      const position = (unit) => (unit.station ? rangeNow : unit.distance);
      const isProtected = (unit) => unit.guard && enemies.some((e) => e !== unit && e.key === unit.guard);
      const startOrbits = () => {
        const circling = enemies.filter((e) => e.orbit && e.orbit.t0 === undefined);
        circling.forEach((unit, i) => Object.assign(unit.orbit, { t0: now, start: (orbitPhase + i / circling.length) % 1 }));
      };
      const canTarget = (unit) => !isProtected(unit) && !(unit.hunted && unit.distance > rangeNow)
        && !(unit.orbit && unit.distance > rangeNow) && inReach(unit)
        && (unit.station || !unit.mobile || unit.distance >= weapon.min_range);
      // EMP, Alpha Shield and Suspend each blunt the enemy's attack, so one waits while another would make it wasted:
      // EMP while Alpha Shield is up, Alpha Shield while EMP holds the enemies, Suspend while either is on. Each goes
      // off as soon as it is ready and not held back, from the first fight ("open") or the first real damage ("hurt").
      const control = { empUntil: -1, empReady: 0, suspendUntil: -1, suspendReady: 0 };
      const controlStarted = () => now >= (controlTactic === "open" ? modulesAt : controlAt);
      const alphaOn = () => shield !== null && shield.key === "AlphaShield" && now < shield.activeUntil;
      const empActive = () => now < control.empUntil;
      const empUpdate = () => {
        if (emp !== null && controlStarted() && now >= control.empReady && !alphaOn()) {
          control.empUntil = now + emp.duration;
          control.empReady = again("EMP", now, emp.delay);
        }
      };
      // An enemy hit by EMP cannot move (LogicWaypointTravelComponent.IsOwnerMovementDisabled).
      const disabled = (unit) => empActive() && unit.emp_resist < 1 && position(unit) <= emp.radius + 300;
      // Whether your weapon destroys an incoming rocket or dart before it lands; shot_down() in build_site.py.
      const shotDown = (distance, speed, projectileHp, impact, busy, mult) => {
        if (!projectileHp || !speed || weapon.kind === "projectile") return false;
        const exposed = Math.min(distance, rangeNow) / speed;
        if (weapon.kind === "pulse") {
          const start = impact - exposed;
          const pulse = nextPulse >= start ? nextPulse : nextPulse + Math.ceil((start - nextPulse) / weapon.interval) * weapon.interval;
          return pulse <= impact && weapon.dps * weapon.interval * mult >= projectileHp;
        }
        if (busy >= weapon.beams) return false;
        const perSlot = (weapon.kind === "ramp" ? weapon.stages[0] : weapon.dps) * mult;
        const kill = perSlot > 0 ? projectileHp / perSlot : Infinity;
        if (kill > exposed) return false;
        if (weapon.switch) pauses.push(impact - exposed + kill + weapon.switch);
        return true;
      };
      // A hunted Bomber flees across its sector at its own speed, so the Battleship closes in at the difference;
      // its rockets, aimed at a fixed point, miss a Battleship that is on the move.
      const spawn = (spec) => {
        if (spec && typeof spec === "object" && spec.hunt) {
          const unit = fromShip(spec.hunt);
          Object.assign(unit, { weapons: [], hunted: true, mobile: true, speed: Math.max(ownSpeed - unit.speed, 1), rest: rangeNow, distance: Math.max(huntFrom, rangeNow) });
          return unit;
        }
        return placed(fresh(spec), rangeNow);
      };

      function threat(unit) {
        let dps = enemyDpsAgainst(unit, now, 0);
        if (unit.period) dps += unit.period.count * enemyDpsAgainst(data.enemies[unit.period.key], now, 0) * 5;
        const reaches = unit.mobile || unit.range >= rangeNow;
        let score = reaches ? dps / Math.max(unit.hp, 1) : 0;
        if (unit.ally_shield && enemies.length > 1) score += 1;
        return score;
      }

      function damageEnemy(unit, amount) {
        if (amount <= 0) return;
        if (unit.shield) amount = unit.shield.absorb(now, amount, false);
        if (!unit.ally_shield) {
          for (const guard of enemies) {
            if (guard.ally_shield && guard.pool > 0 && guard !== unit) {
              const taken = Math.min(guard.pool, amount);
              guard.pool -= taken;
              amount -= taken;
              break;
            }
          }
        }
        dealt += Math.max(0, Math.min(amount, unit.hp));
        if (unit.station) stationDealt += Math.max(0, Math.min(amount, unit.hp));
        unit.hp -= amount;
      }

      const cluster = (primary, count) => [primary].concat(enemies.filter((e) => e !== primary && canTarget(e)).slice(0, Math.max(0, count - 1)));
      const around = (centre, radius) => enemies.filter((e) => !isProtected(e) && Math.abs(position(e) - centre) <= radius);

      // Whether an enemy fires at your Battleship, or the Decoy drawing its fire, this step.
      const firesAtYou = (unit) => {
        if (away || (bond && now < bond.until && unit === bond.unit)) return false;
        if (!unit.mobile && !unit.orbits && !(attackingStation && unit.range >= rangeNow)) return false;
        if (escorted && unit.station) return false;
        if (unit.mobile && unit.distance > unit.rest) return false;
        if ((unit.orbit && unit.distance > unit.range) || !inReach(unit)) return false;
        return !(unit.start && now < unit.start);
      };
      const suspendActive = () => now < control.suspendUntil;
      const suspendUpdate = () => {
        if (suspend !== null && controlStarted() && now >= control.suspendReady && !empActive() && !alphaOn()) {
          control.suspendUntil = now + suspend.duration;
          control.suspendReady = again("Suspend", now, suspend.delay);
        }
      };
      // EMP's factor on an enemy's damage, and the multiplier: Weapon Amplifier times Suspend is the base, and an
      // opponent's own Solitude and Fortify are added to it.
      const fireFactors = (unit, empOn, suspendOn, ampOn) => {
        const factor = empOn && position(unit) <= emp.radius + 300 ? unit.emp_resist : 1;
        let base = 1;
        if (ampOn && !unit.station && (unit.mobile || unit.distance <= amp.radius)) base = amp.factor;
        if (suspendOn && !unit.station && position(unit) <= suspend.radius) base *= suspend.factor;
        return [factor, base + (unit.bonus ? unit.bonus(now) : 0)];
      };
      // [position, reach, damage per second] of each enemy weapon that shoots at your projectiles: one with a target
      // slot (MaxTargets) that neither your Battleship nor a drone holds, or a pulse.
      const interceptors = () => {
        if (away) return [];
        const flags = [empActive(), suspendActive(), inWindow(amp)];
        const out = [];
        for (const unit of enemies) {
          const held = firesAtYou(unit) ? 1 + dronesOut : 0;
          for (const w of unit.weapons) {
            if (w.kind === "projectile" || (!w.pulse && (w.slots ?? w.beams ?? 1) <= held)) continue;
            const [factor, unitMult] = fireFactors(unit, ...flags);
            const rate = (w.kind === "ramp" ? w.stages[0] : w.dps) * factor * unitMult;
            if (rate > 0) out.push([position(unit), unit.range, rate]);
          }
        }
        return out;
      };
      // [seconds after launch, position] where enemies destroy your projectile on its way out to `distance`, or null
      // (intercepted() in build_site.py).
      const intercepted = (distance, speed, projectileHp, linger) => {
        const shooters = interceptors();
        if (!speed) {
          const rate = shooters.filter(([p, reach]) => p <= reach).reduce((a, [, , r]) => a + r, 0);
          return rate > 0 && projectileHp / rate <= linger ? [projectileHp / rate, 0] : null;
        }
        const windows = shooters.map(([p, reach, r]) => [Math.max(0, p - reach), Math.min(distance, p + reach), r]).filter((w) => w[1] > w[0]);
        const points = [...new Set([0, distance, ...windows.flatMap((w) => [w[0], w[1]])])].sort((a, b) => a - b);
        let left = projectileHp;
        for (let i = 0; i + 1 < points.length; i += 1) {
          const a = points[i];
          const b = points[i + 1];
          const rate = windows.filter(([low, high]) => low <= a && high >= b).reduce((sum, w) => sum + w[2], 0);
          if (rate <= 0) continue;
          const need = left * speed / rate;
          if (need <= b - a) return [(a + need) / speed, a + need];
          left -= rate * (b - a) / speed;
        }
        return null;
      };
      // A projectile at `unit`. If enemies shoot it down, it makes its smaller `neutral` blast [damage, radius]
      // where it was destroyed.
      function launch(unit, damage, speed, radius, single, extra, centre, hp, neutral) {
        const distance = position(unit);
        const downed = hp ? intercepted(distance, speed, hp, extra || 0) : null;
        if (downed === null) impacts.push({ time: now + (extra || 0) + (speed ? distance / speed : 0), damage, target: unit, radius, single, centre: centre ?? null });
        else if (neutral && neutral[0] > 0) impacts.push({ time: now + downed[0], damage: neutral[0], target: unit, radius: neutral[1], single: false, centre: downed[1] });
      }

      const hurt = (amount, area) => { hp -= shield ? shield.absorb(now, amount, area) : amount; };
      // stages: [start, end or null] of each stage reached; hunted: [stage, time] of each hunted ship's death.
      const done = (result) => ({ ...result, dealt, stationDealt, maxHp, stages: stageLog, hunted: huntedLog });

      while (now < cap) {
        rangeNow = weaponRange();
        if (nextStageAt !== null && now >= nextStageAt && stages.length) {
          stageIndex += 1;
          const stage = stages.shift();
          if (modulesAt === Infinity && !stage.some((spec) => spec && typeof spec === "object" && spec.hunt)) modulesAt = startModules(now);
          for (const spec of stage) enemies.push(spawn(spec));
          startOrbits();
          guns = (stageIndex < artillery.length ? artillery[stageIndex] : []).map((g) => ({
            ...gunProfile(g.key), next: now + g.offset, until: g.until ?? Infinity, busy: g.busy || [], ...(g.distance ? { distance: g.distance } : {}),
          }));
          stageLog.push([now, null]);
          nextStageAt = null;
          target = null;
        }
        if (nextStageAt === null && stageIndex >= 0 && stageIndex < visitors.length) {
          for (const visitor of visitors[stageIndex]) {
            if (!visitor.joined && now >= visitor.at) {
              const unit = placed(fromShip(visitor.key), rangeNow);
              unit.leaveAt = visitor.stay ? now + visitor.stay : Infinity;
              unit.deadline = visitor.deadline ?? null;
              enemies.push(unit);
              visitor.joined = true;
            }
          }
        }
        for (const crossing of transits) {
          if (!crossing.joined && now >= crossing.at) {
            for (const spec of crossing.guards) {
              const unit = placed(fresh(spec), rangeNow);
              unit.leaveAt = crossing.until;
              enemies.push(unit);
            }
            crossing.joined = true;
            startOrbits();
          }
        }
        while (pending.length && pending[0][0] <= now) {
          const [, key, count] = pending.shift();
          for (let i = 0; i < count; i += 1) enemies.push(placed(fromShip(key), rangeNow));
        }
        empUpdate();
        for (const unit of enemies) {
          const held = bond && now < bond.until && unit === bond.unit;
          if (unit.mobile && unit.distance > unit.rest && !held && (unit.hunted || !disabled(unit))) unit.distance = Math.max(unit.rest, unit.distance - unit.speed * step);
          if (unit.orbit && unit.orbit.t0 !== undefined) unit.distance = orbitDistance(unit);
        }
        if (shield) shield.update(now, step, shield.key === "AlphaShield" && empActive());
        for (const unit of enemies) if (unit.shield) unit.shield.update(now, step);
        dronesOut = 0;
        const hydras = enemies.some((e) => e.weapons.some((w) => w.add));
        if (controlTactic === "hurt" && controlAt === Infinity && modulesAt !== Infinity && hp < maxHp * C.controlHurt) controlAt = now;
        suspendUpdate();
        for (const drone of drones) {
          const support = drone.heal || drone.taunts;
          const waiting = (hydras && !drone.taunts && !drone.turret) || (droneTactic === "hurt" && support && hp >= maxHp * hurtAt);
          if (now >= drone.next && !waiting) {
            drone.start = now + drone.deploy;
            drone.until = now + Math.max(drone.lifetime, drone.deploy);
            drone.next = again(drone.key, now, Math.max(drone.delay, drone.lifetime));
            drone.hp_left = drone.hp;
          }
          if (drone.until > 0 && now >= drone.until && drone.heal) {
            hp = Math.min(maxHp, hp + drone.heal);
            drone.until = -1;
          }
          drone.active = drone.start <= now && now < drone.until;
          if (drone.active) dronesOut += 1;
        }

        away = now < awayUntil;
        const candidates = away ? [] : enemies.filter(canTarget);
        if (!candidates.includes(target)) {
          if (target !== null && weapon.switch) holdUntil = now + weapon.switch;
          target = candidates.length ? candidates.reduce((best, e) => (position(e) < position(best) ? e : best)) : null;
        }
        if (pauses.length) {
          holdUntil = Math.max(holdUntil, ...pauses.filter((p) => p - weapon.switch <= now));
          pauses = pauses.filter((p) => p - weapon.switch > now);
        }
        const landed = impacts.filter((i) => i.time <= now);
        if (landed.length) {
          impacts = impacts.filter((i) => i.time > now);
          for (const impact of landed) {
            let primary = enemies.includes(impact.target) ? impact.target : null;
            if (impact.single) {
              if (primary !== null) damageEnemy(primary, impact.damage);
              continue;
            }
            let hits;
            if (impact.centre !== null) hits = around(impact.centre, impact.radius);
            else {
              primary = primary !== null ? primary : target;
              hits = primary !== null ? around(position(primary), impact.radius) : [];
            }
            for (const unit of hits) damageEnemy(unit, impact.damage);
          }
        }
        const arrived = incoming.filter((i) => i[0] <= now);
        if (arrived.length) {
          incoming = incoming.filter((i) => i[0] > now);
          for (const arrival of arrived) hurt(arrival[1], arrival[2]);
        }
        attackingStation = !!(target && !target.mobile);
        const ampOn = inWindow(amp);
        const ampBase = ampOn ? amp.factor : 1;
        const laserDark = laserQ !== null && laserQ.kind === "dark" && now < laserQ.until;
        const mult = ampBase + bonus(now - modulesAt) + (laserDark ? laserQ.damage_mod - 1 : 0);
        if (weapon.kind === "pulse" && now >= nextPulse) {
          if (!away) {
            for (const unit of enemies.filter((e) => !isProtected(e) && position(e) <= weapon.range)) damageEnemy(unit, weapon.dps * weapon.interval * mult);
          }
          nextPulse = now + weapon.interval;
        }
        if (target && now >= holdUntil) {
          if (weapon.kind === "projectile") {
            if (now >= nextShot) {
              launch(target, weapon.damage * mult, weapon.speed, weapon.radius, weapon.single, 0, null, weapon.hp, [weapon.neutral[0] * mult, weapon.neutral[1]]);
              nextShot = now + weapon.interval;
            }
          } else if (weapon.kind === "ramp") {
            const hits = weapon.beams === 1 ? [target] : cluster(target, weapon.beams);
            if (weapon.beams === 1 && target !== rampTarget) {
              rampTarget = target;
              rampSeconds = 0;
            }
            // A multi-beam laser only charges while it has more than one target in range (LogicModule.GetDamagePerFrame).
            let stageDps;
            if (weapon.beams === 1 || candidates.length > 1) {
              stageDps = rampDps(weapon.stages, weapon.times, rampSeconds);
              rampSeconds += step;
            } else {
              stageDps = weapon.stages[0];
              rampSeconds = 0;
            }
            const baseDamage = stageDps * step;
            for (const unit of hits) damageEnemy(unit, baseDamage * mult);
            // The Laser's Quantum effect is switched on once the beam reaches full charge.
            if (laserQ && now >= laserQ.ready && rampSeconds - step >= weapon.times[1]) {
              laserQ.until = now + laserQ.duration;
              laserQ.ready = quantumRule ? Infinity : now + laserQ.cooldown;
            }
            if (laserQ && laserQ.kind === "light" && now < laserQ.until) hp = Math.min(maxHp, hp + laserQ.heal_pct * baseDamage * hits.length);
          } else if (weapon.kind === "barrage") {
            const extra = Math.min(Math.max(0, enemies.filter((e) => !e.station).length - 1), weapon.cap);
            damageEnemy(target, (weapon.dps + weapon.add * extra) * mult * step);
          } else if (weapon.kind === "dps") {
            for (const unit of cluster(target, weapon.beams)) damageEnemy(unit, weapon.dps * mult * step);
          }
        }
        if (target) {
          const droneMult = ampBase + (unity && inWindow(fortifyCfg) ? unity : 0);
          for (const drone of drones) if (drone.active && drone.dps) damageEnemy(target, drone.dps * step * droneMult);
          for (const rocket of rockets) {
            if (now >= rocket.next) {
              if (rocket.key === "RemoteBomb") {
                // Dropped where the Battleship is; it arms once an enemy ship is within its blast radius.
                if (!enemies.some((e) => !e.station && position(e) <= rocket.radius)) continue;
                launch(target, rocket.damage, 0, rocket.radius, false, rocket.trigger, 0, rocket.hp, rocket.neutral);
              } else {
                launch(target, rocket.damage, rocket.speed, rocket.radius, false, rocket.trigger, null, rocket.hp, rocket.neutral);
              }
              rocket.next = again(rocket.key, now, rocket.delay);
            }
          }
        }
        if (shield && shield.key === "MirrorShield" && now >= mirrorNext) {
          for (const unit of enemies.filter((e) => e.mobile && e.distance <= 1200)) damageEnemy(unit, shield.reflect * shield.mirror_pct);
          shield.reflect = 0;
          mirrorNext = now + 2;
        }

        const mobiles = enemies.filter((e) => e.mobile);
        const jumpAway = () => {
          awayUntil = now + returnTime();
          incoming = [];
          if (bond) bond.until = -1;
        };
        if (destiny && !away && mobiles.length && now >= destiny.ready) {
          if (destiny.fireAt === null) destiny.fireAt = now + destiny.prep;
          else if (now >= destiny.fireAt) {
            for (const unit of mobiles.filter((e) => e.distance <= destiny.radius + 400)) damageEnemy(unit, destiny.damage);
            jumpAway();
            destiny.ready = again("Destiny", now, destiny.delay);
            destiny.fireAt = null;
          }
        }
        if (teleport && !away && enemies.length && hp < maxHp * escapeHull && now >= teleport.ready) {
          if (teleport.fireAt === null) teleport.fireAt = now + teleport.prep;
          else if (now >= teleport.fireAt) {
            jumpAway();
            teleport.ready = again("Teleport", now, teleport.delay);
            teleport.fireAt = null;
          }
        }
        // Leap needs one of the Battleship's drones that is firing, and turrets do not count.
        const firing = drones.some((d) => d.active && d.dps && !d.turret);
        if (leap && !away && firing && enemies.length && now >= leap.ready) {
          if (leap.fireAt === null) leap.fireAt = now + leap.prep;
          else if (now >= leap.fireAt) {
            const hits = mobiles.concat(target !== null && !target.mobile ? [target] : []);
            for (const unit of hits) damageEnemy(unit, leap.damage);
            leap.ready = again("Leap", now, leap.delay);
            leap.fireAt = null;
          }
        }
        if (bond && bond.unit !== null && now >= bond.until && "bondSaved" in bond.unit) {
          bond.unit.distance = bond.unit.bondSaved;
          Reflect.deleteProperty(bond.unit, "bondSaved");
        }
        if (bond && !away && now >= bond.ready) {
          const reachable = mobiles.filter((e) => e.range < rangeNow && !e.station);
          if (reachable.length) {
            bond.unit = maxBy(reachable, threat);
            bond.unit.bondSaved = bond.unit.distance;
            bond.unit.distance = rangeNow;
            bond.until = now + bond.duration;
            bond.ready = again("Bond", now, bond.delay);
          }
        }
        const barrierOn = inWindow(barrier);

        const empOn = empActive();
        const busy = Math.min(weapon.beams, candidates.length);
        const suspendOn = suspendActive();
        const nonTurret = drones.filter((d) => d.active && !d.turret).length;
        let single = 0;
        for (const unit of enemies) {
          if (!firesAtYou(unit)) continue;
          if (unit.engaged === undefined) unit.engaged = now;
          const [factor, unitMult] = fireFactors(unit, empOn, suspendOn, ampOn);
          for (const w of unit.weapons) {
            if (w.kind === "projectile") {
              if (now >= w.next) {
                const travel = w.speed ? unit.distance / w.speed : 0;
                const blocked = barrierOn && !w.ignore_barrier;
                if (!blocked && !shotDown(unit.distance, w.speed, w.hp, now + travel, busy, mult)) incoming.push([now + travel, w.damage * factor * unitMult, w.area ?? true]);
                w.next = now + w.interval;
              }
            } else if (w.kind === "ramp") {
              // A multi-beam laser stays uncharged while the Battleship is its only target.
              if ((w.beams || 1) > 1 && !dronesOut) w.ramp_from = now;
              if (w.ramp_from === undefined) w.ramp_from = unit.engaged;
              single += rampDps(w.stages, w.times, now - w.ramp_from) * factor * unitMult * step;
            } else {
              const extra = w.add ? Math.min(nonTurret, w.cap ?? 8) : 0;
              single += (w.dps + (w.add || 0) * extra) * factor * unitMult * step;
            }
          }
        }
        if (!away && nextStageAt === null) {
          for (const gun of guns) {
            if (now >= gun.next) {
              const impact = now + gun.distance / gun.speed;
              const blocked = barrierOn && !gun.ignore_barrier;
              const aimed = now < gun.until && !gun.busy.some(([start, end]) => start <= now && now < end);
              if (aimed && !blocked && !shotDown(gun.distance, gun.speed, gun.hp, impact, busy, mult)) incoming.push([impact, gun.damage, gun.area]);
              gun.next = now + gun.interval;
            }
          }
        }
        // Enemies keep their target; only a taunting drone (the Decoy) makes them re-pick, so it draws their direct
        // fire until it is shot down. A drone shot down stops counting as a target, and heals its combat amount if any.
        for (const drone of drones) {
          if (single > 0 && drone.active && drone.taunts && drone.hp > 0) {
            const soaked = Math.min(drone.hp_left, single);
            drone.hp_left -= soaked;
            single -= soaked;
            if (drone.hp_left <= 0) {
              drone.active = false;
              drone.until = -1;
              hp = Math.min(maxHp, hp + drone.combat_heal);
            }
          }
        }
        if (single > 0) hurt(single, false);

        const dead = enemies.filter((e) => e.hp <= 0);
        if (dead.length) {
          enemies = enemies.filter((e) => e.hp > 0);
          for (const unit of dead) {
            if (unit.hunted) huntedLog.push([stageIndex, now]);
            if (unit.blast && !away && unit.skimFrom === undefined && position(unit) <= unit.blast[1]) hurt(unit.blast[0], true);
            for (const key of unit.spawns) enemies.push(placed(fromShip(key), unit.distance));
          }
        }
        for (const unit of enemies.slice()) {
          const period = unit.period;
          if (period && now >= period.next) {
            for (let i = 0; i < period.count; i += 1) enemies.push(placed(fromShip(period.key), unit.distance));
            period.next = now + period.every;
          }
        }
        if (enemies.some((e) => (e.leaveAt ?? Infinity) <= now)) enemies = enemies.filter((e) => (e.leaveAt ?? Infinity) > now);
        for (const unit of enemies) {
          if (!unit.blast) continue;
          if (!unit.marks) unit.marks = [];
          unit.marks.push([now, unit.hp]);
          while (now - unit.marks[0][0] > 2) unit.marks.shift();
        }
        const nextLeg = totalStages - stages.length;
        if (teleFinish && teleport && finishAt === null && stages.length && !away && teleport.fireAt === null && now >= teleport.ready
            && enemies.length === 1 && enemies[0].blast && (nextLeg >= legs.length || reaches(nextLeg))) {
          const [firstTime, firstHp] = enemies[0].marks[0];
          const rate = now > firstTime ? (firstHp - enemies[0].hp) / (now - firstTime) : 0;
          if (rate > 0 && enemies[0].hp / rate <= teleport.prep) {
            finishAt = now + teleport.prep;
            teleport.ready = again("Teleport", now, teleport.delay);
          }
        }
        if (vengeance) {
          if (hp <= vengeance.threshold && vengeance.armedAt === null && now >= vengeance.ready) vengeance.armedAt = now;
          if (vengeance.armedAt !== null && now - vengeance.armedAt >= vengeance.prep) {
            for (const unit of enemies.filter((e) => e.mobile || e.distance <= vengeance.radius)) damageEnemy(unit, vengeance.damage);
            vengeance.armedAt = null;
            vengeance.ready = again("Vengeance", now, vengeance.delay);
          }
        }
        if (hp <= 0) return done({ won: false, seconds: now, hull: 0 });
        if (retreatAt && enemies.length && hp < maxHp * retreatAt) return done({ won: false, retreated: true, seconds: now, hull: hp });
        if (enemies.some((e) => e.deadline != null && now >= e.deadline)) return done({ won: false, seconds: now, hull: hp });
        // A Quantum attack is won once its base is destroyed, whatever else is still in the sector.
        if (basesOnly && nextStageAt === null && !stages.length && !enemies.some((e) => e.station)) return done({ won: true, seconds: now, hull: hp });
        if (!enemies.length && nextStageAt === null) {
          if (stageLog.length) stageLog[stageLog.length - 1][1] = now;
          if (!stages.length) return done({ won: true, seconds: now, hull: hp });
          if (finishAt !== null) {
            nextStageAt = finishAt;
            finishAt = null;
          } else {
            const index = totalStages - stages.length;
            nextStageAt = depart(index, canJump(index));
          }
          guns = [];
        }
        if (finishAt !== null && now >= finishAt) {
          // The jump goes ahead; anything still alive is left behind, as with an escape, and you fly back to it.
          if (enemies.length) jumpAway();
          finishAt = null;
        }
        now += step;
      }
      return done({ won: survive, seconds: now, hull: hp });
    }

    // One rung of the ladder as a fight scenario. With `rng`, the parts the game leaves to chance are drawn from it;
    // without, they take the fixed values the loadout pages use (red_scenario_extras in build_site.py).
    function scenario(index, options) {
      const rung = data.rungs[index];
      const rng = options && options.rng;
      const survive = options && options.survive;
      const pick = (items) => items[Math.floor(rng() * items.length)];
      const between = (low, high) => (rng ? low + Math.floor(rng() * (high - low + 1)) : low);
      let result;
      if (rung.maps) {
        const tactic = (options && options.tactic) || "hunt";
        const ships = Math.min((options && options.ships) || rung.shipLimit, rung.shipLimit);
        const starMap = rng ? pick(rung.maps) : rung.maps[0];
        const leaves = Array.from({ length: rung.destroyer.count }, () => (rng ? C.reinforceMin + rng() * (C.reinforceMax - C.reinforceMin) : C.reinforceMin));
        const interval = rung.bomber.max ? gunProfile(rung.bomber.key).interval : 0;
        result = { ...redRun(rung, starMap, ships, tactic, leaves, () => (rng ? rng() * interval : 0)), cap: rung.cap };
      } else if (rung.groups) {
        const tactic = (options && options.tactic) || "hunt";
        const groups = Array.from({ length: rung.sectors }, () => (rng ? pick(rung.groups) : rung.groups[0]).ships);
        const d = rung.destroyer;
        const ic = rung.interceptor;
        const b = rung.bomber;
        const interval = b.max ? gunProfile(b.key).interval : 0;
        const stageVisitors = groups.map(() => []);
        for (let i = 0; i < Math.min(d.count, rung.sectors); i += 1) {
          const leave = rng ? C.reinforceMin + rng() * (C.reinforceMax - C.reinforceMin) : C.reinforceMin;
          const at = leave + C.depart + between(rung.hexes[0], rung.hexes[1]) * rung.hexDistance / d.speed;
          stageVisitors[i].push({ key: d.key, at, stay: null, deadline: at + d.destroyTime });
        }
        for (let n = 0; n < ic.count; n += 1) stageVisitors[rng ? Math.floor(rng() * rung.sectors) : 0].push({ key: ic.key, at: 0, stay: ic.stay, deadline: null });
        const stages = [];
        const legs = [];
        const visitors = [];
        const artillery = [];
        let hunting = false;
        groups.forEach((guards, i) => {
          const hexes = between(rung.hexes[0], rung.hexes[1]);
          const bombers = between(b.min, b.max);
          if (tactic === "hunt" && bombers > 0) {
            hunting = true;
            stages.push(Array.from({ length: bombers }, () => ({ hunt: b.key })));
            legs.push((hexes - 1) * rung.hexDistance);
            visitors.push([]);
            artillery.push([]);
            stages.push(guards);
            legs.push(rung.hexDistance);
          } else {
            stages.push(guards);
            legs.push(hexes * rung.hexDistance);
          }
          visitors.push(stageVisitors[i]);
          artillery.push(tactic === "stand" ? Array.from({ length: bombers }, () => ({ key: b.key, offset: rng ? rng() * interval : 0 })) : []);
        });
        result = { stages, legs, hex: rung.hexDistance, visitors, artillery, cap: rung.cap, save_modules: hunting, hunt_from: rung.edge, teleport_travel: true };
      } else if (rung.opponent) {
        result = { stages: [[{ opponent: rung.opponent, start: rng ? rng() * 2 : 0 }]], arrivals: [], cap: rung.cap };
      } else {
        result = { stages: rung.stages, arrivals: [], cap: rung.cap, legs: [rung.hexDistance], hex: rung.hexDistance };
      }
      result.singleUse = !!rung.singleUse;
      if (options && options.drones) result.drones = options.drones;
      if (options && options.escapeHull) result.escape_hull = options.escapeHull;
      if (options && options.control) result.control = options.control;
      if (options && options.hurtAt) result.hurt_at = options.hurtAt;
      if (rung.objectiveBases) result.objective_bases = true;
      if (options && options.escort) result.escort = true;
      if (options && options.retreatAt) result.retreat_at = options.retreatAt;
      if (options && options.destroyers) result.destroyers = options.destroyers;
      if (options && options.teleFinish !== undefined) result.tele_finish = options.teleFinish;
      if (options && options.teleportTravel !== undefined) result.teleport_travel = options.teleportTravel;
      if (rng) {
        result.pulsePhase = rng();
        result.standoff_roll = rng();
        result.orbit_phase = rng();
      }
      if (options && options.standoffRoll !== undefined) result.standoff_roll = options.standoffRoll;
      if (options && options.orbitPhase !== undefined) result.orbit_phase = options.orbitPhase;
      if (survive) {
        result.cap = C.survival;
        result.survive = true;
      }
      return result;
    }

    const loadoutKey = (l) => [l.weapon, l.shield || "", [...(l.supports || [])].sort().join("+"), [...(l.drones || [])].sort().join("+"),
      Object.entries(l.quantum || {}).filter(([, c]) => c).map(([k, c]) => `${k}:${c[0]}${c[1]}`).sort().join("+")].join("|");

    // Greedy search, as best_loadout() in build_site.py: the best weapon and shield pairs first, then combat modules
    // and drones one slot at a time. `owned(key)` limits it to modules the player has.
    function bestLoadout(ctx, scen, options) {
      const opts = options || {};
      const score = opts.score || fightScore;
      const keep = opts.keep || 2;
      const exclude = opts.exclude || [];
      const slots = data.battleship.slots[ctx.bs - 1];
      const ok = (k) => (opts.owned ? opts.owned(k) : true) && !exclude.includes(k);
      // opts.quantumChoices(key) lists the [kind, level] upgrades the player could run on that module.
      const choicesFor = (k) => {
        const choices = opts.quantumChoices ? opts.quantumChoices(k) : [];
        return choices.length ? choices : [null];
      };
      const withQuantum = (quantum, key, choice) => (choice ? { ...quantum, [key]: choice } : quantum);
      const weapons = data.slots.Weapon.filter((w) => w !== "WeakBattery" && ok(w)).concat(["WeakBattery"]);
      const shields = slots.Shield ? data.slots.Shield.filter(ok) : [];
      const supports = data.slots.Support.filter(ok);
      const drones = data.slots.Drone.filter(ok);
      const cache = new Map();
      const run = (loadout) => {
        const key = loadoutKey(loadout);
        if (!cache.has(key)) cache.set(key, fight(ctx, loadout, scen));
        return cache.get(key);
      };
      const pairs = [];
      for (const weapon of weapons) {
        for (const weaponChoice of choicesFor(weapon)) {
          for (const shield of shields.length ? shields : [null]) {
            for (const shieldChoice of shield ? choicesFor(shield) : [null]) {
              const loadout = { weapon, shield, supports: [], drones: [], quantum: withQuantum(withQuantum({}, weapon, weaponChoice), shield, shieldChoice) };
              pairs.push({ score: score(run(loadout)), loadout });
            }
          }
        }
      }
      pairs.sort((a, b) => compareTuples(b.score, a.score));
      let best = null;
      for (const pair of pairs.slice(0, keep)) {
        let loadout = pair.loadout;
        for (const [slotName, pool, count] of [["supports", supports, slots.Support || 0], ["drones", drones, slots.Drone || 0]]) {
          for (let i = 0; i < count; i += 1) {
            const options2 = pool.filter((m) => !loadout[slotName].includes(m)).flatMap((m) => choicesFor(m).map((choice) => ({ m, choice })));
            if (!options2.length) break;
            const extend = (o) => ({ ...loadout, [slotName]: loadout[slotName].concat([o.m]), quantum: withQuantum(loadout.quantum, o.m, o.choice) });
            const trial = maxBy(options2, (o) => score(run(extend(o))));
            loadout = extend(trial);
          }
        }
        const result = run(loadout);
        if (best === null || compareTuples(score(result), score(best.result)) > 0) best = { loadout, result };
      }
      for (const seed of opts.seeds || []) {
        const result = run(seed);
        if (compareTuples(score(result), score(best.result)) >= 0) best = { loadout: seed, result };
      }
      return { loadout: best.loadout, result: best.result, fights: cache.size };
    }

    return {
      data, fight, scenario, bestLoadout, profile, loadoutKey,
      fightScore, survivalScore: (r) => survivalScore(r, C.survival),
      rng: mulberry32,
    };
  }

  const api = { create, mulberry32, compareTuples };
  if (typeof module !== "undefined" && module.exports) module.exports = api;
  else root.SimEngine = api;
})(typeof window !== "undefined" ? window : globalThis);
