"use strict";

// The star viewer: the replay viewer (viewer.js, loaded first, whose globals this uses) showing the watching
// account's home star as the pilot sees it, with no controls on screen. A switch at the top shows the corporation's
// Quantum Star instead (#qs in the address) and asks the service to put the game there too (POST api/star): a watch
// that stays while the page shows the star, asked again every STAR_ASK_MS. The Quantum Star is drawn from its replay
// while the watch is in it, with the watch's figures, the flare-up's times and the pilot's log lines. The home star
// ends the watch and has the service visit home. Every second it asks the service for the
// pilot's home document: the last minute of the star's replay, the player's resources and
// level, and the star's buildings, scans and hexes. While the pilot is in the star the replay plays LIVE_LAG_SECONDS
// behind its newest frame; once it has left, the last state stays on screen with its timers counted on from when it
// was written. The map can still be dragged and zoomed.
//
// Over the map sits the game's own HUD, built from the HUD prefab's layout (export_render.py "hud"): the level, XP and
// name top left (ProfilePanel, PlayerIndicator.UpdateForLocalPlayer) and the column of credits, hydrogen, crystals and
// ships top right (HUDCurrencyDisplay; CreditsDisplayPanel, FuelDisplayPanel, PremiumCurrencyPanel, FleetDisplayPanel).
// The HUD's buttons and notification badges are left out.

const HOME_POLL_MS = 1000;
// The Quantum Star is asked for again this often while shown, well inside the service's 30-minute hold.
const STAR_ASK_MS = 10 * 60 * 1000;
const HOME_PANELS_MS = 250;
// Live playback runs this far behind the newest frame, so it does not reach the end between documents.
const LIVE_LAG_SECONDS = 2;
// A live view further than this from where it should be jumps there, as after the page was in the background.
const LIVE_RESYNC_SECONDS = 6;
// A live document not rewritten for this long means the pilot stopped without marking it, as when its container stops.
const LIVE_STALE_MS = 15000;
const FEED_LINES = 6;
const SCANNABLE = 1;
// A hidden hex a scanner could reveal has a lighter outline: grey 0.35 against 0.15 for the others, at the sector
// opacity (ClientSector.RefreshFillColor; ClientSector.MaxOpacity 0.75 is taken as the setting).
const SCANNABLE_OUTLINE = "rgba(89, 89, 89, 0.75)";
// The canvas scale of the game's UI at the default interface scale: Screen.width / 1920 * 0.4
// (ClientSettingsManager.RefreshUIScale, the macOS build's). The viewer keeps it at least UI_SCALE_LEAST, the scale on a
// window about 1,440 pixels wide, so the HUD stays readable on a narrow page, while the profile and the currency column
// (HUD_WIDTH units side by side) still fit.
const UI_SCALE_PER_WIDTH = 0.4 / 1920;
const UI_SCALE_LEAST = 0.3;
const HUD_WIDTH = 700;
// HUD parts left out: buttons, badges and effects the game shows on events.
const HUD_LEFT_OUT = /^(AddPCButton|currencyFlash|glow|guidanceroot|animated_stripe)$|Notification$/;
// TextMeshPro alignment flags.
const TMP_LEFT = 1, TMP_CENTRE = 2, TMP_RIGHT = 4, TMP_TOP = 256, TMP_BOTTOM = 1024;
// Unity's Radial360 fill origins (Image.Origin360) as CSS angles: bottom, right, top, left.
const FILL_ORIGIN_DEGREES = [180, 90, 0, 270];

const home = { doc: null, file: null, mtime: null, run: null, fitted: false, hud: null, timeline: null, stateIndex: -1 };
// The Quantum Star's documents: its replay while a watch is in the star (api/qs), the watch's minute document with the
// gates and counters (api/qs-state, watch), and the service's heartbeat with the flare-up's times (api/service).
const quantum = { doc: null, file: null, mtime: null, run: null, fitted: false, none: false, watch: null, watchFile: null, watchMtime: null, service: null, serviceFile: null, serviceMtime: null, answer: null, askedAt: 0 };
// The star on screen: "home" or "qs".
let shownStar = location.hash === "#qs" ? "qs" : "home";
// A recorded document's speeds (the replay viewer's, and faster for a long simulation).
const RECORDING_SPEEDS = [0.25, 0.5, 1, 2, 4, 8, 15, 30, 60, 120, 300];

// ---------- the document ----------

// A live document from the viewer's server: null when the page already has it or there is no answer, {none: true}
// before one is written. The holder keeps the file and time the server named, under the keys given.
async function fetchLive(api, holder, fileKey = "file", mtimeKey = "mtime") {
  let response;
  try {
    response = await fetch(holder[fileKey] ? `${api}?file=${encodeURIComponent(holder[fileKey])}&mtime=${holder[mtimeKey]}` : api);
  } catch (error) {
    return null;
  }
  if (response.status === 204 || !response.ok) {
    return null;
  }
  const doc = await response.json().catch(() => null);
  if (doc && !doc.none) {
    holder[fileKey] = response.headers.get("X-Home-File");
    holder[mtimeKey] = response.headers.get("X-Home-Mtime");
  }
  return doc;
}

// The home document is read whichever star is shown, for the HUD; it goes on the map only while the home star is shown.
async function homePoll() {
  const doc = await fetchLive("api/home", home);
  if (!doc) {
    return;
  }
  if (doc.none) {
    if (shownStar === "home") {
      document.getElementById("loading").textContent = "No home star yet: the pilot writes one while it is in its home star";
    }
    return;
  }
  if (shownStar === "home") {
    applyDocument(doc);
  } else {
    home.doc = doc;
  }
}

// The Quantum Star's documents, read only while it is shown.
async function quantumPoll() {
  const [doc, watch, service] = await Promise.all([
    fetchLive("api/qs", quantum),
    fetchLive("api/qs-state", quantum, "watchFile", "watchMtime"),
    fetchLive("api/service", quantum, "serviceFile", "serviceMtime"),
  ]);
  if (watch && !watch.none) {
    quantum.watch = watch;
  }
  if (service && !service.none) {
    quantum.service = service;
  }
  if (doc) {
    quantum.none = Boolean(doc.none);
    if (!doc.none && shownStar === "qs") {
      applyQuantum(doc);
    } else if (!doc.none) {
      quantum.doc = doc;
    }
  }
  if (shownStar === "qs") {
    updatePanels();
  }
}

// A document the pilot is still writing: marked live and rewritten within LIVE_STALE_MS.
function documentLive(doc) {
  return Boolean(doc?.live) && Date.now() - doc.updated < LIVE_STALE_MS;
}

function homeLive() {
  return documentLive(home.doc);
}

// Where playback stands after a document: LIVE_LAG_SECONDS behind its newest frame while live, else still, at the
// start of a recording or the end of the rest.
function placePlayback(live, newRun, fromStart) {
  const end = replay.duration;
  if (live) {
    const target = Math.max(replay.frames[0].t, end - LIVE_LAG_SECONDS);
    if (newRun || Math.abs(playback.t - target) > LIVE_RESYNC_SECONDS) {
      playback.t = target;
    }
    if (!playback.playing) {
      playback.playing = true;
      playback.last = performance.now();
    }
  } else {
    playback.playing = false;
    playback.t = fromStart ? replay.frames[0].t : end;
  }
  playback.dirty = true;
}

function applyQuantum(doc) {
  const run = `${doc.source}|${doc.replay.star}`;
  const newRun = run !== quantum.run;
  quantum.doc = doc;
  quantum.run = run;
  showReplay(doc.replay);
  document.getElementById("loading").hidden = true;
  if (!quantum.fitted) {
    resize();
    fit();
    quantum.fitted = true;
  }
  placePlayback(documentLive(doc), newRun, false);
}

function applyDocument(doc) {
  const run = `${doc.source}|${doc.replay.star}`;
  const newRun = run !== home.run;
  home.doc = doc;
  home.run = run;
  showReplay(doc.replay);
  // A recorded document (a simulation's) holds the state through time, doc.homes, and plays with the time bar.
  home.timeline = Array.isArray(doc.homes) && doc.homes.length ? doc.homes : null;
  home.stateIndex = -1;
  if (home.timeline) {
    showRecordingBar();
  }
  // An asteroid field's look follows the hydrogen left in it, which the replay notes only when it first sees the field.
  const hydrogen = new Map(doc.home.asteroids || []);
  for (const item of replay.statics) {
    if (item.kind === "AsteroidField" && hydrogen.has(item.id)) {
      item.hydro = hydrogen.get(item.id);
    }
  }
  document.getElementById("loading").hidden = true;
  if (!home.fitted) {
    resize();
    fit();
    home.fitted = true;
  }
  placePlayback(homeLive(), newRun, Boolean(home.timeline));
  // A recording has no Quantum Star beside it.
  document.getElementById("star-switch").hidden = Boolean(home.timeline);
  updatePanels();
}

// The state at the moment shown: for a recorded document, the last one written by then (each holds its time, t).
function homeState() {
  if (!home.doc || shownStar !== "home") {
    return null;
  }
  if (home.timeline) {
    let low = 0, high = home.timeline.length - 1;
    while (low < high) {
      const middle = (low + high + 1) >> 1;
      if (home.timeline[middle].t <= playback.t) {
        low = middle;
      } else {
        high = middle - 1;
      }
    }
    if (low !== home.stateIndex) {
      home.stateIndex = low;
      home.doc.home = home.timeline[low];
      updatePanels();
    }
  }
  return home.doc.home;
}

// The replay viewer's time bar under the map, for a recorded document: its buttons as the replay page labels them.
function showRecordingBar() {
  document.body.classList.add("recording");
  const labels = { "to-start": '<img src="art/Restart.png" alt="Start">', "back-5": "-5s", "back-frame": "&#9664;", "forward-frame": "&#9654;", "forward-5": "+5s", follow: "Follow", fit: "Fit" };
  for (const [id, html] of Object.entries(labels)) {
    document.getElementById(id).innerHTML = html;
  }
  document.getElementById("play-icon").src = "art/play.png";
  document.getElementById("speed").innerHTML = RECORDING_SPEEDS.map((speed) => `<option value="${speed}"${speed === 1 ? " selected" : ""}>${speed}x</option>`).join("");
}

// Seconds gone since the document's state, at the moment shown: on the replay's clock while live, else on the wall
// clock since the document was written, as the server plays the star on meanwhile.
function sinceState() {
  if (!home.doc) {
    return 0;
  }
  if (home.timeline) {
    return playback.t - home.doc.home.t;
  }
  return homeLive() ? playback.t - home.doc.home.t : (Date.now() - home.doc.updated) / 1000;
}

function left(seconds) {
  return Math.max(0, seconds - sinceState());
}

// A time as the game writes it (ClientUtils.getFormattedTime with every part shown from the first): 1d 4h 0m 5s.
function gameTime(seconds) {
  let rest = Math.max(0, Math.round(seconds));
  const parts = [[86400, "d"], [3600, "h"], [60, "m"]];
  let out = "";
  let started = false;
  for (const [size, unit] of parts) {
    const count = Math.floor(rest / size);
    rest %= size;
    if (count > 0 || started) {
      out += `${count}${unit} `;
      started = true;
    }
  }
  return `${out}${rest}s`;
}

// A whole number as the game shows a price (UnityUtils.FormatPriceForDisplay): groups of three split by a space.
function gamePrice(value) {
  return Math.round(value).toLocaleString("en-US").replace(/,/g, " ");
}

// ---------- the map ----------

function sectorByNumber(number) {
  const row = home.doc?.home.sectors.find((sector) => sector[2] === number);
  return row ? sectorAt(row[0], row[1]) : null;
}

// Under the star and everything in the sectors: lighter outlines on hidden hexes a scanner could reveal, each scan in
// progress as the client shows it (Main.HexCellUnderExplorationPrefab on the sector, scaled to its edge, with the time
// left; ClientSector.SetUnderExploration and UpdateExploringTimeRemaining), and each linked warp lane (drawWarpLanes).
function homeGridDraw() {
  const state = homeState();
  if (!state) {
    return;
  }
  const radius = replay.edge * view.scale;
  context.lineWidth = 1;
  for (const [q, r, , kind] of state.sectors) {
    const sector = sectorAt(q, r);
    if (sector && kind === SCANNABLE) {
      hexPath(toScreen({ x: sector.x, y: -sector.y }), radius);
      context.strokeStyle = SCANNABLE_OUTLINE;
      context.stroke();
    }
  }
  for (const building of state.buildings) {
    const sector = building.scan && left(building.scan[1]) > 0 && sectorByNumber(building.scan[0]);
    if (sector) {
      drawScan(toScreen({ x: sector.x, y: -sector.y }), radius, left(building.scan[1]));
    }
  }
  drawWarpLanes(state);
  drawNextScan(radius);
  drawMoons(state);
  drawMinerPrograms(state, radius);
}

// The hub at the other end of a warp lane hub's lane while the client shows it linked (the document's lane, which
// counts down with the rest), else null.
function linkedHub(building) {
  const lane = building?.lane;
  return lane && lane[0] >= 0 && lane[1] >= 0 && left(lane[1]) > 0 ? lane[0] : null;
}

// Each linked warp lane, once: the hub's ActiveBeam from it to the hub it is linked to (WarpLaneHubStateManager
// .UpdateState; render.json "warpLaneHubs"), a line of its texture as wide as the line renderer, the texture repeating
// along the lane and scrolling as F3DBeam sets it (SetBeamPositions, Update).
function drawWarpLanes(state) {
  for (const building of state.buildings) {
    const other = linkedHub(building);
    if (other === null || (other < building.id && linkedHub(state.buildings.find((entry) => entry.id === other)) === building.id)) {
      continue;
    }
    const from = replay.statics.find((entry) => entry.id === building.id);
    const to = from && replay.statics.find((entry) => entry.id === other);
    const beam = from && art.render.warpLaneHubs?.[from.model]?.beam;
    const texture = beam && image(beam.image);
    if (!to || !texture) {
      continue;
    }
    const start = toScreen({ x: from.x, y: -from.y });
    const end = toScreen({ x: to.x, y: -to.y });
    const pixels = unityPixels();
    const width = beam.width * pixels;
    const tile = pixels / beam.repeat;
    const shift = (((performance.now() / 1000) * beam.scroll) % 1) * tile;
    const pattern = context.createPattern(texture, "repeat");
    pattern.setTransform(new DOMMatrix([tile / texture.naturalWidth, 0, 0, width / texture.naturalHeight, -shift, -width / 2]));
    context.save();
    context.globalCompositeOperation = beam.blend === "add" ? "lighter" : "source-over";
    context.translate(start.x, start.y);
    context.rotate(Math.atan2(end.y - start.y, end.x - start.x));
    context.fillStyle = pattern;
    context.fillRect(0, -width / 2, Math.hypot(end.x - start.x, end.y - start.y), width);
    context.restore();
  }
}

// The next scan of the account's scan plan (the live document's nextScan), which the game does
// not show: its hex outlined and faintly filled, and what it would hold if revealed (nextScan.layout, the game's own
// reveal run on a copy of the star): planets, moons, asteroid fields, Cerberus bases and the Cerberus group, dimmed, and
// at full strength while a click has its requirements open (home.nextScanOpen). With a scan planned by the scan job the
// layout is the plan's, at the counter it finishes on (nextScan.planned), and the hex stays while it is scanned;
// otherwise it is at the counter now and changes with each roll. Without a layout, what the plan expects is drawn dimmed
// at the hex's centre. A click on the hex lists what the scan needs (nextScanText), or, once scanning, what it will reveal.
const NEXT_SCAN_ALPHA = 0.35;
const NEXT_SCAN_TYPES = { planet: "planet", base: "Cerberus base", empty: "empty sector", anomaly: "Blue Star anomaly" };

function drawNextScan(radius) {
  const next = home.doc?.nextScan;
  const sector = next && sectorByNumber(next.hex);
  if (!sector) {
    return;
  }
  const ratio = window.devicePixelRatio || 1;
  const at = toScreen({ x: sector.x, y: -sector.y });
  const open = Boolean(home.nextScanOpen);
  const row = next.rows?.[0];
  context.save();
  hexPath(at, radius);
  context.fillStyle = open ? "rgba(140, 205, 255, 0.12)" : "rgba(140, 205, 255, 0.07)";
  context.fill();
  context.setLineDash([6 * ratio, 6 * ratio]);
  context.lineWidth = 1.5 * ratio;
  context.strokeStyle = open ? "rgba(140, 205, 255, 0.9)" : "rgba(140, 205, 255, 0.55)";
  context.stroke();
  context.restore();
  if (next.layout) {
    drawNextScanLayout(next.layout, open ? 1 : NEXT_SCAN_ALPHA);
  } else if (row?.planetModel) {
    const look = planetImage(row.planetModel);
    if (look?.complete && look.naturalWidth) {
      const width = (art.render.planets[row.planetModel] || 1.6) * planetScale({}) * unityPixels();
      const height = width * (look.naturalHeight / look.naturalWidth);
      context.save();
      context.globalAlpha = NEXT_SCAN_ALPHA;
      context.drawImage(look, at.x - width / 2, at.y - height / 2, width, height);
      context.restore();
    }
  } else if (row?.baseModel && art.render.bases?.[row.baseModel]) {
    drawLayers(art.render.bases[row.baseModel], at, unityPixels() * baseGrowth(row.baseModel), { alpha: NEXT_SCAN_ALPHA });
  } else if (next.type === "anomaly" && art.render.prefabs.bsAnomaly) {
    drawLayers(art.render.prefabs.bsAnomaly, at, unityPixels(), { alpha: NEXT_SCAN_ALPHA });
  }
  context.save();
  context.font = `${12 * ratio}px "Roboto Condensed", sans-serif`;
  context.textAlign = "center";
  context.textBaseline = "middle";
  context.fillStyle = "rgba(200, 225, 255, 0.8)";
  const counter = next.layout ? ` (counter ${next.layout.counter})` : "";
  context.fillText(`Next scan ${next.scan}: ${NEXT_SCAN_TYPES[next.type] || next.type}${counter}`, at.x, at.y + 0.8 * radius);
  context.restore();
}

// The layout drawn as the real objects are: asteroid fields and planets as drawStatics draws them, moons as drawMoons
// does, a base's prefab without its weapon indicators (it has no fitted weapons), and each Cerberus ship's model in the
// Cerberus colour facing the client's idle heading, as a ship spawner shows its ships to come (drawSpawners).
function drawNextScanLayout(layout, alpha) {
  for (const field of layout.asteroids || []) {
    drawLayers(asteroidLook(field), toScreen({ x: field.x, y: -field.y }), unityPixels(), { rotation: awayFromStar(field), alpha });
  }
  for (const planet of layout.planets || []) {
    context.save();
    context.globalAlpha = alpha;
    drawPlanet(planet, toScreen({ x: planet.x, y: -planet.y }), null);
    context.restore();
  }
  const moonLayers = (art.render.prefabs.moon || []).filter((layer) => !layer.path.includes("InfoRing"));
  for (const moon of layout.moons || []) {
    drawLayers(moonLayers, toScreen({ x: moon.x, y: -moon.y }), (moon.size / 100) * unityPixels(), { rotation: -Math.atan2(moon.y, moon.x), alpha });
  }
  for (const station of layout.bases || []) {
    const layers = art.render.bases?.[station.model];
    if (layers) {
      drawLayers(layers, toScreen({ x: station.x, y: -station.y }), unityPixels() * baseGrowth(station.model),
        { alpha, filter: (layer) => !/CerberusStationWeaponIndicator/.test(layer.path) });
    }
  }
  const colour = art.render.palette.CerberusColor;
  for (const ship of layout.ships || []) {
    const layers = shipLayers(ship);
    const hull = art.ships[ship.model]?.sprite;
    drawLayers(layers, toScreen({ x: ship.x, y: -ship.y }), shipUnitPixels(ship), {
      rotation: IDLE_HEADING,
      alpha,
      colourFor: (layer) => (colour && (layer.image === hull || layers.length === 1) ? colour : null),
    });
  }
}

// What the next planned scan needs, in the order it is done: the planet upgrades that raise the credit cap to its
// largest payment, the scanner to build, the scan, and colonising a planet it finds. What is already met says so.
function nextScanText(next) {
  const row = next.rows?.[0];
  const reveals = row
    ? [row.planets.length ? row.planets.join(" and ") : null, row.bases ? `${row.bases} Cerberus base` : null,
      row.moons ? `${row.moons} moons` : null, `${row.asteroids} asteroids`, `${gamePrice(row.hydrogenPerDay)} hydrogen a day`].filter(Boolean).join(", ")
    : "";
  const lines = [`Next scan ${next.scan} of the plan: hex ${next.hex}, ${NEXT_SCAN_TYPES[next.type] || next.type}`];
  if (row) {
    lines.push(`Reveals ${row.name}: ${reveals}`);
  }
  if (next.others?.length) {
    lines.push(`The counter could give ${next.others.join(" or ")} instead: check the type with a dry run first`);
  }
  if (next.layout) {
    const counts = {};
    for (const ship of next.layout.ships || []) {
      const name = `${art.shipNames[ship.name] || ship.name} ${ship.level}`;
      counts[name] = (counts[name] || 0) + 1;
    }
    const group = Object.entries(counts).map(([name, count]) => `${count} ${name}`).join(", ");
    lines.push(`Cerberus: ${group || "none"}`);
    if (next.planned) {
      const finish = next.planned.finish ? new Date(next.planned.finish).toLocaleString([], { weekday: "short", hour: "2-digit", minute: "2-digit" }) : "unknown";
      lines.push(`Shown as the scan job's plan reveals it, at counter ${next.planned.counter}, finishing ${finish}`);
    } else {
      lines.push(`Shown as revealed at counter ${next.layout.counter}, the counter now: each roll moves it, so the real layout`,
        "comes from the counter when the scan finishes, which the scan job steers");
    }
  }
  if (next.planned?.started) {
    lines.unshift("Scanning now");
    return lines.join("\n");
  }
  lines.push("", "Needs, in order:");
  let step = 1;
  let spend = 0;
  const cap = `credit cap ${gamePrice(next.storageNeeded)} for the largest payment (now ${gamePrice(next.creditCap)})`;
  if (next.creditCap >= next.storageNeeded) {
    lines.push(`${step++}. ${cap}: met`);
  } else {
    lines.push(`${step++}. ${cap}:`);
    for (const upgrade of next.upgrades || []) {
      lines.push(`   upgrade ${upgrade.planet} in hex ${upgrade.hex} from level ${upgrade.from} to ${upgrade.to}: ${gamePrice(upgrade.cost)} credits, ${gameTime(upgrade.seconds)}, +${gamePrice(upgrade.storage)} storage`);
      spend += upgrade.cost;
    }
    if (next.shortAfterUpgrades > 0) {
      lines.push(`   still ${gamePrice(next.shortAfterUpgrades)} short with every upgrade Red Star level ${next.redStarLevel} allows: a higher Red Star level is needed`);
    }
  }
  const scanner = next.scanner;
  if (scanner) {
    const redStar = scanner.redStarLevel > next.redStarLevel ? `, needs Red Star level ${scanner.redStarLevel} (now ${next.redStarLevel})` : "";
    if (scanner.state === "build") {
      lines.push(`${step++}. build scanner ${scanner.level} in hex ${scanner.hex}: ${gamePrice(scanner.cost)} credits, ${gameTime(scanner.seconds)}${redStar}`);
      spend += scanner.cost;
    } else if (scanner.state === "building") {
      lines.push(`${step++}. scanner ${scanner.level} in hex ${scanner.hex}: being built, ${gameTime(left(scanner.secondsLeft))} left`);
    } else {
      lines.push(`${step++}. scanner ${scanner.level} in hex ${scanner.hex}: built`);
    }
  }
  lines.push(`${step++}. the scan with scanner ${next.scannerLevel}: ${gamePrice(next.scanCost)} credits, ${gameTime(next.scanSeconds)}`);
  spend += next.scanCost;
  if (next.colonise > 0) {
    lines.push(`${step++}. colonise the planet: ${gamePrice(next.colonise)} credits`);
    spend += next.colonise;
  }
  lines.push("", `Credits: ${gamePrice(spend)} to spend, ${gamePrice(next.credits)} now`);
  return lines.join("\n");
}

// Each busy Miner's program on its hexes, as the client marks them while a program is set (Main.MinerRouteIndicatorPrefab
// on the sector, scaled to its edge, with the order in its number; ClientSector.SetMinerRouteIndicator): the prefab's
// HexScanGrid as a filled hex of its colour, its corner marks as the hex's outline in theirs, and the number. The viewer
// shows them for as long as the Miner works through the program.
function drawMinerPrograms(state, unitPixels) {
  const layers = art.render.prefabs.minerRoute || [];
  const grid = layers.find((layer) => layer.mesh === "HexScanGrid");
  const corner = layers.find((layer) => layer.kind === "sprite");
  const text = layers.find((layer) => layer.kind === "text");
  for (const miner of state.miners || []) {
    if (!miner.busy) {
      continue;
    }
    miner.program.forEach((hex, index) => {
      const sector = sectorByNumber(hex);
      if (!sector) {
        return;
      }
      const at = toScreen({ x: sector.x, y: -sector.y });
      const radius = 0.404 * (grid ? Math.hypot(grid.m[0], grid.m[1]) : 1.92) * unitPixels;
      context.save();
      if (grid) {
        const { rgb, alpha } = drawable(grid.colour, grid.blend);
        hexPath(at, radius);
        context.globalAlpha = alpha;
        context.fillStyle = cssColour(rgb, 1);
        context.fill();
      }
      if (corner) {
        const { rgb, alpha } = drawable(corner.colour, corner.blend);
        hexPath(at, radius);
        context.globalAlpha = alpha;
        context.lineWidth = window.devicePixelRatio || 1;
        context.strokeStyle = cssColour(rgb, 1);
        context.stroke();
      }
      if (text) {
        // A TextMesh line is taken as CharacterSize * FontSize / 10 of its transform's units tall.
        const height = ((text.characterSize * text.fontSize) / 10) * Math.hypot(text.m[0], text.m[1]) * unitPixels;
        context.globalAlpha = 1;
        context.font = `${Math.max(10 * (window.devicePixelRatio || 1), height)}px "Roboto Condensed", sans-serif`;
        context.textAlign = "center";
        context.textBaseline = "middle";
        context.fillStyle = cssColour(text.colour.slice(0, 3), text.colour[3]);
        context.fillText(String(index + 1), at.x + text.m[4] * unitPixels, at.y - text.m[5] * unitPixels);
      }
      context.restore();
    });
  }
}

// ---------- moons and shipments ----------

// A moon's place at the moment shown: its orbit's angle moves on 359 degrees a period from the document's, about the
// orbit's centre, anticlockwise (LogicOrbitComponent.updateAngle, which steps it in whole degrees).
function moonAt(moon) {
  const angle = ((moon.angle + (359 * sinceState()) / moon.period) * Math.PI) / 180;
  return { x: moon.centre[0] + moon.radius * Math.cos(angle), y: moon.centre[1] + moon.radius * Math.sin(angle) };
}

// Each moon as ClientMoon draws it: the moon prefab at MoonSize / 100, its image and shadow turned so the lit side faces
// the star (RotateLitSideTowardSun), and its orbit once the view is zoomed in to the camera's MoonRevealZoomFactor: a
// LineRenderer 0.125 units wide in the orbit material's colour, added. Its texture (moonOrbit01) is a bright line a
// thirty-second of that width with a glow fading out to the edges at about a quarter strength, drawn as a thin line
// in a faint wide one.
function drawMoons(state) {
  const layers = (art.render.prefabs.moon || []).filter((layer) => !layer.path.includes("InfoRing"));
  const orbit = art.render.moonOrbit;
  const showOrbits = orbit?.revealZoom != null && zoomState().normalised <= orbit.revealZoom;
  for (const moon of state.moons || []) {
    if (showOrbits) {
      const { rgb, alpha } = drawable(orbit.colour, orbit.blend);
      const centre = toScreen({ x: moon.centre[0], y: -moon.centre[1] });
      context.save();
      context.globalCompositeOperation = BLENDS[orbit.blend] || "source-over";
      context.strokeStyle = cssColour(rgb, 1);
      for (const [width, strength] of [[orbit.width * unityPixels(), 0.12], [window.devicePixelRatio || 1, 1]]) {
        context.globalAlpha = alpha * strength;
        context.lineWidth = Math.max(1, width);
        context.beginPath();
        context.arc(centre.x, centre.y, moon.radius * view.scale, 0, Math.PI * 2);
        context.stroke();
      }
      context.restore();
    }
    const place = moonAt(moon);
    drawLayers(layers, toScreen({ x: place.x, y: -place.y }), (moon.size / 100) * unityPixels(), { rotation: -Math.atan2(place.y, place.x) });
  }
}

// A planet's or moon's shipment ring (render.json "rings", ShipmentsInfoRing): the ring and the bar in the light yellow,
// green with a paid crystal shipment among them, red when it cannot make more now; the bar's foreground grows from its
// background's left edge to the share of the most it holds. sx and sy are canvas pixels to the ring's units.
function drawShipmentRing(ring, at, sx, sy, shipments) {
  const [count, most, crystal, blocked] = shipments;
  const palette = art.render.palette;
  const colour = blocked ? palette.RedPreset_Light : crystal ? palette.GreenPreset_Light : palette.YellowPreset_Light;
  const share = clamp01(count / Math.max(1, most));
  const own = (layer) => layer.path.split("/").pop();
  const background = ring.layers.find((layer) => own(layer) !== ring.parts.Fillbar && layer.path.includes("Fillbar"));
  drawLayers(ring.layers, at, 1, {
    filter: (layer) => share > 0 || own(layer) !== ring.parts.Fillbar,
    colourFor: (layer) => ([ring.parts.Ring, ring.parts.Fillbar, ring.parts.ShipmentsImage].includes(own(layer)) && colour ? colour : null),
    matrixFor: (layer) => {
      let [a, b, c, d, e, f] = layer.m;
      if (own(layer) === ring.parts.Fillbar && background) {
        const full = background.m[0];
        const leftEdge = background.m[4] - full / 2;
        a = full * share;
        e = leftEdge + a / 2;
      }
      return [a * sx, b * sy, c * sx, d * sy, e * sx, f * sy];
    },
  });
}

// The game's count panel (Main.NumShipmentIndicator: a shipment icon and the number), which ShipmentIndicator puts
// over a planet or moon while it is picked as a destination; here it shows whenever shipments wait. Its parts draw in
// sorting order, the number at the 210 ShipmentIndicator gives it: the dark backing, the number, the icon. unitPixels
// is canvas pixels to the panel's units.
const NUMBER_SORTING_ORDER = 210;
function drawShipmentCount(at, unitPixels, count) {
  const layers = art.render.prefabs.numShipments || [];
  const sprites = layers.filter((layer) => layer.kind !== "text");
  drawLayers(sprites.filter((layer) => layer.order < NUMBER_SORTING_ORDER), at, unitPixels);
  for (const layer of layers.filter((entry) => entry.kind === "text")) {
    // A TextMesh line is taken as CharacterSize * FontSize / 10 of its transform's units tall; ShipmentIndicator sets
    // its colour to white.
    const height = ((layer.characterSize * layer.fontSize) / 10) * Math.hypot(layer.m[0], layer.m[1]) * unitPixels;
    context.save();
    context.font = `${height}px "Roboto Condensed", sans-serif`;
    context.textAlign = "center";
    context.textBaseline = "middle";
    context.fillStyle = "#fff";
    context.fillText(String(count), at.x + layer.m[4] * unitPixels, at.y - layer.m[5] * unitPixels);
    context.restore();
  }
  drawLayers(sprites.filter((layer) => layer.order >= NUMBER_SORTING_ORDER), at, unitPixels);
}

// Every planet's and moon's ring, and its count when shipments wait. A planet's ring sits planetInfoRingOffsetY times its
// scale above it at that scale, and its count panel one scale above it (ClientPlanet.Refresh, InitializeShipmentIndicator);
// a moon's ring sits where the prefab puts it within the moon at (0.37, 0.57), and its count panel half a unit above it,
// both in the moon's scale (ClientMoon).
function drawShipments(state) {
  const rings = art.render.rings || {};
  const pixels = unityPixels();
  for (const planet of state.planets) {
    const item = planet.shipments && replay.statics.find((entry) => entry.id === planet.id);
    if (!item || !rings.planet) {
      continue;
    }
    const scale = planetScale(item);
    const centre = toScreen({ x: item.x, y: -item.y });
    const ringAt = { x: centre.x + rings.planet.at[0] * pixels, y: centre.y - (art.render.planetInfoRingOffsetY ?? 0.6) * scale * pixels };
    drawShipmentRing(rings.planet, ringAt, scale * pixels, scale * pixels, planet.shipments);
    if (planet.shipments[0] > 0) {
      drawShipmentCount({ x: centre.x, y: centre.y - scale * pixels }, pixels, planet.shipments[0]);
    }
  }
  for (const moon of state.moons || []) {
    if (!moon.shipments || !rings.moon) {
      continue;
    }
    const scale = moon.size / 100;
    const place = moonAt(moon);
    const centre = toScreen({ x: place.x, y: -place.y });
    const ringAt = { x: centre.x + rings.moon.at[0] * scale * pixels, y: centre.y - rings.moon.at[1] * scale * pixels };
    drawShipmentRing(rings.moon, ringAt, 0.37 * scale * pixels, 0.57 * scale * pixels, moon.shipments);
    if (moon.shipments[0] > 0) {
      drawShipmentCount({ x: centre.x, y: centre.y - 0.5 * scale * pixels }, scale * pixels, moon.shipments[0]);
    }
  }
}

// The scan prefab's meshes are drawn from their shapes, which export_render.py does not carry: HexScanBorder a flat
// topped hex ring of radius 0.404 (outer) and 0.393 (inner), HexScanGrid a filled hex of radius 0.404, both in the
// prefab's units before their layer's scale. The grid's texture is not drawn.
function drawScan(at, unitPixels, secondsLeft) {
  const layers = art.render.prefabs.underExploration || [];
  for (const layer of layers) {
    const scale = Math.hypot(layer.m[0], layer.m[1]);
    const { rgb, alpha } = drawable(layer.colour, layer.blend);
    context.save();
    context.globalCompositeOperation = BLENDS[layer.blend] || "source-over";
    context.globalAlpha = Math.min(1, alpha);
    if (layer.kind === "mesh" && layer.mesh === "HexScanGrid") {
      hexPath(at, 0.404 * scale * unitPixels);
      context.fillStyle = cssColour(rgb, 1);
      context.fill();
    } else if (layer.kind === "mesh" && layer.mesh === "HexScanBorder") {
      hexPath(at, 0.3985 * scale * unitPixels);
      context.lineWidth = Math.max(1, 0.011 * scale * unitPixels);
      context.strokeStyle = cssColour(rgb, 1);
      context.stroke();
    } else if (layer.kind === "quad") {
      context.restore();
      drawLayers([layer], at, unitPixels);
      continue;
    } else if (layer.kind === "text") {
      // A TextMesh line is taken as CharacterSize * FontSize / 10 of its transform's units tall.
      const ratio = window.devicePixelRatio || 1;
      const height = (layer.characterSize * layer.fontSize) / 10 * scale * unitPixels;
      context.font = `${Math.max(9 * ratio, height)}px "Roboto Condensed", sans-serif`;
      context.textAlign = "center";
      context.textBaseline = "middle";
      context.fillStyle = cssColour(rgb, 1);
      context.fillText(gameTime(secondsLeft), at.x + layer.m[4] * unitPixels, at.y - layer.m[5] * unitPixels);
    }
    context.restore();
  }
}

// Over everything: each building's construction or scan bar (the building frame's building_or_upgrading_indicator,
// a SpriteFillbar whose foreground the client scales to the share done, ClientSpaceBuilding.UpdateConstructOrUpgradeFillbar),
// or for a linked warp lane hub the share of the lane's time left, and the Blue Star anomaly (Main.BSAnomalyPrefab),
// which is not among the replay's static objects.
function homeDraw(frame, ships) {
  const state = homeState();
  if (!state) {
    return;
  }
  drawShipments(state);
  drawCargoCounts(state, ships);
  drawMinerHydrogen(state, ships);
  if (state.anomaly && art.render.prefabs.bsAnomaly) {
    drawLayers(art.render.prefabs.bsAnomaly, toScreen({ x: state.anomaly[0], y: -state.anomaly[1] }), unityPixels());
  }
  const frameLayers = (art.render.prefabs.buildingFrame || []).filter((layer) => layer.path.includes("building_or_upgrading_indicator"));
  for (const building of state.buildings) {
    const timer = building.construction || (building.scan && [building.scan[1], building.scan[2]]);
    const lane = !timer && linkedHub(building) !== null ? building.lane : null;
    const item = (timer || lane) && replay.statics.find((entry) => entry.id === building.id);
    // The bar goes when the work is done, which a document written before then can only count down to.
    if (!item || (timer && left(timer[0]) <= 0)) {
      continue;
    }
    const share = lane ? clamp01(left(lane[1]) / Math.max(1, lane[2])) : clamp01(1 - left(timer[0]) / Math.max(1, timer[1]));
    drawLayers(frameLayers, toScreen({ x: item.x, y: -item.y }), unityPixels(), {
      // The prefab authors the fill at 0.8 of its width, as the ship bars' (viewer.js drawBars).
      matrixFor: (layer) => {
        if (!layer.path.endsWith("_fillbar")) {
          return null;
        }
        const [a, b, c, d, e, f] = layer.m;
        const leftEdge = e - a / 2;
        const width = (a / 0.8) * share;
        return [width, b, c, d, leftEdge + width / 2, f];
      },
    });
  }
}

// Whether a warp lane hub shows its active look, for viewer.js: EnabledRoot while its lane has time left, DisabledRoot
// otherwise (WarpLaneHubStateManager.UpdateState; render.json "warpLaneHubs").
function homeLaneActive(id) {
  return linkedHub(homeState()?.buildings.find((entry) => entry.id === id)) !== null;
}

// Whether a building is at work, for viewer.js to show its working indicator: scanning, as the document says, or
// researching (ClientSpaceBuilding.IsBuildingWorking).
function homeBuildingWorking(id) {
  const building = homeState()?.buildings.find((entry) => entry.id === id);
  return Boolean(building?.working) && (!building.scan || left(building.scan[1]) > 0);
}

// What a transport or drone carries, as bars in the ship's cargo bay, stacked as the client stacks them
// (TransportShipmentIcon.RecreateShipmentIcons under ShipModel.ShipmentsArea; render.json "shipCargo"): from the bay's
// startY upwards, a slot maxScale over the hold in y scale, each bar starting half its y scale above the last (the
// client's own step for a sprite half a unit tall). The shipments come first, one YellowPreset bar for all of them
// beyond five slots or in a hold over five, else one bar a slot; then a bar for each artifact in its module type's
// colour, a boosted one flashing (SpriteRendererColorFlash). viewer.js draws them among the ship's layers by sorting
// order, so the hull's top covers their edges and the bay's background shows behind them.
function homeCargoLayers(id, info) {
  const state = homeState();
  const bay = art.render.shipCargo?.[info.model];
  const cargo = state?.cargo?.find(([ship]) => ship === id);
  if (!bay || !cargo || cargo[2] <= 0 || cargo[1] <= 0) {
    return null;
  }
  const [, used, total] = cargo;
  const yellow = art.render.palette.YellowPreset || [1, 0.89, 0.25, 1];
  const moduleColours = art.render.palette.ModuleColorsByType || [];
  const artifacts = (state.artifacts || []).filter(([carrier]) => carrier === id);
  const shipmentSlots = used - artifacts.reduce((sum, [, , slots]) => sum + slots, 0);
  const bars = shipmentSlots > 5 || (shipmentSlots > 0 && total > 5) ? [[shipmentSlots, yellow]] : Array.from({ length: Math.max(0, shipmentSlots) }, () => [1, yellow]);
  for (const [, type, slots, boosted] of artifacts) {
    const colour = moduleColours[type] || yellow;
    bars.push([slots, boosted ? [...colour.slice(0, 3), 0.55 + 0.45 * Math.sin(performance.now() / 150)] : colour]);
  }
  const perSlot = bay.maxScale / total;
  const [boxX, boxY, boxWidth, boxHeight] = bay.box;
  let foot = bay.startY;
  return bars.map(([slots, colour]) => {
    const scale = perSlot * slots;
    const local = [boxWidth * bay.width, 0, 0, -boxHeight * scale, bay.x + boxX * bay.width, foot + boxY * scale];
    foot += scale / 2;
    return { kind: "sprite", path: "cargo", image: bay.image, m: composeMatrix(bay.area, local), blend: "normal", colour, order: bay.order };
  });
}

// The slots in use against the hold, beside each transport and drone carrying anything. The scan counter's levers are
// marked only while in use: the strategic artifact (the brake) at the planet or moon it is
// parked on, and a Miner while a scan keeps it at work (the document's levers.speedUp). The game has no such labels; the
// bars in the bay are its only sign.
function drawCargoCounts(state, ships) {
  const yellow = art.render.palette.YellowPreset || [1, 0.89, 0.25, 1];
  const ratio = window.devicePixelRatio || 1;
  for (const [id, used, total] of state.cargo || []) {
    const ship = ships?.get(id);
    const info = replay.ships[id];
    if (!ship || !info || total <= 0 || used <= 0) {
      continue;
    }
    const at = toScreen(ship);
    context.save();
    context.font = `${11 * ratio}px "Roboto Condensed", sans-serif`;
    context.textBaseline = "middle";
    context.fillStyle = cssColour(yellow, 1);
    context.fillText(`${used}/${total}`, at.x + Math.max(10 * ratio, 0.45 * shipUnitPixels(info)), at.y);
    context.restore();
  }
  const parked = state.strategic?.where === "holder" ? strategicHolderAt(state) : null;
  if (parked) {
    const at = toScreen(parked);
    context.save();
    context.font = `${11 * ratio}px "Roboto Condensed", sans-serif`;
    context.textBaseline = "middle";
    context.fillStyle = "#ffffff";
    context.fillText("strategic artifact (slow down)", at.x + 14 * ratio, at.y + 14 * ratio);
    context.restore();
  }
  for (const miner of home.doc?.levers?.speedUp ? state.miners || [] : []) {
    const ship = ships?.get(miner.id);
    const info = replay.ships[miner.id];
    if (!ship || !info || !miner.busy) {
      continue;
    }
    const at = toScreen(ship);
    context.save();
    context.font = `${11 * ratio}px "Roboto Condensed", sans-serif`;
    context.textBaseline = "middle";
    context.fillStyle = "#ffffff";
    context.fillText("strategic Miner (speed up)", at.x + Math.max(10 * ratio, 0.45 * shipUnitPixels(info)), at.y);
    context.restore();
  }
}

// Where the strategic artifact is parked, in world units with y up: its planet from the replay's static objects, or its
// moon where it is on its orbit now (moonAt).
function strategicHolderAt(state) {
  const id = state.strategic.id;
  const planet = replay.statics.find((entry) => entry.id === id && (state.planets || []).some((each) => each.id === id));
  if (planet) {
    return { x: planet.x, y: -planet.y };
  }
  const moon = (state.moons || []).find((each) => each.id === id);
  if (moon) {
    const place = moonAt(moon);
    return { x: place.x, y: -place.y };
  }
  return null;
}

// The research station's eight artifact boxes (Artifact8Indicator.SetForComponent): the station's research in the
// client's order (GetOrderedResearchQueue: under research, queued, ready to collect), each box its artifact's module
// type colour (Main.ModuleColorsByType, by LogicModuleData.ModuleSlotType), and the rest black.
const MODULE_SLOT_TYPES = ["Trade", "Mining", "Support", "Weapon", "Shield", "Drone"];
const RESEARCH_ORDER = { 1: 0, 0: 1, 2: 2 };

function orderedResearch(building) {
  return [...(building?.research?.items || [])].sort((a, b) => RESEARCH_ORDER[a[0]] - RESEARCH_ORDER[b[0]]);
}

function homeBuildingColour(id, layer) {
  const box = /ArtifactBox(\d+)$/.exec(layer.path);
  if (!box) {
    return null;
  }
  const building = homeState()?.buildings.find((entry) => entry.id === id);
  if (!building?.research) {
    return null;
  }
  const item = orderedResearch(building)[Number(box[1]) - 1];
  const colour = item && art.render.palette.ModuleColorsByType?.[MODULE_SLOT_TYPES.indexOf(item[3])];
  return colour ? [...colour.slice(0, 3), 1] : [0, 0, 0, 1];
}

// A Quantum Star member gate's eight artifact boxes (Artifact8Indicator.SetForStorage, ColorBoxes): the artifacts in
// the gate's storage in its order, each box its artifact's module type colour, and the rest black. The account's own
// gate is read from the live document's controls, the others from the watch's last document.
function quantumGateColour(id, layer) {
  const box = /ArtifactBox(\d+)$/.exec(layer.path);
  if (!box) {
    return null;
  }
  const own = shownControls()?.gates?.find((gate) => gate.id === id);
  const watched = (quantum.watch?.state?.gates || []).find((gate) => gate.id === id)?.storage;
  const item = (own || watched)?.artifacts?.[Number(box[1]) - 1];
  const colour = item && art.render.palette.ModuleColorsByType?.[MODULE_SLOT_TYPES.indexOf(item.type)];
  return colour ? [...colour.slice(0, 3), 1] : [0, 0, 0, 1];
}

// The research station as the game's selection panel shows it (ClientSpaceBuilding.GetSelectionAreaDescription):
// "Researching" with the time left and the share done (1 - time left / the artifact's research time), and here the
// queue and the artifacts ready to collect as well.
function researchText(building) {
  const items = orderedResearch(building);
  const name = (item) => `${item[3]} artifact, Red Star ${item[2]}`;
  const lines = [`Research station: ${items.length} of ${building.research.slots} slots in use`];
  for (const item of items) {
    if (item[0] === 1) {
      const remaining = left(item[1]);
      const share = item[5] > 0 ? ` (${Math.round(100 * (1 - remaining / item[5]))}% done)` : "";
      lines.push(`Researching: ${name(item)}, ${gameTime(remaining)} left${share}`);
    } else if (item[0] === 0) {
      lines.push(`Queued: ${name(item)}, ${gameTime(item[1])} to research`);
    } else {
      lines.push(`Ready to collect: ${name(item)}, ${gamePrice(item[4])} credits`);
    }
  }
  return lines.join("\n");
}

// A Miner's hydrogen aboard against its hold, under it, in the HUD's hydrogen colour (FuelDisplayPanel DefaultColor).
// The game shows these only in its selection panel (SelectionBar.MinerArea); here they are always on.
function drawMinerHydrogen(state, ships) {
  const colour = panelColours("HydrogenDisplay")?.DefaultColor || [0.78, 0.7, 1, 1];
  const ratio = window.devicePixelRatio || 1;
  for (const miner of state.miners || []) {
    const ship = ships?.get(miner.id);
    const info = replay.ships[miner.id];
    if (!ship || !info || !miner.hydrogen) {
      continue;
    }
    const at = toScreen(ship);
    const below = Math.max(14 * ratio, 0.45 * shipUnitPixels(info));
    context.save();
    context.font = `${11 * ratio}px "Roboto Condensed", sans-serif`;
    context.textAlign = "center";
    context.textBaseline = "top";
    context.fillStyle = "rgba(0, 0, 0, 0.6)";
    const text = `${gamePrice(miner.hydrogen[0])} / ${gamePrice(miner.hydrogen[1])}`;
    const width = context.measureText(text).width + 6 * ratio;
    context.fillRect(at.x - width / 2, at.y + below - 1 * ratio, width, 13 * ratio);
    context.fillStyle = cssColour(colour, 1);
    context.fillText(text, at.x, at.y + below);
    context.restore();
  }
}

// A click on an asteroid field shows the hydrogen left in it, on the research station its research (the game shows both
// in its selection panel), and on the next planned scan's hex what that scan needs; a click elsewhere, or a drag, hides
// it.
function bindMapTips() {
  const tipBox = document.getElementById("map-tip");
  let down = null;
  canvas.addEventListener("pointerdown", (event) => (down = { x: event.clientX, y: event.clientY }));
  canvas.addEventListener("click", (event) => {
    tipBox.hidden = true;
    if (!down || Math.hypot(event.clientX - down.x, event.clientY - down.y) > 5 || !replay) {
      return;
    }
    const ratio = window.devicePixelRatio || 1;
    const bounds = canvas.getBoundingClientRect();
    const point = { x: (event.clientX - bounds.left) * ratio, y: (event.clientY - bounds.top) * ratio };
    const reach = Math.max(18 * ratio, 300 * view.scale);
    let best = null;
    for (const item of replay.statics) {
      if (item.kind !== "AsteroidField" || (item.gone != null && playback.t >= item.gone) || (item.appeared != null && playback.t < item.appeared)) {
        continue;
      }
      const at = toScreen({ x: item.x, y: -item.y });
      const distance = Math.hypot(at.x - point.x, at.y - point.y);
      if (distance < reach && (!best || distance < best.distance)) {
        best = { item, distance };
      }
    }
    const station = replay.statics.find((item) => item.kind === "SpaceBuilding" && item.model === "station_research"
      && Math.hypot(toScreen({ x: item.x, y: -item.y }).x - point.x, toScreen({ x: item.x, y: -item.y }).y - point.y) < reach);
    const research = station && homeState()?.buildings.find((entry) => entry.id === station.id && entry.research);
    const next = shownStar === "home" ? home.doc?.nextScan : null;
    const nextSector = next && sectorByNumber(next.hex);
    const inNext = nextSector && Math.hypot(toScreen({ x: nextSector.x, y: -nextSector.y }).x - point.x, toScreen({ x: nextSector.x, y: -nextSector.y }).y - point.y) < 0.85 * replay.edge * view.scale;
    const opened = Boolean(inNext && !best && !research);
    if (home.nextScanOpen !== opened) {
      home.nextScanOpen = opened;
      playback.dirty = true;
    }
    if (!best && !research && !inNext) {
      return;
    }
    if (best) {
      const sector = homeState()?.sectors.find(([q, r]) => sectorAt(q, r) && Math.hypot(sectorAt(q, r).x - best.item.x, sectorAt(q, r).y - best.item.y) <= replay.edge);
      tipBox.textContent = `Asteroid field${sector ? ` in hex ${sector[2]}` : ""}: ${gamePrice(best.item.hydro || 0)} hydrogen`;
    } else if (research) {
      tipBox.textContent = researchText(research);
    } else {
      tipBox.textContent = nextScanText(next);
    }
    tipBox.hidden = false;
    // Kept inside the map: a long tip opens to the left of or above the click when it would run off the edge.
    const x = event.clientX - bounds.left + 12;
    const y = event.clientY - bounds.top + 12;
    tipBox.style.left = `${x + tipBox.offsetWidth > bounds.width ? Math.max(0, x - 24 - tipBox.offsetWidth) : x}px`;
    tipBox.style.top = `${y + tipBox.offsetHeight > bounds.height ? Math.max(0, y - 24 - tipBox.offsetHeight) : y}px`;
  });
}

// ---------- the HUD ----------

// Builds the HUD's nodes once, in the canvas's units, under one element scaled to the page (layoutHud). Each node is a
// RectTransform placed in its parent; a layout group places its children itself.
function buildHud(parts) {
  const root = document.getElementById("hud");
  root.innerHTML = "";
  const canvasRoot = document.createElement("div");
  canvasRoot.className = "node";
  canvasRoot.style.transformOrigin = "0 0";
  root.appendChild(canvasRoot);
  const refs = {};
  const placed = [];
  for (const [name, node] of Object.entries(parts || {})) {
    addNode(node, canvasRoot, name, refs, placed, null);
  }
  return { root: canvasRoot, refs, placed };
}

function addNode(node, parent, path, refs, placed, driven) {
  if (HUD_LEFT_OUT.test(node.name)) {
    return;
  }
  const element = document.createElement("div");
  element.className = "node";
  parent.appendChild(element);
  refs[path] = element;
  placed.push({ node, element, driven });
  if (node.image?.sprite) {
    element.appendChild(spriteElement(node.image));
  }
  if (node.text) {
    const text = document.createElement("div");
    text.className = "text";
    text.textContent = node.text.text;
    styleText(text, node);
    element.appendChild(text);
    element.dataset.text = "1";
  }
  const layout = node.layout;
  node.children.forEach((child) => {
    addNode(child, element, `${path}/${child.name}`, refs, placed, layout ? { group: node, child } : null);
  });
}

function cssRgba(colour, alpha = colour[3]) {
  return `rgba(${Math.round(colour[0] * 255)}, ${Math.round(colour[1] * 255)}, ${Math.round(colour[2] * 255)}, ${alpha})`;
}

// An Image: the game's white UI shapes (white_circle and the like) and any tinted sprite are drawn as a mask over
// their colour, which matches Unity's multiply for white sprites and lets the colour change later; other sprites,
// untinted, as they are. A sliced image keeps its border unstretched; a filled one shows only its share (setFill).
function spriteElement(image) {
  const element = document.createElement("div");
  element.className = "sprite";
  const url = `url("art/${encodeURIComponent(image.sprite)}.png")`;
  const plain = image.colour.slice(0, 3).every((value) => value > 0.99) && !image.sprite.startsWith("white_");
  element.dataset.url = url;
  if (image.type === 1 && image.border && image.spriteSize) {
    const [l, b, r, t] = image.border;
    const [w, h] = image.spriteSize;
    // Slices as shares of the sprite; widths in canvas units: a sprite pixel is 100 / ppu units (the canvas's reference
    // pixels per unit), over the image's multiplier.
    const unit = 100 / (image.ppu || 100) / (image.ppuMultiplier || 1);
    const slice = `${(t / h) * 100}% ${(r / w) * 100}% ${(b / h) * 100}% ${(l / w) * 100}% fill`;
    const widths = `${t * unit}px ${r * unit}px ${b * unit}px ${l * unit}px`;
    element.style.backgroundColor = cssRgba(image.colour);
    element.style.webkitMaskBoxImage = `${url} ${slice.replace(" fill", "")} / ${widths}`;
    element.style.maskBorder = `${url} ${slice} / ${widths}`;
    return element;
  }
  if (plain && image.type !== 3) {
    element.style.backgroundImage = url;
    element.style.opacity = image.colour[3];
  } else {
    element.style.backgroundColor = cssRgba(image.colour);
    element.style.webkitMaskImage = url;
    element.style.maskImage = url;
  }
  if (image.type === 3 && image.fill) {
    element.dataset.fillOrigin = image.fill.origin;
    element.dataset.clockwise = image.fill.clockwise ? "1" : "";
    setFill(element, image.fill.amount);
  }
  return element;
}

// A filled image's share (Image.fillAmount), Radial 360 from its origin: the sprite's mask cut by a conic gradient.
function setFill(element, amount) {
  const share = clamp01(amount);
  const from = FILL_ORIGIN_DEGREES[Number(element.dataset.fillOrigin) || 0];
  const cone = element.dataset.clockwise
    ? `conic-gradient(from ${from}deg, #000 0turn ${share}turn, transparent ${share}turn)`
    : `conic-gradient(from ${from}deg, transparent 0turn ${1 - share}turn, #000 ${1 - share}turn)`;
  const masks = `${element.dataset.url}, ${cone}`;
  element.style.webkitMaskImage = masks;
  element.style.maskImage = masks;
  element.style.webkitMaskSize = "100% 100%, 100% 100%";
  element.style.maskSize = "100% 100%, 100% 100%";
  element.style.webkitMaskComposite = "source-in";
  element.style.maskComposite = "intersect";
}

function styleText(text, node) {
  const style = node.text;
  text.style.fontSize = `${style.size}px`;
  text.style.color = cssRgba(style.colour);
  text.style.justifyContent = style.horizontal & TMP_RIGHT ? "flex-end" : style.horizontal & TMP_CENTRE ? "center" : "flex-start";
  text.style.alignItems = style.vertical & TMP_TOP ? "flex-start" : style.vertical & TMP_BOTTOM ? "flex-end" : "center";
  if (node.outline) {
    const [dx, dy] = node.outline.distance;
    text.style.textShadow = `${dx}px ${-dy}px 0 ${cssRgba(node.outline.colour)}`;
  }
  // A text sized to its content (ContentSizeFitter, preferred width) takes the width its text needs.
  text.style.inset = "0";
  if (node.fitter?.[0] === 2) {
    text.style.position = "relative";
    text.style.height = "100%";
  }
}

// Places every node for the page's size: the canvas is the stage's size over the UI scale, and each RectTransform sits
// in its parent by anchors, position, size and pivot (Unity's y up turned into CSS's y down). A vertical layout group's
// children stack from the top at their preferred heights and the group's width (control and expand width, as the
// currency column has them).
function layoutHud() {
  if (!home.hud) {
    return;
  }
  const stage = document.getElementById("stage");
  const scale = Math.min(Math.max(stage.clientWidth * UI_SCALE_PER_WIDTH, UI_SCALE_LEAST), stage.clientWidth / HUD_WIDTH);
  const width = stage.clientWidth / scale;
  const height = stage.clientHeight / scale;
  const root = home.hud.root;
  root.style.width = `${width}px`;
  root.style.height = `${height}px`;
  root.style.transform = `scale(${scale})`;
  const sizes = new Map([[root, [width, height]]]);
  const stacked = new Map();
  for (const { node, element, driven } of home.hud.placed) {
    const [parentWidth, parentHeight] = sizes.get(element.parentElement) || [width, height];
    let box;
    if (driven) {
      const group = driven.group.layout;
      const offset = stacked.get(element.parentElement) ?? group.padding[2];
      const rowHeight = node.element?.preferredHeight > 0 ? node.element.preferredHeight : node.rect.size[1];
      box = { left: group.padding[0], top: offset, width: parentWidth - group.padding[0] - group.padding[1], height: rowHeight };
      stacked.set(element.parentElement, offset + rowHeight + group.spacing);
    } else {
      box = rectBox(node.rect, parentWidth, parentHeight);
    }
    const fitted = node.fitter?.[0] === 2;
    element.style.left = `${box.left}px`;
    element.style.top = `${box.top}px`;
    element.style.width = fitted ? "auto" : `${box.width}px`;
    element.style.height = `${box.height}px`;
    if (fitted) {
      // Sized to its text, about its pivot: the anchor point is where the pivot sits.
      element.style.left = `${box.left + node.rect.pivot[0] * box.width}px`;
      element.style.transform = `translateX(${-node.rect.pivot[0] * 100}%)`;
    } else {
      const [sx, sy] = node.rect.scale;
      if (sx !== 1 || sy !== 1) {
        element.style.transformOrigin = `${node.rect.pivot[0] * 100}% ${(1 - node.rect.pivot[1]) * 100}%`;
        element.style.transform = `scale(${sx}, ${sy})`;
      }
    }
    sizes.set(element, [box.width, box.height]);
  }
}

function rectBox(rect, parentWidth, parentHeight) {
  const [minX, minY] = rect.anchorMin;
  const [maxX, maxY] = rect.anchorMax;
  const [px, py] = rect.position;
  const [sx, sy] = rect.size;
  const [vx, vy] = rect.pivot;
  const width = (maxX - minX) * parentWidth + sx;
  const height = (maxY - minY) * parentHeight + sy;
  const pivotX = minX * parentWidth + (maxX - minX) * parentWidth * vx + px;
  const pivotY = minY * parentHeight + (maxY - minY) * parentHeight * vy + py;
  const left = pivotX - vx * width;
  const bottom = pivotY - vy * height;
  return { left, top: parentHeight - bottom - height, width, height };
}

// A panel's fill colour against how full its storage is (CreditsDisplayPanel and FuelDisplayPanel Update): its default
// up to 80 %, its warning above, and at full a pulse between warning and full warning every two seconds.
function storageColour(colours, amount, cap) {
  const share = cap > 0 ? amount / cap : 0;
  if (share <= 0.8) {
    return colours.DefaultColor;
  }
  if (amount < cap) {
    return colours.CapacityWarningColor;
  }
  let pulse = (performance.now() / 1000) % 2;
  pulse = pulse > 1 ? 2 - pulse : pulse;
  const smooth = pulse * pulse * (3 - 2 * pulse);
  return colours.CapacityWarningColor.map((value, i) => value + (colours.CapacityFullWarningColor[i] - value) * smooth);
}

function setText(path, value) {
  const element = home.hud.refs[path]?.querySelector(".text");
  if (element && element.textContent !== value) {
    element.textContent = value;
  }
  return element;
}

function setFillAt(path, amount, colour) {
  const sprite = home.hud.refs[path]?.querySelector(":scope > .sprite");
  if (!sprite) {
    return;
  }
  setFill(sprite, amount);
  if (colour) {
    sprite.style.backgroundColor = cssRgba(colour);
  }
}

function panelColours(path) {
  const parts = art.render.hud?.HUDCurrencyDisplay?.children || [];
  return parts.find((part) => part.name === path)?.colours;
}

function updateHud(player) {
  const refs = home.hud?.refs;
  if (!refs) {
    return;
  }
  const column = "HUDCurrencyDisplay";
  const shown = Boolean(player) && player.creditCap > 0;
  for (const name of ["CreditsDisplay", "HydrogenDisplay", "PremiumCurrencyDisplay", "ShipsPanel"]) {
    if (refs[`${column}/${name}`]) {
      refs[`${column}/${name}`].style.visibility = shown ? "visible" : "hidden";
    }
  }
  const profile = refs.ProfilePanel;
  if (profile) {
    profile.style.visibility = player ? "visible" : "hidden";
  }
  if (!player) {
    return;
  }
  const credits = panelColours("CreditsDisplay");
  const hydrogen = panelColours("HydrogenDisplay");
  setText(`${column}/CreditsDisplay/Root/Text`, gamePrice(player.credits));
  setFillAt(`${column}/CreditsDisplay/Root/button_background/bc_background/bc_outline_empty/bc_outline_filled`, player.credits / Math.max(1, player.creditCap),
    credits && storageColour(credits, player.credits, player.creditCap));
  setText(`${column}/HydrogenDisplay/Root/Text`, gamePrice(player.hydrogen));
  setFillAt(`${column}/HydrogenDisplay/Root/button_background/fuelIcon/indicator_empty/indicator_filled`, player.hydrogen / Math.max(1, player.hydrogenCap),
    hydrogen && storageColour(hydrogen, player.hydrogen, player.hydrogenCap));
  setText(`${column}/PremiumCurrencyDisplay/Root/Text`, gamePrice(player.crystals));
  setText(`${column}/ShipsPanel/Root/ShipsText`, player.shipSlots > 0 ? `${player.ships} / ${player.shipSlots}` : String(player.ships));
  setFillAt(`${column}/ShipsPanel/Root/PCIcon/ship_fillbar_outline_empty/ship_fillbar_outline_filled`, player.shipSlots > 0 ? player.ships / player.shipSlots : 1);

  // The player's indicator in BluePreset_Light (PlayerIndicator.SetColor): the XP fill, its background at its own
  // alpha, the level and the name.
  const blue = art.render.palette.BluePreset_Light;
  const indicator = "ProfilePanel/Root/PlayerIndicator";
  setFillAt(`${indicator}/FillImage`, player.xp, blue);
  const background = refs[`${indicator}/FillImage_background`]?.querySelector(".sprite");
  if (background && blue) {
    background.style.backgroundColor = cssRgba(blue, 0.222);
  }
  const level = setText(`${indicator}/LevelText`, String(player.level));
  const name = setText(`${indicator}/Name`, player.name || "");
  for (const element of [level, name]) {
    if (element && blue) {
      element.style.color = cssRgba(blue, 1);
    }
  }
  fitName(name, refs[`${indicator}/Name`]);
}

// The name's auto size (TextMeshPro enableAutoSizing): the largest size up to its maximum that fits the box.
function fitName(element, box) {
  const node = art.render.hud?.ProfilePanel && findHudNode(art.render.hud.ProfilePanel, "Name");
  if (!element || !box || !node?.text?.auto || element.dataset.fitted === element.textContent) {
    return;
  }
  const [smallest, largest] = node.text.auto;
  let size = largest;
  element.style.fontSize = `${size}px`;
  while (size > smallest && element.scrollWidth > box.clientWidth) {
    size -= 2;
    element.style.fontSize = `${size}px`;
  }
  element.dataset.fitted = element.textContent;
}

function findHudNode(node, name) {
  if (node.name === name) {
    return node;
  }
  for (const child of node.children) {
    const found = findHudNode(child, name);
    if (found) {
      return found;
    }
  }
  return null;
}

// ---------- the pilot's panel ----------

// A building's name from the game's text, which is in capitals (SHORT RANGE SCANNER), in the panel's case.
function buildingName(name) {
  const text = art.buildingNames?.[name] || name;
  return text === text.toUpperCase() ? text.toLowerCase().replace(/\b\w/g, (letter) => letter.toUpperCase()) : text;
}

// What a ship's hover adds in the home star (viewer.js shipTip): a drone's hydrogen aboard and life left, and the cargo
// a ship carries.
function homeShipMeters(id) {
  const state = homeState();
  if (!state) {
    return "";
  }
  const rows = [];
  const drone = (state.drones || []).find(([droneId]) => droneId === id);
  if (drone) {
    rows.push(["Hydrogen aboard", drone[1].toLocaleString()], ["Life left", gameTime(Math.max(0, drone[2] - sinceState()))]);
  }
  const cargo = (state.cargo || []).find(([shipId]) => shipId === id);
  if (cargo) {
    const artifacts = (state.artifacts || []).filter(([carrier]) => carrier === id).length;
    const parts = [`${cargo[1]} / ${cargo[2]}`];
    if (cargo[3] > 0) {
      parts.push(`${cargo[3]} shipment${cargo[3] === 1 ? "" : "s"}`);
    }
    if (artifacts > 0) {
      parts.push(`${artifacts} artifact${artifacts === 1 ? "" : "s"}`);
    }
    rows.push(["Cargo", parts.join(", ")]);
    if ((state.artifacts || []).some(([carrier, , , , strategic]) => carrier === id && strategic === 1)) {
      rows.push(["Strategic artifact (slow down)", state.strategic?.atResearchStation ? "aboard, AT THE RESEARCH STATION" : "aboard, never researched"]);
    }
  }
  return rows.map(([label, value]) => `<div class="meter"><span>${escapeHtml(label)}</span><span>${escapeHtml(value)}</span></div>`).join("");
}

function updateFeed() {
  const doc = home.doc;
  const state = document.getElementById("feed-state");
  const timers = document.getElementById("timers");
  const lines = document.getElementById("feed-lines");
  if (!doc) {
    return;
  }
  if (home.timeline) {
    // A recording: its notes up to the moment shown.
    state.innerHTML = `<span class="live">&#9654; Recording</span> · ${escapeHtml(doc.source)}`;
    timers.innerHTML = `<li>${escapeHtml(`Random counter ${doc.home.counter}`)}</li>`;
    lines.innerHTML = replay.events.filter((event) => event.kind === "note" && event.t <= playback.t).slice(-FEED_LINES)
      .map((event) => `<li>${escapeHtml(`${clockAt(event.t, true)}  ${event.text}`)}</li>`).join("");
    return;
  }
  const written = new Date(doc.updated);
  const at = written.toLocaleString("en-NZ", { day: "numeric", month: "short", hour: "2-digit", minute: "2-digit", hour12: false });
  const ago = gameTime((Date.now() - doc.updated) / 1000);
  state.innerHTML = homeLive()
    ? `<span class="live">&#9679; Live</span> · ${escapeHtml(doc.source)}`
    : doc.live
      ? `<span class="stale">&#9679; No word from the pilot since ${at} (${ago} ago)</span> · ${escapeHtml(doc.source)}`
      : `<span class="stale">&#9675; Not in the home star now</span> · last seen ${at} (${ago} ago); timers counted on since · ${escapeHtml(doc.source)}`;
  const rows = [];
  for (const building of doc.home.buildings) {
    if (building.construction) {
      const done = left(building.construction[0]) <= 0;
      rows.push(`${buildingName(building.name)} in hex ${building.hex}: level ${building.construction[2]} ${done ? "done by now" : `in ${gameTime(left(building.construction[0]))}`}`);
    }
    if (building.scan) {
      const done = left(building.scan[1]) <= 0;
      rows.push(`Scan of hex ${building.scan[0]} from hex ${building.hex}: ${done ? "done by now" : `${gameTime(left(building.scan[1]))} left`}`);
    }
    const lane = building.lane && laneRow(building, doc.home.buildings);
    if (lane) {
      rows.push(lane);
    }
  }
  for (const miner of doc.home.miners || []) {
    rows.push(miner.text);
  }
  rows.push(`Random counter ${doc.home.counter}`);
  // The service's answer to the switch, for a couple of minutes after it.
  if (quantum.answer?.star === "home" && Date.now() - quantum.answer.at < 2 * 60 * 1000) {
    rows.unshift(`The service: ${quantum.answer.text}`);
  }
  timers.innerHTML = rows.map((row) => `<li>${escapeHtml(row)}</li>`).join("");
  lines.innerHTML = (doc.status || []).slice(-FEED_LINES).map((line) => `<li>${escapeHtml(line)}</li>`).join("");
}

// A warp lane hub's line in the timers: its lane linked with the time left, or not linked, as the client words a hub
// (TID_WARP_HUB_LINKED, TID_WARP_HUB_NOT_LINKED), saying when a lane linked before has run out. A lane's two hubs share
// one line, under the hub with the lower id.
function laneRow(building, buildings) {
  const other = buildings.find((entry) => entry.id === building.lane[0]);
  if (!other) {
    return `${buildingName(building.name)} in hex ${building.hex}: not linked`;
  }
  if (other.id < building.id && other.lane?.[0] === building.id) {
    return null;
  }
  const lane = `Warp lane from hex ${building.hex} to hex ${other.hex}`;
  return linkedHub(building) !== null ? `${lane}: linked, ${gameTime(left(building.lane[1]))} left` : `${lane}: not linked, its time ran out`;
}

// The Quantum Star's panel: whether the pilot is in the star, the flare-up's times as the service last read them, what
// the watch last counted (players, artifacts on the members' link gates, Cerberus bases destroyed, shipments
// collected), and the pilot's latest log lines.
function updateQuantumFeed() {
  const doc = quantum.doc;
  const state = document.getElementById("feed-state");
  const timers = document.getElementById("timers");
  const lines = document.getElementById("feed-lines");
  if (!doc) {
    state.innerHTML = `<span class="stale">&#9675; No view of the Quantum Star yet</span> · the pilot writes one while a Quantum Star watch is in the star`;
  } else {
    const ago = gameTime((Date.now() - doc.updated) / 1000);
    state.innerHTML = documentLive(doc)
      ? `<span class="live">&#9679; Live</span> · ${escapeHtml(doc.source)}`
      : doc.live
        ? `<span class="stale">&#9679; No word from the pilot since ${wallTime(doc.updated)} (${ago} ago)</span> · ${escapeHtml(doc.source)}`
        : `<span class="stale">&#9675; Not in the Quantum Star now</span> · last seen ${wallTime(doc.updated)} (${ago} ago) · ${escapeHtml(doc.source)}`;
  }
  const rows = [];
  if (quantum.answer?.star === "qs") {
    rows.push(`The service: ${quantum.answer.text}`);
  }
  const service = quantum.service;
  const now = Date.now() / 1000;
  if (service?.flareStart && service?.flareEnd) {
    if (now < service.flareStart) {
      rows.push(`Next flare-up ${wallTime(service.flareStart * 1000)}, in ${gameTime(service.flareStart - now)}`);
    } else if (now < service.flareEnd) {
      rows.push(`Flare-up under way: ends ${wallTime(service.flareEnd * 1000)}, in ${gameTime(service.flareEnd - now)}`);
    }
  }
  if (service?.quantumUntil && service.quantumUntil > now) {
    rows.push(`Watching the star until ${wallTime(service.quantumUntil * 1000)}`);
  }
  const watched = quantum.watch?.state;
  if (watched) {
    const gates = watched.gates || [];
    const held = gates.reduce((sum, gate) => sum + (gate.storage?.artifacts?.length || 0), 0);
    const holding = gates.filter((gate) => gate.storage?.artifacts?.length).length;
    rows.push(`${(watched.players || []).length} players · ${held} artifact${held === 1 ? "" : "s"} on ${holding} of ${gates.length} link gates`);
    if (watched.counters) {
      rows.push(`${watched.counters.basesDestroyed} Cerberus bases destroyed · ${watched.counters.shipmentsCollected} shipments collected`);
    }
    rows.push(`The watch's figures as of ${wallTime(quantum.watch.updated)}`);
  }
  timers.innerHTML = rows.map((row) => `<li>${escapeHtml(row)}</li>`).join("");
  lines.innerHTML = (doc?.status || []).slice(-FEED_LINES).map((line) => `<li>${escapeHtml(line)}</li>`).join("");
}

// A moment on the wall clock, as the panels write it: day, month and 24-hour time.
function wallTime(milliseconds) {
  return new Date(milliseconds).toLocaleString("en-NZ", { day: "numeric", month: "short", hour: "2-digit", minute: "2-digit", hour12: false });
}

// ---------- the star switch ----------

function bindStarSwitch() {
  const bar = document.getElementById("star-switch");
  bar.addEventListener("click", (event) => {
    const star = event.target?.closest("button")?.dataset.star;
    if (star) {
      showStar(star);
    }
  });
  markStarSwitch();
}

function markStarSwitch() {
  for (const button of document.querySelectorAll("#star-switch button")) {
    const on = button.dataset.star === shownStar;
    button.classList.toggle("on", on);
    button.setAttribute("aria-pressed", String(on));
  }
  document.title = shownStar === "qs" ? "Quantum Star" : "Home Star";
}

// Puts the other star on the map, fitted to the window, at its own live moment; with no document yet the map is empty
// and says why.
function showStar(star) {
  if (star === shownStar) {
    return;
  }
  shownStar = star;
  history.replaceState(null, "", star === "qs" ? "#qs" : location.pathname + location.search);
  markStarSwitch();
  selectedId = null;
  document.getElementById("map-tip").hidden = true;
  home.fitted = quantum.fitted = false;
  home.run = quantum.run = null;
  const doc = star === "qs" ? quantum.doc : home.doc;
  if (doc) {
    if (star === "qs") {
      applyQuantum(doc);
    } else {
      applyDocument(doc);
    }
  } else {
    replay = null;
    playback.playing = false;
    context.clearRect(0, 0, canvas.width, canvas.height);
    const loading = document.getElementById("loading");
    loading.hidden = false;
    loading.textContent = star === "qs" ? "Reading the Quantum Star" : "Waiting for the pilot";
  }
  askForStar(star);
  if (star === "qs") {
    quantumPoll().then(() => {
      if (shownStar === "qs" && !quantum.doc && quantum.none) {
        document.getElementById("loading").textContent = "No Quantum Star yet: the pilot writes one while a Quantum Star watch is in the star";
      }
    });
  }
  updatePanels();
}

// Asks the service to put the star in the game; its answer, or why it did not, shows in the Quantum Star's panel.
async function askForStar(star) {
  quantum.askedAt = Date.now();
  let text;
  try {
    const response = await fetch("api/star", { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify({ star: star === "qs" ? "quantum" : "home" }) });
    const body = await response.json().catch(() => ({}));
    text = body.note || body.error || `it answered ${response.status}`;
  } catch (error) {
    text = `no answer: ${error.message}`;
  }
  quantum.answer = { star, text, at: Date.now() };
  updatePanels();
}

// While the Quantum Star is shown and the page is in view, the watch is asked for again before it runs out.
function keepStar() {
  if (shownStar === "qs" && document.visibilityState === "visible" && Date.now() - quantum.askedAt >= STAR_ASK_MS) {
    askForStar("qs");
  }
}

// ---------- buttons ----------

// For the selected ship on the live view, buttons that ask the service to act now, on the viewer's own port. A Miner
// gets mining and a transport a shipment check or an artifact trip (POST api/force), on the home star. Any ship of the
// account's, in whichever star is shown, gets the orders the pilot's live document names in its controls
// (orders::Controls) (POST api/order): Move, then a click on where to; at a gate it may jump from, the jump to the
// Quantum Star or home; at its own Quantum Star gate, each artifact in the gate to load and each aboard to unload; and
// at an object holding Quantum Credits for the account (the fire planet in a flare-up), loading them. The answer shows under them: what was sent, or why not, the game's reason included. A
// recording has no service behind it, so none show.
function shownControls() {
  if (home.timeline) {
    return null;
  }
  const doc = shownStar === "qs" ? quantum.doc : home.doc;
  return doc && documentLive(doc) ? doc.controls : null;
}

function artifactName(item) {
  return item.type ? `${item.type} artifact${item.level ? ` ${item.level}` : ""}` : `shipment ${item.uid}`;
}

function controlActions(controls, id) {
  const ship = controls?.ships?.find((entry) => entry.id === id);
  if (!ship) {
    return [];
  }
  const star = controls.star === "quantum" ? "quantum" : controls.star === "home" ? "home" : undefined;
  const order = (fields, label) => ["order", label, { star, ship: id, ...fields }];
  const picking = (kind) => home.moving === id && home.pickKind === kind;
  const actions = [["move", picking("move") ? "Moving: click where to (Cancel)" : "Move"]];
  if (ship.rocket) {
    actions.push(["rocket", picking("rocket") ? "Rocket: click the ship or place to fire at (Cancel)" : "Fire rocket"]);
  }
  if (ship.drone) {
    const cost = ship.drone.hydrogen > 0 ? ` (${gamePrice(ship.drone.hydrogen)} hydrogen)` : "";
    actions.push(["drone", picking("drone") ? "Shipment drone: click where to send it (Cancel)" : `Launch shipment drone${cost}`]);
  }
  if (ship.jump) {
    const cost = ship.jump.hydrogen > 0 ? ` (${gamePrice(ship.jump.hydrogen)} hydrogen)` : "";
    actions.push(order({ kind: "jump" }, ship.jump.to === "quantum" ? `Jump to the Quantum Star${cost}` : `Jump home${cost}`));
  }
  const gate = controls.gates?.find((entry) => entry.id === ship.docked);
  if (gate) {
    for (const item of gate.artifacts) {
      actions.push(order({ kind: "gate", gate: gate.id, load: item.uid }, `Load ${artifactName(item)}`));
    }
    for (const item of ship.aboard.filter((entry) => entry.type)) {
      actions.push(order({ kind: "gate", gate: gate.id, unload: item.uid }, `Unload ${artifactName(item)}`));
    }
  }
  for (const shipment of (controls.shipments || []).filter((entry) => entry.holder === ship.docked)) {
    actions.push(order({ kind: "load", holder: shipment.holder, job: shipment.uid },
      `Load ${gamePrice(shipment.quantumCredits)} Quantum Credits (${shipment.slots} slots)`));
  }
  return actions;
}

function updateActions() {
  const panel = home.actions || (home.actions = createActionsPanel());
  const state = homeState();
  const id = selectedId;
  if (home.moving != null && home.moving !== id) {
    home.moving = null;
  }
  let actions = [];
  if (!home.timeline && state && id != null && !(state.drones || []).some(([drone]) => drone === id)) {
    if ((state.miners || []).some((miner) => miner.id === id)) {
      actions = [["mining", "Start mining"]];
    } else if ((state.cargo || []).some(([ship]) => ship === id)) {
      actions = [["shipments", "Start shipments"], ["artifacts", "Artifact trip"]];
    }
  }
  if (id != null) {
    actions = actions.concat(controlActions(shownControls(), id));
  }
  const key = `${id}:${JSON.stringify(actions)}`;
  if (panel.dataset.key === key) {
    return;
  }
  panel.dataset.key = key;
  panel.orders = actions;
  panel.hidden = actions.length === 0;
  const answer = panel.querySelector(".answer")?.textContent || "";
  panel.innerHTML = actions.length === 0 ? "" : `<div class="name">${escapeHtml(shipLabel(id))}</div>` +
    actions.map(([action, label], index) => `<button data-action="${action}" data-index="${index}">${escapeHtml(label)}</button>`).join("") +
    `<div class="answer">${escapeHtml(answer)}</div>`;
}

async function askService(path, body) {
  const answer = home.actions.querySelector(".answer");
  answer.textContent = "asking the service";
  try {
    const response = await fetch(path, { method: "POST", headers: { "Content-Type": "application/json" }, body: JSON.stringify(body) });
    const reply = await response.json().catch(() => ({}));
    answer.textContent = reply.note || reply.error || `the service answered ${response.status}`;
  } catch (error) {
    answer.textContent = `no answer from the service: ${error.message}`;
  }
}

function createActionsPanel() {
  const panel = document.createElement("section");
  panel.id = "actions";
  panel.hidden = true;
  panel.addEventListener("click", (event) => {
    const button = event.target?.closest?.("button");
    const action = button?.dataset?.action;
    if (!action) {
      return;
    }
    if (action === "move" || action === "drone" || action === "rocket") {
      const cancel = home.moving === selectedId && home.pickKind === action;
      home.moving = cancel ? null : selectedId;
      home.pickKind = action;
      panel.querySelector(".answer").textContent = home.moving == null ? ""
        : action === "drone" ? "click the planet or station whose shipments the drone should take"
        : action === "rocket" ? "click the ship or place to fire the rocket at"
        : "click the planet, gate or field to go to";
      panel.dataset.key = "";
      updateActions();
    } else if (action === "order") {
      askService("api/order", panel.orders[Number(button.dataset.index)][2]);
    } else {
      askService("api/force", { action });
    }
  });
  document.getElementById("stage").appendChild(panel);
  return panel;
}

// While a ship is moving (the Move button), or its shipment drone is being launched (the drone button), a click on the
// map sends it to the object nearest the click, of those within reach; a click on nothing leaves it waiting. The star
// itself is no destination.
function orderClick(point) {
  if (home.moving == null || !replay) {
    return false;
  }
  // A rocket is fired at a ship when the click is on one.
  if (home.pickKind === "rocket") {
    const hit = shipAt(point);
    if (hit && hit.ship.id !== home.moving) {
      const ship = home.moving;
      home.moving = null;
      home.actions.dataset.key = "";
      const controls = shownControls();
      const star = controls?.star === "quantum" ? "quantum" : controls?.star === "home" ? "home" : undefined;
      askService("api/order", { kind: "rocket", star, ship, to: hit.ship.id });
      return true;
    }
  }
  const ratio = window.devicePixelRatio || 1;
  const reach = Math.max(24 * ratio, 300 * view.scale);
  let best = null;
  for (const item of replay.statics) {
    if (item.kind === "Star" || (item.gone != null && playback.t >= item.gone) || (item.appeared != null && playback.t < item.appeared)) {
      continue;
    }
    const at = toScreen({ x: item.x, y: -item.y });
    const distance = Math.hypot(at.x - point.x, at.y - point.y);
    if (distance < reach && (!best || distance < best.distance)) {
      best = { item, distance };
    }
  }
  if (!best) {
    return true;
  }
  const ship = home.moving;
  home.moving = null;
  home.actions.dataset.key = "";
  const controls = shownControls();
  const star = controls?.star === "quantum" ? "quantum" : controls?.star === "home" ? "home" : undefined;
  const kind = home.pickKind === "drone" || home.pickKind === "rocket" ? home.pickKind : "move";
  askService("api/order", { kind, star, ship, to: best.item.id });
  return true;
}

function updatePanels() {
  if (home.doc) {
    updateHud(home.doc.home.player);
  }
  if (shownStar === "qs") {
    updateQuantumFeed();
    updateActions();
    if (!documentLive(quantum.doc)) {
      playback.dirty = true;
    }
    return;
  }
  if (!home.doc) {
    return;
  }
  updateFeed();
  updateActions();
  if (!homeLive()) {
    // The timers on the map move with the wall clock while nothing plays.
    playback.dirty = true;
  }
}

// ---------- start ----------

async function homeStart() {
  bindControls();
  // The art is asked for again every few seconds until it comes, as while the service restarts.
  for (;;) {
    try {
      art = await fetch("art.json").then((response) => {
        if (!response.ok) {
          throw new Error(`the viewer answered ${response.status}`);
        }
        return response.json();
      });
      break;
    } catch (error) {
      document.getElementById("loading").textContent = `Could not load the art (${error.message}); trying again`;
      await new Promise((resolve) => setTimeout(resolve, 5000));
    }
  }
  home.hud = buildHud(art.render.hud);
  bindMapTips();
  layoutHud();
  new ResizeObserver(layoutHud).observe(document.getElementById("stage"));
  bindStarSwitch();
  if (shownStar === "qs") {
    shownStar = "home";
    showStar("qs");
  }
  await homePoll();
  setInterval(() => {
    homePoll();
    if (shownStar === "qs") {
      quantumPoll();
    }
    keepStar();
  }, HOME_POLL_MS);
  document.addEventListener("visibilitychange", keepStar);
  setInterval(updatePanels, HOME_PANELS_MS);
  requestAnimationFrame(tick);
}

homeStart();
