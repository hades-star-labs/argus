"use strict";

// The simulator's server for the bundle on a PHP host that keeps nothing between requests: a
// stand-in for sim_serve.py's recorded flare-up, kept in the page, which sim.js calls where it would call sim_serve.py
// (its "api"). It mirrors sim_serve.py's apply_flare, takeover_tick, flare_horizon and Recording.locate, so change the two
// together. A takeover run is a chain of requests to window.SIM_ENDPOINT (sim.php), each running the harness once in
// its stateless mode (harness Stateless.cs) for a stretch of the star: the first takes over from the capture's pack, and
// each one after goes on from the save the one before returned. A change to the orders goes on from the latest save
// before the change; a change to the takeover or the setup starts a new chain. The page keeps the saves, the replay
// stitched from each request's stretch and the orders; the setup and orders also go in the browser's storage, so a
// reload keeps them and works the run out again.
window.simStateless = (() => {
  const TICKS = 20;
  // Replay frames are this many ticks apart; a takeover starts on one (sim_serve.py FRAME_TICKS).
  const FRAME_TICKS = 5;
  // How a run is worked out after a change: first FIRST_STRETCH_SECONDS of game past the change, so its effect shows
  // within a request's fixed cost (the harness starting, about 2 s); then requests of at most each budget in turn, in
  // seconds of computing, the last repeating. Each request costs that fixed time again, so later ones are long. The
  // host stops a request at 120 s (PHP max_execution_time).
  const FIRST_STRETCH_SECONDS = 30;
  const BUDGETS_SECONDS = [8, 6, 30];
  const STORE = "hades-sim-stateless";
  const endpoint = window.SIM_ENDPOINT || "sim.php";

  const local = {
    options: null,
    loading: null,
    setup: null,
    orders: [],
    takeovers: [],
    stash: {},
    change: null,
    // Each recorded visit's place on the recording's clock (serve.py join_visits), from the recording.
    places: null,
    run: null,
    count: 0,
  };

  const getJson = (path) => fetch(path).then((response) => {
    if (!response.ok) {
      throw new Error(`${path}: ${response.status}`);
    }
    return response.json();
  });

  function remember() {
    try {
      localStorage.setItem(STORE, JSON.stringify({ setup: local.setup, orders: local.orders, takeovers: local.takeovers, stash: local.stash }));
    } catch (error) {
      // Storage is a convenience: without it a reload starts from the recording.
    }
  }

  function recalled() {
    try {
      return JSON.parse(localStorage.getItem(STORE) || "null");
    } catch (error) {
      return null;
    }
  }

  function ready() {
    local.loading ??= getJson("options.json").then((options) => {
      local.options = options;
      const kept = recalled();
      local.setup = kept?.setup?.star === "flare" ? kept.setup : options.defaultSetup;
      local.orders = kept?.setup?.star === "flare" ? kept.orders || [] : [];
      local.takeovers = kept?.setup?.star === "flare" ? kept.takeovers || [] : [];
      local.stash = kept?.stash || {};
    });
    return local.loading;
  }

  // ---------- the flare-up's clock (sim_serve.py) ----------

  function takeoverTick(orders, takeovers) {
    const ticks = orders.map((order) => order.tick).concat(takeovers.map((entry) => entry.tick));
    return ticks.length ? Math.floor(Math.min(...ticks) / FRAME_TICKS) * FRAME_TICKS : null;
  }

  // The pack folder, visit and seconds into it holding a moment of the recording, or null.
  function locate(seconds) {
    const packs = local.options.packs || {};
    const place = (local.places || []).find((entry) => entry.start <= seconds && seconds <= entry.end && packs[entry.session]);
    return place ? { pack: packs[place.session], visit: place.number, seconds: Math.round((seconds - place.shift) * 1000) / 1000 } : null;
  }

  function changeTick(oldOrders, orders, oldTakeovers, takeovers) {
    const ticks = [];
    const before = new Map(oldOrders.map((order) => [order.id, order]));
    const after = new Map(orders.map((order) => [order.id, order]));
    for (const id of new Set([...before.keys(), ...after.keys()])) {
      if (JSON.stringify(before.get(id)) !== JSON.stringify(after.get(id))) {
        ticks.push(...[before.get(id), after.get(id)].filter(Boolean).map((order) => order.tick));
      }
    }
    const beforeShips = new Map(oldTakeovers.map((entry) => [entry.ship, entry.tick]));
    const afterShips = new Map(takeovers.map((entry) => [entry.ship, entry.tick]));
    for (const ship of new Set([...beforeShips.keys(), ...afterShips.keys()])) {
      if (beforeShips.get(ship) !== afterShips.get(ship)) {
        ticks.push(...[beforeShips.get(ship), afterShips.get(ship)].filter((tick) => tick != null));
      }
    }
    return ticks.length ? Math.min(...ticks) : null;
  }

  // Orders on the recording's clock moved onto the run's, which starts at the takeover.
  const shifted = (orders, offset) => orders.map((order) => ({ ...order, tick: Math.max(1, order.tick - offset) }));

  // The run's end on its own clock: the flare-up's time past your last order, or past the takeover.
  const horizonOf = (orders) => Math.max(0, ...orders.map((order) => order.tick)) + (local.options.flareAfterLast ?? 600) * TICKS;

  // ---------- a run: a chain of requests ----------

  function newRun(offset, place) {
    local.count += 1;
    const setup = local.setup;
    const run = {
      number: local.count,
      offset,
      args: {
        pack: place.pack, visit: place.visit, seconds: place.seconds, seed: setup.seed, bs: setup.bs, fixes: setup.fixes,
        bases: setup.bases || {}, loadout: setup.loadout || [], spawnLoadout: setup.spawnLoadout || [], shipLoadouts: setup.shipLoadouts || {}, othersRecorded: Boolean(setup.othersRecorded),
      },
      setupKey: JSON.stringify(setup),
      state: "starting",
      error: null,
      log: [],
      // Each request's stretch: the tick it started from, its replay, and the tick past which its replay is cut.
      chunks: [],
      saves: [],
      carry: null,
      results: {},
      ships: [],
      gate: null,
      base: null,
      baseDown: null,
      frames: 0,
      version: 0,
      resumed: null,
      generation: 0,
      controller: null,
      stitched: null,
    };
    setOrders(run);
    return run;
  }

  function setOrders(run) {
    run.orders = shifted(local.orders, run.offset);
    run.horizon = horizonOf(run.orders);
  }

  function stop(run) {
    run.generation += 1;
    run.controller?.abort();
    run.state = "stopped";
  }

  function fail(run, reason) {
    run.state = "failed";
    run.error = reason;
  }

  // Goes on from the latest save before this tick of the run's clock, with the orders as they are now.
  function rewind(run, tick) {
    run.generation += 1;
    run.controller?.abort();
    run.saves = run.saves.filter((save) => save.tick < tick);
    const base = run.saves[run.saves.length - 1];
    const kept = base ? base.tick : 0;
    run.chunks = run.chunks.filter((chunk) => chunk.from < kept);
    if (run.chunks.length) {
      const last = run.chunks[run.chunks.length - 1];
      last.until = Math.min(last.until ?? Infinity, kept);
    }
    setOrders(run);
    const ticks = new Map(run.orders.map((order) => [order.id, order.tick]));
    run.results = Object.fromEntries(Object.entries(run.results).filter(([id]) => (ticks.get(id) ?? kept + 1) <= kept));
    run.frames = kept / TICKS;
    run.resumed = base ? kept / TICKS : null;
    run.stitched = null;
    run.error = null;
    run.state = base ? "running" : "starting";
    compute(run, tick);
  }

  // Works the run out from its latest save; change is the tick on the run's clock the change is at (0 for a new run).
  async function compute(run, change = 0) {
    const generation = ++run.generation;
    let count = 0;
    while (run.generation === generation) {
      const base = run.saves[run.saves.length - 1];
      const from = base ? base.tick : 0;
      if (base && from >= run.horizon) {
        run.state = "paused";
        return;
      }
      const request = {
        orders: run.orders,
        horizon: count === 0 ? Math.min(run.horizon, Math.max(from, change) + FIRST_STRETCH_SECONDS * TICKS) : run.horizon,
        from,
        budget: BUDGETS_SECONDS[Math.min(count, BUDGETS_SECONDS.length - 1)],
        ...(base ? { save: base.save, subtick: base.subtick, carry: run.carry } : {}),
      };
      count += 1;
      run.controller = new AbortController();
      let answer;
      try {
        const response = await fetch(endpoint, {
          method: "POST",
          headers: { "Content-Type": "application/json" },
          body: JSON.stringify({ run: run.args, request }),
          signal: run.controller.signal,
        });
        const text = await response.text();
        try {
          answer = JSON.parse(text);
        } catch (error) {
          throw new Error(`${response.status} ${text.replace(/<[^>]*>/g, " ").replace(/\s+/g, " ").trim().slice(0, 200)}`);
        }
      } catch (error) {
        if (run.generation === generation) {
          fail(run, `the simulator's server did not answer: ${error.message}`);
        }
        return;
      }
      if (run.generation !== generation) {
        return;
      }
      run.log = String(answer.log || "").split("\n").slice(-60);
      const result = answer.result;
      if (answer.error || !result || result.error) {
        fail(run, answer.error || result?.error || `the harness stopped (exit ${answer.exit})`);
        return;
      }
      take(run, from, result);
    }
  }

  function take(run, from, result) {
    run.chunks.push({ from, raw: result.replay, until: null });
    run.saves.push(...result.saves);
    run.carry = result.carry;
    run.ships = result.ships;
    for (const entry of result.results) {
      run.results[entry.id] = { state: entry.state, at: entry.at, reason: entry.reason };
    }
    run.gate = result.gate ?? run.gate;
    run.base = result.base ?? run.base;
    run.baseDown ??= result.baseDown;
    run.frames = result.tick / TICKS;
    run.version += 1;
    run.stitched = null;
    run.state = result.tick >= run.horizon ? "paused" : result.stopped === "ended" ? "done" : "running";
    // The page shows it now rather than at its next poll (sim.js).
    window.dispatchEvent(new Event("sim-state"));
  }

  // ---------- the run's replay, stitched from its requests' stretches ----------

  const at3 = (value) => Math.round(value * 1000) / 1000;

  // One replay on the run's clock from each request's: times moved by where the stretch starts, player numbers made the
  // first stretch's (by name; "You" and Cerberus by kind), the frame each stretch repeats from the one before dropped,
  // and every object kept with when it appeared and went.
  function stitch(run) {
    if (run.stitched) {
      return run.stitched;
    }
    let merged = null;
    const statics = new Map();
    const spawners = new Map();
    for (const [index, chunk] of run.chunks.entries()) {
      const raw = chunk.raw;
      const start = chunk.from / TICKS;
      const until = chunk.until == null ? Infinity : chunk.until / TICKS;
      const shift = (value) => (value == null ? value : at3(value + start));
      if (!merged) {
        merged = { ...raw, players: [], ships: {}, frames: [], events: [], hiddenSectors: [], flareup: null, supernova: null, rocketPaths: {} };
      }
      const numbers = raw.players.map((player) => {
        let number = merged.players.findIndex((other) => other.kind === player.kind && (player.kind === "me" || player.kind === "cerberus" || other.name === player.name));
        if (number < 0) {
          number = merged.players.length;
          merged.players.push(player);
        }
        return number;
      });
      const owner = (value) => (value == null ? value : numbers[value]);
      const lastT = merged.frames.length ? merged.frames[merged.frames.length - 1].t : -Infinity;
      for (const frame of raw.frames) {
        const t = shift(frame.t);
        if (t > lastT && t <= until) {
          merged.frames.push({ ...frame, t, rockets: (frame.rockets || []).map((rocket) => { const copy = rocket.slice(); copy[4] = owner(copy[4]); return copy; }) });
        }
      }
      for (const event of raw.events) {
        const t = shift(event.t);
        if (t > lastT && t <= until) {
          merged.events.push({ ...event, t, ...(event.owner != null ? { owner: owner(event.owner) } : {}), ...(event.by != null ? { by: owner(event.by) } : {}) });
        }
      }
      for (const [id, info] of Object.entries(raw.ships)) {
        merged.ships[id] = { ...info, owner: owner(info.owner) };
      }
      const present = new Set();
      for (const item of raw.statics) {
        const appeared = shift(item.appeared);
        if (appeared != null && appeared > until) {
          continue;
        }
        const gone = item.gone != null && shift(item.gone) <= until ? shift(item.gone) : null;
        const known = statics.get(item.id);
        present.add(item.id);
        statics.set(item.id, {
          ...item,
          vulnerableTo: owner(item.vulnerableTo),
          member: owner(item.member),
          appeared: known ? known.appeared : appeared ?? (index === 0 ? null : start),
          gone,
        });
      }
      if (index > 0) {
        for (const item of statics.values()) {
          if (!present.has(item.id) && item.gone == null) {
            item.gone = start;
          }
        }
        for (const span of merged.hiddenSectors) {
          span[3] ??= start;
        }
      }
      for (const spawner of raw.spawners || []) {
        const appeared = shift(spawner.appeared);
        if (appeared > until) {
          continue;
        }
        const gone = spawner.gone != null && shift(spawner.gone) <= until ? shift(spawner.gone) : null;
        const known = spawners.get(spawner.id);
        spawners.set(spawner.id, { ...spawner, appeared: known ? known.appeared : appeared, spawnsAt: shift(spawner.spawnsAt), gone });
      }
      for (const [id, path] of Object.entries(raw.rocketPaths || {})) {
        const to = path.to.map(([t, x, y]) => [shift(t), x, y]).filter(([t]) => t <= until);
        if (to.length) {
          const known = (merged.rocketPaths[id] ||= { area: path.area, to: [] });
          known.to.push(...to.filter(([t, x, y]) => !known.to.length || known.to[known.to.length - 1][1] !== x || known.to[known.to.length - 1][2] !== y));
        }
      }
      for (const [q, r, from, to] of raw.hiddenSectors || []) {
        if (shift(from) <= until) {
          merged.hiddenSectors.push([q, r, shift(from), to == null || shift(to) > until ? null : shift(to)]);
        }
      }
      if (raw.flareup && !merged.flareup) {
        merged.flareup = [shift(raw.flareup[0]), shift(raw.flareup[1])];
      }
      if (raw.supernova != null && merged.supernova == null && shift(raw.supernova) <= until) {
        merged.supernova = shift(raw.supernova);
      }
    }
    if (merged) {
      merged.statics = [...statics.values()];
      merged.spawners = [...spawners.values()];
    }
    run.stitched = merged;
    return merged;
  }

  // ---------- what sim.js asks for ----------

  function report(run) {
    if (!run) {
      return null;
    }
    return {
      number: run.number, state: run.state, clock: run.frames, frames: run.frames, version: run.version, ships: run.ships, fits: [],
      results: run.results, takeovers: { 1: "0:00" }, result: null, baseDown: run.baseDown, gate: run.gate, base: run.base,
      resumed: run.resumed, takeover: run.offset / TICKS, error: run.error, log: run.log,
    };
  }

  async function state() {
    await ready();
    return {
      setup: local.setup, orders: local.orders, takeovers: local.takeovers, stash: local.stash, change: local.change,
      recording: { state: local.places ? "ready" : "loading", error: null }, run: report(local.run),
    };
  }

  // sim_serve.py apply_flare: no run until a takeover; a new run when the takeover or the setup changes, else the run
  // going picks up from its latest save before the change.
  function applyFlare() {
    const tick = takeoverTick(local.orders, local.takeovers);
    const run = local.run;
    if (tick == null) {
      if (run) {
        stop(run);
      }
      local.run = null;
      local.change = null;
      return null;
    }
    if (!local.places) {
      return "the recording is not loaded yet";
    }
    const place = locate(tick / TICKS);
    if (!place) {
      return `nothing was recorded at ${(tick / TICKS).toFixed(1)} s, so there is no star to take over there`;
    }
    const same = run && run.setupKey === JSON.stringify(local.setup) && run.offset === tick && run.state !== "failed";
    if (same) {
      const change = changeTick(local.applied.orders, local.orders, local.applied.takeovers, local.takeovers);
      if (change == null) {
        return null;
      }
      local.change = change / TICKS;
      rewind(run, Math.max(1, change - run.offset));
      return null;
    }
    if (run) {
      stop(run);
    }
    local.change = tick / TICKS;
    local.run = newRun(tick, place);
    compute(local.run);
    return null;
  }

  async function apply(body) {
    await ready();
    const setup = body.setup || local.setup;
    if (setup.star !== "flare") {
      return { error: "only the recorded flare-up plays here" };
    }
    local.applied = { orders: local.orders, takeovers: local.takeovers };
    local.setup = JSON.parse(JSON.stringify(setup));
    local.orders = (body.orders || []).map((order) => ({
      id: String(order.id), tick: Math.trunc(order.tick), ship: Math.trunc(order.ship), kind: String(order.kind),
      ...(order.dock != null ? { dock: Math.trunc(order.dock) } : {}),
      ...(order.module ? { module: String(order.module) } : {}),
      ...(order.target ? { target: Math.trunc(order.target) } : {}),
      ...(order.shipId ? { shipId: Math.trunc(order.shipId) } : {}),
      ...(order.targetId ? { targetId: Math.trunc(order.targetId) } : {}),
    }));
    local.takeovers = (body.takeovers || []).map((entry) => ({ ship: Math.trunc(entry.ship), tick: Math.trunc(entry.tick) }));
    if (body.stash && typeof body.stash === "object") {
      local.stash = body.stash;
    }
    remember();
    const error = applyFlare();
    return error ? { error } : state();
  }

  // A gzip-compressed JSON file of the bundle. A host may send a .gz file marked as gzip-encoded, in which case the
  // browser has unpacked it already.
  async function gzipJson(path) {
    const response = await fetch(path);
    if (!response.ok) {
      throw new Error(`${path}: ${response.status}`);
    }
    const bytes = new Uint8Array(await response.arrayBuffer());
    return bytes[0] === 0x1f && bytes[1] === 0x8b
      ? new Response(new Blob([bytes]).stream().pipeThrough(new DecompressionStream("gzip"))).json()
      : JSON.parse(new TextDecoder().decode(bytes));
  }

  // The recording split as serve.py split_replay writes it: the index here, its parts as the page asks for them.
  async function recording() {
    await ready();
    let data;
    try {
      data = await gzipJson("recording/index.json.gz");
    } catch (error) {
      return { state: { state: "failed", error: error.message } };
    }
    local.places = data.visits || [];
    // Orders kept from an earlier visit to the page: work their run out again.
    local.applied = { orders: [], takeovers: [] };
    applyFlare();
    return { data };
  }

  return {
    options: async () => {
      await ready();
      return local.options;
    },
    art: () => getJson("art.json"),
    state,
    apply,
    extend: async () => {},
    recording,
    recordingPart: (file) => gzipJson(`recording/${file}`),
    replay: async () => (local.run && local.run.chunks.length ? stitch(local.run) : null),
  };
})();
