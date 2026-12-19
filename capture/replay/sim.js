"use strict";

// The simulator viewer: the replay viewer (viewer.js, loaded first, whose globals this uses) with the simulator on
// top, in the manner of the game's White Star time machine (TimeMachineHUD). The star runs from the start with the
// orders given here, each at the time on the time bar when it was given; the lab's scripted player flies a ship until
// its first order or its takeover. A change to the orders plays the star on from the change, or from 0:00 while the lab
// player still flies a ship there; a change to the setup starts it from 0:00 (sim_serve.py, harness Sim.cs). The
// replay reloads as the run writes it.
//
// Ships are numbered as the lab labels them (BS1, BS2, BS3). Sectors are named as players name them: column a to e
// from the left, row from the top of the map.
//
// The recorded flare-up works differently (sim_serve.py "flare"): the time bar is the recording, joined from its visits,
// and you watch what happened until you take your Battleship over. The run then starts at that moment and its replay is
// joined on after it (joinRun). The bar always spans the whole recording; a stretch the run has not computed yet shows
// "Simulating" over a dimmed map, and one that was never recorded shows "No data" until the takeover.

const TICKS = 20;
// The bundle's in-page stand-in is asked this often; sim_serve.py is long-polled instead (longPoll).
const POLL_MS = 600;
const LONG_POLL_RETRY_MS = 2000;
// The least time between two requests for the state. A computing run changes it with every line it reports (each
// second of game time), so a held request comes back at once; without this the page would ask hundreds of times a run.
const LONG_POLL_MIN_GAP_MS = 500;
// A newer replay of a run is fetched only when needed (replayNeeded): the local server rewrites the whole replay every
// 30 s of game while a run computes, mostly far ahead of what is watched. Near the end of what is loaded, it is fetched
// REPLAY_LEAD_SECONDS ahead of playback, or REPLAY_LEAD_WALL_SECONDS of watching at speed if that is more, so it
// arrives before playback gets there.
const REPLAY_LEAD_SECONDS = 30;
const REPLAY_LEAD_WALL_SECONDS = 15;
// The panels redrawn for the moment shown, and a run's horizon checked, while long polling.
const PANELS_MS = 1000;
const APPLY_DELAY_MS = 150;
// A run waits at its horizon; within EXTEND_WITHIN_SECONDS of the end of the time bar, or EXTEND_LEAD_WALL_SECONDS of
// playing at the current speed if that is more, the page asks for EXTEND_SECONDS more (sim_serve.py /api/extend), so the
// star never ends but at a supernova. A Dark Red Star run computes at about 40 times real time.
const EXTEND_WITHIN_SECONDS = 90;
const EXTEND_LEAD_WALL_SECONDS = 20;
const EXTEND_SECONDS = 300;
// World units round a dock's centre that a click picks it by, before the minimum on screen.
const DOCK_REACH = { Planet: 700, AsteroidField: 350, SpaceBuilding: 450, CerberusStation: 650 };
const DOCK_WORDS = { Planet: "planet", AsteroidField: "asteroid", SpaceBuilding: "stargate", CerberusStation: "Quantum Base" };
const SLOT_NAMES = { Weapon: "Weapon", Shield: "Shield", Support: "Support", Drone: "Drone", Trade: "Trade", Mining: "Mining" };
// The slot types a lab Battleship's fit is chosen from.
const BATTLESHIP_SLOTS = ["Weapon", "Shield", "Support", "Drone"];

const sim = {
  options: null,
  state: null,
  setup: null,
  orders: [],
  takeovers: [],
  // The run and replay version on screen.
  loaded: { number: 0, version: 0 },
  // A module waiting for its target: { ship, module, kind: "dock" | "ship", range }.
  picking: null,
  focus: null,
  // The replay as last loaded, and the change (seconds) the page is keeping it up to (holdUntil).
  raw: null,
  hold: null,
  applyTimer: null,
  polling: false,
  commandKey: "",
  nextId: 1,
  // Each star's orders and takeovers while another star is set up: a star's orders mean nothing on another star. The
  // server keeps them too (sim_serve.py "stash"), so they outlast a reload.
  ordersByStar: {},
  // The recorded flare-up: the recording as prepared once, whether it is loading, and the run's replay as last loaded.
  recording: null,
  recordingLoading: false,
  veil: null,
  // Whose loadout the setup form shows in the recorded flare-up: null for your Battleship, else another player's ship
  // by id; and the form's loadouts while it is open, applied when it is submitted.
  loadoutShip: null,
  draft: { loadout: [], shipLoadouts: {} },
  // An order given while playing: play on once what follows is worked out.
  resumeAfterChange: false,
};

const byId = (id) => document.getElementById(id);

const getJson = (path) => fetch(path).then((response) => response.json());
const postJson = (path, body) => fetch(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) }).then((response) => response.json());

// The simulator's server: sim_serve.py, or in the bundle for a PHP host the stand-in sim-stateless.js puts here.
const api = window.simStateless || {
  options: () => getJson("/api/options"),
  art: () => getJson("/art.json"),
  // With since (the revision last had), sim_serve.py holds the request until the state is worth sending, and with until
  // (seconds on the run's clock) until the run's frames reach it at the latest (state_after).
  state: (since, until) => getJson(since ? `/api/state?since=${encodeURIComponent(since)}${until != null ? `&until=${until}` : ""}` : "/api/state"),
  apply: (body) => postJson("/api/apply", body),
  extend: (to) => postJson("/api/extend", { to }),
  // { data } when the recording is ready (the split recording's index, or the whole recording from a server that has
  // no parts), else { state } with why it is not.
  recording: async () => {
    let response = await fetch("/recording/index.json");
    if (response.status === 404) {
      response = await fetch("/recording.json");
    }
    return response.ok ? { data: await response.json() } : { state: await response.json().catch(() => ({})) };
  },
  recordingPart: (file) => getJson(`/recording/${file.replace(/\.gz$/, "")}`),
  replay: async () => {
    const response = await fetch("/replay.json");
    return response.ok ? response.json() : null;
  },
};

// ---------- names ----------

// On the time bar's clock: a joined recording counts from its flare-up's start (clockAt).
function tickClock(tickValue) {
  return replay ? clockAt(tickValue / TICKS) : clock(tickValue / TICKS);
}

function sectorOf(x, y) {
  let best = null;
  for (const sector of replay.sectors) {
    const distance = Math.hypot(sector.x - x, sector.y - y);
    if (!best || distance < best.distance) {
      best = { sector, distance };
    }
  }
  return best?.sector;
}

function sectorName(sector) {
  if (!sector) {
    return "";
  }
  const column = replay.sectors.filter((other) => other.q === sector.q);
  const top = Math.max(...column.map((other) => other.r));
  const left = Math.min(...replay.sectors.map((other) => other.q));
  return `${String.fromCharCode(97 + sector.q - left)}${top - sector.r + 1}`;
}

function dockText(id) {
  const item = replay?.statics.find((entry) => entry.id === id);
  if (!item) {
    return `dock ${id}`;
  }
  if (item.kind === "SpaceBuilding") {
    const where = sectorName(sectorOf(item.x, item.y));
    if (item.name === "QSMemberGate") {
      return id === sim.state?.run?.gate ? `your gate in ${where}` : `member gate ${id} in ${where}`;
    }
    return item.name === "Stargate" ? "the stargate" : `${item.name || "building"} ${id} in ${where}`;
  }
  if (item.kind === "CerberusStation") {
    return "the Quantum Base";
  }
  return `${DOCK_WORDS[item.kind] || "dock"} ${id} in ${sectorName(sectorOf(item.x, item.y))}`;
}

// The game's module names are capitals in its text table (TELEPORT, MASS BATTERY); in a sentence they read better
// capitalised, keeping short ones (EMP) as they are.
function moduleTitleText(title) {
  return title.split(" ").map((word) => (word.length <= 3 ? word : word[0] + word.slice(1).toLowerCase())).join(" ");
}

function moduleTitle(name) {
  return moduleTitleText(art?.moduleNames[name] || name);
}

function orderText(order) {
  if (order.kind === "move") {
    return `Move to ${dockText(order.dock)}`;
  }
  if (order.kind === "cancel") {
    return "Cancel the route";
  }
  if (order.kind === "refresh") {
    return "Refresh at your gate";
  }
  if (order.kind === "depart") {
    return "Depart now";
  }
  const target = order.dock != null ? ` at ${dockText(order.dock)}` : order.targetId ? ` on ${shipLabel(order.targetId)}` : order.target ? ` on BS${order.target}` : "";
  return `${moduleTitle(order.module)}${target}`;
}

// ---------- ships ----------

function runShips() {
  return sim.state?.run?.ships || [];
}

// The number (1 for BS1) of one of your Battleships by its object id, else null.
function shipNumber(id) {
  const reported = runShips().find((ship) => ship.ship > 0 && ship.id === id);
  if (reported) {
    return reported.ship;
  }
  const info = replay?.ships[id];
  if (!info || info.drone || replay.players[info.owner]?.kind !== "me") {
    return null;
  }
  return Number(info.label) || 1;
}

function shipId(number) {
  if (recordedFlare() && !takenOverAt(playback.t)) {
    return recordedBattleship(playback.t);
  }
  return runShips().find((ship) => ship.ship === number)?.id ?? null;
}

function shipModules(number) {
  return runShips().find((ship) => ship.ship === number)?.modules || [];
}

function selectedNumber() {
  return selectedId == null ? null : shipNumber(selectedId);
}

// Who an order is for: one of your Battleships by number ({ ship: n }) or, in the recorded flare-up, another player's
// own ship by its object id ({ ship: 0, shipId }), which the harness flies as its owner (Sim.cs ShipId). Never a drone
// or a Cerberus ship. An order carries these fields, so an order is also a "who".
function whoFor(id) {
  if (id == null) {
    return null;
  }
  const number = shipNumber(id);
  if (number) {
    return { ship: number };
  }
  const info = replay?.ships[id];
  return recordedFlare() && info && !info.drone && replay.players[info.owner]?.kind === "player" ? { ship: 0, shipId: id } : null;
}

function selectedWho() {
  return whoFor(selectedId);
}

function sameWho(order, who) {
  return order.ship === who.ship && (who.ship !== 0 || order.shipId === who.shipId);
}

// BS1, or another player's ship by its kind and level ("Transport 6").
function whoShort(who) {
  return who.ship ? `BS${who.ship}` : shipLabel(who.shipId) || `ship ${who.shipId}`;
}

// As whoShort, with another player's ship's owner ("Transport 6 of Player 4").
function whoText(who) {
  const owner = who.ship ? null : replay?.players[replay.ships[who.shipId]?.owner]?.name;
  return owner ? `${whoShort(who)} of ${owner}` : whoShort(who);
}

function whoPilotText(who, t) {
  if (who.ship) {
    return pilotText(who.ship, t);
  }
  const at = sim.state?.run?.takeover;
  return at == null || t < at ? "Recorded" : `Flown by your orders since ${clockAt(at)}`;
}

// A ship's modules as the run reports them: which need a target, and what kind. Another player's ship the run does
// not report by this id (the flare-up's arrival builds every object anew) gets them as any ship in the run has them.
function whoModules(who) {
  if (who.ship) {
    return shipModules(who.ship);
  }
  const reported = runShips().find((ship) => ship.ship === 0 && ship.id === who.shipId);
  if (reported) {
    return reported.modules;
  }
  const byName = new Map(runShips().flatMap((ship) => ship.modules).map((module) => [module.name, module]));
  return (replay?.ships[who.shipId]?.modules || []).map((name) => byName.get(name)).filter(Boolean);
}

// The tick the scripted player hands a ship over: its takeover, else its first order.
function takeoverTick(number) {
  const ticks = sim.takeovers.filter((entry) => entry.ship === number).map((entry) => entry.tick)
    .concat(sim.orders.filter((order) => order.ship === number).map((order) => order.tick));
  return ticks.length ? Math.min(...ticks) : null;
}

// A Quantum Star: one Battleship, played by its rules. The recorded flare-up is one too.
function arena() {
  return sim.setup?.star === "quantum" || sim.setup?.star === "flare";
}

function recordedFlare() {
  return sim.setup?.star === "flare";
}

function pilotText(number, t) {
  if (recordedFlare()) {
    const at = sim.state?.run?.takeover;
    return at == null || t < at ? "Recorded" : `You since ${clockAt(at)}`;
  }
  if (arena()) {
    return "You";
  }
  const at = takeoverTick(number);
  if (at == null) {
    return "Lab player";
  }
  return t * TICKS < at ? `Lab player until ${tickClock(at)}` : `You since ${tickClock(at)}`;
}

// The second the ship is lost in this run, or null.
function lostAt(number) {
  const id = shipId(number);
  return id == null ? null : replay?.events.find((event) => event.kind === "lost" && event.ship === id)?.t ?? null;
}

// How the ship left, from a rebuilt recording's loss: "destroyed", "jumped out" or "expired"; "lost" when not said.
function lostHow(number) {
  const id = shipId(number);
  const how = id == null ? null : replay?.events.find((event) => event.kind === "lost" && event.ship === id)?.how;
  return how === "jumped" ? "jumped out" : how || "lost";
}

// ---------- orders ----------

function addOrder(order) {
  if (recordedFlare() && !takenOverAt(playback.t) && within(replay?.gaps || [], playback.t)) {
    setHint("Nothing was recorded here, so there is no star to take over. Pick a recorded moment.");
    return;
  }
  const tick = Math.max(1, Math.round(playback.t * TICKS));
  sim.orders.push({ id: `o${Date.now().toString(36)}${sim.nextId++}`, tick, ...order });
  sim.orders.sort((a, b) => a.tick - b.tick);
  // Playback stops at the order while what follows is worked out, and plays on once it is (resumeAfterChange).
  sim.resumeAfterChange = playback.playing;
  pause();
  scheduleApply(tick / TICKS);
  setHint(`${whoShort(order)}: ${orderText(order)} at ${tickClock(tick)}. Working out what follows.`);
  renderPanels();
}

function deleteOrder(id) {
  const order = sim.orders.find((entry) => entry.id === id);
  sim.orders = sim.orders.filter((entry) => entry.id !== id);
  if (order) {
    scheduleApply(order.tick / TICKS);
  }
  renderPanels();
}

function setTakeover(number, tick) {
  // Undoing your takeover in the recorded flare-up undoes one made for another player's loadout too (ship 0).
  sim.takeovers = sim.takeovers.filter((entry) => entry.ship !== number && !(tick == null && recordedFlare() && entry.ship === 0));
  if (tick != null) {
    sim.takeovers.push({ ship: number, tick });
  }
  scheduleApply(tick != null ? tick / TICKS : 0);
  renderPanels();
}

function scheduleApply(focus) {
  sim.focus = sim.focus == null ? focus : Math.min(sim.focus, focus);
  clearTimeout(sim.applyTimer);
  sim.applyTimer = setTimeout(applyNow, APPLY_DELAY_MS);
}

async function applyNow() {
  if (recordedFlare() && sim.recording) {
    sim.setup.spawnLoadout = spawnLoadout();
  }
  const body = { setup: sim.setup, orders: sim.orders, takeovers: sim.takeovers, stash: sim.ordersByStar, focus: sim.focus };
  sim.focus = null;
  const answer = await api.apply(body);
  if (answer.error) {
    setHint(`The simulator refused the setup: ${answer.error}`);
    return;
  }
  sim.state = answer;
  if (answer.change != null) {
    holdUntil(answer.change);
  }
  renderPanels();
}

// After a change to the orders the page keeps the replay it has up to the change, which the new run repeats exactly
// (the star is deterministic), and takes the new run's replay once it has been written past that point
// (sim_serve.py change_tick). Orders run after the frame of their tick is taken, so frames up to the change stand,
// and events from it on are the new run's.
function holdUntil(seconds) {
  sim.hold = sim.hold == null ? seconds : Math.min(sim.hold, seconds);
  sim.prepared = null;
  sim.sliceToken = (sim.sliceToken || 0) + 1;
  if (recordedFlare()) {
    showFlare();
    return;
  }
  if (!sim.raw) {
    return;
  }
  const kept = {
    ...sim.raw,
    frames: sim.raw.frames.filter((frame) => frame.t <= sim.hold),
    events: sim.raw.events.filter((event) => event.t < sim.hold),
    supernova: sim.raw.supernova != null && sim.raw.supernova <= sim.hold ? sim.raw.supernova : null,
  };
  if (kept.frames.length > 0) {
    showReplay(kept);
  }
}

// ---------- the map ----------

function dockAt(point) {
  const ratio = window.devicePixelRatio || 1;
  let best = null;
  for (const item of replay.statics) {
    if (item.kind === "Star" || (item.gone != null && playback.t >= item.gone) || (item.appeared != null && playback.t < item.appeared)
      || (item.name === "QSMemberGate" && item.member === null)) {
      continue;
    }
    const at = toScreen({ x: item.x, y: -item.y });
    const reach = Math.max(14 * ratio, (DOCK_REACH[item.kind] || 400) * view.scale);
    const distance = Math.hypot(at.x - point.x, at.y - point.y);
    if (distance <= reach && (!best || distance < best.distance)) {
      best = { item, at, reach, distance };
    }
  }
  return best;
}

// Called by viewer.js for a click on the map; true when the click gave an order or picked a target.
function simClick(point) {
  if (!replay) {
    return false;
  }
  if (sim.picking) {
    const picking = sim.picking;
    if (picking.kind === "dock") {
      const hit = dockAt(point);
      if (hit) {
        sim.picking = null;
        addOrder({ ...picking.who, kind: "module", module: picking.module, dock: hit.item.id });
      }
    } else {
      const hit = shipAt(point);
      const target = hit && whoFor(hit.ship.id);
      if (target) {
        sim.picking = null;
        addOrder({ ...picking.who, kind: "module", module: picking.module, ...(target.ship ? { target: target.ship } : { targetId: target.shipId }) });
      }
    }
    return true;
  }
  const who = selectedWho();
  // A click on a ship or a rocket selects it (viewer.js), whatever dock is under it.
  if (who && !shipAt(point) && !rocketAt(point)) {
    const hit = dockAt(point);
    if (hit) {
      addOrder({ ...who, kind: "move", dock: hit.item.id });
      return true;
    }
  }
  return false;
}

// Called by viewer.js at the end of each draw: the dock under the pointer, the reach of a module picking its target,
// and the selected ship's orders still ahead.
function simDraw(frame, ships, t) {
  const ratio = window.devicePixelRatio || 1;
  // Playing into the end of what is computed: play on once more is loaded (poll). In the recorded flare-up the bar runs
  // past what is computed, so playback waits at its edge.
  if (playback.playing && recordedFlare() && replay.computedEnd != null && t >= replay.computedEnd && replay.computedEnd < replay.duration) {
    pause();
    seek(replay.computedEnd);
    sim.playingToEnd = true;
  } else if (playback.playing) {
    sim.playingToEnd = replay.duration - t < 1;
  }
  updateVeil(t);
  const who = selectedWho();
  const selected = selectedId != null ? ships.get(selectedId) : null;
  if (sim.picking?.range && selected) {
    const at = toScreen(selected);
    context.save();
    context.strokeStyle = "rgba(255, 195, 92, 0.55)";
    context.setLineDash([8 * ratio, 6 * ratio]);
    context.lineWidth = 1.5 * ratio;
    context.beginPath();
    context.arc(at.x, at.y, sim.picking.range * view.scale, 0, Math.PI * 2);
    context.stroke();
    context.restore();
  }
  if (pointer && (sim.picking?.kind === "dock" || (who && !sim.picking)) && !shipAt(pointer)) {
    const hit = dockAt(pointer);
    if (hit) {
      context.save();
      context.strokeStyle = sim.picking ? "rgba(255, 195, 92, 0.9)" : "rgba(92, 200, 255, 0.9)";
      context.lineWidth = 2 * ratio;
      context.beginPath();
      context.arc(hit.at.x, hit.at.y, hit.reach, 0, Math.PI * 2);
      context.stroke();
      context.restore();
    }
  }
  if (who) {
    context.save();
    context.font = `${12 * ratio}px "Roboto Condensed", sans-serif`;
    context.textAlign = "center";
    for (const order of sim.orders) {
      if (!sameWho(order, who) || order.dock == null || order.tick / TICKS <= t) {
        continue;
      }
      const item = replay.statics.find((entry) => entry.id === order.dock);
      if (!item) {
        continue;
      }
      const at = toScreen({ x: item.x, y: -item.y });
      context.fillStyle = "rgba(255, 195, 92, 0.95)";
      context.fillText(`${whoShort(who)} ${tickClock(order.tick)}`, at.x, at.y - 18 * ratio);
    }
    context.restore();
  }
  renderCommand(frame, selected);
}

// ---------- the command bar ----------

function setHint(text, picking = false, refused = false) {
  const hint = byId("command-hint");
  hint.textContent = text;
  hint.classList.toggle("picking", picking);
  hint.classList.toggle("refused", refused);
  sim.hintSet = performance.now();
}

// An order the game refused, said once in the command bar where it was given: on a narrow screen the orders list,
// which also gives the reason, is on another tab.
// Refusals already there when the page opens are only listed.
function announceRefusals() {
  if (!sim.state?.run) {
    return;
  }
  const opening = !sim.announced;
  sim.announced ??= new Set();
  for (const order of sim.orders) {
    const result = sim.state?.run?.results?.[order.id];
    const key = `${order.id}:${result?.reason}`;
    if (result && result.state !== "ran" && !sim.announced.has(key)) {
      sim.announced.add(key);
      if (!opening) {
        setHint(`${whoShort(order)}: ${orderText(order)} refused at ${tickClock(order.tick)}: ${result.reason || "no reason given"}`, false, true);
      }
    }
  }
}

function renderCommand(frame, ship) {
  const box = byId("command");
  const who = selectedWho();
  if (!who || !replay || (ship && awaitingJumpHome(ship, replay.ships[selectedId]))) {
    box.hidden = true;
    sim.picking = null;
    sim.commandKey = "";
    return;
  }
  const number = who.ship;
  const running = frame.modules?.get(selectedId);
  const key = JSON.stringify([who, selectedId, frame.t, ship?.hp, ship?.shield, sim.picking, sim.orders.length, sim.takeovers, runShips().length, running ? [...running.entries()] : null]);
  if (key === sim.commandKey) {
    return;
  }
  sim.commandKey = key;
  box.hidden = false;
  const info = replay.ships[selectedId];
  const lost = number ? lostAt(number) : null;
  byId("command-ship").textContent = `${whoText(who)}${lost != null && lost <= playback.t ? " (lost)" : ""}`;
  byId("command-ship").style.color = shipColour(selectedId);
  byId("command-pilot").textContent = whoPilotText(who, playback.t);
  byId("command-health").innerHTML = ship ? healthMeters(ship, info) : "";
  const known = whoModules(who);
  const waiting = recordedFlare() && !takenOverAt(playback.t);
  byId("command-modules").innerHTML = (info.modules || []).map((name, index) => {
    const meta = known.find((module) => module.name === name);
    const left = running?.get(index);
    const spent = spentOnQS(selectedId, index, playback.t);
    const tile = moduleTile(name, info.timers?.[index], left, info.levels?.[index], spent);
    if (!tile) {
      return "";
    }
    const state = waiting ? "passive" : !meta?.activated ? "passive" : sim.picking?.module === name ? "picking" : left || spent ? "busy" : "ready";
    return tile.replace('<div class="module', `<div data-module="${escapeHtml(name)}" data-index="${index}" class="${state} module`);
  }).join("");
  const explicit = sim.takeovers.find((entry) => entry.ship === number);
  // Taking over and the loadout are your Battleship's; another player's ship is flown from the takeover by its orders.
  byId("command-takeover").hidden = (arena() && !recordedFlare()) || !number;
  byId("command-refresh").hidden = !arena();
  const at = takeoverOr(playback.t);
  byId("command-loadout").hidden = !recordedFlare()
    || (number ? engagedBy(recordedBattleship(at), at) : !shipSlotsOf(selectedId) || !inStarAtTakeover(selectedId) || engagedBy(selectedId, at));
  byId("command-takeover").textContent = recordedFlare()
    ? (explicit ? `Undo the takeover at ${tickClock(explicit.tick)}` : `Take over at ${clockAt(playback.t)}`)
    : explicit ? "Hand back to the lab player" : `Take over at ${clock(playback.t)}`;
  if (waiting && !sim.picking && (!sim.hintSet || performance.now() - sim.hintSet > 6000)) {
    setHint(`Recorded until you take over. Take over at ${clockAt(playback.t)}, or click a dock to move there from this moment; modules fire once the simulation runs.`);
    sim.hintSet = 0;
  } else if (sim.picking) {
    setHint(`Pick ${sim.picking.kind === "dock" ? "a dock" : "a Battleship"} for ${moduleTitle(sim.picking.module)}${sim.picking.range ? ` (reach ${sim.picking.range.toLocaleString()})` : ""}. Esc cancels.`, true);
  } else if (!sim.hintSet || performance.now() - sim.hintSet > 6000) {
    setHint(`Click a dock to move ${whoShort(who)} there at ${clock(playback.t)}, or a module to fire it then.`);
    sim.hintSet = 0;
  }
}

// Hull and shield as bars with their numbers, in the colours of the ship's bars on the map.
function healthMeters(ship, info) {
  const palette = art.render.palette;
  const hull = clamp01(ship.hp / (info.maxHp || 1));
  const meter = (label, value, most, share, colour) =>
    `<span class="health"><span class="label">${label}</span><span class="track"><span style="width:${(share * 100).toFixed(1)}%;background:${cssColour(colour)}"></span></span>` +
    `<span class="value">${value.toLocaleString()} / ${most.toLocaleString()}</span></span>`;
  return meter("Hull", ship.hp, info.maxHp, hull, healthColour(hull, ship.hp >= info.maxHp)) +
    (info.maxShield ? meter("Shield", ship.shield, info.maxShield, clamp01(ship.shield / info.maxShield), palette.BluePreset_Light || [0.36, 0.78, 1, 1]) : "");
}

// The range of the command bar's module under the pointer or finger, round the selected ship (viewer.js moduleRange).
function showModuleRange(event) {
  const tile = event.type === "pointerleave" || event.type === "pointerup" || event.type === "pointercancel" ? null : event.target.closest?.("[data-index]");
  const radius = tile && selectedId != null ? replay?.ships[selectedId]?.radii?.[Number(tile.dataset.index)] : 0;
  const next = radius ? { ship: selectedId, radius } : null;
  if (next?.ship !== moduleRange?.ship || next?.radius !== moduleRange?.radius) {
    moduleRange = next;
    playback.dirty = true;
  }
}

function onModuleClick(event) {
  const tile = event.target.closest("[data-module]");
  const who = selectedWho();
  if (!tile || !who) {
    return;
  }
  const name = tile.dataset.module;
  if (recordedFlare() && !takenOverAt(playback.t)) {
    setHint("Take over first: your modules fire once the simulation runs from the takeover.");
    return;
  }
  const meta = whoModules(who).find((module) => module.name === name);
  if (!meta?.activated) {
    setHint(`${moduleTitle(name)} is passive: it works by itself.`);
    return;
  }
  if (spentOnQS(selectedId, Number(tile.dataset.index), playback.t)) {
    setHint(`${moduleTitle(name)} is used in this Quantum Star: Refresh at gate readies it again.`);
    return;
  }
  if (meta.target) {
    sim.picking = sim.picking?.module === name ? null : { who, module: name, kind: meta.target, range: meta.range };
    sim.commandKey = "";
    playback.dirty = true;
    return;
  }
  addOrder({ ...who, kind: "module", module: name });
}

// ---------- side panels ----------

function renderPanels() {
  renderRunState();
  renderShips();
  renderOrders();
  renderSetupSummary();
}

function renderRunState() {
  const run = sim.state?.run;
  const box = byId("run-state");
  if (recordedFlare()) {
    box.innerHTML = flareRunText(run) + baseText();
    byId("run-lines").textContent = run ? run.log.join("\n") : "";
    return;
  }
  if (!run) {
    box.innerHTML = `<span class="state">Starting</span>`;
    return;
  }
  const notFitted = run.fits.filter((line) => line.includes("could not fit"));
  const shown = replay ? ` · shown to ${clock(replay.duration)}` : "";
  const text = {
    starting: `<span class="state">Starting the run</span>`,
    running: `<span class="state">${run.resumed != null ? `Picked up at ${clock(run.resumed)}` : "Running from 0:00"}</span>: computed to ${clock(run.clock)}${shown}`,
    rewinding: `<span class="state">Picking up at your change</span>${shown}`,
    refused: `<span class="state">Starting again from 0:00</span>: the lab player flies a ship at your change, and its state is in no save`,
    paused: `<span class="state">Computed to ${clock(run.frames)}</span>: more is worked out as you move on`,
    done: `<span class="state">Done</span>: ${escapeHtml(arena() ? arenaResult(run) : run.result || "")}`,
    failed: `<span class="warn">The run failed</span>: see the run log`,
    stopped: `<span class="state">Restarting</span>`,
  }[run.state] || escapeHtml(run.state);
  box.innerHTML = text + baseText() + notFitted.map((line) => `<div class="warn">${escapeHtml(line)}</div>`).join("");
  byId("run-lines").textContent = run.log.join("\n");
}

// The arena's outcome from the run's result line ("destroyed at 1:40, ..." when every ship is lost).
function arenaResult(run) {
  if (run.baseDown) {
    return `the base falls at ${run.baseDown}`;
  }
  const lost = /^destroyed at ([0-9:]+)/.exec(run.result || "");
  return lost ? `every ship is lost by ${lost[1]}, the base still standing` : `the base still stands after ${clock(replay?.duration || 0)}`;
}

// The Quantum Base's hull and shield at the time on the time bar, or when it fell: in the recorded flare-up, the base
// the server set against you.
function baseText() {
  const item = recordedFlare() ? yourBase(playback.t) : replay?.statics.find((entry) => entry.kind === "CerberusStation");
  if (!item) {
    return "";
  }
  const name = `Quantum Base level ${item.level}`;
  if (item.gone != null && playback.t >= item.gone) {
    return `<div class="base">${name}: destroyed at ${clock(item.gone)}</div>`;
  }
  const state = replay.frames[frameIndex(playback.t)].bases?.get(item.id);
  if (!state) {
    return "";
  }
  const weapons = (item.weapons || []).map(moduleTitle).join(", ");
  return `<div class="base">${name} at ${clock(playback.t)}: hull ${state.hp.toLocaleString()} / ${item.baseHp.toLocaleString()}, ` +
    `shield ${state.shield.toLocaleString()} / ${item.baseShield.toLocaleString()}${weapons ? `; weapons ${escapeHtml(weapons)}` : ""}</div>`;
}

function renderShips() {
  const count = arena() ? 1 : sim.options?.ships || 0;
  const items = [];
  for (let number = 1; number <= count; number++) {
    const id = shipId(number);
    const explicit = sim.takeovers.find((entry) => entry.ship === number);
    const lost = lostAt(number);
    const pilot = pilotText(number, playback.t);
    items.push(`<li data-ship="${number}"><span class="name" style="color:${id != null && replay ? shipColour(id) : "inherit"}">BS${number}</span>` +
      `<span class="pilot ${pilot.startsWith("You") ? "you" : ""}">${escapeHtml(pilot)}${lost != null ? ` · <span class="lost">${lostHow(number)} at ${clock(lost)}</span>` : ""}</span>` +
      (arena() && !recordedFlare() ? "<span></span>" : `<button class="small" data-takeover="${number}">${explicit ? (recordedFlare() ? "Undo takeover" : "Hand back") : "Take over here"}</button>`) + "</li>");
  }
  byId("ship-list").innerHTML = items.join("");
}

function outcomeOf(order) {
  const run = sim.state?.run;
  const result = run?.results?.[order.id];
  if (result) {
    // The harness runs an order at its tick and reports the time on the run's clock, which in the recorded flare-up
    // starts at the takeover; the order's own tick gives it on the time bar's clock.
    return result.state === "ran"
      ? `<span class="outcome ran">ran at ${tickClock(order.tick)}</span>`
      : `<span class="outcome refused">refused at ${tickClock(order.tick)}: ${escapeHtml(result.reason || "")}</span>`;
  }
  if (!run || ["stopped", "starting", "rewinding", "refused"].includes(run.state) || !(sim.state.orders || []).some((entry) => entry.id === order.id)) {
    return `<span class="outcome pending">waiting for the run</span>`;
  }
  if (run.state === "running" && (run.takeover ?? 0) + run.clock < order.tick / TICKS) {
    return `<span class="outcome ahead">not reached yet</span>`;
  }
  return `<span class="outcome refused">never ran (the ship was lost, or the run ended first)</span>`;
}

// The loadout changes the setup makes in the recorded flare-up, each listed with the orders at the takeover, where it
// applies: your Battleship's ({ ship: 1 }) and other players' ships' ({ ship: 0, shipId }).
function loadoutChanges() {
  if (!recordedFlare()) {
    return [];
  }
  const yours = sim.setup.loadout?.length ? [{ ship: 1, entries: sim.setup.loadout }] : [];
  return yours.concat(Object.entries(sim.setup.shipLoadouts || {}).map(([id, entries]) => ({ ship: 0, shipId: Number(id), entries })));
}

// The takeover's tick on the recording's clock: the run's, else the earliest order or takeover (sim_serve.py
// takeover_tick), else null.
function takeoverTickNow() {
  if (sim.state?.run?.takeover != null) {
    return Math.round(sim.state.run.takeover * TICKS);
  }
  const ticks = sim.orders.map((order) => order.tick).concat(sim.takeovers.map((entry) => entry.tick));
  return ticks.length ? Math.floor(Math.min(...ticks) / 5) * 5 : null;
}

function loadoutText(entries) {
  return parseLoadout(entries).filter((module) => module.name).map((module) => `${moduleTitle(module.name)} ${module.level}`).join(", ") || "every slot empty";
}

// Cancels a loadout change. Another player's ship's change made a takeover of its own when there was none (ship 0);
// it goes with the last of those changes.
function cancelLoadout(key) {
  if (key === "yours") {
    sim.setup.loadout = [];
  } else {
    Reflect.deleteProperty(sim.setup.shipLoadouts, key);
    if (!Object.keys(sim.setup.shipLoadouts).length) {
      sim.takeovers = sim.takeovers.filter((entry) => entry.ship !== 0);
    }
  }
  scheduleApply((takeoverTickNow() ?? 0) / TICKS);
  renderPanels();
}

function renderOrders() {
  const changes = loadoutChanges();
  const count = sim.orders.length + changes.length;
  byId("order-count").textContent = count ? String(count) : "";
  if (!count) {
    byId("order-list").innerHTML = arena()
      ? `<li class="none"><span class="empty">No orders yet. Select ${recordedFlare() ? "your Battleship or any player's ship" : "your Battleship"}, then click a dock or a module.</span></li>`
      : `<li class="none"><span class="empty">No orders: the lab player flies every ship. Select one of your Battleships, then click a dock or a module.</span></li>`;
    return;
  }
  announceRefusals();
  const at = takeoverTickNow() ?? 0;
  byId("order-list").innerHTML = changes.map((change) =>
    `<li><span class="at" data-seek="${at / TICKS}">${tickClock(at)}</span>` +
    `<span>${escapeHtml(whoShort(change))}</span><span class="what">Loadout: ${escapeHtml(loadoutText(change.entries))}<span class="outcome ran">from the takeover</span></span>` +
    `<button data-loadout="${change.ship ? "yours" : change.shipId}" title="Cancel this loadout change">&#215;</button></li>`).join("") +
    sim.orders.map((order) =>
      `<li data-order="${escapeHtml(order.id)}"><span class="at" data-seek="${order.tick / TICKS}">${tickClock(order.tick)}</span>` +
      `<span>${escapeHtml(whoShort(order))}</span><span class="what">${escapeHtml(orderText(order))}${outcomeOf(order)}</span>` +
      `<button data-delete="${escapeHtml(order.id)}" title="Delete this order">&#215;</button></li>`).join("");
}

function fleetSummary(fleet) {
  const same = fleet.every((loadout) => loadout === fleet[0]);
  const text = (loadout) => loadout.split(",").map((entry) => {
    const [name, level] = entry.split(":");
    return `${moduleTitle(name)} ${level}`;
  }).join(", ");
  if (fleet.length === 1) {
    return text(fleet[0]);
  }
  return same ? `${fleet.length} ships with ${text(fleet[0])}` : fleet.map((loadout, index) => `BS${index + 1}: ${text(loadout)}`).join("; ");
}

function renderSetupSummary() {
  if (!sim.setup || !sim.options) {
    return;
  }
  const setup = sim.setup;
  if (setup.star === "flare") {
    const edited = Object.keys(setup.bases || {}).length;
    byId("setup-summary").textContent = "Quantum Star flare-up of 8 November 2026: watch the recording, and take your Battleship over at any recorded " +
      `moment. From then on ${setup.othersRecorded ? "only other players'" : "nobody's"} recorded commands run, apart from the flare-up's own arrival, and the game's logic plays the rest. ` +
      "Any player's ship takes your orders too: select it and give one, and the takeover starts there if it has not yet. " +
      (edited ? `${edited} base${edited === 1 ? " has" : "s have"} changed weapons from the takeover.` : "Every base keeps the weapons the server fitted.") +
      (setup.loadout?.length ? " Your Battleship is refitted at the takeover." : "") +
      (Object.keys(setup.shipLoadouts || {}).length ? ` ${Object.keys(setup.shipLoadouts).length} other player${Object.keys(setup.shipLoadouts).length === 1 ? "'s ship is" : "s' ships are"} refitted at the takeover.` : "") +
      (setup.othersRecorded ? " Other players' ships follow their recorded orders after the takeover, to the end of that visit's recording." : "") +
      ` A run goes on ${Math.round((sim.options?.flareAfterLast ?? 600) / 60)} minutes past your last order.`;
    return;
  }
  if (setup.star === "quantum") {
    const weapons = setup.baseWeapons.map((name) => sim.options.baseWeaponChoices.find((weapon) => weapon.name === name)?.title || name).map(moduleTitleText).join(", ");
    byId("setup-summary").textContent = `Quantum Star: the recorded star in a flare-up, its dark section holding only your level ${setup.baseLevel} base ` +
      `with ${weapons} (the server's layout, guards and waves are not recorded yet). One Battleship ${setup.bs}: ${fleetSummary(setup.fleet.slice(0, 1))}. ` +
      `Each module fires once until you refresh at your gate.`;
    return;
  }
  byId("setup-summary").textContent = `Dark Red Star ${sim.options.level}, seed ${setup.seed}, ${sim.options.maps[setup.maps].toLowerCase()}, ` +
    `Battleship ${setup.bs}. ${fleetSummary(setup.fleet)}.`;
}

// ---------- the recorded flare-up ----------

// Whether the moment is in the run's part: at or after the takeover of a run going.
function takenOverAt(t) {
  const at = sim.state?.run?.takeover;
  return at != null && t >= at;
}

// Your Battleship in the recording at a moment (it gets a new id each time it jumps in).
function recordedBattleship(t) {
  const step = sim.recording?.step ?? 0;
  return (sim.recording?.battleships || []).find((ship) => ship.stretches.some(([from, to]) => from <= t + 1e-6 && t < to + step - 1e-6))?.id ?? null;
}

function inForce(item, t) {
  return (item.appeared == null || t >= item.appeared) && (item.gone == null || t < item.gone);
}

// The base set against you, as it stands at a moment.
function yourBase(t) {
  return replay?.statics.find((item) => item.kind === "CerberusStation" && replay.players[item.vulnerableTo]?.kind === "me" && inForce(item, t))
    ?? replay?.statics.find((item) => item.kind === "CerberusStation" && replay.players[item.vulnerableTo]?.kind === "me");
}

// Every base the recording holds, once each, yours first.
function recordedBases() {
  const seen = new Set();
  const bases = (sim.recording?.statics || []).filter((item) => item.kind === "CerberusStation" && !seen.has(item.id) && seen.add(item.id));
  const mine = (item) => (sim.recording.players[item.vulnerableTo]?.kind === "me" ? 0 : 1);
  return bases.sort((a, b) => mine(a) - mine(b) || a.id - b.id);
}

function baseLabel(item) {
  const player = sim.recording?.players[item.vulnerableTo];
  const owner = player?.kind === "me" ? "Your base" : player ? `${player.name}'s base` : `Base ${item.id}`;
  return `${owner}, level ${item.level}`;
}

// The weapons changed from what the server fitted, by base id.
function readBases() {
  const bases = {};
  for (const row of byId("setup-bases").querySelectorAll("[data-base]")) {
    const weapons = [...row.querySelectorAll(".base-weapon")].map((select) => select.value);
    const recorded = recordedBases().find((item) => String(item.id) === row.dataset.base)?.weapons || [];
    if (weapons.join(",") !== recorded.join(",")) {
      bases[row.dataset.base] = weapons;
    }
  }
  return bases;
}

// The recording prepared for the page. A split one (serve.py split_replay) gets its parts, the part holding the moment
// shown loaded before it is first drawn; a part shown later becomes the recording's frames, and the time bar's replay
// is joined again (showFlare). A whole one has your Battleships' stretches worked out from its frames, as the split
// recording's index carries them.
async function prepareRecording(data) {
  if (!data.parts) {
    const recording = prepare(data);
    recording.battleships = battleshipsIn(recording);
    return recording;
  }
  const recording = await prepareSplit(data, api.recordingPart, playback.t);
  recording.showPart = (part) => {
    Object.assign(sim.recording, part);
    showFlare();
  };
  return recording;
}

// Your Battleships in a whole recording: each with the stretches of consecutive frames holding it, and when it first
// fired or was hit (serve.py split_replay works out the same for a split one).
function battleshipsIn(recording) {
  const yours = new Map(Object.entries(recording.ships).filter(([, info]) => info.name === "Battleship" && recording.players[info.owner]?.kind === "me")
    .map(([id, info]) => [Number(id), { id: Number(id), stretches: [], engaged: null, maxHp: info.maxHp }]));
  let previous = null;
  for (const frame of recording.frames) {
    for (const [id, ship] of frame.ships) {
      const found = yours.get(id);
      if (!found) {
        continue;
      }
      const last = found.stretches[found.stretches.length - 1];
      if (last && last[1] === previous) {
        last[1] = frame.t;
      } else {
        found.stretches.push([frame.t, frame.t]);
      }
      if (found.engaged == null && ship.hp < found.maxHp) {
        found.engaged = frame.t;
      }
    }
    for (const shot of frame.fire || []) {
      const found = yours.get(shot.shooter);
      if (found && found.engaged == null) {
        found.engaged = frame.t;
      }
    }
    previous = frame.t;
  }
  return [...yours.values()].filter((ship) => ship.stretches.length);
}

async function loadRecording() {
  if (sim.recording || sim.recordingLoading) {
    return;
  }
  sim.recordingLoading = true;
  const loading = byId("loading");
  loading.hidden = false;
  loading.textContent = "Loading the recorded flare-up";
  try {
    for (;;) {
      const answer = await api.recording();
      if (answer.data) {
        sim.recording = await prepareRecording(answer.data);
        break;
      }
      const state = answer.state;
      if (state.state !== "building") {
        loading.textContent = `The recording is not available: ${state.error || state.state}`;
        return;
      }
      loading.textContent = "Preparing the recording";
      await new Promise((resolve) => setTimeout(resolve, 2000));
    }
  } catch (error) {
    loading.textContent = `The recording is not available: ${error.message}`;
    return;
  } finally {
    sim.recordingLoading = false;
  }
  showFlare();
  loading.hidden = true;
  resize();
  fit();
  renderPanels();
}

// Loads the run's replay when a newer one is written, and shows the recording joined with it.
async function pollFlare(state) {
  loadRecording();
  if (!sim.recording) {
    return;
  }
  const run = state.run;
  if (!run) {
    if (sim.loaded.number !== 0 || replay?.takeover != null) {
      sim.raw = null;
      sim.hold = null;
      sim.loaded = { number: 0, version: 0 };
      showFlare();
    }
    return;
  }
  const computing = ["starting", "running", "rewinding", "refused"].includes(run.state);
  const held = sim.hold != null && computing && run.takeover + run.frames < sim.hold;
  if (run.number !== sim.loaded.number && run.version === 0) {
    // A new run: the recording up to its takeover, and nothing computed after it yet.
    sim.raw = null;
    sim.loaded = { number: run.number, version: 0 };
    showFlare();
    return;
  }
  if (run.version > 0 && !held && (run.number !== sim.loaded.number || run.version !== sim.loaded.version)
    && replayNeeded(run, replay?.computedEnd ?? 0) && !sim.fetching) {
    sim.fetching = true;
    try {
      const raw = await api.replay();
      if (raw) {
        sim.hold = null;
        sim.loaded = { number: run.number, version: run.version };
        showRunInSlices(raw);
      }
    } finally {
      sim.fetching = false;
    }
  }
}

// Whether a newer replay of the run is wanted now: the first of a run, one bringing a change made into view, or one
// reaching past the end of what is loaded as playback nears it.
function replayNeeded(run, loadedEnd) {
  if (run.number !== sim.loaded.number || sim.hold != null) {
    return true;
  }
  return playback.t + Math.max(REPLAY_LEAD_SECONDS, playback.speed * REPLAY_LEAD_WALL_SECONDS) >= loadedEnd;
}

// Frames of a run's replay prepared at a time (preparedRun): a long stretch is shown a slice after another, with the map
// drawn between, so taking it in never holds the page up. On a phone a slice takes some tens of milliseconds.
const SLICE_FRAMES = 200;

// Shows a run's replay as far as it is prepared, a slice further each step, from what is prepared already (none after
// a change). A newer replay, or a change (holdUntil), ends the steps of an older one.
function showRunInSlices(raw) {
  const token = (sim.sliceToken = (sim.sliceToken || 0) + 1);
  const kept = sim.prepared;
  let upto = kept && kept.number === sim.state?.run?.number && kept.count > 1 && kept.count < raw.frames.length && raw.frames[kept.count - 1].t === kept.lastT ? kept.count : 0;
  const step = () => {
    if (token !== sim.sliceToken) {
      return;
    }
    const before = replay?.computedEnd ?? 0;
    upto = Math.min(raw.frames.length, upto + SLICE_FRAMES);
    sim.raw = upto === raw.frames.length ? raw : { ...raw, frames: raw.frames.slice(0, upto) };
    showFlare();
    sim.commandKey = "";
    if (sim.playingToEnd && !playback.playing && replay.computedEnd > before) {
      sim.playingToEnd = false;
      play();
    }
    resumeAfterChange(replay.computedEnd);
    if (upto < raw.frames.length) {
      requestAnimationFrame(() => setTimeout(step, 0));
    }
  };
  step();
}

// Plays on after an order given while playing, once the replay reaches past the moment shown.
function resumeAfterChange(end) {
  if (sim.resumeAfterChange && !playback.playing && end > playback.t + 1e-6) {
    sim.resumeAfterChange = false;
    play();
  }
}

function showFlare() {
  if (!sim.recording) {
    return;
  }
  const at = sim.state?.run?.takeover;
  showPrepared(at == null ? { ...sim.recording, takeover: null, computedEnd: sim.recording.duration } : joinRun(sim.recording, sim.raw, at));
}

// Frames past what is computed: the map with no ships, under the "Simulating" veil.
const NO_SHIPS = new Map();
function emptyFrame(t) {
  return { t, ships: NO_SHIPS, planets: null, rockets: NO_SHIPS, zone: null, modules: null, bases: null, fire: null, headings: null, shields: null };
}

const earlierThan = (t) => (entry) => entry.t < t;

// The recording up to the takeover, then the run's replay (when there is one, cut at a change still being worked
// out), then empty frames to the end of the recording. Each recorded object stops at the takeover and the run's own
// description of it takes over, since the run can change it (a base's weapons). Without a replay yet the recorded
// objects stay as they were at the takeover.
function joinRun(recording, raw, at) {
  const step = recording.step;
  const run = raw ? preparedRun(raw, recording, at) : null;
  // The run goes on flareAfterLast seconds past your last order or the takeover (sim_serve.py flare_horizon).
  const last = Math.max(at, ...sim.orders.map((order) => order.tick / TICKS));
  const end = Math.round((last + (sim.options?.flareAfterLast ?? 600)) / step) * step;
  const runFrames = run ? run.frames.filter((frame) => frame.t >= at && frame.t <= end && (sim.hold == null || frame.t <= sim.hold)) : [];
  const frames = recording.frames.filter((frame) => frame.t < at).concat(runFrames);
  const computedEnd = frames.length ? frames[frames.length - 1].t : 0;
  // Past what is computed: one empty frame, and one at the end so the time bar reaches it.
  if (computedEnd < end - 1e-6) {
    frames.push(emptyFrame(Math.round((computedEnd + step) * 1000) / 1000));
    if (end > computedEnd + step) {
      frames.push(emptyFrame(end));
    }
  }
  const clip = (spans) => (spans || []).filter(([from]) => from < at).map(([from, to]) => [from, Math.min(to, at)]);
  const statics = recording.statics.filter((item) => item.appeared == null || item.appeared < at)
    .map((item) => ({ ...item, gone: item.gone != null && item.gone <= at ? item.gone : run ? at : null }));
  const after = run ? (list) => list.filter((entry) => entry.t >= at && (sim.hold == null || entry.t <= sim.hold)) : () => [];
  return {
    ...recording,
    frames,
    events: recording.events.filter(earlierThan(at)).concat(after(run?.events || [])),
    pops: recording.pops.filter(earlierThan(at)).concat(after(run?.pops || [])),
    blasts: recording.blasts.filter(earlierThan(at)).concat(after(run?.blasts || [])),
    fires: recording.fires.filter(earlierThan(at)).concat(after(run?.fires || [])),
    jumps: recording.jumps.filter(earlierThan(at)).concat(after(run?.jumps || [])),
    rocketEnds: recording.rocketEnds.filter(earlierThan(at)).concat(after(run?.rocketEnds || [])),
    qsFlights: (recording.qsFlights || []).filter(earlierThan(at)),
    // A spawner still waiting at the takeover is in the run's star, which records it from there.
    spawners: (recording.spawners || []).filter((spawner) => spawner.appeared < at).map((spawner) => ({ ...spawner, gone: Math.min(spawner.gone ?? Infinity, at) }))
      .concat(run?.spawners || []),
    statics: run ? statics.concat(run.statics) : statics,
    ships: run ? { ...recording.ships, ...run.ships } : recording.ships,
    players: run ? run.players : recording.players,
    gaps: clip(recording.gaps),
    qsUses: Object.fromEntries(Object.entries(recording.qsUses || {}).map(([id, uses]) => [id, uses.filter(([, t]) => t < at)])),
    unchecked: clip(recording.unchecked),
    // The run's rockets from the takeover; an id it gives a new rocket is its own, whatever the recording later gave it.
    rocketPaths: run ? { ...recording.rocketPaths, ...run.rocketPaths } : recording.rocketPaths,
    hiddenSectors: (recording.hiddenSectors || []).filter(([, , from]) => from < at)
      .map(([q, r, from, to]) => [q, r, from, to == null ? at : Math.min(to, at)]).concat(run?.hiddenSectors || []),
    duration: end,
    takeover: at,
    computedEnd,
    partsUntil: at,
  };
}

// The run's replay prepared on the recording's clock (remapRun, prepare), kept between updates (sim.prepared). A replay
// that only adds frames to the one prepared last, as each stretch of a run does between changes, prepares just the
// frames it adds, from the last one before them so headings, jumps and module activations carry across the join. A
// change to the orders starts afresh (holdUntil), since the frames after the change differ.
function preparedRun(raw, recording, at) {
  const kept = sim.prepared;
  const number = sim.state?.run?.number;
  const same = kept && kept.at === at && kept.number === number;
  if (same && kept.raw === raw) {
    return kept.run;
  }
  const count = kept?.count ?? 0;
  let run;
  if (same && count > 1 && raw.frames.length > count && raw.frames[count - 1].t === kept.lastT) {
    run = joinPrepared(kept.run, prepare(remapRun({ ...raw, frames: raw.frames.slice(count - 1) }, recording, at)));
  } else {
    run = prepare(remapRun(raw, recording, at));
  }
  sim.prepared = { raw, at, number, run, count: raw.frames.length, lastT: raw.frames[raw.frames.length - 1]?.t };
  return run;
}

// The run's replay on the recording's clock: its times moved by the takeover, and its player numbers made the
// recording's (by name; "You" and Cerberus by kind).
function remapRun(raw, recording, at) {
  const players = recording.players.slice();
  const numbers = raw.players.map((player) => {
    let index = players.findIndex((other) => other.kind === player.kind && (player.kind === "me" || player.kind === "cerberus" || other.name === player.name));
    if (index < 0) {
      index = players.length;
      players.push(player);
    }
    return index;
  });
  const owner = (value) => (value == null ? value : numbers[value]);
  const shift = (value) => (value == null ? value : Math.round((value + at) * 1000) / 1000);
  const ships = {};
  for (const [id, info] of Object.entries(raw.ships)) {
    ships[id] = { ...info, owner: owner(info.owner) };
  }
  return {
    ...raw,
    players,
    ships,
    frames: raw.frames.map((frame) => ({ ...frame, t: shift(frame.t), rockets: (frame.rockets || []).map((rocket) => { const copy = rocket.slice(); copy[4] = owner(copy[4]); return copy; }) })),
    events: raw.events.map((event) => ({ ...event, t: shift(event.t), ...(event.owner != null ? { owner: owner(event.owner) } : {}), ...(event.by != null ? { by: owner(event.by) } : {}) })),
    statics: raw.statics.map((item) => ({ ...item, appeared: item.appeared != null ? shift(item.appeared) : at, gone: shift(item.gone), vulnerableTo: owner(item.vulnerableTo), member: owner(item.member) })),
    hiddenSectors: (raw.hiddenSectors || []).map(([q, r, from, to]) => [q, r, shift(from), to == null ? null : shift(to)]),
    spawners: (raw.spawners || []).map((spawner) => ({ ...spawner, appeared: shift(spawner.appeared), spawnsAt: shift(spawner.spawnsAt), gone: shift(spawner.gone) })),
    rocketPaths: Object.fromEntries(Object.entries(raw.rocketPaths || {}).map(([id, path]) => [id, { ...path, to: path.to.map(([t, x, y]) => [shift(t), x, y]) }])),
    flareup: raw.flareup ? [shift(raw.flareup[0]), shift(raw.flareup[1])] : null,
    supernova: raw.supernova != null ? shift(raw.supernova) : null,
  };
}

// "No data" over the dimmed map in a stretch never recorded (before the takeover), and "Simulating" past what the run
// has computed.
function updateVeil(t) {
  let text = null;
  if (playback.waiting) {
    text = replay?.parts?.error ? `Could not load this part of the recording: ${replay.parts.error}` : "Loading";
  } else if (recordedFlare() && replay) {
    if (!takenOverAt(t) && within(replay.gaps || [], t)) {
      text = "No data";
    } else if (replay.takeover != null && t >= replay.takeover && t > replay.computedEnd + 1e-6) {
      text = "Simulating";
    }
  }
  if (text === sim.veil) {
    return;
  }
  sim.veil = text;
  byId("veil").hidden = text == null;
  byId("veil-text").textContent = text || "";
}

function flareRunText(run) {
  const recording = sim.state?.recording;
  if (!sim.recording) {
    return `<span class="state">${recording?.state === "failed" || recording?.state === "missing" ? `The recording is not available: ${escapeHtml(recording.error || "")}` : "Loading the recording"}</span>`;
  }
  if (!run) {
    return `<span class="state">Watching the recording</span>: take your Battleship over at any recorded moment.`;
  }
  const at = run.takeover ?? 0;
  const text = {
    starting: `<span class="state">Taking over at ${clockAt(at)}</span>`,
    running: `<span class="state">Taken over at ${clockAt(at)}</span>: computed to ${clockAt(at + run.clock)}`,
    rewinding: `<span class="state">Picking up at your change</span>`,
    paused: `<span class="state">Taken over at ${clockAt(at)}</span>: computed to ${clockAt(at + run.frames)}; more is worked out as you move on`,
    done: `<span class="state">Taken over at ${clockAt(at)}</span>: the star has ended`,
    failed: `<span class="warn">${run.error ? `Can't take over at ${clockAt(at)}: ${escapeHtml(run.error)}` : "The run failed: see the run log"}</span>`,
    stopped: `<span class="state">Restarting</span>`,
  }[run.state] || escapeHtml(run.state);
  return text;
}

// The takeover's moment when there is one, else the moment given: where a loadout change would apply.
function takeoverOr(t) {
  return sim.state?.run?.takeover ?? t;
}

// When a recorded ship first fired or was hit, by its id (Infinity if never): yours from the recording's battleships,
// another player's from its shipsEngaged. A loadout can change only before.
function firstEngaged(id) {
  return (sim.recording?.battleships || []).find((ship) => ship.id === id)?.engaged ?? sim.recording?.shipsEngaged?.[id] ?? Infinity;
}

// A Battleship not in the star then jumps in fresh at the takeover, so it has not engaged.
function engagedBy(id, t) {
  return id != null && t >= firstEngaged(id);
}

// Your most recent recorded Battleship at or before a moment, else the next one after it.
function latestRecordedBattleship(t) {
  let before = null;
  let after = null;
  for (const ship of sim.recording?.battleships || []) {
    for (const [from, to] of ship.stretches) {
      if (from <= t + 1e-6) {
        const seen = Math.min(to, t);
        if (!before || seen > before.seen) {
          before = { id: ship.id, seen };
        }
      } else if (!after || from < after.from) {
        after = { id: ship.id, from };
      }
    }
  }
  return (before || after)?.id ?? null;
}

// The fit a Battleship jumped in at the takeover gets when yours is not in the star then (sim_serve.py
// "spawnLoadout"): your last recorded Battleship's, unless you set a loadout.
function spawnLoadout() {
  const ticks = sim.orders.map((order) => order.tick).concat(sim.takeovers.map((entry) => entry.tick));
  // Only when you fly your Battleship: orders for other players' ships alone take over without jumping one in.
  if (!sim.orders.some((order) => order.ship === 1) && !sim.takeovers.some((entry) => entry.ship === 1)) {
    return [];
  }
  const at = Math.floor(Math.min(...ticks) / 5) * 5 / TICKS;
  if (recordedBattleship(at) != null) {
    return [];
  }
  return recordedLoadout(at).map((module, index) => (module.name ? `${index}:${module.name}:${module.level}` : `${index}::0`));
}

// Your recorded Battleship's modules at a moment, slot by slot (options.fleet.slots).
function recordedLoadout(t) {
  const fleet = sim.options?.fleet;
  const info = sim.recording?.ships[recordedBattleship(t) ?? latestRecordedBattleship(t)];
  return fleet && info ? modulesBySlot(info, fleet.slots) : [];
}

// A ship's modules slot by slot, each fitted module going to the next slot of its type; an empty slot is
// { name: "", level: 0 }.
function modulesBySlot(info, slots) {
  const slotOf = (name) => sim.options.modules.find((module) => module.name === name)?.slot;
  const left = (info.modules || []).map((name, index) => ({ name, level: info.levels?.[index] || 1 }));
  return slots.map((slot) => {
    const index = left.findIndex((module) => slotOf(module.name) === slot);
    return index < 0 ? { name: "", level: 0 } : left.splice(index, 1)[0];
  });
}

// A loadout as the harness takes it: "<slot>:<module>:<level>", or "<slot>::0" for an empty slot; and back.
const loadoutEntries = (modules) => modules.map((module, index) => (module.name ? `${index}:${module.name}:${module.level}` : `${index}::0`));
const parseLoadout = (entries) => entries.map((entry) => {
  const [, name, level] = entry.split(":");
  return { name, level: Number(level) };
});

// Another player's ship's module slots at its level (options.shipSlots), or null for a kind whose modules the setup
// does not change (a flagship's are fixed).
function shipSlotsOf(id) {
  const info = replay?.ships[id];
  const levels = info && sim.options?.shipSlots?.[info.name];
  return levels ? levels[Math.min(levels.length, Math.max(1, info.level || 1)) - 1] : null;
}

// Whether a ship is in the star at the moment a loadout change applies: the takeover, else the moment shown.
function inStarAtTakeover(id) {
  return replay?.frames[frameIndex(takeoverOr(playback.t))]?.ships.has(id) ?? false;
}

// The setup's loadout section shows your Battleship's modules, or another player's ship's (sim.loadoutShip). Rows
// read into sim.draft as the section switches ship, so the setup applies every ship's changes together.
function showLoadoutRows() {
  const who = sim.loadoutShip == null ? { ship: 1 } : { ship: 0, shipId: sim.loadoutShip };
  byId("setup-loadout-title").textContent = `${whoText(who)}: modules from the takeover, while it has not engaged`;
  byId("setup-loadout").innerHTML = loadoutRows();
}

function keepLoadoutRows() {
  if (sim.loadoutShip == null) {
    sim.draft.loadout = readFlareLoadout();
  } else {
    sim.draft.shipLoadouts = readShipLoadouts();
  }
}

function loadoutRows() {
  if (sim.loadoutShip != null) {
    return shipLoadoutRows(sim.loadoutShip);
  }
  const fleet = sim.options?.fleet;
  if (!fleet || !sim.recording) {
    return "<p>Your stored fleet is not available.</p>";
  }
  const at = takeoverOr(playback.t);
  const chosen = sim.draft.loadout.length ? parseLoadout(sim.draft.loadout) : recordedLoadout(at);
  const engaged = engagedBy(recordedBattleship(at), at);
  return (engaged ? `<p>Your Battleship has fired or been hit by ${clockAt(at)}, so its loadout is fixed from there.</p>` : "") +
    slotRows(fleet.slots, chosen, (slot) => sim.options.modules.filter((module) => module.slot === slot), engaged);
}

// Another player's ship: any module of each slot's type, at any level.
function shipLoadoutRows(id) {
  const info = replay?.ships[id];
  const slots = shipSlotsOf(id);
  if (!info || !slots) {
    return "<p>This ship's modules cannot be changed.</p>";
  }
  const at = takeoverOr(playback.t);
  const chosen = sim.draft.shipLoadouts[id] ? parseLoadout(sim.draft.shipLoadouts[id]) : modulesBySlot(info, slots);
  const engaged = engagedBy(id, at);
  return (engaged ? `<p>This ship has fired or been hit by ${clockAt(at)}, so its loadout is fixed from there.</p>` : "") +
    slotRows(slots, chosen, (slot) => sim.options.modules.filter((module) => module.slot === slot), engaged);
}

// A row per slot: a module of the slot's type, from choices(slot) or the one fitted, then its level.
function slotRows(slots, chosen, choices, engaged) {
  return slots.map((slot, index) => {
    const fitted = chosen[index]?.name || "";
    const modules = choices(slot);
    if (fitted && !modules.some((module) => module.name === fitted)) {
      modules.push(sim.options.modules.find((module) => module.name === fitted) || { name: fitted, title: fitted });
    }
    return `<div class="loadout-row"><span>${escapeHtml(SLOT_NAMES[slot] || slot)} slot</span>` +
      `<select class="loadout-module" data-slot="${index}" aria-label="${escapeHtml(SLOT_NAMES[slot] || slot)} slot module"${engaged ? " disabled" : ""}>` +
      `<option value="">Empty</option>` +
      modules.map((module) => `<option value="${escapeHtml(module.name)}"${module.name === fitted ? " selected" : ""}>${escapeHtml(moduleTitleText(module.title))}</option>`).join("") +
      `</select>${levelSelect(index, fitted, chosen[index]?.level, engaged)}</div>`;
  }).join("");
}

// A module's level choices, from 1 to its highest in the modules table. A module newly picked starts at your stored
// fleet's level when it is fitted to your Battleship and you have unlocked it, else at its highest.
function levelSelect(slot, name, chosen, disabled) {
  const levels = sim.options.modules.find((module) => module.name === name)?.levels || 1;
  const stored = sim.loadoutShip == null ? sim.options.fleet?.modules.find((module) => module.name === name)?.level : null;
  const options = name ? Array.from({ length: levels }, (_, index) => index + 1).map((level) =>
    `<option value="${level}"${level === (chosen || stored || levels) ? " selected" : ""}>${level}</option>`).join("") : "";
  return `<select class="loadout-level" data-slot="${slot}" aria-label="Level"${disabled || !name ? " disabled" : ""}>${options}</select>`;
}

// The loadout the section shows, as entries, or null when it cannot change (the ship has engaged).
function readLoadoutRows() {
  const selects = [...byId("setup-loadout").querySelectorAll(".loadout-module")];
  if (!selects.length || selects[0].disabled) {
    return null;
  }
  const levelOf = (select) => byId("setup-loadout").querySelector(`.loadout-level[data-slot="${select.dataset.slot}"]`)?.value || "1";
  return selects.map((select) => (select.value ? `${select.dataset.slot}:${select.value}:${levelOf(select)}` : `${select.dataset.slot}::0`));
}

// Your Battleship's loadout as the harness takes it, or [] when it is the recorded one.
function readFlareLoadout() {
  const entries = sim.loadoutShip == null ? readLoadoutRows() : null;
  if (!entries) {
    return sim.draft.loadout;
  }
  return entries.join(",") === loadoutEntries(recordedLoadout(takeoverOr(playback.t))).join(",") ? [] : entries;
}

// Other players' ships' loadouts by id, with the ship the section shows read from it (left out when recorded).
function readShipLoadouts() {
  const loadouts = { ...sim.draft.shipLoadouts };
  const id = sim.loadoutShip;
  const entries = id == null ? null : readLoadoutRows();
  if (entries) {
    if (entries.join(",") === loadoutEntries(modulesBySlot(replay.ships[id], shipSlotsOf(id))).join(",")) {
      Reflect.deleteProperty(loadouts, id);
    } else {
      loadouts[id] = entries;
    }
  }
  return loadouts;
}

// A changed loadout applies from a takeover: the one there is, else one now. False when the ship (your Battleship, or
// another player's by id) has already engaged. A takeover made for another player's ship jumps no Battleship of yours in.
function takeLoadoutTakeover(id = null) {
  const at = takeoverOr(playback.t);
  if (engagedBy(id ?? recordedBattleship(at), at)) {
    setHint(`${id == null ? "Your Battleship" : whoShort({ ship: 0, shipId: id })} has already fired or been hit by ${clockAt(at)}, so its loadout cannot change there.`);
    return false;
  }
  const taken = id == null ? sim.takeovers.some((entry) => entry.ship === 1) : sim.takeovers.length > 0 || sim.orders.length > 0;
  if (sim.state?.run?.takeover == null && !taken) {
    if (within(replay?.gaps || [], playback.t)) {
      setHint("Nothing was recorded here, so there is no star to take over. Pick a recorded moment.");
      return false;
    }
    sim.takeovers.push({ ship: id == null ? 1 : 0, tick: Math.max(1, Math.round(playback.t * TICKS)) });
  }
  return true;
}

// ---------- the setup form ----------

function moduleOptions(selected) {
  const groups = {};
  for (const module of sim.options.modules.filter((entry) => BATTLESHIP_SLOTS.includes(entry.slot))) {
    (groups[module.slot] ||= []).push(module);
  }
  return Object.entries(groups).map(([slot, modules]) => `<optgroup label="${SLOT_NAMES[slot] || slot}">` +
    modules.map((module) => `<option value="${module.name}"${module.name === selected ? " selected" : ""}>${escapeHtml(module.title)}</option>`).join("") +
    "</optgroup>").join("");
}

function levelOptions(name, selected) {
  const levels = sim.options.modules.find((module) => module.name === name)?.levels || 1;
  return Array.from({ length: levels }, (_, index) => index + 1)
    .map((level) => `<option value="${level}"${level === selected ? " selected" : ""}>${level}</option>`).join("");
}

function fitRow(name, level) {
  return `<div class="fit"><select class="fit-module">${moduleOptions(name)}</select>` +
    `<select class="fit-level">${levelOptions(name, level)}</select><button type="button" class="fit-remove" title="Remove">&#215;</button></div>`;
}

function shipForm(index, loadout) {
  const fits = loadout.split(",").filter(Boolean).map((entry) => entry.split(":"));
  return `<div class="ship" data-index="${index}"><div class="ship-head"><span>BS${index + 1}</span><span>` +
    (index > 0 ? `<button type="button" class="small copy-first">Same as BS1</button> ` : "") +
    `<button type="button" class="small add-fit">Add module</button></span></div>` +
    fits.map(([name, level]) => fitRow(name, Number(level))).join("") + "</div>";
}

function buildSetupForm() {
  const options = sim.options;
  const setup = sim.setup;
  byId("seed-list").innerHTML = options.seeds.map((seed) => `<option value="${seed}">`).join("");
  byId("setup-seed").value = setup.seed;
  byId("setup-star").innerHTML = Object.entries(options.stars).map(([key, label]) => `<option value="${key}"${key === setup.star ? " selected" : ""}>${escapeHtml(label)}</option>`).join("");
  setupStarClasses(setup.star);
  sim.draft = { loadout: [...(setup.loadout || [])], shipLoadouts: { ...(setup.shipLoadouts || {}) } };
  byId("setup-others").checked = Boolean(setup.othersRecorded);
  showLoadoutRows();
  byId("setup-bases").innerHTML = recordedBases().map((item) => `<div class="base-row" data-base="${item.id}"><span>${escapeHtml(baseLabel(item))}</span>` +
    (setup.bases?.[item.id] || item.weapons || []).map((selected) => `<select class="base-weapon">` +
      options.baseWeaponChoices.map((weapon) => `<option value="${weapon.name}"${weapon.name === selected ? " selected" : ""}>${escapeHtml(moduleTitleText(weapon.title))}</option>`).join("") +
      "</select>").join("") + "</div>").join("") || "<p>The recording is still loading.</p>";
  byId("setup-base-level").innerHTML = Array.from({ length: options.baseLevels }, (_, index) => index + 1)
    .map((level) => `<option value="${level}"${level === setup.baseLevel ? " selected" : ""}>${level}</option>`).join("");
  byId("setup-base-weapons").innerHTML = setup.baseWeapons.map((selected) => `<select class="base-weapon">` +
    options.baseWeaponChoices.map((weapon) => `<option value="${weapon.name}"${weapon.name === selected ? " selected" : ""}>${escapeHtml(moduleTitleText(weapon.title))}</option>`).join("") +
    "</select>").join("");
  byId("setup-maps").innerHTML = Object.entries(options.maps).map(([key, label]) => `<option value="${key}"${key === setup.maps ? " selected" : ""}>${escapeHtml(label)}</option>`).join("");
  byId("setup-bs").innerHTML = Array.from({ length: options.bsLevels }, (_, index) => index + 1)
    .map((level) => `<option value="${level}"${level === setup.bs ? " selected" : ""}>${level}</option>`).join("");
  byId("setup-fleet").innerHTML = setup.fleet.map((loadout, index) => shipForm(index, loadout)).join("");
  byId("setup-fixes").value = setup.fixes;
}

// The setup shows the fields the star picked takes; the recorded flare-up takes none.
function setupStarClasses(star) {
  byId("setup").classList.toggle("quantum", star === "quantum");
  byId("setup").classList.toggle("flare", star === "flare");
}

function readLoadout(ship) {
  return [...ship.querySelectorAll(".fit")].map((row) => `${row.querySelector(".fit-module").value}:${row.querySelector(".fit-level").value}`).join(",");
}

function bindSetup() {
  byId("setup-toggle").addEventListener("click", () => {
    const form = byId("setup");
    form.hidden = !form.hidden;
    form.classList.remove("loadout-open");
    byId("setup-toggle").textContent = form.hidden ? "Edit" : "Close";
    if (!form.hidden) {
      buildSetupForm();
    }
  });
  const fleet = byId("setup-fleet");
  byId("setup-star").addEventListener("change", (event) => setupStarClasses(event.target.value));
  // A module picked for a slot starts at your stored level for it.
  byId("setup-loadout").addEventListener("change", (event) => {
    const select = event.target.closest(".loadout-module");
    if (select) {
      byId("setup-loadout").querySelector(`.loadout-level[data-slot="${select.dataset.slot}"]`).outerHTML = levelSelect(select.dataset.slot, select.value, null, false);
    }
  });
  fleet.addEventListener("change", (event) => {
    if (event.target.classList.contains("fit-module")) {
      const level = event.target.closest(".fit").querySelector(".fit-level");
      const levels = sim.options.modules.find((module) => module.name === event.target.value)?.levels || 1;
      level.innerHTML = levelOptions(event.target.value, Math.min(Number(level.value), levels));
    }
  });
  fleet.addEventListener("click", (event) => {
    const ship = event.target.closest(".ship");
    if (event.target.classList.contains("fit-remove")) {
      event.target.closest(".fit").remove();
    } else if (event.target.classList.contains("add-fit")) {
      ship.insertAdjacentHTML("beforeend", fitRow(sim.options.modules[0].name, 1));
    } else if (event.target.classList.contains("copy-first")) {
      const first = fleet.querySelector('.ship[data-index="0"]');
      ship.outerHTML = shipForm(Number(ship.dataset.index), readLoadout(first));
    }
  });
  byId("setup-reset").addEventListener("click", () => {
    const maps = byId("setup-maps").value;
    sim.setup = { ...sim.setup, maps, bs: sim.options.bs, fixes: sim.options.fixes, fleet: Array(sim.options.ships).fill(sim.options.loadouts[maps]) };
    buildSetupForm();
  });
  byId("setup").addEventListener("submit", (event) => {
    event.preventDefault();
    const seed = Number(byId("setup-seed").value);
    if (!Number.isInteger(seed) || seed < 1) {
      setHint("The seed must be a whole number from 1.");
      return;
    }
    const star = byId("setup-star").value;
    if (star !== sim.setup.star) {
      sim.ordersByStar[sim.setup.star] = { orders: sim.orders, takeovers: sim.takeovers };
      ({ orders: sim.orders, takeovers: sim.takeovers } = sim.ordersByStar[star] || { orders: [], takeovers: [] });
    }
    const applied = sim.setup;
    sim.setup = {
      star,
      baseLevel: Number(byId("setup-base-level").value),
      baseWeapons: [...byId("setup-base-weapons").querySelectorAll(".base-weapon")].map((select) => select.value),
      seed,
      maps: byId("setup-maps").value,
      bs: Number(byId("setup-bs").value),
      fixes: byId("setup-fixes").value.replace(/\s+/g, ""),
      fleet: [...fleet.querySelectorAll(".ship")].map(readLoadout),
      bases: readBases(),
      othersRecorded: byId("setup-others").checked,
    };
    keepLoadoutRows();
    sim.setup.loadout = sim.draft.loadout;
    sim.setup.shipLoadouts = sim.draft.shipLoadouts;
    if (star === "flare" && sim.setup.loadout.length && !takeLoadoutTakeover()) {
      sim.setup.loadout = [];
    }
    // Another player's ship changed since the setup applied must not have engaged by the takeover.
    for (const [id, entries] of Object.entries(sim.setup.shipLoadouts)) {
      if (star === "flare" && entries.join(",") !== (applied.shipLoadouts?.[id] || []).join(",") && !takeLoadoutTakeover(Number(id))) {
        Reflect.deleteProperty(sim.setup.shipLoadouts, id);
      }
    }
    clearTimeout(sim.applyTimer);
    sim.focus = 0;
    applyNow();
    renderPanels();
  });
}

// ---------- start ----------

// The narrow screen's sheet (sim.css): a tab shows its section and opens the sheet; the open tab closes it.
function showSheet(tab, open) {
  const side = byId("side");
  side.dataset.tab = tab;
  side.classList.toggle("open", open);
  byId("sheet-tabs").querySelectorAll("button").forEach((button) => button.classList.toggle("active", button.dataset.tab === tab));
  setTimeout(resize, 250);
}

function bindSheet() {
  const side = byId("side");
  byId("sheet-tabs").addEventListener("click", (event) => {
    const button = event.target.closest("[data-tab]");
    if (button) {
      showSheet(button.dataset.tab, !(side.classList.contains("open") && side.dataset.tab === button.dataset.tab));
    }
  });
  showSheet(side.dataset.tab, false);
}

function bindPanels() {
  bindSheet();
  // Your own play, pause or move along the time bar wins over playing on after an order.
  for (const [id, kind] of [["play", "click"], ["scrub", "input"], ["to-start", "click"], ["back-5", "click"], ["forward-5", "click"]]) {
    byId(id).addEventListener(kind, () => {
      sim.resumeAfterChange = false;
    });
  }
  byId("command-modules").addEventListener("click", onModuleClick);
  for (const type of ["pointermove", "pointerdown", "pointerup", "pointercancel", "pointerleave"]) {
    byId("command-modules").addEventListener(type, showModuleRange);
  }
  byId("command-cancel").addEventListener("click", () => {
    const who = selectedWho();
    if (who) {
      addOrder({ ...who, kind: "cancel" });
    }
  });
  byId("command-depart").addEventListener("click", () => {
    const who = selectedWho();
    if (who) {
      addOrder({ ...who, kind: "depart" });
    }
  });
  byId("command-loadout").addEventListener("click", () => {
    const who = selectedWho();
    showSheet("sim-setup", true);
    const form = byId("setup");
    if (form.hidden) {
      sim.loadoutShip = who && !who.ship ? who.shipId : null;
      byId("setup-toggle").click();
    } else {
      keepLoadoutRows();
      sim.loadoutShip = who && !who.ship ? who.shipId : null;
      showLoadoutRows();
    }
    form.classList.add("loadout-open");
    byId("setup-loadout-section").scrollIntoView({ block: "start" });
  });
  byId("command-refresh").addEventListener("click", () => {
    const who = selectedWho();
    if (who) {
      addOrder({ ...who, kind: "refresh" });
    }
  });
  // On a narrow screen the command bar folds to its title row, so the map shows behind it.
  byId("command-fold").addEventListener("click", () => {
    const folded = byId("command").classList.toggle("folded");
    byId("command-fold").setAttribute("aria-expanded", String(!folded));
    byId("command-fold").innerHTML = folded ? "&#9652;" : "&#9662;";
  });
  byId("command-takeover").addEventListener("click", () => {
    const number = selectedNumber();
    if (number) {
      const explicit = sim.takeovers.find((entry) => entry.ship === number);
      setTakeover(number, explicit ? null : Math.max(1, Math.round(playback.t * TICKS)));
    }
  });
  byId("ship-list").addEventListener("click", (event) => {
    const takeover = event.target.closest("[data-takeover]");
    const row = event.target.closest("[data-ship]");
    if (takeover) {
      const number = Number(takeover.dataset.takeover);
      const explicit = sim.takeovers.find((entry) => entry.ship === number);
      setTakeover(number, explicit ? null : Math.max(1, Math.round(playback.t * TICKS)));
    } else if (row) {
      const id = shipId(Number(row.dataset.ship));
      if (id != null) {
        selectedId = id;
        playback.dirty = true;
      }
    }
  });
  byId("order-list").addEventListener("click", (event) => {
    const remove = event.target.closest("[data-delete]");
    const loadout = event.target.closest("[data-loadout]");
    const at = event.target.closest("[data-seek]");
    if (remove) {
      deleteOrder(remove.dataset.delete);
    } else if (loadout) {
      cancelLoadout(loadout.dataset.loadout);
    } else if (at && replay) {
      pause();
      seek(Number(at.dataset.seek));
    }
  });
  window.addEventListener("keydown", (event) => {
    if (event.key === "Escape" && sim.picking) {
      sim.picking = null;
      sim.commandKey = "";
      playback.dirty = true;
    }
  });
  bindSetup();
}

async function poll() {
  // A poll asked for while one is under way runs straight after it, so news of a run is never left for the next tick.
  if (sim.polling) {
    sim.pollAgain = true;
    return;
  }
  sim.polling = true;
  sim.pollAgain = false;
  let answered = true;
  try {
    // A change waiting to show (holdUntil) asks for the moment the run's frames reach it.
    const until = sim.hold != null ? Math.max(0, sim.hold - (sim.state?.run?.takeover ?? 0)) : null;
    const state = await api.state(sim.revision, until);
    sim.revision = state.revision;
    sim.state = state;
    const run = state.run;
    if (state.setup.star === "flare") {
      await pollFlare(state);
    } else {
      await loadRunReplay(run);
    }
    extendIfNear(run);
    renderPanels();
  } catch (error) {
    answered = false;
    byId("run-state").innerHTML = `<span class="warn">The simulator server is not answering</span>: ${escapeHtml(error.message)}`;
  } finally {
    sim.polling = false;
    if (sim.pollAgain) {
      poll();
    }
  }
  return answered;
}

// A lab run's newer replay, when it is needed (replayNeeded), shown in place of the one on screen.
async function loadRunReplay(run) {
  const computing = run && ["starting", "running", "rewinding", "refused"].includes(run.state);
  const held = sim.hold != null && computing && run.frames < sim.hold;
  if (!run || run.version <= 0 || held || (run.number === sim.loaded.number && run.version === sim.loaded.version)
    || !replayNeeded(run, replay?.duration ?? 0) || sim.fetching) {
    return;
  }
  sim.fetching = true;
  try {
    const raw = await api.replay();
    if (!raw) {
      return;
    }
    const first = !replay;
    const previous = replay?.duration ?? 0;
    sim.raw = raw;
    sim.hold = null;
    showReplay(sim.raw);
    if (sim.playingToEnd && !playback.playing && playback.t >= previous - 0.05 && replay.duration > previous) {
      sim.playingToEnd = false;
      play();
    }
    resumeAfterChange(replay.duration);
    sim.loaded = { number: run.number, version: run.version };
    sim.commandKey = "";
    if (first) {
      byId("loading").hidden = true;
      resize();
      fit();
    }
  } finally {
    sim.fetching = false;
  }
}

// Asks sim_serve.py for the state again as soon as each answer comes; each request is held until the state changes,
// so this asks about once every 20 s while nothing does. A failed request waits a moment before the next.
async function longPoll() {
  for (;;) {
    const asked = performance.now();
    const answered = await poll();
    // A server that gives no revision answers at once (one started before long polling), so it is asked at intervals.
    const pause = Math.max(!answered ? LONG_POLL_RETRY_MS : sim.revision ? 0 : POLL_MS, LONG_POLL_MIN_GAP_MS - (performance.now() - asked));
    if (pause) {
      await new Promise((resolve) => setTimeout(resolve, pause));
    }
  }
}

// Asks the run for more time when the time bar is near the end of what it has computed.
async function extendIfNear(run) {
  if (recordedFlare()) {
    return;
  }
  const within = Math.max(EXTEND_WITHIN_SECONDS, playback.speed * EXTEND_LEAD_WALL_SECONDS);
  const offset = run?.takeover ?? 0;
  const end = recordedFlare() ? replay?.computedEnd ?? 0 : replay?.duration ?? 0;
  if (!run || run.state !== "paused" || !replay || end - playback.t > within || sim.extendedFrom === `${run.number}:${run.frames}`) {
    return;
  }
  sim.extendedFrom = `${run.number}:${run.frames}`;
  await api.extend(offset + run.frames + EXTEND_SECONDS);
}

async function simStart() {
  bindControls();
  bindPanels();
  resize();
  try {
    const [options, artData, state] = await Promise.all([api.options(), api.art(), api.state()]);
    sim.options = options;
    art = artData;
    sim.state = state;
    sim.setup = state.setup;
    sim.orders = state.orders;
    sim.takeovers = state.takeovers;
    sim.ordersByStar = state.stash || {};
  } catch (error) {
    byId("loading").textContent = `Could not reach the simulator: ${error.message}`;
    return;
  }
  renderPanels();
  if (sim.setup.star === "flare") {
    loadRecording();
  } else if (!sim.state.run) {
    sim.focus = 0;
    await applyNow();
  }
  if (window.simStateless) {
    // The bundle's stand-in for the server (sim-stateless.js) answers in the page, and says when a run has moved on.
    setInterval(poll, POLL_MS);
    window.addEventListener("sim-state", poll);
    poll();
  } else {
    longPoll();
    // What depends on the moment shown, and a run's horizon nearing, no longer come with each answer.
    // A newer replay is fetched as playback nears the end of what is loaded (replayNeeded), whether or not the state
    // has changed since.
    setInterval(() => {
      const state = sim.state;
      if (state?.setup.star === "flare") {
        pollFlare(state);
      } else if (state?.run) {
        loadRunReplay(state.run);
      }
      extendIfNear(state?.run);
      renderPanels();
    }, PANELS_MS);
  }
  requestAnimationFrame(tick);
}

simStart();
