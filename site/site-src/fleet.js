// The My fleet page: ship levels and module levels, saved to this browser through FleetStore on every change.
(function () {
  "use strict";
  const rootEl = document.getElementById("app-root");
  if (!rootEl || rootEl.dataset.app !== "fleet") return;
  const { h, icon } = window.WIKI_UI;
  const FLEET = window.WIKI_PAGE.fleet;
  const SLOT_ORDER = ["Weapon", "Shield", "Support", "Drone", "Trade", "Mining"];

  let fleet = window.FleetStore.load();
  const wasSaved = fleet !== null;
  if (!fleet) fleet = { battleship: 1, transport: 1, miner: 1, scanner: null, modules: {}, quantum: {} };
  let filter = "";

  const ownedCount = () => FLEET.modules.filter((m) => (fleet.modules[m.key] || 0) > 0).length;
  // Quantum level n needs the module at m.quantumNeeds[n - 1] or higher.
  const quantumCap = (m, level) => m.quantumNeeds.filter((needed) => level >= needed).length;
  const needsText = (needs) => {
    const shown = needs.map((needed) => (needed ? String(needed) : "any level"));
    return `${shown.slice(0, -1).join(", ")} and ${shown[shown.length - 1]}`;
  };
  const namesText = (names) => (names.length > 1 ? `${names.slice(0, -1).join(", ")} and ${names[names.length - 1]}` : names[0]);
  // Quantum modules whose needs differ from QuantumUpgradeBaseLevels, grouped by level count: "Rocket Launcher and
  // Cerberus Drone (10 levels) need any level, 4, 6, 7 and 8".
  const shorterQuantum = Object.values(FLEET.modules
    .filter((m) => m.quantum && m.quantumNeeds.some((needed, i) => needed !== FLEET.quantumBaseLevels[i]))
    .reduce((groups, m) => ({ ...groups, [m.max]: [...(groups[m.max] || []), m] }), {}))
    .map((group) => `${namesText(group.map((m) => m.name))} (${group[0].max} levels) ${group.length > 1 ? "need" : "needs"} ${needsText(group[0].quantumNeeds)}`);

  function quantumControls(m, level) {
    const tracks = fleet.quantum[m.key] || { dark: 0, light: 0 };
    const cap = quantumCap(m, level);
    const pick = (kind) => {
      const select = h("select", { "aria-label": `${m.name} ${kind} Quantum level`, onchange: (event) => {
        const next = { ...tracks, [kind]: Number(event.target.value) };
        if (next.dark || next.light) fleet.quantum[m.key] = next;
        else Reflect.deleteProperty(fleet.quantum, m.key);
        commit();
        renderModules();
      } }, Array.from({ length: FLEET.maxQuantum + 1 }, (_, i) => h("option", { value: String(i) }, i ? `Q${i}` : "None")));
      select.value = String(tracks[kind]);
      return h("label", { class: `quantum-pick ${kind}` }, h("span", {}, kind === "dark" ? "Dark" : "Light"), select);
    };
    const over = Math.max(tracks.dark, tracks.light) > cap;
    return h("div", { class: "fleet-quantum" }, pick("dark"), pick("light"),
      h("span", { class: over ? "note warn" : "note" }, over ? `Level ${level} runs Quantum up to Q${cap}` : `Level ${level} allows Q${cap}`));
  }

  function commit() {
    const ok = window.FleetStore.save(fleet);
    status.textContent = ok ? `Saved in this browser. ${ownedCount()} of ${FLEET.modules.length} modules owned.` : "This browser is blocking storage, so changes last only until the page closes. Use the export code to keep them.";
    status.classList.toggle("warn", !ok);
    exportBox.value = window.FleetStore.encode(fleet);
  }

  function levelSelect(current, max, label, onChange, allowZero) {
    const select = h("select", { "aria-label": label, onchange: (event) => onChange(Number(event.target.value)) },
      (allowZero ? [h("option", { value: "0" }, "Not owned")] : []).concat(
        Array.from({ length: max }, (_, i) => h("option", { value: String(i + 1) }, `Level ${i + 1}`))));
    select.value = String(current);
    return select;
  }

  const status = h("p", { class: "note fleet-status", role: "status" });
  const exportBox = h("textarea", { class: "code-box", readonly: true, rows: 3, "aria-label": "Export code", spellcheck: "false" });
  const importBox = h("textarea", { class: "code-box", rows: 3, placeholder: "Paste an export code here", "aria-label": "Import code", spellcheck: "false" });
  const importMessage = h("p", { class: "note", role: "status" });
  const modulesHost = h("div");
  const shipsHost = h("div", { class: "fleet-ships" });

  function scannerSelect() {
    const select = h("select", { "aria-label": "Red Star Scanner level", onchange: (event) => { fleet.scanner = Number(event.target.value) || null; commit(); } },
      [h("option", { value: "0" }, "Not set")].concat(Array.from({ length: FLEET.scannerMax }, (_, i) => h("option", { value: String(i + 1) }, `Level ${i + 1}`))));
    select.value = String(Math.min(fleet.scanner || 0, FLEET.scannerMax));
    return select;
  }

  function renderShips() {
    shipsHost.replaceChildren(...FLEET.ships.map((ship) => {
      const field = ship.key.toLowerCase();
      return h("div", { class: "fleet-ship" }, icon(ship.image, ""),
        h("div", {}, h("h3", {}, ship.name),
          levelSelect(fleet[field], ship.max, `${ship.name} level`, (value) => { fleet[field] = value; commit(); }, false)));
    }), h("div", { class: "fleet-ship" }, h("div", {}, h("h3", {}, "Red Star Scanner"), scannerSelect())));
  }

  function renderModules() {
    const groups = SLOT_ORDER.map((slot) => {
      const items = FLEET.modules.filter((m) => m.slot === slot && (!filter || m.name.toLowerCase().includes(filter)));
      if (!items.length) return null;
      const first = items[0];
      return h("div", { class: "fleet-group", style: `--cat:${first.color}` },
        h("h3", { class: "fleet-group-head" }, first.slotName, h("span", { class: "count" }, `${items.filter((m) => (fleet.modules[m.key] || 0) > 0).length} / ${items.length}`)),
        h("div", { class: "fleet-modules" }, items.map((m) => {
          const level = fleet.modules[m.key] || 0;
          return h("div", { class: level > 0 ? "fleet-module owned" : "fleet-module" },
            icon(m.icon, "fleet-icon"),
            h("div", { class: "fleet-module-text" }, h("b", {}, m.name, m.quantum ? h("span", { class: "q-badge", title: "Has Quantum upgrades" }, "Q") : null),
              h("span", { class: "note" }, m.rs ? `Blueprint from Red Star ${m.rs}` : "Starting module")),
            levelSelect(Math.min(level, m.max), m.max, `${m.name} level`, (value) => { fleet.modules[m.key] = value; commit(); renderModules(); }, true),
            m.quantum && level > 0 ? quantumControls(m, level) : null);
        })));
    });
    modulesHost.replaceChildren(...groups.filter(Boolean));
  }

  function fillTypical() {
    const typical = FLEET.typical[String(fleet.battleship)] || {};
    fleet.modules = { ...typical };
    commit();
    renderModules();
  }

  const quickFill = h("div", { class: "button-row" },
    h("button", { type: "button", class: "btn primary", onclick: fillTypical }, "Fill typical levels for my Battleship level"),
    h("button", { type: "button", class: "btn", onclick: () => {
      fleet.modules = Object.fromEntries(FLEET.modules.map((m) => [m.key, m.max]));
      fleet.quantum = Object.fromEntries(FLEET.modules.filter((m) => m.quantum).map((m) => [m.key, { dark: FLEET.maxQuantum, light: FLEET.maxQuantum }]));
      commit();
      renderModules();
    } }, "Set every module to max"),
    h("button", { type: "button", class: "btn", onclick: () => { fleet.modules = {}; fleet.quantum = {}; commit(); renderModules(); } }, "Clear all modules"));

  const search = h("input", { type: "search", class: "fleet-filter", placeholder: "Filter modules", "aria-label": "Filter modules",
    oninput: (event) => { filter = event.target.value.trim().toLowerCase(); renderModules(); } });

  function doImport() {
    const decoded = window.FleetStore.decode(importBox.value);
    if (!decoded) {
      importMessage.textContent = "That is not a My fleet export code. Codes start with DNF1:.";
      return;
    }
    fleet = decoded;
    commit();
    renderShips();
    renderModules();
    importBox.value = "";
    importMessage.textContent = `Imported: Battleship level ${fleet.battleship}, ${ownedCount()} modules owned.`;
  }

  async function copyCode() {
    try {
      await navigator.clipboard.writeText(exportBox.value);
      importMessage.textContent = "Export code copied.";
    } catch (error) {
      exportBox.select();
      importMessage.textContent = "Select the code and copy it.";
    }
  }

  rootEl.replaceChildren(
    h("section", { class: "panel" }, h("h2", {}, "Ships"),
      wasSaved ? null : h("div", { class: "callout" }, h("b", {}, "Nothing saved yet"),
        h("p", {}, "Pick your Battleship level, press Fill typical levels, then correct the modules that differ. Every change saves straight away.")),
      shipsHost,
      h("p", { class: "note" }, "The simulators use your Battleship level, module levels and Red Star Scanner level. The scanner level is your Red Star level: the Dark Red Star simulator recommends only levels it opens, and the Quantum Star simulator prices each jump by it. Transport and Miner levels are stored with your fleet, but the simulators do not use them.")),
    h("section", { class: "panel" }, h("h2", {}, "Modules"),
      h("p", { class: "note" }, "Typical levels pair each Battleship level with the module level of the same Credit price, and include only blueprints from Red Stars your Battleship level usually reaches. Filling typical levels leaves your Quantum upgrades as they are."),
      h("p", { class: "note" }, `Modules marked Q have Quantum upgrades: a Dark track and a Light track, each up to Q${FLEET.maxQuantum}. A fitted module runs one track at a time. Q1 to Q${FLEET.maxQuantum} need module level ${needsText(FLEET.quantumBaseLevels)}. The game counts these as if every module had ${FLEET.maxModuleLevel} levels, so a module with fewer levels needs that many fewer${shorterQuantum.length ? `: ${shorterQuantum.join("; ")}` : ""}.`),
      quickFill, search, status, modulesHost),
    h("section", { class: "panel" }, h("h2", {}, "Move your fleet to another device"),
      h("p", { class: "note" }, "Your fleet is saved in this browser only. Copy the code below and import it on another device or browser."),
      exportBox, h("div", { class: "button-row" }, h("button", { type: "button", class: "btn", onclick: copyCode }, "Copy code")),
      importBox, h("div", { class: "button-row" }, h("button", { type: "button", class: "btn", onclick: doImport }, "Import code")), importMessage),
    h("section", { class: "panel" }, h("h2", {}, FLEET.stars.length > 1 ? "Simulators" : "Simulator"),
      h("div", { class: "artifact-grid" }, FLEET.stars.map((star) => h("a", { class: "artifact-card", href: `sim-${star.key}.html` }, icon(star.icon, ""), h("div", {}, h("h3", {}, star.title), h("div", { class: "note card-note" }, "Open the simulator")))))));

  renderShips();
  renderModules();
  status.textContent = wasSaved ? `Saved in this browser. ${ownedCount()} of ${FLEET.modules.length} modules owned.` : "Not saved yet.";
  exportBox.value = window.FleetStore.encode(fleet);
})();
