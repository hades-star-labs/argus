// The player's fleet as the My fleet page saves it and the simulators read it:
// {battleship, transport, miner, scanner, modules: {moduleKey: level}, quantum: {moduleKey: {dark, light}}}, where a
// module level of 0 means the module is not owned, each Quantum track runs 0 to 5, and scanner is the Red Star Scanner
// level, or null when not set (fleets saved before it existed have none).
// It lives in this browser's localStorage only; storage can be blocked, so every access is guarded.
(function () {
  "use strict";
  const STORAGE_KEY = "dnwiki.fleet.v1";
  const CODE_PREFIX = "DNF1:";

  const clampInt = (value, low, high) => Math.max(low, Math.min(high, Math.round(Number(value) || 0)));

  function normalise(raw) {
    if (!raw || typeof raw !== "object") return null;
    const modules = {};
    for (const [key, level] of Object.entries(raw.modules || {})) {
      if (/^[A-Za-z0-9_]{1,64}$/.test(key)) modules[key] = clampInt(level, 0, 99);
    }
    const quantum = {};
    for (const [key, tracks] of Object.entries(raw.quantum || {})) {
      if (!/^[A-Za-z0-9_]{1,64}$/.test(key) || !tracks || typeof tracks !== "object") continue;
      const dark = clampInt(tracks.dark, 0, 5);
      const light = clampInt(tracks.light, 0, 5);
      if (dark || light) quantum[key] = { dark, light };
    }
    const scanner = raw.scanner ? clampInt(raw.scanner, 1, 99) : null;
    return { battleship: clampInt(raw.battleship, 1, 7), transport: clampInt(raw.transport, 1, 7), miner: clampInt(raw.miner, 1, 7), scanner, modules, quantum };
  }

  function load() {
    try {
      const raw = localStorage.getItem(STORAGE_KEY);
      return raw ? normalise(JSON.parse(raw)) : null;
    } catch (error) {
      return null;
    }
  }

  function save(fleet) {
    try {
      localStorage.setItem(STORAGE_KEY, JSON.stringify(normalise(fleet)));
      return true;
    } catch (error) {
      return false;
    }
  }

  function clear() {
    try {
      localStorage.removeItem(STORAGE_KEY);
    } catch (error) {
      // Nothing was stored if storage is blocked.
    }
  }

  // Only owned modules go into the code, which keeps it short enough to paste into a chat message.
  function encode(fleet) {
    const clean = normalise(fleet);
    clean.modules = Object.fromEntries(Object.entries(clean.modules).filter(([, level]) => level > 0));
    return CODE_PREFIX + btoa(JSON.stringify(clean));
  }

  function decode(code) {
    const text = String(code || "").trim();
    if (!text.startsWith(CODE_PREFIX)) return null;
    try {
      return normalise(JSON.parse(atob(text.slice(CODE_PREFIX.length))));
    } catch (error) {
      return null;
    }
  }

  window.FleetStore = { load, save, clear, encode, decode, normalise };
})();
