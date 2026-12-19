"use strict";

// Plays back a rebuilt star (replay.json from Capture.dll rebuild) on a canvas, drawn the way the game client draws
// its map: art.json (serve.py) carries the client's palette, map camera and map prefabs (render.json) and the sprites
// each ship model draws, and images come from art/ (sprites), tex/ (textures) and planet/ beside the page. World coordinates are
// the game's logic units with y flipped, so the map reads as it does in the client.

const GATE_SIZE = 620;
// Canvas heading (clockwise from up) of the client's default travel direction, 35 degrees anticlockwise from east.
const IDLE_HEADING = ((90 - 35) * Math.PI) / 180;
// Particle textures drawn as one particle; the rest are animation sheets or shaped emitters that only read right
// animated, so they are left out.
const PARTICLE_TEXTURES = new Set(["tex:FlareFx_01", "tex:Flare_GlowFx_01", "tex:SunGlow01", "tex:SmallGlow", "tex:ShipShield", "tex:ShieldRings",
  "tex:EMP_Ring01", "tex:Default-ParticleSystem", "tex:areaShield_fill_circle", "tex:starflare01", "tex:currency_impulse_flare01", "tex:warpjumpFx_spark",
  "tex:supernova1", "tex:warpjumpFx_ring", "tex:MiningSpark01", "tex:timeWarp_Ring_lv1", "tex:timeWarp_Ring_lv2", "tex:timeWarp_Ring_lv3",
  "tex:warpjumpFx_aura", "tex:WarpOuterGlow", "tex:colonyRing01"]);
// Textures holding one quarter of a ring centred on their bottom-left corner, which the material mirrors into a whole
// ring (Suspend's TimeSlow_Sustained).
const QUADRANT_TEXTURES = new Set(["tex:timeWarp_Ring_lv1", "tex:timeWarp_Ring_lv2", "tex:timeWarp_Ring_lv3"]);
const STAR_NAMES = { 0: "Yellow Star", 1: "Red Star", 2: "White Star", 3: "Blue Star" };
// A ship that moves further than this between two frames jumped or teleported rather than flew.
const JUMP_DISTANCE = 1500;
const POP_SECONDS = 2.5;
const BLAST_SECONDS = 1.2;
const WARP_SECONDS = 1.0;
const COMMAND_TEXT = {
  SetStaticObjectWaypoint: "Move",
  SetWaypoint: "Move",
  FleetDepartNow: "Depart now",
  FleetCancelDepart: "Cancel move",
  StartJumpingShip: "Jump in",
  AddIncomingJumpFleet: "Arriving",
  AddPlayerInfosToSolarSystem: "Players joined",
  AddLogEntry: "Log entry",
};
const MOVE_COMMANDS = new Set(["SetStaticObjectWaypoint", "SetWaypoint", "FleetDepartNow", "FleetCancelDepart", "AddLogEntry", "AddPlayerInfosToSolarSystem"]);

const canvas = document.getElementById("map");
const context = canvas.getContext("2d");
const marks = document.getElementById("marks");
const scrub = document.getElementById("scrub");
const tip = document.getElementById("tip");

let replay = null;
let art = null;
const view = { x: 0, y: 0, scale: 0.05 };
// scrubbing: the time bar's thumb is held (pressed until released), so it is left where the pointer has it.
const playback = { t: 0, playing: false, speed: 1, follow: false, last: 0, dirty: true, waiting: false, scrubbing: false };
let hoverables = [];
let pointer = null;
// The ship clicked on, shown with its attack range until another click.
let selectedId = null;
// The rocket clicked on, shown with where it lands and the ring it damages there; and where each rocket was drawn.
let selectedRocketId = null;
let rocketHoverables = [];
// The Cerberus base clicked on, shown with its card and attack range, and where each base was drawn this frame.
let selectedBaseId = null;
let baseHoverables = [];

// ---------- replay preparation ----------

// An owner's colour as the client picks it (Game.GetPlayerColor): yours OwnFleetColor; Cerberus CerberusColor, or
// DarkCerberusColor in a Dark Red Star; the Blue Star bot BlueStarBotShips; other players EnemyWSShips in a Blue Star
// and OtherPlayersColor by their place among the star's players elsewhere (the replay's player order stands in for
// the client's).
function ownerRgba(ownerIndex) {
  const palette = art.render.palette;
  const owner = replay.players[ownerIndex];
  if (!owner) {
    return [1, 1, 1, 1];
  }
  switch (owner.kind) {
    case "me":
      return palette.OwnFleetColor;
    case "bot":
      return palette.BlueStarBotShips;
    case "cerberus":
      return replay.dark ? palette.DarkCerberusColor : palette.CerberusColor;
    default: {
      if (replay.starType === 3) {
        return palette.EnemyWSShips;
      }
      const humans = replay.players.filter((p) => p.kind === "me" || p.kind === "player");
      return palette.OtherPlayersColor[humans.indexOf(owner) % palette.OtherPlayersColor.length];
    }
  }
}

function colourOf(ownerIndex) {
  return cssColour(ownerRgba(ownerIndex), 1);
}

function shipRgba(id) {
  const info = replay.ships[id];
  return info ? ownerRgba(info.owner) : [1, 1, 1, 1];
}

function shipColour(id) {
  return cssColour(shipRgba(id), 1);
}

function angleBetween(from, to) {
  return Math.atan2(to.x - from.x, -(to.y - from.y));
}

// A frame row's route: ticks until departure (-1 once moving), the travel time the client labels the first leg
// with while waiting, then the points the route passes, y flipped.
function parseRoute(values) {
  if (values.length < 2) {
    return null;
  }
  const points = [];
  for (let i = 2; i + 1 < values.length; i += 2) {
    points.push({ x: values[i], y: -values[i + 1] });
  }
  return { depart: values[0], label: values[1], points };
}

// A frame's running module timers by ship, then by index into the ship's modules: ticks left of prep, effect and
// cooldown. Replays recorded before module timers were written have none.
function moduleTimers(rows) {
  const byShip = new Map();
  for (const [ship, index, prep, effect, cooldown, targetX, targetY] of rows) {
    if (!byShip.has(ship)) {
      byShip.set(ship, new Map());
    }
    byShip.get(ship).set(index, { prep, effect, cooldown, target: targetX == null ? null : { x: targetX, y: -targetY } });
  }
  return byShip;
}

// When modules fire, from their timers: a module whose charge ends, or one without a charge whose effect or cooldown
// starts (ClientObject.OnModuleActivated), with where the ship was then and a frame before (a Teleport's start). A pulse
// weapon fires each time its cooldown starts again (LogicCombatComponent.Tick, PlayScaledEffectAtPosition). Rocket and
// dart launchers are left out: their cooldown runs from each launch, which shows no activation effect
// (LogicBomberAIHandler, LogicCombatComponent.Tick). The first frame has nothing before it, so a timer already running
// there (a run's takeover, or a part's first frame, which is the part before's last) is no activation.
function moduleFires(frames, ships) {
  const fires = [];
  let previous = new Map();
  frames.forEach((frame, i) => {
    const now = new Map();
    for (const [ship, byIndex] of frame.modules || []) {
      for (const [index, state] of byIndex) {
        const key = `${ship}:${index}`;
        const before = previous.get(key);
        now.set(key, state);
        const name = ships[ship]?.modules?.[index];
        if (art.weaponEffects[name] === "projectile") {
          continue;
        }
        const started = state.prep === 0 && (state.effect > 0 || state.cooldown > 0) && (!before || before.prep > 0);
        const pulsed = art.weaponEffects[name] === "pulse" && before && before.cooldown > 0 && state.cooldown > before.cooldown;
        if (i > 0 && (started || pulsed)) {
          const at = frame.ships.get(ship);
          const from = frames[i - 1]?.ships.get(ship) || at;
          if (at) {
            fires.push({ t: frame.t, ship, index, at: { x: at.x, y: at.y }, from: { x: from.x, y: from.y } });
          }
        }
      }
    }
    previous = now;
  });
  return fires;
}

function prepare(data) {
  data.starType = Number(data.starType);
  // Replays recorded before the star level was written carry it only in the title ("Dark Red Star 11, seed 5").
  data.level ??= Number(/\b(\d+)\b/.exec(data.title || "")?.[1]) || 0;
  const step = data.frameTicks / data.ticksPerSecond;
  const pops = data.events
    .filter((event) => event.kind === "command" && event.module && event.ran && event.ship != null)
    .map((event) => ({ t: event.t, ship: event.ship, module: event.module }));
  // How rockets ended, drawn as effects rather than listed.
  const rocketEnds = data.events.filter((event) => event.kind === "rocket").map((event) => ({ ...event, y: -event.y }));
  // A fallen Quantum Star base's artifacts flying to the member gates, drawn, not listed.
  const qsFlights = data.events.filter((event) => event.kind === "qsArtifact").map((event) => ({ ...event, y: -event.y }));
  const events = data.events.filter((event) => event.kind !== "rocket" && event.kind !== "qsArtifact");
  // A split replay (FrameParts) comes without frames; its parts are prepared as they load.
  const moving = prepareFrames(data.frames || [], data);
  const spawners = (data.spawners || []).map((spawner) => ({
    ...spawner,
    y: -spawner.y,
    ships: spawner.ships.map(([name, model, scale, x, y]) => ({ name, model, scale, x, y: -y })),
  }));
  return { ...data, events, step, ...moving, pops, rocketEnds, qsFlights, spawners, duration: data.duration ?? moving.frames[moving.frames.length - 1].t };
}

// The frames of a replay, or of one part of a split replay, with what is worked out from one frame to the next: ship
// headings, jumps, module activations, and where each ship lost was last seen.
function prepareFrames(rawFrames, data) {
  const step = data.frameTicks / data.ticksPerSecond;
  const frames = rawFrames.map((frame) => ({
    t: frame.t,
    ships: new Map(frame.ships.map(([id, x, y, hp, shield, flags, target, ...route]) => [id, { id, x, y: -y, hp, shield, flags, target, route: parseRoute(route) }])),
    planets: frame.planets ? new Map(frame.planets) : null,
    rockets: new Map(frame.rockets.map(([id, name, x, y, owner, hp, full]) => [id, { id, name, x, y: -y, owner, hp, full }])),
    zone: frame.zone ? { radius: frame.zone[0], seconds: frame.zone[1], shrink: frame.zone[2] } : null,
    modules: frame.modules ? moduleTimers(frame.modules) : null,
    bases: frame.bases ? new Map(frame.bases.map(([id, hp, shield, ...targets]) => [id, { hp, shield, targets }])) : null,
    fire: frame.fire ? frame.fire.map(([shooter, target, ticks, weapon]) => ({ shooter, target, ticks, weapon })) : null,
    headings: frame.headings ? new Map(frame.headings) : null,
    shields: frame.shields ? frame.shields.map(([ship, index, strength, down]) => ({ ship, index, strength, down: down === 1 })) : null,
  }));

  // A ship's heading is the client's, which the replay records each frame (along the route's first leg,
  // or 35 degrees anticlockwise from east with no route, turning at 600 degrees a second). Replays written before
  // headings were recorded face a ship along its movement to the next frame, along its route's first leg while it
  // waits, else 35 degrees. A rocket faces along its movement and keeps its last heading.
  const heading = new Map();
  const jumps = [];
  const lastSeen = new Map();
  // Player ships running out of hull (awaitingJumpHome), which explode there rather than when the server removes them.
  const hullOut = [];
  const playerShip = (id) => {
    const info = data.ships?.[id];
    return Boolean(info) && !info.drone && ["player", "me"].includes(data.players?.[info.owner]?.kind);
  };
  frames.forEach((frame, index) => {
    const next = frames[index + 1];
    for (const [kind, items] of [["ship", frame.ships], ["rocket", frame.rockets]]) {
      for (const item of items.values()) {
        const ahead = next && (kind === "ship" ? next.ships : next.rockets).get(item.id);
        const key = `${kind}${item.id}`;
        item.moving = false;
        if (ahead) {
          const distance = Math.hypot(ahead.x - item.x, ahead.y - item.y);
          if (distance >= JUMP_DISTANCE && kind === "ship") {
            jumps.push({ t: next.t, from: { x: item.x, y: item.y }, to: { x: ahead.x, y: ahead.y }, ship: item.id });
          } else if (distance > 3) {
            heading.set(key, angleBetween(item, ahead));
            item.moving = true;
          }
        }
        const recorded = kind === "ship" ? frame.headings?.get(item.id) : undefined;
        if (recorded !== undefined) {
          item.heading = ((90 - recorded) * Math.PI) / 180;
        } else if (kind === "ship" && !item.moving) {
          const leg = item.route?.points?.[0];
          item.heading = leg && Math.hypot(leg.x - item.x, leg.y - item.y) > 3 ? angleBetween(item, leg) : IDLE_HEADING;
        } else {
          item.heading = heading.get(key) ?? (kind === "ship" ? IDLE_HEADING : 0);
        }
        if (kind === "ship") {
          const before = lastSeen.get(item.id);
          if (before && before.hp > 0 && item.hp <= 0 && playerShip(item.id)) {
            hullOut.push({ t: frame.t, ship: item.id, x: item.x, y: item.y });
          }
          lastSeen.set(item.id, { x: item.x, y: item.y, t: frame.t, hp: item.hp });
        }
      }
    }
  });

  const blasts = data.events
    .filter((event) => event.kind === "lost" && lastSeen.has(event.ship) && !(lastSeen.get(event.ship).hp <= 0 && playerShip(event.ship)))
    .map((event) => ({ t: event.t, ship: event.ship, ...lastSeen.get(event.ship) }))
    .concat(hullOut);
  const fires = moduleFires(frames, data.ships);
  // A Teleport's jump has the game's own activation effect at both ends, so it gets no warp ring of the viewer's.
  const teleports = fires.filter((fire) => data.ships[fire.ship]?.modules?.[fire.index] === "Teleport");
  const warps = jumps.filter((jump) => !teleports.some((fire) => fire.ship === jump.ship && Math.abs(fire.t - jump.t) <= step * 2));
  return { frames, jumps: warps, blasts, fires };
}

// Two preparations of consecutive frames joined, the second starting with the first's last frame: a jump or module
// activation is found between two frames and dated at the later, and a loss is drawn from where its ship was last seen.
function joinPrepared(kept, tail) {
  const from = tail.frames[0].t;
  const upTo = (list) => list.filter((entry) => entry.t <= from);
  const after = (list) => list.filter((entry) => entry.t > from);
  return {
    ...tail,
    frames: kept.frames.slice(0, -1).concat(tail.frames),
    jumps: upTo(kept.jumps).concat(after(tail.jumps)),
    fires: upTo(kept.fires).concat(after(tail.fires)),
    blasts: kept.blasts.filter((entry) => entry.t < from).concat(tail.blasts.filter((entry) => entry.t >= from)),
  };
}

// Frames prepared PREPARE_SLICE at a time, the page free to draw between slices, so a part of a split replay never holds
// it up (on a phone a whole part takes about a second).
const PREPARE_SLICE = 200;

async function prepareFramesInSlices(rawFrames, data) {
  let prepared = prepareFrames(rawFrames.slice(0, PREPARE_SLICE + 1), data);
  for (let start = PREPARE_SLICE; start < rawFrames.length - 1; start += PREPARE_SLICE) {
    await new Promise((resolve) => setTimeout(resolve, 0));
    prepared = joinPrepared(prepared, prepareFrames(rawFrames.slice(start, start + PREPARE_SLICE + 1), data));
  }
  return prepared;
}

// A replay too long to hold whole (a joined recording, split by serve.py split_replay) comes as an index, everything
// but the frames, and parts of frames fetched as the time bar reaches them. PARTS_KEPT parts stay prepared: the one
// shown and those nearest it. Each part ends with the next part's first frame, so it draws up to the moment the next
// one takes over. fetchPart(file) gives a part's JSON.
const PARTS_KEPT = 3;
// Seconds of play before the end of the part shown at which the next is fetched; at speed, that many seconds of
// watching (PARTS_LEAD_WALL_SECONDS) if that is more.
const PARTS_LEAD_SECONDS = 60;
const PARTS_LEAD_WALL_SECONDS = 20;
// A part that failed to load is asked for again after this long, not on every frame drawn.
const PARTS_RETRY_MS = 5000;

class FrameParts {
  constructor(index, fetchPart) {
    this.index = index;
    this.list = index.parts;
    this.fetchPart = fetchPart;
    this.ready = new Map();
    this.pending = new Map();
    this.shown = -1;
    this.error = null;
    this.failed = new Map();
  }

  // The part holding a moment: the last to start at or before it.
  at(t) {
    let low = 0;
    let high = this.list.length - 1;
    while (low < high) {
      const middle = (low + high + 1) >> 1;
      if (this.list[middle].start <= t + 1e-6) {
        low = middle;
      } else {
        high = middle - 1;
      }
    }
    return low;
  }

  // Fetches and prepares a part unless it is ready or on its way; resolves when it is ready.
  load(number) {
    if (number < 0 || number >= this.list.length || this.ready.has(number) || performance.now() - (this.failed.get(number) ?? -Infinity) < PARTS_RETRY_MS) {
      return Promise.resolve();
    }
    if (!this.pending.has(number)) {
      this.pending.set(number, this.fetchPart(this.list[number].file).then((raw) => prepareFramesInSlices(raw.frames, this.index)).then((prepared) => {
        this.ready.set(number, prepared);
        const near = [...this.ready.keys()].sort((a, b) => Math.abs(a - this.shown) - Math.abs(b - this.shown)).slice(0, PARTS_KEPT);
        for (const kept of [...this.ready.keys()]) {
          if (kept !== number && kept !== this.shown && !near.includes(kept)) {
            this.ready.delete(kept);
          }
        }
        this.error = null;
        this.failed.delete(number);
      }).catch((error) => {
        this.error = error.message;
        this.failed.set(number, performance.now());
      }).finally(() => {
        this.pending.delete(number);
        playback.dirty = true;
      }));
    }
    return this.pending.get(number);
  }
}

// A split replay prepared with the part holding a moment, loaded before it is first drawn.
async function prepareSplit(data, fetchPart, t) {
  const prepared = prepare(data);
  const parts = new FrameParts(prepared, fetchPart);
  const first = parts.at(t);
  await parts.load(first);
  if (!parts.ready.has(first)) {
    throw new Error(parts.error || "its first part did not load");
  }
  parts.shown = first;
  prepared.parts = parts;
  return Object.assign(prepared, parts.ready.get(first));
}

// Before each frame drawn of a split replay: the part holding the moment shown, fetched when it is not ready, and the
// next one fetched ahead of play. False while the part needed is on its way, when playback holds. A replay may say up
// to when it needs the parts (partsUntil: the simulator's takeover, after which its own run is shown) and how to show
// one (showPart: by default its frames become the replay's).
function keepParts() {
  const parts = replay?.parts;
  const t = playback.t;
  if (!parts || t >= (replay.partsUntil ?? Infinity)) {
    playback.waiting = false;
    return true;
  }
  const number = parts.at(t);
  const lead = Math.max(PARTS_LEAD_SECONDS, playback.speed * PARTS_LEAD_WALL_SECONDS);
  // Dragging the time bar across parts fetches none of them: only the part where the thumb is let go.
  if (!playback.scrubbing && parts.list[number].end - t < lead && parts.list[number].end < (replay.partsUntil ?? Infinity)) {
    parts.load(number + 1);
  }
  if (number !== parts.shown) {
    if (!parts.ready.has(number)) {
      if (!playback.scrubbing) {
        parts.load(number);
      }
      playback.waiting = true;
      return false;
    }
    parts.shown = number;
    (replay.showPart || ((part) => Object.assign(replay, part)))(parts.ready.get(number));
    playback.dirty = true;
  }
  playback.waiting = false;
  return true;
}

// ---------- the moment being shown ----------

// The last frame at or before a moment. Frames are in time order and usually a step apart, but a joined recording has
// one empty frame where each stretch not recorded begins and nothing until the next visit (serve.py join_visits).
function frameIndex(t) {
  const frames = replay.frames;
  const guess = Math.floor(t / replay.step + 1e-6);
  if (guess >= 0 && guess < frames.length && Math.abs(frames[guess].t - guess * replay.step) < 1e-3
    && (guess + 1 >= frames.length || frames[guess + 1].t > t + 1e-6)) {
    return guess;
  }
  let low = 0;
  let high = frames.length - 1;
  while (low < high) {
    const middle = (low + high + 1) >> 1;
    if (frames[middle].t <= t + 1e-6) {
      low = middle;
    } else {
      high = middle - 1;
    }
  }
  return low;
}

function lerpAngle(a, b, f) {
  let delta = b - a;
  while (delta > Math.PI) delta -= 2 * Math.PI;
  while (delta < -Math.PI) delta += 2 * Math.PI;
  return a + delta * f;
}

function blend(items, nextItems, f, isShip) {
  const out = new Map();
  for (const item of items.values()) {
    const ahead = nextItems ? nextItems.get(item.id) : null;
    if (!ahead) {
      // Gone by the next frame: destroyed, landed or out of the star. Shown until halfway, then the blast takes over.
      if (f < 0.5 || !nextItems) {
        out.set(item.id, item);
      }
      continue;
    }
    const distance = Math.hypot(ahead.x - item.x, ahead.y - item.y);
    if (isShip && distance >= JUMP_DISTANCE) {
      out.set(item.id, f < 0.5 ? item : ahead);
      continue;
    }
    out.set(item.id, {
      ...item,
      x: item.x + (ahead.x - item.x) * f,
      y: item.y + (ahead.y - item.y) * f,
      heading: lerpAngle(item.heading, ahead.heading, f),
    });
  }
  return out;
}

function snapshot(t) {
  const index = frameIndex(t);
  const frame = replay.frames[index];
  const next = replay.frames[index + 1];
  // Never blended across a stretch not recorded, where the next frame is far ahead. A replay that keeps frames further
  // apart while ships move (a long simulation's) says how far apart it still blends (blendSeconds).
  const span = next ? next.t - frame.t : 0;
  const f = next && span <= (replay.blendSeconds ?? replay.step * 1.5) ? Math.min(1, Math.max(0, (t - frame.t) / span)) : 0;
  return {
    frame,
    ships: blend(frame.ships, next ? next.ships : null, f, true),
    rockets: blend(frame.rockets, next ? next.rockets : null, f, false),
  };
}

// ---------- drawing ----------
//
// The map is drawn the way the client draws it, from render.json (scripts/export_render.py): the client's palette,
// its map camera, and the prefabs it builds the map from, each flattened into layers of images placed in the prefab's
// own Unity units. One logic unit is camera.logicToUnity Unity units.

const BLENDS = { normal: "source-over", add: "lighter", multiply: "multiply" };
// Red alpha of a sector's Bomber coverage by how many Bombers cover it (ClientSector.AlphaPerBomberCoverage).
const BOMBER_COVERAGE_ALPHA = [0, 0.15, 0.4, 0.65, 0.8, 0.9, 1];
// Hex neighbours by axial offset (LogicHexGridMap.AdjacentCellIndices).
const NEIGHBOURS = [[1, 0], [1, -1], [0, -1], [-1, 0], [-1, 1], [0, 1]];
// Hex outlines: #9C9C9C at SectorOpacity (default 1) times ClientSector.MaxOpacity, drawn one pixel wide.
const HEX_OUTLINE = "rgba(156, 156, 156, 0.75)";
// A sector hidden from the recording's player (replay.hiddenSectors): the client fills it and dims its outline to 0.15
// grey (ClientSector.RefreshFillColor). The fill's colour is the viewer's; the hex prefab's fill material is not exported.
const HIDDEN_FILL = "rgba(2, 5, 9, 0.62)";
const HIDDEN_OUTLINE = "rgba(38, 38, 38, 0.75)";
// Shield modules the client keeps on while installed (their bar and effect show at any strength).
const PASSIVE_SHIELDS = new Set(["PassiveShield", "ColossusShield"]);
// Shields whose effect is sized to an area around the ship rather than to the ship.
const AREA_SHIELDS = new Set(["AreaShield", "PhoenixShield", "MirrorShield", "BlastShield", "FlagshipAreaShield", "CerbDroneAreaShield", "CerbDroneMirrorShield"]);
// Route lines keep a constant on-screen width, and their dot texture repeats 0.45 times per pixel of length divided
// by that width (RouteSegment.UpdateTextureScaleAndOffset).
const ROUTE_WIDTH = 3;
const ROUTE_REPEAT = 0.45;

const clamp01 = (value) => Math.max(0, Math.min(1, value));

function toScreen(point) {
  return {
    x: (point.x - view.x) * view.scale + canvas.width / 2,
    y: (point.y - view.y) * view.scale + canvas.height / 2,
  };
}

function resize() {
  const ratio = window.devicePixelRatio || 1;
  canvas.width = Math.round(canvas.clientWidth * ratio);
  canvas.height = Math.round(canvas.clientHeight * ratio);
  sizeMarks();
  if (replay) {
    constrainView();
  }
  playback.dirty = true;
}

function fit() {
  if (!replay) {
    return;
  }
  const xs = replay.sectors.map((s) => s.x);
  const ys = replay.sectors.map((s) => -s.y);
  const pad = replay.edge * 1.2;
  const width = Math.max(...xs) - Math.min(...xs) + 2 * pad;
  const height = Math.max(...ys) - Math.min(...ys) + 2 * pad;
  view.x = (Math.max(...xs) + Math.min(...xs)) / 2;
  view.y = (Math.max(...ys) + Math.min(...ys)) / 2;
  view.scale = Math.min(canvas.width / width, canvas.height / height);
  constrainView();
  playback.follow = false;
  document.getElementById("follow").classList.remove("on");
  playback.dirty = true;
}

// ---------- the client's map camera ----------

// Canvas pixels per Unity unit.
function unityPixels() {
  return view.scale / art.render.camera.logicToUnity;
}

// Whether the star's nebula (drawBackground) covers the whole canvas at this scale with the view centred at (x, y):
// it is a square that grows from scaleAtMaxZoom to scaleAtMinZoom Unity units as the view zooms out and follows the
// camera at its scroll speed, so zooming out far enough, or panning far enough, shows its edge.
function nebulaCovers(scale, x, y) {
  const nebula = replay && art ? starLook()?.nebula : null;
  if (!nebula) {
    return true;
  }
  const camera = art.render.camera;
  const pixels = scale / camera.logicToUnity;
  const ortho = canvas.height / 2 / pixels;
  const normalised = clamp01((ortho - camera.MinOrthoSize) / (camera.MaxOrthoSize - camera.MinOrthoSize));
  const half = ((normalised * nebula.scaleAtMinZoom + (1 - normalised) * nebula.scaleAtMaxZoom) * pixels) / 2;
  const centreX = (x * nebula.scroll - x) * scale + canvas.width / 2;
  const centreY = (y * nebula.scroll - y) * scale + canvas.height / 2;
  return centreX - half <= 0 && centreX + half >= canvas.width && centreY - half <= 0 && centreY + half >= canvas.height;
}

// The smallest scale at which the nebula still covers the canvas with the view centred at (x, y).
function coveringScale(x, y) {
  let low = 0.0005;
  let high = 2;
  if (nebulaCovers(low, x, y)) {
    return low;
  }
  for (let i = 0; i < 40; i++) {
    const middle = (low + high) / 2;
    if (nebulaCovers(middle, x, y)) {
      high = middle;
    } else {
      low = middle;
    }
  }
  return high;
}

// Keeps the view inside the nebula: zooming in as far as needed, and where no zoom covers the canvas from the view's
// centre, bringing the centre in towards the star until the current zoom does.
// Zooms to a scale keeping a world point at a screen point (the wheel's cursor, a pinch's midpoint), which also pans
// with a pinch's fingers. A zoom out that would show the nebula's edge is refused, so the view stops at the furthest zoom
// it allows. Following a ship, the view stays on it and only the scale changes.
function zoomAbout(world, screen, wanted) {
  const scale = Math.max(0.01, Math.min(2, wanted));
  const x = playback.follow ? view.x : world.x - (screen.x - canvas.width / 2) / scale;
  const y = playback.follow ? view.y : world.y - (screen.y - canvas.height / 2) / scale;
  if (scale >= view.scale || nebulaCovers(scale, x, y)) {
    view.scale = scale;
    view.x = x;
    view.y = y;
  }
  constrainView();
  playback.dirty = true;
}

function worldAt(screen) {
  return { x: (screen.x - canvas.width / 2) / view.scale + view.x, y: (screen.y - canvas.height / 2) / view.scale + view.y };
}

function constrainView() {
  if (nebulaCovers(view.scale, view.x, view.y)) {
    return;
  }
  const scale = coveringScale(view.x, view.y);
  if (nebulaCovers(scale, view.x, view.y)) {
    view.scale = scale;
    return;
  }
  let inside = 0;
  let outside = 1;
  for (let i = 0; i < 30; i++) {
    const middle = (inside + outside) / 2;
    if (nebulaCovers(view.scale, view.x * middle, view.y * middle)) {
      inside = middle;
    } else {
      outside = middle;
    }
  }
  view.x *= inside;
  view.y *= inside;
}

// The camera's zoom factor for the current view: its orthographic half height runs linearly from MinOrthoSize to
// MaxOrthoSize as the zoom factor's normalised value runs from 0 to 1 (SolarSystemCamera.RefreshCameraPosition).
function zoomState() {
  const camera = art.render.camera;
  const ortho = canvas.height / 2 / unityPixels();
  const normalised = clamp01((ortho - camera.MinOrthoSize) / (camera.MaxOrthoSize - camera.MinOrthoSize));
  return { normalised, factor: camera.MinZoomFactor + normalised * (1 - camera.MinZoomFactor) };
}

// The extra scale ships, their bars and their shield effects get: 2 when zoomed out to MinScaleZoomLevel or beyond,
// falling to 0.1 at MaxScaleZoomLevel (ClientCapitalShip.UpdateScaleZoom). It keeps ships about the same size on
// screen across most of the zoom range.
function shipZoomScale() {
  const camera = art.render.camera;
  const f = clamp01((zoomState().factor - camera.MinScaleZoomLevel) / (camera.MaxScaleZoomLevel - camera.MinScaleZoomLevel));
  return f * 0.1 + (1 - f) * 2;
}

// Canvas pixels per prefab unit for a ship's scale root: Unity pixels times ModelScale and the zoom scale.
function shipUnitPixels(info) {
  return unityPixels() * ((info.scale || 100) / 100) * shipZoomScale();
}

// ---------- images and colours ----------

const images = new Map();
const tints = new Map();

// A sprite by name (the sprite export, art/) or a texture as "tex:<name>" (render.json's textures, tex/).
function image(name) {
  if (!name) {
    return null;
  }
  let found = images.get(name);
  if (!found) {
    found = new Image();
    found.onload = () => (playback.dirty = true);
    found.src = name.startsWith("tex:") ? `tex/${encodeURIComponent(name.slice(4))}.png` : `art/${encodeURIComponent(name)}.png`;
    images.set(name, found);
  }
  return found.complete && found.naturalWidth ? found : null;
}

function cssColour(rgba, alpha = rgba[3]) {
  const channel = (v) => Math.round(255 * clamp01(v));
  return `rgba(${channel(rgba[0])}, ${channel(rgba[1])}, ${channel(rgba[2])}, ${clamp01(alpha)})`;
}

// The image multiplied by a colour, as a Unity sprite renderer or tinted shader multiplies it: each pixel's colour
// times the tint, its alpha kept. The canvas's own multiply mode cannot stand in, since over a partly transparent
// pixel it mixes in the tint itself.
function tinted(name, rgb) {
  const source = image(name);
  if (!source || rgb.every((v) => v === 1)) {
    return source;
  }
  const key = `${name}|${rgb.map((v) => v.toFixed(3)).join(",")}`;
  if (tints.has(key)) {
    return tints.get(key);
  }
  const copy = document.createElement("canvas");
  copy.width = source.naturalWidth;
  copy.height = source.naturalHeight;
  const g = copy.getContext("2d");
  g.drawImage(source, 0, 0);
  const pixels = g.getImageData(0, 0, copy.width, copy.height);
  const data = pixels.data;
  for (let i = 0; i < data.length; i += 4) {
    data[i] *= rgb[0];
    data[i + 1] *= rgb[1];
    data[i + 2] *= rgb[2];
  }
  g.putImageData(pixels, 0, 0);
  tints.set(key, copy);
  return copy;
}

// A colour above 1 (legacy particle shaders double their tint) cannot be drawn as such; for additive layers the
// excess moves into alpha, which adds the same light.
function drawable(colour, blend) {
  let rgb = colour.slice(0, 3);
  let alpha = colour[3];
  const peak = Math.max(...rgb);
  if (blend === "add" && peak > 1) {
    rgb = rgb.map((v) => v / peak);
    alpha *= peak;
  }
  return { rgb, alpha: Math.min(1, alpha) };
}

// ---------- prefab layers ----------

// The 2D affine matrix m then n, as export_render.py composes a prefab's transforms.
function composeMatrix(m, n) {
  const [a, b, c, d, e, f] = m;
  const [a2, b2, c2, d2, e2, f2] = n;
  return [a * a2 + c * b2, b * a2 + d * b2, a * c2 + c * d2, b * c2 + d * d2, a * e2 + c * f2 + e, b * e2 + d * f2 + f];
}

// A building layer under the client's ZoomScalers (render.json layer.zoom, outermost first: [pivot x, pivot y, the scale
// the prefab stores, MinScale, MaxScale]), as ZoomScaler.Update scales each node: MaxScale at the camera's
// MaxScaleZoomLevel and closer, MinScale at MinScaleZoomLevel and farther, blended between. Each node's scale for the
// zoom over its stored one, about the node's origin, innermost first.
function zoomedMatrix(layer) {
  const camera = art.render.camera;
  const f = clamp01((zoomState().factor - camera.MinScaleZoomLevel) / (camera.MaxScaleZoomLevel - camera.MinScaleZoomLevel));
  let m = layer.m;
  for (const [x, y, stored, min, max] of [...layer.zoom].reverse()) {
    const k = (f * max + (1 - f) * min) / (stored || 1);
    m = composeMatrix([k, 0, 0, k, x * (1 - k), y * (1 - k)], m);
  }
  return m;
}

// Draws a prefab's layers with their origin at a canvas point, unitPixels canvas pixels to a prefab unit.
// Options: rotation (canvas radians), alpha, filter(layer), colourFor(layer) to replace a layer's colour, and
// matrixFor(layer) to replace its placement.
function drawLayers(layers, at, unitPixels, options = {}) {
  if (!layers) {
    return;
  }
  for (const layer of layers) {
    // A particle drawn from a sprite of its texture sheet (export_render.py sheet_sprites) is one still image, unlike the
    // animated sheets PARTICLE_TEXTURES leaves out.
    if ((options.filter && !options.filter(layer)) || (layer.kind === "particle" && !layer.sprite && !PARTICLE_TEXTURES.has(layer.image))) {
      continue;
    }
    const { rgb, alpha } = drawable(options.colourFor?.(layer) || layer.colour, layer.blend);
    const opacity = alpha * (options.alpha ?? 1);
    if (opacity <= 0.002) {
      continue;
    }
    const [a, b, c, d, e, f] = options.matrixFor?.(layer) || layer.m;
    context.save();
    context.translate(at.x, at.y);
    if (options.rotation) {
      context.rotate(options.rotation);
    }
    context.scale(unitPixels, -unitPixels);
    if (layer.kind === "particle") {
      // Particles face the camera: their size follows the transform's scale, never its rotation or stretch.
      const size = Math.sqrt(Math.abs(a * d - b * c));
      context.transform(size, 0, 0, -size, e, f);
    } else {
      context.transform(a, b, c, d, e, f);
    }
    context.globalAlpha = opacity;
    context.globalCompositeOperation = BLENDS[layer.blend] || "source-over";
    if (layer.kind === "mesh") {
      drawMesh(layer.mesh, rgb, unitPixels * Math.sqrt(Math.abs(a * d - b * c)));
    } else if (layer.image === "tex:Default-ParticleSystem") {
      // Unity's default particle is a soft round blob.
      const blob = context.createRadialGradient(0, 0, 0, 0, 0, 0.5);
      blob.addColorStop(0, cssColour(rgb, 1));
      blob.addColorStop(1, cssColour(rgb, 0));
      context.fillStyle = blob;
      context.fillRect(-0.5, -0.5, 1, 1);
    } else {
      const name = options.imageFor?.(layer) || layer.image;
      const picture = tinted(name, rgb);
      if (picture && QUADRANT_TEXTURES.has(name)) {
        for (const [sx, sy] of [[1, 1], [-1, 1], [1, -1], [-1, -1]]) {
          context.save();
          context.scale(sx, sy);
          context.drawImage(picture, 0, -0.5, 0.5, 0.5);
          context.restore();
        }
      } else if (picture) {
        context.drawImage(picture, -0.5, -0.5, 1, 1);
      }
    }
    context.restore();
  }
}

// The few meshes the map's prefabs use, drawn from their shapes: a hex of radius 1 (the sector cell meshes) and a
// thin ring of radius 0.5 (modRangeOutline, 0.47% of its diameter wide).
function drawMesh(mesh, rgb, pixelsPerUnit) {
  const ratio = window.devicePixelRatio || 1;
  context.fillStyle = cssColour(rgb, 1);
  context.strokeStyle = cssColour(rgb, 1);
  if (mesh === "HexMeshFilled") {
    hexPath({ x: 0, y: 0 }, 1);
    context.fill();
  } else if (mesh === "modRangeOutline") {
    context.beginPath();
    context.arc(0, 0, 0.4977, 0, Math.PI * 2);
    context.lineWidth = Math.max(0.0047, (2 * ratio) / pixelsPerUnit);
    context.stroke();
  }
}

function hexPath(centre, radius) {
  context.beginPath();
  for (let k = 0; k < 6; k++) {
    const angle = (Math.PI / 3) * k;
    const x = centre.x + radius * Math.cos(angle);
    const y = centre.y + radius * Math.sin(angle);
    k === 0 ? context.moveTo(x, y) : context.lineTo(x, y);
  }
  context.closePath();
}

// ---------- the star and its backdrop ----------

function starLook() {
  const stars = art.render.stars;
  return stars[replay.starModel] || (replay.starType === 3 ? stars.Blue_Star : null) || stars[`DRed_Star_${replay.level}`] || stars.Red_Star_1;
}

// Behind everything: the camera's skybox, fixed to the screen and stretched to it, added in the star's skybox tint
// (SolarSystemCamera.SetSkyboxTint; a legacy additive shader, so the tint counts double); then the star's nebula
// quad, which follows the camera at NebulaScrollSpeed and grows from NebulaScaleAtMaxZoom to NebulaScaleAtMinZoom
// Unity units as the view zooms out (ClientStar.Update). The nebula shader is the game's own and is approximated:
// its mask texture is added in _Color2 and its main texture, masked, in _Color.
function drawBackground() {
  context.globalCompositeOperation = "source-over";
  context.globalAlpha = 1;
  context.fillStyle = "#000";
  context.fillRect(0, 0, canvas.width, canvas.height);
  const look = starLook();
  if (!look) {
    return;
  }
  const landscape = canvas.width > canvas.height;
  const sky = landscape ? "Skybox01_Wide" : art.render.skybox?.image;
  const tint = drawable(look.skyboxTint.map((v, i) => (i < 3 ? 2 * v : v)), "add");
  const skyImage = sky && tinted(sky, tint.rgb);
  if (skyImage) {
    context.globalCompositeOperation = "lighter";
    context.globalAlpha = tint.alpha;
    context.drawImage(skyImage, 0, 0, canvas.width, canvas.height);
  }
  const nebula = look.nebula;
  if (nebula) {
    const { normalised } = zoomState();
    const size = (normalised * nebula.scaleAtMinZoom + (1 - normalised) * nebula.scaleAtMaxZoom) * unityPixels();
    const centre = toScreen({ x: view.x * nebula.scroll, y: view.y * nebula.scroll });
    const picture = nebulaImage(nebula);
    if (picture) {
      context.drawImage(picture, centre.x - size / 2, centre.y - size / 2, size, size);
    }
  }
  context.globalAlpha = 1;
  context.globalCompositeOperation = "source-over";
}

// The nebula as one image: the mask's brightness blends _Color2 (dark) into _Color (bright), colour and alpha alike,
// and the main texture multiplies the result.
const nebulaImages = new Map();
function nebulaImage(nebula) {
  const key = nebula.textures._MaskTex + nebula.textures._MainTex;
  if (nebulaImages.has(key)) {
    return nebulaImages.get(key);
  }
  const mask = image(nebula.textures._MaskTex);
  const main = nebula.textures._MainTex && nebula.textures._MainTex !== "tex:white" ? image(nebula.textures._MainTex) : null;
  if (!mask || (nebula.textures._MainTex !== "tex:white" && !main)) {
    return null;
  }
  const size = 512;
  const read = (source) => {
    const g = Object.assign(document.createElement("canvas"), { width: size, height: size }).getContext("2d");
    g.drawImage(source, 0, 0, size, size);
    return g.getImageData(0, 0, size, size);
  };
  const maskData = read(mask).data;
  const mainData = main ? read(main).data : null;
  const out = Object.assign(document.createElement("canvas"), { width: size, height: size });
  const g = out.getContext("2d");
  const result = g.createImageData(size, size);
  const [low, high] = [nebula.colours._Color2, nebula.colours._Color];
  for (let i = 0; i < maskData.length; i += 4) {
    const level = Math.max(maskData[i], maskData[i + 1], maskData[i + 2]) / 255;
    for (let c = 0; c < 4; c++) {
      let value = low[c] + (high[c] - low[c]) * level;
      if (mainData) {
        value *= c < 3 ? mainData[i + c] / 255 : mainData[i + 3] / 255;
      }
      result.data[i + c] = Math.round(255 * clamp01(value));
    }
  }
  g.putImageData(result, 0, 0);
  nebulaImages.set(key, out);
  return out;
}

// The star prefab's own layers at the star's position. Its particle systems are drawn as one particle each; the
// sphere and storm meshes use the game's shaders and are left out. Through a Quantum Star's flare-up the star also
// shows its flare (render.json "flare": the SupernovaFX systems the client leaves at full emission then).
function drawStar(t) {
  const look = starLook();
  const object = replay.statics.find((item) => item.kind === "Star");
  if (!look || replay.supernova != null && t >= replay.supernova) {
    return;
  }
  const centre = toScreen(object ? { x: object.x, y: -object.y } : { x: 0, y: 0 });
  drawLayers(look.layers, centre, unityPixels(), { filter: (layer) => layer.kind !== "mesh" });
  if (replay.flareup && t >= replay.flareup[0] && t < replay.flareup[1]) {
    drawLayers(look.flare, centre, unityPixels(), { filter: (layer) => layer.kind !== "mesh" });
  }
  if (replay.flareup && look.burst) {
    drawBurst(look.burst, centre, t - (replay.flareup[0] - (look.burstLead || 0)));
  }
}

// A particle system's alpha at a share of its lifetime, from its colour over lifetime keys (render.json "alpha"), or
// fading as the square of the time left when it has none.
function lifetimeAlpha(keys, share) {
  if (!keys?.length) {
    return (1 - share) ** 2;
  }
  if (share <= keys[0][0]) {
    return keys[0][1];
  }
  for (let index = 1; index < keys.length; index++) {
    const [time, alpha] = keys[index];
    if (share <= time) {
      const [before, from] = keys[index - 1];
      return from + ((alpha - from) * (share - before)) / Math.max(time - before, 1e-6);
    }
  }
  return keys[keys.length - 1][1];
}

// The one-off burst the client puts on the star system's effects root when the flare-up or supernova is burstLead
// seconds away (render.json stars "burst": ClientStar.UpdateSupernovaAppearance loads stars/<SupernovaFX>). Each
// particle system is drawn as one particle from its start delay, by its colour over lifetime.
function drawBurst(layers, centre, age) {
  for (const layer of layers) {
    const life = layer.life || 1;
    const own = age - (layer.delay || 0);
    if (own < 0 || own > life || layer.kind === "mesh") {
      continue;
    }
    drawLayers([layer], centre, unityPixels(), { alpha: lifetimeAlpha(layer.alpha, own / life) });
  }
}

// The supernova, when the replay records one: the star's burst (drawBurst) when render.json has it, else a flash
// spreading from the star over SUPERNOVA_SECONDS and fading, drawn over everything.
const SUPERNOVA_SECONDS = 3;

function drawSupernova(t) {
  const look = starLook();
  if (replay.supernova != null && look?.burst) {
    const object = replay.statics.find((item) => item.kind === "Star");
    drawBurst(look.burst, toScreen(object ? { x: object.x, y: -object.y } : { x: 0, y: 0 }), t - (replay.supernova - (look.burstLead || 0)));
    return;
  }
  if (replay.supernova == null || t < replay.supernova) {
    return;
  }
  const share = Math.min(1, (t - replay.supernova) / SUPERNOVA_SECONDS);
  const object = replay.statics.find((item) => item.kind === "Star");
  const centre = toScreen(object ? { x: object.x, y: -object.y } : { x: 0, y: 0 });
  const reach = Math.max(1, Math.hypot(canvas.width, canvas.height) * share);
  const glow = context.createRadialGradient(centre.x, centre.y, 0, centre.x, centre.y, reach);
  glow.addColorStop(0, `rgba(255, 252, 235, ${0.95 * (1 - 0.6 * share)})`);
  glow.addColorStop(0.6, `rgba(255, 170, 80, ${0.6 * (1 - share)})`);
  glow.addColorStop(1, "rgba(255, 90, 40, 0)");
  context.fillStyle = glow;
  context.fillRect(0, 0, canvas.width, canvas.height);
}

// ---------- sectors ----------

function sectorAt(q, r) {
  if (!replay.sectorIndex) {
    replay.sectorIndex = new Map(replay.sectors.map((sector) => [`${sector.q},${sector.r}`, sector]));
  }
  return replay.sectorIndex.get(`${q},${r}`);
}

function hiddenAt(sector, t) {
  if (!replay.hiddenIndex) {
    replay.hiddenIndex = new Map();
    for (const [q, r, from, to] of replay.hiddenSectors || []) {
      const key = `${q},${r}`;
      replay.hiddenIndex.set(key, (replay.hiddenIndex.get(key) || []).concat([[from, to]]));
    }
  }
  return (replay.hiddenIndex.get(`${sector.q},${sector.r}`) || []).some(([from, to]) => t >= from && (to == null || t < to));
}

function drawGrid(frame) {
  const radius = replay.edge * view.scale;
  context.lineWidth = 1;
  for (const sector of replay.sectors) {
    hexPath(toScreen({ x: sector.x, y: -sector.y }), radius);
    if (hiddenAt(sector, playback.t)) {
      context.fillStyle = HIDDEN_FILL;
      context.fill();
      context.strokeStyle = HIDDEN_OUTLINE;
    } else {
      context.strokeStyle = HEX_OUTLINE;
    }
    context.stroke();
  }
  // In Red Stars from level 7 the client marks each sector a Bomber can fire on: the Bomber's bound sector and its
  // six neighbours, never the star's (ClientCapitalShip.ShowBomberCoverage); the fill's red alpha rises with the
  // number of Bombers (ClientSector.RefreshBomberCoverage, which overrides the prefab's own fill colour).
  if (replay.starType === 1 && replay.level >= 7) {
    const coverage = new Map();
    for (const ship of frame.ships.values()) {
      const bound = replay.ships[ship.id]?.bound;
      if (!bound) {
        continue;
      }
      for (const [dq, dr] of [[0, 0], ...NEIGHBOURS]) {
        const key = `${bound[0] + dq},${bound[1] + dr}`;
        if (key !== "0,0") {
          coverage.set(key, (coverage.get(key) || 0) + 1);
        }
      }
    }
    for (const [key, count] of coverage) {
      const [q, r] = key.split(",").map(Number);
      const sector = sectorAt(q, r);
      if (!sector) {
        continue;
      }
      const alpha = BOMBER_COVERAGE_ALPHA[Math.min(count, BOMBER_COVERAGE_ALPHA.length - 1)];
      drawLayers(art.render.prefabs.bomberCoverage, toScreen({ x: sector.x, y: -sector.y }), radius, {
        colourFor: (layer) => (layer.kind === "mesh" ? [1, 0, 0, alpha] : null),
      });
    }
  }
  // A Blue Star marks the star's sector, which damages ships in it (HexGridRenderer.CreateHexCells).
  if (replay.starType === 3) {
    const centre = sectorAt(0, 0);
    if (centre) {
      drawLayers(art.render.prefabs.starDamage, toScreen({ x: centre.x, y: -centre.y }), radius);
    }
  }
}

// ---------- static objects ----------

function drawStatics(frame, t) {
  baseHoverables = [];
  for (const item of replay.statics) {
    if (item.kind === "Star" || (item.gone != null && t >= item.gone) || (item.appeared != null && t < item.appeared)) {
      continue;
    }
    const at = toScreen({ x: item.x, y: -item.y });
    if (item.kind === "Planet") {
      drawPlanet(item, at, frame);
    } else if (item.kind === "AsteroidField") {
      drawLayers(asteroidLook(item), at, unityPixels(), { rotation: awayFromStar(item) });
    } else if (item.kind === "CerberusStation") {
      drawBase(item, at, frame);
    } else if (item.kind === "SpaceBuilding" && replay.starType === 0 && art.render.buildings?.[item.model]) {
      // A home star's building: its model prefab (spacebuildings PrefabModel, ClientSpaceBuilding.LoadModel), whose
      // meshes export_render.py draws into images as seen from above. The part the client shows only while the
      // building scans or researches (render.json "buildingIndicators") shows when the home star viewer says it works.
      // A particle system that plays once (looping false, such as the burst when the indicator turns on) is left out,
      // since one still particle cannot stand in for it. The research station's eight artifact boxes take their colours
      // from the home star viewer (homeBuildingColour). The parts the client rescales with the zoom, such as each
      // station's outer node, are drawn at the zoom's scale (zoomedMatrix).
      const indicator = art.render.buildingIndicators?.[item.model];
      const working = typeof homeBuildingWorking === "function" && homeBuildingWorking(item.id);
      // A warp lane hub shows one of its two looks (render.json "warpLaneHubs"): the active one only while the home
      // star viewer says its lane has time left (WarpLaneHubStateManager.UpdateState).
      const hub = art.render.warpLaneHubs?.[item.model];
      const laneActive = typeof homeLaneActive === "function" && homeLaneActive(item.id);
      drawLayers(art.render.buildings[item.model], at, unityPixels(), {
        filter: (layer) => layer.looping !== false && !(indicator && !working && layer.path.startsWith(indicator))
          && !(hub && layer.path.startsWith(`${laneActive ? hub.inactive : hub.active}/`)),
        colourFor: typeof homeBuildingColour === "function" ? (layer) => homeBuildingColour(item.id, layer) : null,
        matrixFor: (layer) => (layer.zoom ? zoomedMatrix(layer) : null),
      });
    } else if (item.kind === "SpaceBuilding") {
      // A Quantum Star member gate shows only while a player is linked to it, in that player's colour, with the
      // player's name under it: blue for you, grey for anyone else (ClientSpaceBuilding.UpdateCorpStarGate).
      const memberGate = item.name === "QSMemberGate";
      if (memberGate && item.member == null) {
        continue;
      }
      const ring = tinted("JumpGateRing_02", memberGate ? ownerRgba(item.member).slice(0, 3) : [0.5, 0.83, 1]);
      const size = GATE_SIZE * view.scale;
      if (ring) {
        context.globalCompositeOperation = "lighter";
        context.drawImage(ring, at.x - size / 2, at.y - size / 2, size, size);
        context.globalCompositeOperation = "source-over";
      }
      // Its artifacts as the client shows them (QSGateArtifactsInfoBar.SetForGate): the gate prefab's info bar, whose
      // eight boxes (Artifact8Indicator.SetForStorage) take their colours from the home star viewer
      // (quantumGateColour).
      const gateArt = art.render.buildings?.station_qs_incoming_gate;
      if (memberGate && gateArt && typeof quantumGateColour === "function") {
        drawLayers(gateArt, at, unityPixels(), {
          filter: (layer) => layer.path.includes("/QSGateArtifactsInfoBar/"),
          colourFor: (layer) => quantumGateColour(item.id, layer),
          matrixFor: (layer) => (layer.zoom ? zoomedMatrix(layer) : null),
        });
      }
      const member = memberGate ? replay.players[item.member] : null;
      if (member) {
        const ratio = window.devicePixelRatio || 1;
        context.font = `${12 * ratio}px "Roboto Condensed", sans-serif`;
        context.textAlign = "center";
        context.fillStyle = member.kind === "me" ? "rgba(140, 205, 255, 0.95)" : "rgba(160, 160, 160, 0.9)";
        context.fillText(member.name, at.x, at.y + size / 2 + 14 * ratio);
      }
    }
  }
}

// A Cerberus base drawn from its prefab (render.json "bases", by the replay's model), as ClientCerberusStation draws
// it: its ScaleRoot grows from 1 to MaxScale as the view zooms out past StartScalingAfterZoomLevel, its weapon
// indicators show the fitted weapons' icons in order (one indicator for each weapon), and its shield and hull show as
// two bars under it, shield in BluePreset_Light and hull in the health colours. A selected base shows its attack
// range.
// How much a base's ScaleRoot has grown at the view's zoom (its MaxScale past StartScalingAfterZoomLevel).
function baseGrowth(model) {
  const scaler = art.render.baseScalers?.[model];
  const { normalised } = zoomState();
  return scaler && normalised > scaler.StartScalingAfterZoomLevel
    ? 1 + (scaler.MaxScale - 1) * ((normalised - scaler.StartScalingAfterZoomLevel) / (1 - scaler.StartScalingAfterZoomLevel))
    : 1;
}

function drawBase(item, at, frame) {
  const layers = art.render.bases?.[item.model];
  if (!layers) {
    return;
  }
  const unitPixels = unityPixels() * baseGrowth(item.model);
  const weapons = item.weapons || [];
  const indicator = (layer) => {
    const match = /CerberusStationWeaponIndicator(?: \((\d+)\))?/.exec(layer.path);
    return match ? Number(match[1] || 0) : -1;
  };
  drawLayers(layers, at, unitPixels, {
    filter: (layer) => indicator(layer) < weapons.length,
    imageFor: (layer) => (layer.path.endsWith("/moduleimage") ? art.moduleIcons[weapons[indicator(layer)]] : null),
  });
  const radius = 0.8 * unitPixels;
  baseHoverables.push({ id: item.id, x: at.x, y: at.y, r: radius, item });
  const ratio = window.devicePixelRatio || 1;
  if (selectedBaseId === item.id && item.range) {
    context.save();
    context.strokeStyle = "rgba(255, 90, 70, 0.6)";
    context.setLineDash([8 * ratio, 6 * ratio]);
    context.lineWidth = 1.5 * ratio;
    context.beginPath();
    context.arc(at.x, at.y, item.range * view.scale, 0, Math.PI * 2);
    context.stroke();
    context.restore();
  }
  const state = frame.bases?.get(item.id);
  if (!state || !item.baseHp) {
    return;
  }
  const width = 2 * radius;
  const height = 4 * ratio;
  const left = at.x - radius;
  let top = at.y + radius + 4 * ratio;
  const palette = art.render.palette;
  const hullShare = clamp01(state.hp / item.baseHp);
  for (const [share, colour] of [[clamp01(state.shield / (item.baseShield || 1)), palette.BluePreset_Light || [0.36, 0.78, 1, 1]], [hullShare, healthColour(hullShare, hullShare >= 0.8)]]) {
    context.fillStyle = "rgba(0, 0, 0, 0.6)";
    context.fillRect(left, top, width, height);
    context.fillStyle = cssColour(colour);
    context.fillRect(left, top, width * share, height);
    top += height + 2 * ratio;
  }
}

function baseAt(point) {
  return baseHoverables.find((entry) => Math.hypot(entry.x - point.x, entry.y - point.y) <= entry.r) || null;
}

// The card for a base: its hull, shield, attack range and weapons (cerberus_stations; a Quantum Base's DN_ rows).
function baseTip(entry) {
  const { item } = entry;
  const state = replay.frames[frameIndex(playback.t)].bases?.get(item.id);
  const name = `${item.name?.startsWith("DN_") ? "Quantum Base" : "Cerberus Base"} level ${item.level}`;
  const weapons = (item.weapons || []).map((weapon) => moduleTile(weapon, null, null)).join("");
  tip.innerHTML = `<div class="name" style="color:${cssColour(art.render.palette.QuantumCerberusColor || [1, 0.4, 0.4, 1])}">${escapeHtml(name)}</div>` +
    `<div class="owner">Cerberus</div>` +
    (state ? `<div class="meter"><span>Hull</span><span>${state.hp.toLocaleString()} / ${item.baseHp.toLocaleString()}</span></div>` +
      `<div class="meter"><span>Shield</span><span>${state.shield.toLocaleString()} / ${item.baseShield.toLocaleString()}</span></div>` : "") +
    (item.range ? `<div class="meter"><span>Attack range</span><span>${item.range.toLocaleString()}</span></div>` : "") +
    (weapons ? `<div class="modules">${weapons}</div>` : "");
  const ratio = window.devicePixelRatio || 1;
  tip.style.left = `${Math.max(8, Math.min(canvas.clientWidth - 270, entry.x / ratio + 16))}px`;
  tip.style.top = `${Math.max(8, entry.y / ratio - 20)}px`;
  tip.hidden = false;
}

// A base's fire: a line from the base to each ship its weapons are firing at.
function drawBaseFire(frame, ships) {
  if (!frame.bases) {
    return;
  }
  const ratio = window.devicePixelRatio || 1;
  context.save();
  context.strokeStyle = "rgba(255, 90, 70, 0.75)";
  context.lineWidth = 1.5 * ratio;
  for (const [id, state] of frame.bases) {
    const item = replay.statics.find((entry) => entry.id === id);
    if (!item) {
      continue;
    }
    const from = toScreen({ x: item.x, y: -item.y });
    for (const target of state.targets) {
      const ship = ships.get(target);
      if (ship) {
        const to = toScreen(ship);
        context.beginPath();
        context.moveTo(from.x, from.y);
        context.lineTo(to.x, to.y);
        context.stroke();
      }
    }
  }
  context.restore();
}

// A Red Star field drawn from AsteroidFieldPrefabs_RS while it holds hydrogen for you, else from
// AsteroidFieldPrefabs_BS; the prefab's index grows with the hydrogen at the AsteroidDisplaySizes thresholds
// (ClientAsteroidField).
function asteroidLook(item) {
  const prefabs = art.render.prefabs;
  if (item.credit) {
    return prefabs.asteroidsCredits;
  }
  // A home star's fields use the plain set (Main.AsteroidFieldPrefabs), sized by hydrogen alone.
  const list = replay.starType === 0 && prefabs.asteroids ? prefabs.asteroids : item.hydro > 0 ? prefabs.asteroidsRS : prefabs.asteroidsBS;
  const sizes = replay.asteroidSizes || [];
  let index = 0;
  for (let i = sizes.length; i > 0; i--) {
    if ((item.hydro || 0) >= sizes[i - 1]) {
      index = i;
      break;
    }
  }
  return list[Math.min(index, list.length - 1)];
}

// Asteroid fields and planet images are turned to point away from the star, so shadows trail outwards and planets
// are lit on the star's side (ClientAsteroidField.refresh, ClientPlanet.RotateLitSideTowardSun). As a canvas angle.
function awayFromStar(item) {
  return -Math.atan2(item.y, item.x);
}

function healthColour(fraction, full) {
  const states = art.render.palette.HealthStateColors;
  return fraction < 0.2 ? states[3] : fraction < 0.5 ? states[2] : !full ? states[1] : states[0];
}

const planetImages = new Map();

function planetImage(model) {
  let found = planetImages.get(model);
  if (!found) {
    found = new Image();
    found.onload = () => (playback.dirty = true);
    found.src = `planet/${encodeURIComponent(model)}.png`;
    planetImages.set(model, found);
  }
  return found.complete && found.naturalWidth ? found : null;
}

// A planet's image at PlanetSize / 100 of its prefab's size, grown as the view zooms out past PlanetScaler's
// StartScalingAfterZoomLevel, up to MaxScale times when fully out (ClientPlanet.Refresh, PlanetScaler).
function planetScale(item) {
  const scaler = art.render.planetScaler;
  let growth = 1;
  const { normalised } = zoomState();
  if (scaler && normalised > scaler.StartScalingAfterZoomLevel) {
    growth = 1 + (scaler.MaxScale - 1) * ((normalised - scaler.StartScalingAfterZoomLevel) / (1 - scaler.StartScalingAfterZoomLevel));
  }
  return ((item.size || 100) / 100) * growth;
}

// The planet's body, and in stars whose level spawns Destroyers its health bar (PlanetHealthBar: HealthStateColors
// below 20% and 50%, while damaged, and at full). The bar's place is the viewer's: it sits on the planet's artifact
// info bar in the client, which is not exported.
function drawPlanet(item, at, frame) {
  const look = item.model ? planetImage(item.model) : null;
  const width = (art.render.planets[item.model] || 1.6) * planetScale(item) * unityPixels();
  if (look) {
    const height = width * (look.naturalHeight / look.naturalWidth);
    context.save();
    context.translate(at.x, at.y);
    context.rotate(awayFromStar(item));
    context.drawImage(look, -width / 2, -height / 2, width, height);
    context.restore();
  }
  if (!item.healthBar || !item.maxHp) {
    return;
  }
  const hp = frame.planets?.get(item.id) ?? item.maxHp;
  const fraction = clamp01(hp / item.maxHp);
  const ratio = window.devicePixelRatio || 1;
  const barWidth = Math.max(24 * ratio, width * 0.8);
  const barHeight = Math.max(2 * ratio, barWidth * 0.06);
  const x = at.x - barWidth / 2;
  const y = at.y - width / 2 - barHeight - 6 * ratio;
  const background = image("fillbar");
  if (background) {
    context.drawImage(background, x, y, barWidth, barHeight);
  }
  context.fillStyle = cssColour(healthColour(fraction, hp >= item.maxHp));
  context.fillRect(x, y, barWidth * fraction, barHeight);
}

// ---------- the Blue Star collapse ----------

// BlueStarKillCirle: the current kill radius in a blue outline, everything outside it darkened; for the last 20 s
// of each period, the radius after the next shrink in a red outline with red added outside it. The two disc sprites
// (blueStarCircle01 and 02) are placed with their disc edges on those radii, as the client shows them.
function drawZone(frame, t) {
  const zone = frame.zone;
  if (!zone) {
    return;
  }
  const layers = art.render.prefabs.killCircle;
  const centre = toScreen({ x: 0, y: 0 });
  const secondsLeft = Math.max(0, zone.seconds - (t - frame.t));
  const discMatrix = (layer) => (layer.image?.startsWith("blueStarCircle") ? [2 / 0.95, 0, 0, -2 / 0.95, 0, 0] : null);
  const next = zone.radius - zone.shrink;
  if (secondsLeft <= 20 && next > 0) {
    drawDiscOutside(layers.find((l) => l.image === "blueStarCircle02"), centre, next);
    drawLayers(layers, centre, next * view.scale, { filter: (l) => l.path.includes("/ContractionWarning/") && !l.image?.startsWith("blueStarCircle") });
  }
  drawDiscOutside(layers.find((l) => l.image === "blueStarCircle01"), centre, zone.radius);
  drawLayers(layers, centre, zone.radius * view.scale, { filter: (l) => l.path.includes("/CurrentKillZone/") && !l.image?.startsWith("blueStarCircle"), matrixFor: discMatrix });
  if (secondsLeft <= 20 && next > 0) {
    const ratio = window.devicePixelRatio || 1;
    context.fillStyle = "rgba(255, 190, 170, 0.9)";
    context.font = `${13 * ratio}px "Roboto Condensed", sans-serif`;
    context.textAlign = "center";
    context.fillText(`${Math.ceil(secondsLeft)}s`, centre.x, centre.y - zone.radius * view.scale - 8 * ratio);
  }
}

// A disc sprite's outside colour (its corner pixel) across everything beyond radius, blended as the layer is.
function drawDiscOutside(layer, centre, radius) {
  const source = layer && image(layer.image);
  if (!source) {
    return;
  }
  if (!layer.outside) {
    const probe = document.createElement("canvas");
    probe.width = probe.height = 1;
    const g = probe.getContext("2d");
    g.drawImage(source, 0, 0, 1, 1, 0, 0, 1, 1);
    const [r, gr, b] = g.getImageData(0, 0, 1, 1).data;
    layer.outside = [r / 255, gr / 255, b / 255];
  }
  const { rgb, alpha } = drawable(layer.colour, layer.blend);
  const colour = layer.blend === "multiply" ? layer.outside : layer.outside.map((v, i) => v * rgb[i]);
  context.save();
  context.beginPath();
  context.rect(0, 0, canvas.width, canvas.height);
  context.arc(centre.x, centre.y, radius * view.scale, 0, Math.PI * 2, true);
  context.globalCompositeOperation = BLENDS[layer.blend];
  context.globalAlpha = layer.blend === "multiply" ? 1 : alpha;
  context.fillStyle = cssColour(colour, 1);
  context.fill("evenodd");
  context.restore();
}

// ---------- ships ----------

// A ship's sprite layers in the order Unity draws them: by sorting order, prefab order among equals. The prefab lists a
// transport's hull (order 200) before its cargo bay background (order 0).
const sortedShipLayers = new Map();

function shipLayers(info) {
  const layers = art.render.ships[info.model];
  if (layers && layers.length) {
    if (!sortedShipLayers.has(info.model)) {
      sortedShipLayers.set(info.model, [...layers].sort((a, b) => (a.order || 0) - (b.order || 0)));
    }
    return sortedShipLayers.get(info.model);
  }
  const sprite = art.ships[info.model]?.sprite;
  return sprite ? [{ kind: "sprite", image: sprite, m: [1.4, 0, 0, -2.8, 0, 0], blend: "normal", colour: [1, 1, 1, 1], order: 0 }] : [];
}

function shieldModule(info) {
  return (info.modules || []).find((name) => art.render.shields.byModule[name]);
}

// Shield effects (the module's SustainedFX prefab) hang off the ship's scale root. The enemy version is for owner 0
// in Red Stars and for anyone but you in a Blue Star (ModuleEnemyVersionEffect). A passive shield's effect is always
// on, fading with the shield left (ModuleAlphaEffect); an active one shows while it holds.
// Motion Shield (module_fx/MotionShield_Sustained) shows only while its ship is actively moving
// (ModuleMotionShieldEffect, LogicCapitalShip.IsActivelyMovingForMotionShieldPurposes), turned along the ship's travel
// (OrientEffectToShipMoveDirection) and sized by the ship's model. Its parts are untextured particles drawn by the
// game's own shader, which cannot be read, so each is a soft glow of its system's size, stretch, colour, emission rate,
// lifetime and alpha over life: motionShield01 and motionShield02.
const MOTION_SHIELD_PARTS = [
  { rgb: [0.15, 0.65, 1], size: 0.54, long: 5.5, wide: 3, rate: 2, life: 1, shrink: 1, alpha: [[0, 0], [0.25, 1], [1, 0]] },
  { rgb: [0.25, 0.69, 1], size: 0.36, long: 1.32, wide: 1.65, rate: 3, life: 3, shrink: 0.61, alpha: [[0, 0], [0.1, 1], [1, 0]] },
];

function drawMotionShield(ship, at, unitPixels) {
  if (!ship.moving || ship.flags & 1) {
    return;
  }
  context.save();
  context.globalCompositeOperation = "lighter";
  context.translate(at.x, at.y);
  context.rotate(ship.heading);
  for (const part of MOTION_SHIELD_PARTS) {
    const gap = 1 / part.rate;
    for (let age = playback.t % gap; age < part.life; age += gap) {
      const share = age / part.life;
      const scale = part.size * (1 - (1 - part.shrink) * share) * unitPixels / 2;
      context.save();
      context.scale(part.wide * scale, part.long * scale);
      const glow = context.createRadialGradient(0, 0, 0, 0, 0, 1);
      const alpha = 0.75 * keyed(part.alpha, share);
      glow.addColorStop(0, cssColour([...part.rgb, 1], alpha));
      glow.addColorStop(0.55, cssColour([...part.rgb, 1], alpha * 0.55));
      glow.addColorStop(1, cssColour([...part.rgb, 1], 0));
      context.fillStyle = glow;
      context.fillRect(-1, -1, 2, 2);
      context.restore();
    }
  }
  context.restore();
}

// Whether a ship's Alpha Shield is in effect: the client shows it from activation until its effect timer runs out
// (ClientObject.OnModuleActivated, OnModuleDeactivated), knocked out or not. Damage never lowers its strength
// (LogicModule.ApplyDamageToShield), so ship rows carry no shield for it and the frame's module rows say when it runs.
function alphaShieldOn(frame, ship, info) {
  const index = info.modules?.indexOf("AlphaShield") ?? -1;
  return index >= 0 && (frame.modules?.get(ship.id)?.get(index)?.effect || 0) > 0;
}

function drawShieldEffect(frame, ship, info, at, unitPixels) {
  const module = shieldModule(info);
  if (!module || AREA_SHIELDS.has(module)) {
    return;
  }
  if (module === "MotionShield") {
    drawMotionShield(ship, at, unitPixels);
    return;
  }
  const owner = replay.players[info.owner];
  const enemy = replay.starType === 3 ? owner?.kind !== "me" : owner?.kind === "cerberus" || owner?.kind === "bot";
  const names = art.render.shields.byModule[module];
  const layers = art.render.shields[enemy ? names.enemy : names.own];
  const passive = PASSIVE_SHIELDS.has(module);
  const holding = passive ? info.maxShield > 0 : module === "AlphaShield" ? alphaShieldOn(frame, ship, info) : ship.shield > 0;
  if (!layers || !holding) {
    return;
  }
  const strength = info.maxShield > 0 ? clamp01(ship.shield / info.maxShield) : 1;
  drawLayers(layers, at, unitPixels, { alpha: passive ? strength : 1 });
}

// Area shields (Phoenix Shield, Area Shield and the like) from the replay's "shields" rows, round their ship at the
// module's effect radius (ClientObject.CreateModuleFX scales the effect to it): the game's fill texture and a ring, in
// the colour of the shield's prefab (render.json shields; the enemy version for Cerberus). The client's ring mesh drains
// a strength indicator by the strength left (ModuleAreaShieldEffect); here the ring's bright arc is that strength. A
// ring pulses outward over the rings particles' lifetime. A knocked-out shield is not drawn.
function drawAreaShields(frame, ships, t) {
  if (!frame.shields) {
    return;
  }
  const ratio = window.devicePixelRatio || 1;
  for (const shield of frame.shields) {
    const ship = ships.get(shield.ship);
    const info = replay.ships[shield.ship];
    if (shield.down || !ship || !info) {
      continue;
    }
    const names = art.render.shields.byModule[info.modules?.[shield.index]];
    const owner = replay.players[info.owner];
    const enemy = owner?.kind === "cerberus" || owner?.kind === "bot" || (replay.starType === 3 && owner?.kind !== "me");
    const rings = (names && art.render.shields[enemy ? names.enemy : names.own] || []).find((layer) => layer.kind === "particle");
    const tint = rings?.colour || (enemy ? [0.98, 0.71, 0.78, 0.69] : [0, 0.59, 1, 0.69]);
    const radius = (info.radii?.[shield.index] || 0) * view.scale;
    if (radius < 2) {
      continue;
    }
    const at = toScreen(ship);
    const phase = (t % (rings?.life || 2)) / (rings?.life || 2);
    const fill = tinted("tex:areaShield_fill_circle", tint.slice(0, 3));
    context.save();
    if (fill) {
      context.globalAlpha = 0.35;
      context.globalCompositeOperation = "lighter";
      context.drawImage(fill, at.x - radius, at.y - radius, 2 * radius, 2 * radius);
      context.globalCompositeOperation = "source-over";
      context.globalAlpha = 1;
    }
    context.lineWidth = 1.5 * ratio;
    context.strokeStyle = cssColour(tint, 0.35);
    context.beginPath();
    context.arc(at.x, at.y, radius, 0, Math.PI * 2);
    context.stroke();
    context.lineWidth = 3 * ratio;
    context.strokeStyle = cssColour(tint, 0.9);
    context.beginPath();
    context.arc(at.x, at.y, radius, -Math.PI / 2, -Math.PI / 2 + (Math.PI * 2 * clamp01(shield.strength / 100)));
    context.stroke();
    context.lineWidth = 2 * ratio;
    context.strokeStyle = cssColour(tint, 0.45 * (1 - phase));
    context.beginPath();
    context.arc(at.x, at.y, radius * (0.85 + 0.15 * phase), 0, Math.PI * 2);
    context.stroke();
    context.restore();
  }
}

// A player's ship destroyed in a corporation star is not removed: it waits with no hull for the server to send it home
// (LogicCapitalShip's sanctuary branch, then LogicCommandStartJumpingShip), which can take minutes or not come while
// the client watches, and the client draws it at a quarter opacity meanwhile (ClientCapitalShip.Update, PendingJump).
// The viewer shows it destroyed instead: it explodes where its hull runs out (prepareFrames) and is not drawn after.
function awaitingJumpHome(ship, info) {
  return ship.hp <= 0 && !info.drone && ["player", "me"].includes(replay.players[info.owner]?.kind);
}

// Ship spawners as ClientShipSpawner shows them. The spawner (Main.ShipSpawnerPrefab, whose spawn
// area LogicUnitsScaleHelper sizes to twice the spawner's radius) shows from its creation and fades out over the second
// from 5 s before its spawn. Each ship still to come shows only from SPAWNER_PREVIEW_SECONDS before the spawn (or while
// the spawner is selected in the client, which the viewer cannot do): its model at its spawn position in the Cerberus
// colour at half opacity, turned to the client's default heading. The prefab's red flares (a shaped emitter) and its
// countdown ring (a strip texture drawn round a ring mesh) are left out (PARTICLE_TEXTURES).
const SPAWNER_PREVIEW_SECONDS = 120;
const SPAWNER_FADE_FROM_SECONDS = 5;

function drawSpawners(t) {
  const prefab = art.render.prefabs?.shipSpawner;
  const palette = art.render.palette;
  const colour = replay.dark ? palette.DarkCerberusColor : palette.CerberusColor;
  for (const spawner of replay.spawners || []) {
    if (t < spawner.appeared || (spawner.gone != null && t >= spawner.gone)) {
      continue;
    }
    const left = spawner.spawnsAt - t;
    const area = clamp01(left - (SPAWNER_FADE_FROM_SECONDS - 1));
    if (prefab && area > 0) {
      drawLayers(prefab, toScreen(spawner), view.scale * 2 * spawner.radius, { alpha: area });
    }
    if (left >= SPAWNER_PREVIEW_SECONDS) {
      continue;
    }
    for (const coming of spawner.ships) {
      const layers = shipLayers(coming);
      const hull = art.ships[coming.model]?.sprite;
      drawLayers(layers, toScreen(coming), shipUnitPixels(coming), {
        rotation: IDLE_HEADING,
        alpha: 0.5,
        colourFor: (layer) => (layer.image === hull || layers.length === 1 ? colour : null),
      });
    }
  }
}

function drawShips(frame, ships, t) {
  hoverables = [];
  const ordered = [...ships.values()].sort((a, b) => (replay.ships[a.id].drone ? 0 : 1) - (replay.ships[b.id].drone ? 0 : 1));
  for (const ship of ordered) {
    const info = replay.ships[ship.id];
    if (awaitingJumpHome(ship, info)) {
      continue;
    }
    const colour = shipRgba(ship.id);
    const unitPixels = shipUnitPixels(info);
    const at = toScreen(ship);
    const hull = art.ships[info.model]?.sprite;
    const shipOnly = shipLayers(info);
    // What a transport or drone carries, as bars inside its cargo bay (home.js), drawn between the layers below the
    // bars' sorting order and those above it.
    const cargo = typeof homeCargoLayers === "function" ? homeCargoLayers(ship.id, info) : null;
    const layers = cargo?.length ? [...shipOnly, ...cargo].sort((a, b) => (a.order || 0) - (b.order || 0)) : shipOnly;
    const alpha = ship.flags & 4 ? 0.35 : 1;
    if (ship.id === selectedId && art.ships[info.model]?.glow) {
      const body = shipOnly.find((layer) => layer.image === hull) || shipOnly[0];
      const glow = { kind: "sprite", image: art.ships[info.model].glow, m: body.m.map((v, i) => (i < 4 ? v * 1.25 : v)), blend: "add", colour, order: 0 };
      drawLayers([glow], at, unitPixels, { rotation: ship.heading, alpha: 0.6 + 0.25 * Math.sin(t * 4) });
    }
    // The hull, top layer and selection glow take the owner's colour in place of their own (ShipModel.SetColor).
    drawLayers(layers, at, unitPixels, { rotation: ship.heading, alpha, colourFor: (layer) => (layer.image === hull || layers.length === 1 ? colour : null) });
    drawShieldEffect(frame, ship, info, at, unitPixels);
    // The Solitude icon under the ship while Solitude is on (ShipModel.UpdateStatusIcons: SolitudeIndicatorPrefab on the
    // ship's effects root, unrotated).
    if (ship.flags & 2) {
      drawLayers(art.render.prefabs.solitude, at, unitPixels, { alpha });
    }
    const extent = Math.max(...layers.map((l) => Math.hypot(l.m[0], l.m[1]) + Math.hypot(l.m[2], l.m[3])), 1) * unitPixels / 2;
    if (ship.flags & 1) {
      const ring = tinted("EMP_Ring01", [0.56, 0.85, 1]);
      if (ring) {
        const pulse = 1.15 + 0.12 * Math.sin(t * 8);
        context.globalCompositeOperation = "lighter";
        context.drawImage(ring, at.x - extent * pulse, at.y - extent * pulse, extent * 2 * pulse, extent * 2 * pulse);
        context.globalCompositeOperation = "source-over";
      }
    }
    drawBars(frame, ship, info, at, unitPixels);
    hoverables.push({ ship, info, x: at.x, y: at.y, r: Math.max(12, extent) });
  }
}

// Ship bars from the ship prefab's HealthStates, unrotated on its scale root: the hull bar only while damaged, in
// HealthStateColors at 80%, 50% and 20%; the shield bar while a passive shield is fitted or an active one holds, in
// its own blue, or AOEColor for a Blast Shield (ClientCapitalShip.UpdateHealthBars). A fill's width is its share.
// Alpha Shield's bar is full while it is in effect and not knocked out (GetEnabledShieldModule).
function drawBars(frame, ship, info, at, unitPixels) {
  const layers = art.render.prefabs.shipBars;
  if (!layers || info.maxHp <= 1) {
    return;
  }
  const module = shieldModule(info);
  const alphaShield = module === "AlphaShield" && alphaShieldOn(frame, ship, info);
  const showHull = ship.hp < info.maxHp;
  const showShield = alphaShield ? !(ship.flags & 8) : info.maxShield > 0 && module && (PASSIVE_SHIELDS.has(module) || ship.shield > 0);
  const hullShare = clamp01(ship.hp / info.maxHp);
  const shieldShare = alphaShield ? 1 : info.maxShield > 0 ? clamp01(ship.shield / info.maxShield) : 0;
  const palette = art.render.palette;
  drawLayers(layers, at, unitPixels, {
    filter: (layer) => (layer.path.includes("shiphealth") ? showHull : layer.path.includes("shipshield") ? showShield : false),
    colourFor: (layer) => {
      if (!layer.path.endsWith("_fillbar")) {
        return null;
      }
      if (layer.path.includes("shiphealth")) {
        return healthColour(hullShare, hullShare >= 0.8);
      }
      return module === "BlastShield" ? palette.AOEColor : null;
    },
    matrixFor: (layer) => {
      if (!layer.path.endsWith("_fillbar")) {
        return null;
      }
      // The prefab authors the fill at 0.8 of its width; the client sets that scale to the share, anchored left.
      const share = layer.path.includes("shiphealth") ? hullShare : shieldShare;
      const [a, b, c, d, e, f] = layer.m;
      const left = e - a / 2;
      const width = (a / 0.8) * share;
      return [width, b, c, d, left + width / 2, f];
    },
  });
}

// The arrow over the selected ship (Main.SelectionIndicatorFx): on its scale root at three times, unrotated, in the
// ship's colour.
function drawSelection(ships) {
  const ship = selectedId != null ? ships.get(selectedId) : null;
  if (!ship) {
    return;
  }
  const info = replay.ships[ship.id];
  const colour = shipRgba(ship.id);
  drawLayers(art.render.prefabs.selection, toScreen(ship), shipUnitPixels(info) * 3, {
    colourFor: (layer) => (layer.path.endsWith("/arrow") || layer.path.endsWith("/glow") ? colour : null),
  });
}

// A docked Destroyer's threat circle at its blast radius (Main.DestroyerThreatPrefab), in its idle state.
function drawThreats(ships) {
  const layers = art.render.prefabs.destroyerThreat;
  for (const ship of ships.values()) {
    const info = replay.ships[ship.id];
    if (!info.blast || ship.moving) {
      continue;
    }
    drawLayers(layers, toScreen(ship), info.blast * view.scale, { filter: (layer) => layer.path.includes("/idle/") });
  }
}

// ---------- routes ----------

// Every ship with waypoints gets a dotted route (ClientCapitalShip): BluePreset at 20%, or RedPreset at 20% for the
// first leg while the ship waits to depart; the selected ship's in SelectedFleetRouteColor or
// SelectedFleetDepartingRouteColor. While it waits, the first leg is labelled with the travel time.
function drawRoutes(ships, frame) {
  const palette = art.render.palette;
  const ratio = window.devicePixelRatio || 1;
  const width = ROUTE_WIDTH * ratio;
  context.save();
  context.lineCap = "round";
  context.lineWidth = width;
  context.setLineDash([0.01, width / ROUTE_REPEAT]);
  const ends = [];
  for (const ship of ships.values()) {
    const route = frame.ships.get(ship.id)?.route;
    if (!route || route.points.length === 0) {
      continue;
    }
    const selected = ship.id === selectedId;
    const waiting = route.depart >= 0;
    let from = toScreen(ship);
    route.points.forEach((point, leg) => {
      const to = toScreen(point);
      const departing = waiting && leg === 0;
      const colour = selected
        ? (departing ? palette.SelectedFleetDepartingRouteColor : palette.SelectedFleetRouteColor)
        : (departing ? [...palette.RedPreset.slice(0, 3), 0.2] : [...palette.BluePreset.slice(0, 3), 0.2]);
      context.strokeStyle = cssColour(colour);
      context.beginPath();
      context.moveTo(from.x, from.y);
      context.lineTo(to.x, to.y);
      context.stroke();
      if (departing && route.label > 0) {
        context.setLineDash([]);
        context.fillStyle = "rgba(255, 255, 255, 0.9)";
        context.font = `${13 * ratio}px "Roboto Condensed", sans-serif`;
        context.textAlign = "center";
        context.fillText(formattedTime(route.label), (from.x + to.x) / 2, (from.y + to.y) / 2 - 4 * ratio);
        context.setLineDash([0.01, width / ROUTE_REPEAT]);
      }
      from = to;
    });
    ends.push(from);
  }
  context.restore();
  // The destination indicator at each route's end (RouteDestinationIndicatorPrefab): it turns at 30 degrees a second
  // (SimpleRotate) and its alpha runs the SpriteFlashAnim loop, decoded from its streamed curve, both on real time.
  const now = performance.now() / 1000;
  const flash = routeFlash(now % 1);
  for (const end of ends) {
    drawLayers(art.render.prefabs.routeDestination, end, unityPixels(), { rotation: (-now * 30 * Math.PI) / 180, alpha: flash });
  }
}

// SpriteFlashAnim: alpha 1 at the start, 0.29 at half a second, 1 again at a second, as two cubic pieces.
function routeFlash(time) {
  if (time < 0.5) {
    return ((5.9218 * time - 5.4931) * time - 0.1457) * time + 1;
  }
  const t = time - 0.5;
  return ((-10.4366 * t + 10.4366) * t - 1.1974) * t + 0.2941;
}

// ClientUtils.getFormattedTime for the short times routes show: minutes and seconds.
function formattedTime(seconds) {
  const minutes = Math.floor(seconds / 60);
  return minutes > 0 ? `${minutes}m ${seconds % 60}s` : `${seconds}s`;
}

// ---------- weapons ----------

function weaponEffect(info) {
  for (const name of info.modules || []) {
    const effect = art.weaponEffects[name];
    if (effect) {
      return effect;
    }
  }
  return null;
}

// The colour along the middle of a beam texture, sampled once.
const beamColours = new Map();
function beamColour(name) {
  if (beamColours.has(name)) {
    return beamColours.get(name);
  }
  const source = image(name);
  if (!source) {
    return null;
  }
  const probe = document.createElement("canvas");
  probe.width = 8;
  probe.height = 1;
  const g = probe.getContext("2d");
  g.drawImage(source, 0, source.naturalHeight / 2, source.naturalWidth, 1, 0, 0, 8, 1);
  const data = g.getImageData(0, 0, 8, 1).data;
  const colour = [0, 1, 2].map((c) => [0, 1, 2, 3, 4, 5, 6, 7].reduce((sum, i) => sum + data[i * 4 + c], 0) / (8 * 255));
  beamColours.set(name, colour);
  return colour;
}

// Weapon fire from each frame's fire rows (Replay.cs ShipFire and StationFire), as the client draws it:
// - a beam to each target of a beam or chain ray weapon, and from a docked Destroyer to its planet (WeaponEffectBeam,
//   WeaponEffectChainRay): the friendly beam for your ships, the enemy beam for Cerberus and bases, the neutral beam for
//   other players
// - a bullet to each target of a bullets weapon (batteries, Barrage, Cerberus guns), fired every damage frame and landing
//   a damage frame later, so the row's ticks to landing place it on its flight (LogicCombatComponent
//   .ReduceFrameCounterForTarget, BatteryProjectile). It fades in and out over the first and last 15% of the flight, at
//   the shooter's zoom scale over ten, in the shooter's colour; a Sentinel's and a base's are the strong projectile, a
//   base's in RedPreset_Light (ClientCerberusStation.OnProjectileFired)
// - a base without fitted weapons streams bullets at its target (ClientCerberusStation.UpdateBullets)
// Rocket launchers draw nothing (their rockets are drawn), and pulse weapons draw their activation at each pulse
// (drawModuleEffects).
function drawFire(frame, ships, rockets, t) {
  const damageFrame = replay.damageFrameTicks || 10;
  const statics = new Map(replay.statics.map((item) => [item.id, item]));
  const at = (id) => {
    const found = ships.get(id) || rockets.get(id);
    if (found) {
      return found;
    }
    const item = statics.get(id);
    return item ? { x: item.x, y: -item.y } : null;
  };
  for (const shot of frame.fire) {
    const ship = ships.get(shot.shooter);
    const base = ship ? null : statics.get(shot.shooter);
    const from = ship || (base ? { x: base.x, y: -base.y } : null);
    const to = at(shot.target);
    if (!from || !to) {
      continue;
    }
    const info = ship ? replay.ships[ship.id] : null;
    const effect = shot.weapon === -2 ? "beam" : ship ? weaponEffect(info) : shot.weapon >= 0 ? art.weaponEffects[base.weapons?.[shot.weapon]] : "bullets";
    if (effect === "beam" || effect === "chainray") {
      drawBeam(toScreen(from), toScreen(to), ship ? replay.players[info.owner]?.kind : "cerberus");
      continue;
    }
    if (effect !== "bullets") {
      continue;
    }
    const progress = shot.ticks >= 0
      ? (((damageFrame - shot.ticks + (t - frame.t) * replay.ticksPerSecond) / damageFrame) % 1 + 1) % 1
      : ((t * replay.ticksPerSecond / damageFrame + shot.shooter * 0.37) % 1 + 1) % 1;
    const strong = !ship || info.name.includes("Sentinel");
    const colour = ship ? shipRgba(ship.id) : art.render.palette.RedPreset_Light;
    const scale = ship ? shipZoomScale() : 1;
    drawBullet(toScreen(from), toScreen(to), progress, strong, colour, scale);
  }
}

function drawBeam(from, to, ownerKind) {
  const ratio = window.devicePixelRatio || 1;
  const beam = art.render.beams[ownerKind === "me" ? "friendly" : ownerKind === "player" ? "neutral" : "enemy"]?.[0];
  const colour = beam && beamColour(beam.image);
  if (!colour) {
    return;
  }
  context.save();
  context.globalCompositeOperation = "lighter";
  context.strokeStyle = cssColour(colour, 1);
  context.lineCap = "round";
  for (const [width, alpha] of [[6 * ratio, 0.25], [2.2 * ratio, 0.9]]) {
    context.globalAlpha = alpha;
    context.lineWidth = width;
    context.beginPath();
    context.moveTo(from.x, from.y);
    context.lineTo(to.x, to.y);
    context.stroke();
  }
  context.restore();
}

function drawBullet(from, to, progress, strong, colour, zoomScale) {
  const fade = Math.min(1, progress / 0.15, (1 - progress) / 0.15);
  const point = { x: from.x + (to.x - from.x) * progress, y: from.y + (to.y - from.y) * progress };
  const prefab = strong ? art.render.prefabs.strongBatteryProjectile : art.render.prefabs.batteryProjectile;
  const angle = Math.atan2(to.y - from.y, to.x - from.x) + Math.PI / 2;
  drawLayers(prefab, point, (unityPixels() * zoomScale) / 10, {
    rotation: angle,
    alpha: fade,
    matrixFor: (layer) => [layer.m[0], layer.m[1], layer.m[2], layer.m[3], 0, 0],
    colourFor: (layer) => (layer.path.endsWith("_Tint") ? colour : null),
  });
}

// Weapon fire for replays written before fire rows (drawFire): each ship's one recorded target, beams for beam and
// chain ray weapons and a looping bullet for the rest; rocket launchers and pulse weapons draw nothing.
function drawWeapons(ships, rockets, t) {
  const ratio = window.devicePixelRatio || 1;
  for (const ship of ships.values()) {
    if (ship.target < 0) {
      continue;
    }
    const target = ships.get(ship.target) || rockets.get(ship.target);
    const info = replay.ships[ship.id];
    const effect = weaponEffect(info);
    if (!target || !effect || effect === "pulse" || effect === "projectile") {
      continue;
    }
    const from = toScreen(ship);
    const to = toScreen(target);
    if (effect === "beam" || effect === "chainray") {
      const kind = replay.players[info.owner]?.kind;
      const beam = art.render.beams[kind === "me" ? "friendly" : kind === "player" ? "neutral" : "enemy"]?.[0];
      const colour = beam && beamColour(beam.image);
      if (!colour) {
        continue;
      }
      context.save();
      context.globalCompositeOperation = "lighter";
      context.strokeStyle = cssColour(colour, 1);
      context.lineCap = "round";
      for (const [width, alpha] of [[6 * ratio, 0.25], [2.2 * ratio, 0.9]]) {
        context.globalAlpha = alpha;
        context.lineWidth = width;
        context.beginPath();
        context.moveTo(from.x, from.y);
        context.lineTo(to.x, to.y);
        context.stroke();
      }
      context.restore();
      continue;
    }
    const phase = ((t * 1.6 + ship.id * 0.37) % 1 + 1) % 1;
    const fade = Math.min(1, phase / 0.15, (1 - phase) / 0.15);
    const point = { x: from.x + (to.x - from.x) * phase, y: from.y + (to.y - from.y) * phase };
    const prefab = info.name.includes("Sentinel") ? art.render.prefabs.strongBatteryProjectile : art.render.prefabs.batteryProjectile;
    const angle = Math.atan2(to.y - from.y, to.x - from.x) + Math.PI / 2;
    const colour = shipRgba(ship.id);
    drawLayers(prefab, point, (unityPixels() * shipZoomScale()) / 10, {
      rotation: angle,
      alpha: fade,
      matrixFor: (layer) => [layer.m[0], layer.m[1], layer.m[2], layer.m[3], 0, 0],
      colourFor: (layer) => (layer.path.endsWith("_Tint") ? colour : null),
    });
  }
}

function drawRockets(rockets) {
  rocketHoverables = [];
  for (const rocket of rockets.values()) {
    const look = art.rockets[rocket.name] || art.rockets.BomberRocket;
    const colour = ownerRgba(rocket.owner);
    const body = look && tinted(look.sprite, colour);
    const at = toScreen(rocket);
    const ratio = window.devicePixelRatio || 1;
    if (!body) {
      context.fillStyle = cssColour(colour);
      context.fillRect(at.x - 2, at.y - 2, 4, 4);
      continue;
    }
    const scale = (unityPixels() * shipZoomScale()) / 100;
    const w = Math.max(5 * ratio, body.width * scale);
    const h = w * (body.height / body.width);
    rocketHoverables.push({ id: rocket.id, x: at.x, y: at.y, r: Math.max(12 * ratio, w) });
    context.save();
    context.translate(at.x, at.y);
    context.rotate(rocket.heading);
    const glow = look.glow && tinted(look.glow, colour);
    if (glow) {
      context.globalCompositeOperation = "lighter";
      context.drawImage(glow, -w, -h, w * 2, h * 2);
      context.globalCompositeOperation = "source-over";
    }
    context.drawImage(body, -w / 2, -h / 2, w, h);
    context.restore();
    // While damaged, a health bar in the health colours at 80%, 50% and 20% (ClientProjectile.UpdateHealthBar).
    if (rocket.full > 0 && rocket.hp < rocket.full) {
      const share = clamp01(rocket.hp / rocket.full);
      const states = art.render.palette.HealthStateColors;
      const width = Math.max(16 * ratio, w * 1.4);
      const height = 3 * ratio;
      const top = at.y + Math.max(h, w) / 2 + 3 * ratio;
      context.fillStyle = "rgba(0, 0, 0, 0.6)";
      context.fillRect(at.x - width / 2, top, width, height);
      context.fillStyle = cssColour(states[share < 0.2 ? 3 : share < 0.5 ? 2 : share < 0.8 ? 1 : 0]);
      context.fillRect(at.x - width / 2, top, width * share, height);
    }
  }
}

function rocketAt(point) {
  let best = null;
  for (const entry of rocketHoverables) {
    const distance = Math.hypot(entry.x - point.x, entry.y - point.y);
    if (distance <= entry.r && (!best || distance < best.distance)) {
      best = { ...entry, distance };
    }
  }
  return best;
}

// The selected rocket's landing (the replay's rocketPaths): a dashed line to where it lands, as
// it stands at the moment shown, and for a rocket dealing area damage the ring it damages there with its radius, in its
// owner's colour. A dart, which hits one ship, or a rocket that disables, gets the line alone.
function drawRocketLanding(rockets, t) {
  const rocket = selectedRocketId != null ? rockets.get(selectedRocketId) : null;
  const path = rocket && replay.rocketPaths?.[selectedRocketId];
  if (!path?.to?.length) {
    return;
  }
  const entry = path.to.filter(([from]) => from <= t + 1e-6).pop() || path.to[0];
  const landing = toScreen({ x: entry[1], y: -entry[2] });
  const at = toScreen(rocket);
  const ratio = window.devicePixelRatio || 1;
  const colour = ownerRgba(rocket.owner);
  context.save();
  context.strokeStyle = cssColour(colour, 0.9);
  context.lineWidth = 1.5 * ratio;
  context.setLineDash([6 * ratio, 5 * ratio]);
  context.beginPath();
  context.moveTo(at.x, at.y);
  context.lineTo(landing.x, landing.y);
  context.stroke();
  context.setLineDash([]);
  if (path.area) {
    context.beginPath();
    context.arc(landing.x, landing.y, path.area * view.scale, 0, Math.PI * 2);
    context.fillStyle = cssColour(colour, 0.14);
    context.fill();
    context.lineWidth = 2 * ratio;
    context.stroke();
    context.fillStyle = cssColour(colour, 0.95);
    context.font = `${12 * ratio}px "Roboto Condensed", sans-serif`;
    context.textAlign = "center";
    context.fillText(`blast radius ${path.area.toLocaleString()}`, landing.x, landing.y - path.area * view.scale - 6 * ratio);
  }
  context.restore();
}

// A module's range while its button in the simulator's command bar is pressed or under the pointer, as the client
// shows FleetModuleRangeIndicatorPrefab round the selected ship (ModuleButton2.ShowAbilityRangeIndicator): { ship,
// radius }, set by sim.js.
let moduleRange = null;

// The colours of the client's FleetModuleRangeIndicatorPrefab (modRangeFill and modRangeOutline) and
// FleetHealRangeIndicatorPrefab (attack_Ring01 in four quarters: a dim disc with a bright edge).
const MODULE_RANGE_RGBA = [0.62, 0.9, 1, 1];
const HEAL_RANGE_RGBA = [0.62, 1, 0.9, 1];

function drawRangeDisc(at, radius, rgba, fill, edge) {
  const ratio = window.devicePixelRatio || 1;
  context.beginPath();
  context.arc(at.x, at.y, radius, 0, Math.PI * 2);
  context.fillStyle = cssColour(rgba, fill);
  context.fill();
  context.strokeStyle = cssColour(rgba, edge);
  context.lineWidth = 1.5 * ratio;
  context.stroke();
}

// Attack range rings: always for your Battleships, and for whichever ship is selected. A Repair Drone's heal range
// shows round it for as long as it lives (ClientCapitalShip.UpdateOnDeathHealRangeIndicator), and a module's range
// while its button is held (moduleRange).
function drawRanges(ships) {
  const ratio = window.devicePixelRatio || 1;
  for (const ship of ships.values()) {
    const info = replay.ships[ship.id];
    const mine = replay.players[info.owner]?.kind === "me" && !info.drone;
    const selected = ship.id === selectedId;
    if (!info.range || !(mine || selected) || awaitingJumpHome(ship, info)) {
      continue;
    }
    const at = toScreen(ship);
    context.beginPath();
    context.arc(at.x, at.y, info.range * view.scale, 0, Math.PI * 2);
    context.strokeStyle = cssColour(shipRgba(ship.id), selected ? 0.7 : 0.35);
    context.lineWidth = (selected ? 1.5 : 1) * ratio;
    context.stroke();
  }
  for (const ship of ships.values()) {
    const heal = art.healRanges?.[replay.ships[ship.id].name];
    if (heal) {
      drawRangeDisc(toScreen(ship), heal * view.scale, HEAL_RANGE_RGBA, 0.06, 0.25);
    }
  }
  const held = moduleRange && ships.get(moduleRange.ship);
  if (held) {
    drawRangeDisc(toScreen(held), moduleRange.radius * view.scale, MODULE_RANGE_RGBA, 0.16, 0.9);
  }
}

// Pulse_activate's three parts (module_fx/Pulse_activate: aoeRings1, aoeRings2 and ring). They are untextured
// particles drawn by the game's own particle shader, which cannot be read, so each is drawn as a ring at the pulse's
// range, from each of its bursts, grown and faded by the part's own size and alpha over its life.
const PULSE_RINGS = [
  { rgb: [1, 0.25, 0], life: 0.6, bursts: [0], grow: [0.754, 1], alpha: [[0, 0], [0.085, 0.612], [0.265, 0.192], [0.456, 1], [0.635, 0.663], [0.815, 1], [1, 0]] },
  { rgb: [1, 0.56, 0.16], life: 0.5, bursts: [0, 0.05, 0.1], grow: [0.447, 1], alpha: [[0, 0], [0.209, 1], [0.506, 0], [0.582, 0.938], [1, 0]] },
  { rgb: [1, 0.25, 0], life: 0.6, bursts: [0], grow: [1, 1], alpha: [[0, 0], [0.124, 1], [0.25, 0.396], [0.444, 1], [1, 0]] },
];

function keyed(keys, share) {
  const after = keys.findIndex(([at]) => at >= share);
  if (after <= 0) {
    return keys[Math.max(after, 0)][1];
  }
  const [from, a] = keys[after - 1];
  const [to, b] = keys[after];
  return a + ((b - a) * (share - from)) / (to - from || 1);
}

function drawPulse(at, radius, age) {
  const ratio = window.devicePixelRatio || 1;
  context.save();
  context.globalCompositeOperation = "lighter";
  for (const part of PULSE_RINGS) {
    for (const burst of part.bursts) {
      const share = (age - burst) / part.life;
      if (share < 0 || share > 1) {
        continue;
      }
      context.beginPath();
      context.arc(at.x, at.y, radius * view.scale * (part.grow[0] + (part.grow[1] - part.grow[0]) * share), 0, Math.PI * 2);
      context.strokeStyle = cssColour([...part.rgb, 1], keyed(part.alpha, share) * 0.8);
      context.lineWidth = 3 * ratio;
      context.stroke();
    }
  }
  context.restore();
}

function drawEffects(ships, t) {
  const ratio = window.devicePixelRatio || 1;
  context.globalCompositeOperation = "lighter";
  for (const jump of replay.jumps) {
    const age = t - jump.t;
    if (age < -WARP_SECONDS / 2 || age > WARP_SECONDS) {
      continue;
    }
    const ring = tinted("warpjumpFx_ring", shipRgba(jump.ship));
    if (!ring) {
      continue;
    }
    for (const [point, start] of [[jump.from, -WARP_SECONDS / 2], [jump.to, 0]]) {
      const local = (t - (jump.t + start)) / WARP_SECONDS;
      if (local < 0 || local > 1) {
        continue;
      }
      const at = toScreen(point);
      const size = Math.max(30 * ratio, 700 * view.scale) * (0.6 + local);
      context.globalAlpha = 1 - local;
      context.drawImage(ring, at.x - size / 2, at.y - size / 2, size, size);
    }
  }
  for (const blast of replay.blasts) {
    const age = t - blast.t;
    if (age < 0 || age > BLAST_SECONDS) {
      continue;
    }
    const local = age / BLAST_SECONDS;
    const at = toScreen(blast);
    const ring = tinted("HighlightRing", shipRgba(blast.ship));
    const flash = image("FlareFx_01");
    const size = Math.max(24 * ratio, 500 * view.scale) * (0.4 + local * 1.4);
    context.globalAlpha = 1 - local;
    if (ring) {
      context.drawImage(ring, at.x - size / 2, at.y - size / 2, size, size);
    }
    if (flash) {
      context.drawImage(flash, at.x - size, at.y - size / 2, size * 2, size);
    }
  }
  drawQsFlights(t);
  context.globalCompositeOperation = "source-over";
  for (const pop of replay.pops) {
    const age = t - pop.t;
    const ship = ships.get(pop.ship);
    if (age < 0 || age > POP_SECONDS || !ship) {
      continue;
    }
    const icon = image(art.moduleIcons[pop.module]);
    if (!icon) {
      continue;
    }
    const at = toScreen(ship);
    const size = 34 * ratio;
    context.globalAlpha = Math.min(1, (POP_SECONDS - age) / 0.6);
    context.drawImage(icon, at.x - size / 2, at.y - size - 30 * ratio - age * 12 * ratio, size, size);
  }
  context.globalAlpha = 1;
}

// A fallen Quantum Star base's artifact flights (module_fx/QSBase_DestroyedTarget, played once for each member gate
// whose artifact turned Quantum: ClientSolarSystem.PlayQSBaseDestroyedEffectAtPosition). Its Attract_Fx particle leaves
// the base in a direction of its own at up to 0.75 Unity units a second, while the ParticleSystemAttractor moves it
// straight at the gate at MoveTowardsSpeed by its age: none for a second, rising to 10 Unity units a second at 2 s. It
// trails white for 0.02 s and is removed within 0.1 Unity units of the gate, where its deathSpark bursts (7 Unity units,
// 1 s) and the gate glows for 5 s (ClientSpaceBuilding.ForceGlowTimer). The whole effect lasts 15 s
// (OneOffEffect.TimeToStayOpaque). The particle shader cannot be read, so the particle and the spark are soft white
// glows, and the gate's glow a halo in its member's colour.
const QS_FLIGHT = { drift: 0.75, rampFrom: 1, rampTo: 2, top: 10, reach: 0.1, trail: 0.02, spark: 1, sparkSize: 7, glow: 5, lasts: 15, step: 1 / 60 };
const qsFlightPaths = new WeakMap();

// The particle's path at QS_FLIGHT.step a point, until it reaches the gate or the effect ends; its drift is the same on
// every draw, from the gate's id and the moment.
function qsFlightPath(flight, gate) {
  let path = qsFlightPaths.get(flight);
  if (path) {
    return path;
  }
  const perUnity = 1 / art.render.camera.logicToUnity;
  const seed = Math.sin(flight.gate * 12.9898 + flight.t * 78.233) * 43758.5453;
  const angle = (seed - Math.floor(seed)) * Math.PI * 2;
  const drift = QS_FLIGHT.drift * (((seed * 7) % 1 + 1) % 1) * perUnity;
  const at = { x: flight.x, y: flight.y };
  const points = [{ x: at.x, y: at.y }];
  let arrived = null;
  for (let age = QS_FLIGHT.step; age <= QS_FLIGHT.lasts && arrived == null; age += QS_FLIGHT.step) {
    at.x += Math.cos(angle) * drift * QS_FLIGHT.step;
    at.y += Math.sin(angle) * drift * QS_FLIGHT.step;
    const ramp = clamp01((age - QS_FLIGHT.rampFrom) / (QS_FLIGHT.rampTo - QS_FLIGHT.rampFrom));
    const move = ramp * QS_FLIGHT.top * perUnity * QS_FLIGHT.step;
    const distance = Math.hypot(gate.x - at.x, gate.y - at.y);
    if (distance <= move || distance - move <= QS_FLIGHT.reach * perUnity) {
      at.x = gate.x;
      at.y = gate.y;
      arrived = age;
    } else if (move > 0) {
      at.x += ((gate.x - at.x) / distance) * move;
      at.y += ((gate.y - at.y) / distance) * move;
    }
    points.push({ x: at.x, y: at.y });
  }
  path = { points, arrived };
  qsFlightPaths.set(flight, path);
  return path;
}

function softGlow(at, radius, rgb, alpha) {
  const glow = context.createRadialGradient(at.x, at.y, 0, at.x, at.y, radius);
  glow.addColorStop(0, cssColour([...rgb, 1], alpha));
  glow.addColorStop(1, cssColour([...rgb, 1], 0));
  context.fillStyle = glow;
  context.fillRect(at.x - radius, at.y - radius, radius * 2, radius * 2);
}

function drawQsFlights(t) {
  const ratio = window.devicePixelRatio || 1;
  for (const flight of replay.qsFlights || []) {
    const age = t - flight.t;
    if (age < 0 || age > QS_FLIGHT.lasts) {
      continue;
    }
    const item = replay.statics.find((entry) => entry.id === flight.gate);
    if (!item) {
      continue;
    }
    const gate = { x: item.x, y: -item.y };
    const { points, arrived } = qsFlightPath(flight, gate);
    if (arrived == null || age < arrived) {
      const index = Math.min(points.length - 1, Math.floor(age / QS_FLIGHT.step));
      const tail = points[Math.max(0, index - Math.round(QS_FLIGHT.trail / QS_FLIGHT.step))];
      const head = toScreen(points[index]);
      const from = toScreen(tail);
      context.beginPath();
      context.moveTo(from.x, from.y);
      context.lineTo(head.x, head.y);
      context.strokeStyle = "rgba(255, 255, 255, 0.85)";
      context.lineWidth = 2 * ratio;
      context.stroke();
      softGlow(head, 7 * ratio, [1, 1, 1], 0.95);
      continue;
    }
    const since = age - arrived;
    const at = toScreen(gate);
    if (since <= QS_FLIGHT.spark) {
      softGlow(at, (QS_FLIGHT.sparkSize / 2) * unityPixels(), [0.78, 0.78, 0.78], 0.6 * (1 - since / QS_FLIGHT.spark));
    }
    if (since <= QS_FLIGHT.glow) {
      softGlow(at, Math.max(18 * ratio, 900 * view.scale), ownerRgba(item.member).slice(0, 3), 0.55);
    }
  }
}

// ---------- module effects ----------

// Module effects as ClientObject and ClientCapitalShip play them. While a module charges: its charge-up effect on the
// ship (ClientActivationFx, on the ship's scale root); for Teleport, Leap, Dispatch and Destiny a line in the ship's
// colour to the target and the teleport icon over the ship; and Destiny's and Vengeance's threat circle round the
// ship, Leap's and Dispatch's round the target. While its effect lasts: its sustained effect (SustainedFX) at its
// effect radius (shields have their own, drawShieldEffect). When it fires: its activation effect (ActivateFX), left
// where it was fired for Destiny and Vengeance (ActivateFXStaysInPlace) and played at both ends of a Teleport. A
// particle system is drawn as one particle; one in an activation effect fades over its start lifetime, which is the
// viewer's stand-in for the system's own animation, as is the threat circle's fill growing with the charge (the
// client animates it, ModuleInPrepThreatIndicator).
const THREAT_ALPHAS = { circle_filled: 7 / 255, Ring01: 50 / 255, rings: 65 / 255 };
const FIRE_SECONDS_MAX = 5;

function moduleEffect(name) {
  return art.render.moduleEffects?.[name] || null;
}

// One module_fx prefab at a point. radius > 0 scales each particle system to the effect's diameter, as CreateModuleFX
// sets its localScale; age fades each layer over its start lifetime, as the square of the time left (a one-off
// effect's particles fade fast). A charge-up effect's systems emit all through the charge, their particles fading as
// they go, so one particle drawn at its start colour stands for them at CHARGE_ALPHA. A prefab with versions of one
// part named _lv1 to _lv3 (Suspend's rings, each more elaborate) shows one: which the client picks for which level is
// not in the export, so module levels 1 to 15 go to them by thirds.
const CHARGE_ALPHA = 0.35;

// Whether an effect's part shows at a module level: each ModuleFxForSpecificLevels above it lists its levels, or the
// lowest level from which it shows (export_render.py levels_shown).
function shownAtLevel(layer, level) {
  return (layer.levels || []).every(([levels, andAbove]) => (andAbove ? level >= levels[0] : levels.includes(level)));
}

function drawModuleFx(name, at, unitPixels, radius, age, level, alpha = 1) {
  const layers = art.render.moduleFx?.[name];
  if (!layers) {
    return;
  }
  const scale = 2 * radius * art.render.camera.logicToUnity;
  for (const layer of layers) {
    const life = layer.life || 1;
    if ((age != null && age > life) || !shownAtLevel(layer, level || 1)) {
      continue;
    }
    drawLayers([layer], at, unitPixels, {
      alpha: alpha * (age == null ? 1 : (1 - age / life) ** 2),
      // A system in Shape scaling mode keeps its particles' size; the radius only spreads where they appear.
      matrixFor: (part) => (radius > 0 && part.unit && part.scaling !== 2 ? [part.unit[0] * scale, part.unit[1] * scale, part.unit[2] * scale, part.unit[3] * scale, part.unit[4], part.unit[5]] : null),
      filter: (part) => part.kind !== "mesh",
    });
  }
}

// How rockets end: the rocket's ImpactFX or DestroyedFX where it ended, at world scale
// (ClientObject.PlayEffect), and the area damage ring scaled to its radius in the owner's colour
// (ClientObject.OnAreaDamageApplied: GenericAOEIndicator, set to the radius at once). Each particle fades over its
// own lifetime.
const ROCKET_END_SECONDS = 3;
function drawRocketEnds(t) {
  for (const end of replay.rocketEnds || []) {
    const age = t - end.t;
    if (age < 0 || age > ROCKET_END_SECONDS) {
      continue;
    }
    const at = toScreen(end);
    const fade = (layer) => Math.max(0, 1 - age / (layer.life || 1)) ** 2;
    const effect = art.render.projectileFx?.[end.fx];
    for (const layer of effect || []) {
      if (age <= (layer.life || 1)) {
        drawLayers([layer], at, unityPixels(), { alpha: fade(layer), filter: (part) => part.kind !== "mesh" });
      }
    }
    if (end.area) {
      const colour = ownerRgba(end.owner);
      for (const layer of art.render.prefabs.areaDamage || []) {
        if (age <= (layer.life || 1)) {
          drawLayers([layer], at, unityPixels() * end.area * art.render.camera.logicToUnity, { alpha: fade(layer), colourFor: () => colour });
        }
      }
    }
  }
}

function drawModuleEffects(frame, ships, t) {
  const ratio = window.devicePixelRatio || 1;
  for (const ship of ships.values()) {
    const running = frame.modules?.get(ship.id);
    const info = replay.ships[ship.id];
    if (!running || !info.modules) {
      continue;
    }
    const at = toScreen(ship);
    const colour = shipRgba(ship.id);
    for (const [index, state] of running) {
      const name = info.modules[index];
      const effect = moduleEffect(name);
      if (state.prep > 0) {
        if (effect?.charge) {
          drawModuleFx(effect.charge, at, shipUnitPixels(info), 0, null, info.levels?.[index], CHARGE_ALPHA);
        }
        const target = state.target ? toScreen(state.target) : null;
        if (info.lines?.[index] && target) {
          context.save();
          context.lineCap = "round";
          context.lineWidth = ROUTE_WIDTH * ratio;
          context.setLineDash([0.01, (ROUTE_WIDTH * ratio) / ROUTE_REPEAT]);
          context.strokeStyle = cssColour(colour);
          context.beginPath();
          context.moveTo(at.x, at.y);
          context.lineTo(target.x, target.y);
          context.stroke();
          context.restore();
          const icon = art.render.prefabs.teleportIndicator;
          if (icon) {
            drawLayers(icon, { x: at.x, y: at.y - 34 * ratio }, shipUnitPixels(info));
          }
        }
        const threat = info.threats?.[index];
        const centre = threat && (threat.kind === "leap" || threat.kind === "dispatch") ? target : threat ? at : null;
        const prefab = threat && art.render.prefabs[`${threat.kind}Threat`];
        if (prefab && centre) {
          const total = info.timers?.[index]?.[0] || state.prep;
          const progress = clamp01(1 - state.prep / total);
          const pixels = threat.radius * view.scale;
          drawLayers(prefab, centre, pixels, {
            filter: (layer) => !layer.path.includes("/module_img"),
            colourFor: (layer) => {
              const part = layer.path.split("/").pop();
              return part in THREAT_ALPHAS ? [colour[0], colour[1], colour[2], THREAT_ALPHAS[part]] : null;
            },
          });
          context.fillStyle = cssColour(colour, 0.12);
          context.beginPath();
          context.arc(centre.x, centre.y, pixels * progress, 0, Math.PI * 2);
          context.fill();
        }
      }
      if (state.effect > 0 && effect?.sustained && !art.render.shields.byModule[name]) {
        const enemy = replay.starType === 3 && replay.players[info.owner]?.kind !== "me";
        const radius = info.radii?.[index] || 0;
        drawModuleFx(enemy && effect.sustainedEnemy ? effect.sustainedEnemy : effect.sustained, at, effect.zoom ? shipUnitPixels(info) : unityPixels(), radius, null, info.levels?.[index]);
      }
    }
  }
  for (const fire of replay.fires) {
    const age = t - fire.t;
    if (age < 0 || age > FIRE_SECONDS_MAX) {
      continue;
    }
    const info = replay.ships[fire.ship];
    const name = info.modules?.[fire.index];
    const radius = info.radii?.[fire.index] || 0;
    const ship = ships.get(fire.ship);
    if (art.weaponEffects[name] === "pulse") {
      drawPulse(toScreen(ship || fire.at), radius, age);
      continue;
    }
    const effect = moduleEffect(name);
    if (!effect?.activate) {
      continue;
    }
    const pixels = effect.zoom && !effect.stays ? shipUnitPixels(info) : unityPixels();
    drawModuleFx(effect.activate, toScreen(effect.stays || !ship ? fire.at : ship), pixels, radius, age, info.levels?.[fire.index]);
    if (name === "Teleport") {
      drawModuleFx(effect.activate, toScreen(fire.from), unityPixels(), radius, age, info.levels?.[fire.index]);
    }
  }
}

// Follow keeps the selected ship in the middle, or your first Battleship while no ship is selected. A selected ship
// not on the map at this moment (lost, or not yet arrived) leaves the view where it is.
function followedShip(ships) {
  if (selectedId != null) {
    return ships.get(selectedId) || null;
  }
  return [...ships.values()].find((ship) => replay.players[replay.ships[ship.id].owner].kind === "me" && !replay.ships[ship.id].drone) || null;
}

function draw() {
  const t = playback.t;
  const { frame, ships, rockets } = snapshot(t);
  if (playback.follow) {
    const followed = followedShip(ships);
    if (followed) {
      view.x = followed.x;
      view.y = followed.y;
    }
  }
  constrainView();
  drawBackground();
  drawGrid(frame);
  // The home star viewer's hexes: scannable outlines and scans in progress (home.js).
  if (typeof homeGridDraw === "function") {
    homeGridDraw(frame, t);
  }
  drawStar(t);
  drawZone(frame, t);
  drawStatics(frame, t);
  drawThreats(ships);
  drawRoutes(ships, frame);
  drawRanges(ships);
  if (frame.fire) {
    drawFire(frame, ships, rockets, t);
  } else {
    drawWeapons(ships, rockets, t);
    drawBaseFire(frame, ships);
  }
  drawRockets(rockets);
  drawRocketLanding(rockets, t);
  drawRocketEnds(t);
  drawAreaShields(frame, ships, t);
  drawSpawners(t);
  drawShips(frame, ships, t);
  drawSelection(ships);
  drawModuleEffects(frame, ships, t);
  drawEffects(ships, t);
  drawSupernova(t);
  // The simulator viewer's marks: the dock under the pointer while it picks one, and pending orders (sim.js).
  if (typeof simDraw === "function") {
    simDraw(frame, ships, t);
  }
  // The home star viewer's building timers and the Blue Star anomaly (home.js).
  if (typeof homeDraw === "function") {
    homeDraw(frame, ships, t);
  }
  updateTip();
  updateClock(ships);
}

// ---------- panels ----------

// A time as m:ss.s, or h:mm:ss.s from an hour; with hours, always as hh:mm:ss.s (the time bar's clocks).
function clock(seconds, hours = false) {
  const sign = seconds < 0 ? "-" : "";
  const tenths = Math.round(Math.abs(seconds) * 10);
  const whole = Math.floor(tenths / 36000);
  const minutes = Math.floor(tenths / 600) % 60;
  const rest = ((tenths % 600) / 10).toFixed(1).padStart(4, "0");
  if (hours) {
    return `${sign}${String(whole).padStart(2, "0")}:${String(minutes).padStart(2, "0")}:${rest}`;
  }
  return whole ? `${sign}${whole}:${String(minutes).padStart(2, "0")}:${rest}` : `${sign}${minutes}:${rest}`;
}

// A moment of the replay as the clock shows it: a replay joined from several visits counts from its flare-up's start
// (serve.py clockZero), so the time before it shows as negative. The simulator's panels can ask before the replay has
// loaded, when there is no offset to apply yet.
function clockAt(t, hours = false) {
  return clock(t - (replay?.clockZero || 0), hours);
}

// Whether a moment falls inside one of a joined replay's stretches ([start, end] pairs: gaps, unchecked).
function within(spans, t) {
  return (spans || []).some(([start, end]) => t >= start && t < end);
}

// A ship's kind and level ("Battleship 6"); empty while no replay has loaded (the simulator lists orders before then).
function shipLabel(id) {
  const info = replay?.ships[id];
  if (!info) {
    return "";
  }
  return `${art.shipNames[info.name] || info.name} ${info.level}${info.label ? ` #${info.label}` : ""}`;
}

// Ship names are coloured by owner, since two players can each have a Battleship of the same level.
function shipText(id) {
  const info = replay.ships[id];
  return info ? `<span style="color:${shipColour(id)}">${escapeHtml(shipLabel(id))}</span>` : "";
}

function eventText(event) {
  if (event.kind === "note") {
    const ship = event.ship != null && replay.ships[event.ship] ? `${shipText(event.ship)} · ` : "";
    return `${ship}<span class="note">${escapeHtml(event.text)}</span>`;
  }
  if (event.kind === "lost") {
    const by = event.by != null ? ` by ${replay.players[event.by].name}` : "";
    return `${shipText(event.ship)} <span class="lost">destroyed${escapeHtml(by)}</span>`;
  }
  const what = event.module ? art.moduleNames[event.module] || event.module : COMMAND_TEXT[event.command] || event.command.replace(/([a-z])([A-Z])/g, "$1 $2");
  const ship = event.ship != null && replay.ships[event.ship] ? `${shipText(event.ship)} · ` : "";
  return `${ship}${escapeHtml(`${what}${event.ran ? "" : " (rejected)"}`)}`;
}

function escapeHtml(text) {
  return String(text).replace(/[&<>"]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" })[c]);
}

function eventOwner(event) {
  if (event.kind === "lost" || event.kind === "note") {
    return replay.ships[event.ship] ? replay.ships[event.ship].owner : null;
  }
  return event.owner;
}

let logItems = [];

function buildLog() {
  const showMoves = document.getElementById("show-moves").checked;
  const log = document.getElementById("log");
  log.innerHTML = "";
  logItems = [];
  for (const event of replay.events) {
    if (!showMoves && event.kind === "command" && MOVE_COMMANDS.has(event.command)) {
      continue;
    }
    const owner = eventOwner(event);
    const item = document.createElement("li");
    const icon = event.module ? art.moduleIcons[event.module] : null;
    item.innerHTML = `<span class="at">${clockAt(event.t)}</span>` +
      (icon ? `<img src="art/${encodeURIComponent(icon)}.png" alt="">` : `<span class="swatch" style="color:${event.ship != null && replay.ships[event.ship] ? shipColour(event.ship) : owner != null ? colourOf(owner) : "#8ea3c4"}"></span>`) +
      `<span>${eventText(event)}</span>`;
    item.title = owner != null ? replay.players[owner].name : "";
    item.addEventListener("click", () => {
      pause();
      seek(Math.max(0, event.t - 0.5));
    });
    log.appendChild(item);
    logItems.push({ event, item });
  }
  lastCurrent = null;
}

function buildPlayers() {
  const list = document.getElementById("players");
  list.innerHTML = "";
  replay.players.forEach((player, index) => {
    const item = document.createElement("li");
    item.innerHTML = `<span class="swatch" style="color:${colourOf(index)}"></span><span>${escapeHtml(player.name)}${player.kind === "me" && player.name !== "You" && !replay.anonymous ? " (you)" : ""}</span><span class="count" data-owner="${index}"></span>`;
    list.appendChild(item);
  });
}

let lastCurrent = null;

function updateClock(ships) {
  document.getElementById("now").textContent = clockAt(playback.t, true);
  const trust = document.getElementById("trust");
  if (replay.gaps && trust) {
    // In the simulator's recorded flare-up (sim.js joinRun), the stretch from the takeover on is the game's logic alone.
    const simulated = replay.takeover != null && playback.t >= replay.takeover;
    const state = simulated ? "simulated" : within(replay.gaps, playback.t) ? "gap" : within(replay.unchecked, playback.t) ? "approximate" : "checked";
    trust.hidden = false;
    trust.className = state;
    trust.textContent = { simulated: "simulated", gap: "not recorded", approximate: "approximate", checked: "checked" }[state];
    trust.title = {
      simulated: "From your takeover the game's logic plays the star, with no recorded commands",
      gap: "You were away from this star, so nothing was recorded",
      approximate: "After the last client checksum the rebuild matched, so it may differ from what happened",
      checked: "The rebuild matched your client's checksums here",
    }[state];
  }
  if (!playback.scrubbing) {
    scrub.value = playback.t;
  }
  const counts = new Map();
  for (const ship of ships.values()) {
    const info = replay.ships[ship.id];
    if (!info.drone && !awaitingJumpHome(ship, info)) {
      counts.set(info.owner, (counts.get(info.owner) || 0) + 1);
    }
  }
  for (const cell of document.querySelectorAll("#players .count")) {
    const n = counts.get(Number(cell.dataset.owner)) || 0;
    cell.textContent = `${n} ship${n === 1 ? "" : "s"}`;
  }
  let current = null;
  for (const entry of logItems) {
    const past = entry.event.t <= playback.t + 1e-6;
    entry.item.classList.toggle("past", past);
    if (past) {
      current = entry;
    }
  }
  if (current !== lastCurrent) {
    lastCurrent?.item.classList.remove("current");
    current?.item.classList.add("current");
    if (current) {
      current.item.scrollIntoView({ block: "nearest" });
    }
    lastCurrent = current;
  }
}

function sizeMarks() {
  const ratio = window.devicePixelRatio || 1;
  marks.width = Math.round(marks.clientWidth * ratio);
  marks.height = Math.round(marks.clientHeight * ratio);
  drawMarks();
}

function drawMarks() {
  if (!replay) {
    return;
  }
  const g = marks.getContext("2d");
  g.clearRect(0, 0, marks.width, marks.height);
  // The range input's thumb is 14 px wide, so the track starts and ends 7 px in.
  const ratio = window.devicePixelRatio || 1;
  const inset = 7 * ratio;
  const span = marks.width - inset * 2;
  const across = (t) => inset + (t / replay.duration) * span;
  g.fillStyle = "rgba(142, 163, 196, 0.28)";
  for (const [start, end] of replay.gaps || []) {
    g.fillRect(across(start), 0, Math.max(ratio, across(end) - across(start)), marks.height);
  }
  g.fillStyle = "rgba(232, 168, 56, 0.85)";
  for (const [start, end] of replay.unchecked || []) {
    g.fillRect(across(start), marks.height - 2 * ratio, Math.max(ratio, across(end) - across(start)), 2 * ratio);
  }
  for (const event of replay.events) {
    const lost = event.kind === "lost";
    if (!lost && !event.module) {
      continue;
    }
    const owner = eventOwner(event);
    const x = inset + (event.t / replay.duration) * span;
    g.fillStyle = event.ship != null && replay.ships[event.ship] ? shipColour(event.ship) : owner != null ? colourOf(owner) : "#8ea3c4";
    g.globalAlpha = lost ? 0.55 : 0.95;
    const height = lost ? 7 * ratio : 11 * ratio;
    g.fillRect(Math.round(x), lost ? marks.height / 2 + 4 * ratio : marks.height / 2 - 4 * ratio - height, Math.max(1, ratio), height);
  }
  g.globalAlpha = 1;
}

function shipAt(point) {
  let best = null;
  for (const entry of hoverables) {
    const distance = Math.hypot(entry.x - point.x, entry.y - point.y);
    if (distance <= entry.r && (!best || distance < best.distance)) {
      best = { ...entry, distance };
    }
  }
  return best;
}

// A module icon in the ship card with the state ModuleButton2 shows, prep first as its Vengeance button does: the
// activation prep, then the effect, each with the time left and a bar of the share left; then the recharge, which
// greys the icon, shades the share still to recharge and shows the time left. Seconds left are counted as the
// client counts them (client_ConvertActualTicksToRemainingTimeInSeconds): 1 + whole seconds of ticks.
// A module's icon, with its level in a badge when known, and while it prepares, runs or cools down, how long is left.
function moduleTile(name, totals, left, level, spent = false) {
  const icon = art.moduleIcons[name];
  if (!icon) {
    return "";
  }
  const image = `<img src="art/${encodeURIComponent(icon)}.png" alt="">${level ? `<span class="level">${level}</span>` : ""}`;
  const title = escapeHtml(`${art.moduleNames[name] || ""}${level ? ` ${level}` : ""}`);
  if (spent && !(left?.prep > 0 || left?.effect > 0)) {
    return `<div class="module spent" title="${title}: used in this Quantum Star until Refresh at gate">${image}<span class="shade"></span></div>`;
  }
  if (!left) {
    return `<div class="module" title="${title}">${image}</div>`;
  }
  const [prepTotal, effectTotal, cooldownTotal] = totals || [0, 0, 0];
  const [state, ticks, total] = left.prep > 0 ? ["prep", left.prep, prepTotal]
    : left.effect > 0 ? ["active", left.effect, effectTotal]
      : ["cooling", left.cooldown, cooldownTotal];
  const share = total > 0 ? Math.min(1, ticks / total) : 1;
  const seconds = 1 + Math.floor(ticks / replay.ticksPerSecond);
  return `<div class="module ${state}" title="${title}" style="--left:${share.toFixed(3)}">${image}<span class="shade"></span>` +
    `<span class="bar"></span><span class="time">${formattedTime(seconds)}</span></div>`;
}

// In a Quantum Star (GetStarType 4, a corporation star) a module started without QSMultiUse is spent once used
// (LogicModule.StartModuleActivation sets ActivatedOnQS; serve.py qs_single_use lists them) until Refresh at gate
// clears it (LogicCommandRefreshQSShip). The client's
// button counts its effect down, then stays dark with no countdown (ModuleButton2.RefreshUseStatus) while the logic's
// cooldown runs on unseen. Activations come from the split recording's index (qsUses, every part's) and from the frames
// prepared here (fires). A recorded refresh names only its owner (the recorder reads a command's ship from m_fleetId, and
// RefreshQSShip's is ShipId), so it readies every ship of that owner.
const qsRefreshes = new WeakMap();

function spentOnQS(shipId, index, t) {
  const info = replay.ships[shipId];
  if (Number(replay.starType) !== 4 || !art.qsSingleUse?.includes(info?.modules?.[index])) {
    return false;
  }
  let used = -Infinity;
  for (const [usedIndex, at] of replay.qsUses?.[shipId] || []) {
    if (usedIndex === index && at <= t) {
      used = Math.max(used, at);
    }
  }
  for (const fire of replay.fires) {
    if (fire.ship === shipId && fire.index === index && fire.t <= t) {
      used = Math.max(used, fire.t);
    }
  }
  if (used === -Infinity) {
    return false;
  }
  let refreshes = qsRefreshes.get(replay.events);
  if (!refreshes) {
    refreshes = replay.events.filter((event) => event.command === "RefreshQSShip" && event.ran);
    qsRefreshes.set(replay.events, refreshes);
  }
  return !refreshes.some((event) => event.t > used && event.t <= t && (event.ship === shipId || (event.ship == null && event.owner === info.owner)));
}

// The card for the ship or base under the pointer, else for the selected ship, else for the selected base.
function updateTip() {
  const hovered = pointer && shipAt(pointer);
  const hoveredBase = !hovered && pointer && baseAt(pointer);
  if (hoveredBase) {
    baseTip(hoveredBase);
    return;
  }
  const best = hovered || hoverables.find((entry) => entry.ship.id === selectedId);
  if (!best) {
    const base = baseHoverables.find((entry) => entry.id === selectedBaseId);
    if (base) {
      baseTip(base);
      return;
    }
    tip.hidden = true;
    return;
  }
  const { ship, info } = best;
  const owner = replay.players[info.owner];
  const running = replay.frames[frameIndex(playback.t)].modules?.get(ship.id);
  const modules = (info.modules || []).map((name, index) => moduleTile(name, info.timers?.[index], running?.get(index), info.levels?.[index], spentOnQS(ship.id, index, playback.t))).join("");
  tip.innerHTML = `<div class="name" style="color:${shipColour(ship.id)}">${escapeHtml(shipLabel(ship.id))}</div>` +
    `<div class="owner">${escapeHtml(owner.name)}</div>` +
    `<div class="meter"><span>Hull</span><span>${Math.max(0, ship.hp).toLocaleString()} / ${info.maxHp.toLocaleString()}</span></div>` +
    (info.maxShield ? `<div class="meter"><span>Shield</span><span>${ship.shield.toLocaleString()} / ${info.maxShield.toLocaleString()}</span></div>` : "") +
    (info.range ? `<div class="meter"><span>Attack range</span><span>${info.range.toLocaleString()}</span></div>` : "") +
    (ship.flags & 1 ? `<div class="meter"><span>Disabled</span></div>` : "") +
    (typeof homeShipMeters === "function" ? homeShipMeters(ship.id) : "") +
    (modules ? `<div class="modules">${modules}</div>` : "");
  const ratio = window.devicePixelRatio || 1;
  const left = Math.min(canvas.clientWidth - 270, best.x / ratio + 16);
  tip.style.left = `${Math.max(8, left)}px`;
  tip.style.top = `${Math.max(8, best.y / ratio - 20)}px`;
  tip.hidden = false;
}

// ---------- playback ----------

// A gzip-compressed JSON file of a published copy, unpacked here unless the host already sent it unpacked.
async function fetchGzipJson(path) {
  const response = await fetch(path);
  if (!response.ok) {
    throw new Error(`${path}: ${response.status}`);
  }
  const bytes = new Uint8Array(await response.arrayBuffer());
  if (bytes[0] !== 0x1f || bytes[1] !== 0x8b) {
    return JSON.parse(new TextDecoder().decode(bytes));
  }
  return new Response(new Blob([bytes]).stream().pipeThrough(new DecompressionStream("gzip"))).json();
}

// The replay: replay.json from the local servers, or what a published copy names (serve.py --export): the split
// replay's index in REPLAY_PARTS (a folder of index.json.gz and its parts), or the gzip file in REPLAY_SOURCE.
async function fetchReplay() {
  if (window.REPLAY_PARTS) {
    return fetchGzipJson(`${window.REPLAY_PARTS}index.json.gz`);
  }
  const source = window.REPLAY_SOURCE || "replay.json";
  return source.endsWith(".gz") ? fetchGzipJson(source) : fetch(source).then((response) => response.json());
}

// The second a link ending in #t=95.5 opens the replay at, or null.
function linkedSecond() {
  const linked = /(?:^#|&)t=([0-9.]+)/.exec(location.hash);
  return linked ? Number(linked[1]) : null;
}

function seek(t) {
  playback.t = Math.max(0, Math.min(replay.duration, t));
  playback.dirty = true;
}

function play() {
  if (playback.t >= replay.duration) {
    playback.t = 0;
  }
  playback.playing = true;
  playback.last = performance.now();
  document.getElementById("play-icon").src = "art/pause.png";
}

function pause() {
  playback.playing = false;
  document.getElementById("play-icon").src = "art/play.png";
  playback.dirty = true;
}

function step(direction) {
  pause();
  const index = frameIndex(playback.t + 1e-6);
  const target = replay.frames[Math.max(0, Math.min(replay.frames.length - 1, index + direction))];
  seek(target.t);
}

function setSpeed(value) {
  playback.speed = value;
  document.getElementById("speed").value = String(value);
}

function tick(now) {
  if (replay) {
    const ready = keepParts();
    // The simulator shows a part on its way over the map (sim.js updateVeil); the replay viewer with its loading message.
    if (!window.SIM_VIEWER && replay.parts && document.getElementById("loading").hidden === playback.waiting) {
      document.getElementById("loading").hidden = !playback.waiting;
      document.getElementById("loading").textContent = replay.parts.error ? `Could not load this part of the replay: ${replay.parts.error}` : "Loading";
    }
    if (playback.playing) {
      if (ready) {
        playback.t += ((now - playback.last) / 1000) * playback.speed;
      }
      playback.last = now;
      if (playback.t >= replay.duration) {
        playback.t = replay.duration;
        pause();
      }
      playback.dirty = true;
    }
    if (playback.dirty) {
      playback.dirty = false;
      draw();
    }
  }
  requestAnimationFrame(tick);
}

function bindControls() {
  document.getElementById("play").addEventListener("click", () => (playback.playing ? pause() : play()));
  document.getElementById("to-start").addEventListener("click", () => {
    pause();
    seek(0);
  });
  document.getElementById("back-5").addEventListener("click", () => seek(playback.t - 5));
  document.getElementById("forward-5").addEventListener("click", () => seek(playback.t + 5));
  document.getElementById("back-frame").addEventListener("click", () => step(-1));
  document.getElementById("forward-frame").addEventListener("click", () => step(1));
  document.getElementById("speed").addEventListener("change", (e) => setSpeed(Number(e.target.value)));
  document.getElementById("fit").addEventListener("click", fit);
  document.getElementById("follow").addEventListener("click", (e) => {
    playback.follow = !playback.follow;
    e.currentTarget.classList.toggle("on", playback.follow);
    playback.dirty = true;
  });
  document.getElementById("show-moves").addEventListener("change", buildLog);
  scrub.addEventListener("input", () => seek(Number(scrub.value)));
  // While the thumb is held the bar is left to the pointer. Letting go hands the keys back to the page (Space, the
  // arrows), which a focused time bar would otherwise keep for itself.
  scrub.addEventListener("pointerdown", () => {
    playback.scrubbing = true;
  });
  const letGo = () => {
    if (playback.scrubbing) {
      playback.scrubbing = false;
      scrub.blur();
      playback.dirty = true;
    }
  };
  window.addEventListener("pointerup", letGo);
  window.addEventListener("pointercancel", letGo);

  const speeds = [...document.getElementById("speed").options].map((option) => Number(option.value));
  window.addEventListener("keydown", (e) => {
    if (["SELECT", "INPUT", "TEXTAREA"].includes(e.target.tagName) || !replay) {
      return;
    }
    const keys = {
      " ": () => (playback.playing ? pause() : play()),
      ArrowLeft: () => (e.shiftKey ? seek(playback.t - 5) : step(-1)),
      ArrowRight: () => (e.shiftKey ? seek(playback.t + 5) : step(1)),
      Home: () => seek(0),
      End: () => seek(replay.duration),
      f: fit,
      Escape: () => {
        selectedId = null;
        selectedRocketId = null;
        selectedBaseId = null;
        playback.dirty = true;
      },
      b: () => document.getElementById("follow").click(),
      "+": () => setSpeed(speeds[Math.min(speeds.length - 1, speeds.indexOf(playback.speed) + 1)]),
      "=": () => setSpeed(speeds[Math.min(speeds.length - 1, speeds.indexOf(playback.speed) + 1)]),
      "-": () => setSpeed(speeds[Math.max(0, speeds.indexOf(playback.speed) - 1)]),
    };
    if (keys[e.key]) {
      e.preventDefault();
      keys[e.key]();
    }
  });

  let drag = null;
  // Fingers on the map by pointer id. Two make a pinch, which zooms about the point between them; until every finger
  // is lifted after a pinch, the one left neither pans nor selects.
  const touches = new Map();
  let pinch = null;
  let pinched = false;
  const screenPoint = (e) => {
    const ratio = window.devicePixelRatio || 1;
    const box = canvas.getBoundingClientRect();
    return { x: (e.clientX - box.left) * ratio, y: (e.clientY - box.top) * ratio };
  };
  const twoFingers = () => {
    const [a, b] = [...touches.values()];
    return { distance: Math.hypot(a.x - b.x, a.y - b.y), middle: { x: (a.x + b.x) / 2, y: (a.y + b.y) / 2 } };
  };
  canvas.addEventListener("pointerdown", (e) => {
    canvas.setPointerCapture(e.pointerId);
    touches.set(e.pointerId, screenPoint(e));
    if (touches.size === 2) {
      const { distance, middle } = twoFingers();
      pinch = { distance: Math.max(1, distance), scale: view.scale, world: worldAt(middle) };
      pinched = true;
      drag = null;
      canvas.classList.remove("dragging");
      return;
    }
    if (touches.size > 2 || pinched) {
      return;
    }
    drag = { x: e.clientX, y: e.clientY, viewX: view.x, viewY: view.y };
    canvas.classList.add("dragging");
  });
  canvas.addEventListener("pointermove", (e) => {
    pointer = screenPoint(e);
    if (touches.has(e.pointerId)) {
      touches.set(e.pointerId, pointer);
    }
    if (pinch && touches.size >= 2) {
      const { distance, middle } = twoFingers();
      zoomAbout(pinch.world, middle, (pinch.scale * distance) / pinch.distance);
      return;
    }
    if (drag) {
      // A pan stops where it would show the nebula's edge, on each axis.
      const ratio = window.devicePixelRatio || 1;
      const x = drag.viewX - ((e.clientX - drag.x) * ratio) / view.scale;
      const y = drag.viewY - ((e.clientY - drag.y) * ratio) / view.scale;
      if (nebulaCovers(view.scale, x, view.y)) {
        view.x = x;
      }
      if (nebulaCovers(view.scale, view.x, y)) {
        view.y = y;
      }
      if (playback.follow) {
        document.getElementById("follow").click();
      }
    }
    playback.dirty = true;
  });
  const lift = (e) => {
    touches.delete(e.pointerId);
    pinch = null;
    if (touches.size === 0) {
      pinched = false;
    }
  };
  canvas.addEventListener("pointercancel", (e) => {
    lift(e);
    drag = null;
    canvas.classList.remove("dragging");
  });
  canvas.addEventListener("pointerup", (e) => {
    lift(e);
    // A press and release without dragging selects the ship under it, or clears the selection.
    if (drag && Math.hypot(e.clientX - drag.x, e.clientY - drag.y) < 5) {
      const ratio = window.devicePixelRatio || 1;
      const box = canvas.getBoundingClientRect();
      const point = { x: (e.clientX - box.left) * ratio, y: (e.clientY - box.top) * ratio };
      // The simulator viewer takes a click that gives an order (sim.js), as the home viewer does a move's destination
      // (home.js orderClick); otherwise it selects as here.
      if (!(typeof simClick === "function" && simClick(point, e)) && !(typeof orderClick === "function" && orderClick(point))) {
        const hit = shipAt(point);
        const rocket = hit ? null : rocketAt(point);
        selectedId = hit ? hit.ship.id : null;
        selectedRocketId = rocket ? rocket.id : null;
        selectedBaseId = hit || rocket ? null : baseAt(point)?.id ?? null;
      }
      playback.dirty = true;
    }
    drag = null;
    canvas.classList.remove("dragging");
  });
  canvas.addEventListener("pointerleave", () => {
    pointer = null;
    playback.dirty = true;
  });
  canvas.addEventListener("wheel", (e) => {
    e.preventDefault();
    const at = screenPoint(e);
    zoomAbout(worldAt(at), at, view.scale * Math.exp(-e.deltaY * 0.0015));
  }, { passive: false });
  window.addEventListener("resize", resize);
  // The map and the time bar also change size without the window: the narrow layout's sheet opens under the map, and
  // the bar rewraps as its clock and trust label change.
  const observer = new ResizeObserver(resize);
  observer.observe(canvas);
  observer.observe(marks);
}

async function start() {
  bindControls();
  try {
    const [replayData, artData] = await Promise.all([fetchReplay(), fetch("art.json").then((r) => r.json())]);
    art = artData;
    if (replayData.parts) {
      showPrepared(await prepareSplit(replayData, (file) => fetchGzipJson(`${window.REPLAY_PARTS}${file}`), linkedSecond() ?? 0));
    } else {
      showReplay(replayData);
    }
  } catch (error) {
    document.getElementById("loading").textContent = `Could not load the replay: ${error.message}`;
    return;
  }
  // The loading message stays on the page, shown again while a part of a split replay is on its way (tick).
  document.getElementById("loading").hidden = true;
  resize();
  fit();
  const seekToHash = () => {
    const second = linkedSecond();
    if (second != null) {
      seek(second);
    }
  };
  window.addEventListener("hashchange", seekToHash);
  seekToHash();
  requestAnimationFrame(tick);
}

// Puts a replay on screen: the title, the time bar, the players and the event log. The simulator viewer (sim.js)
// calls it again each time its run writes a newer replay, keeping the view and the time.
function showReplay(replayData) {
  showPrepared(prepare(replayData));
}

// Puts a prepared replay on screen, keeping the moment shown when it is still inside the replay.
function showPrepared(prepared) {
  replay = prepared;
  playback.t = Math.min(playback.t, replay.duration);
  playback.dirty = true;
  const humans = replay.players.filter((p) => p.kind === "me" || p.kind === "player").length;
  const starName = replay.dark ? "Dark Red Star" : STAR_NAMES[replay.starType] || "Star";
  document.getElementById("star-name").textContent = replay.title ? replay.title.split(":")[0] : `${starName}${replay.level ? ` ${replay.level}` : ""} replay`;
  const lost = replay.events.filter((e) => e.kind === "lost").length;
  document.getElementById("star-sub").textContent = replay.title
    ? `${replay.title.split(":").slice(1).join(":").trim()} · ${clock(replay.duration)} · ${lost} ship${lost === 1 ? "" : "s"} lost`
    : `${clock(replay.duration)} · ${humans} player${humans === 1 ? "" : "s"} · ${lost} ship${lost === 1 ? "" : "s"} lost`;
  document.getElementById("total").textContent = clockAt(replay.duration, true);
  scrub.max = replay.duration;
  scrub.step = replay.step;
  drawMarks();
  buildPlayers();
  buildLog();
}

// The simulator viewer sets SIM_VIEWER and starts itself (sim.js), as does the home star viewer with HOME_VIEWER (home.js).
if (!window.SIM_VIEWER && !window.HOME_VIEWER) {
  start();
}
