(() => {
  const SITE = window.WIKI_SITE;
  const PAGE = window.WIKI_PAGE;
  const STAR_ORDER = ["", "Y", "R", "W", "B", "Q", "PvE", "PvP"];
  const INFERRED_HINT = "Label inferred from the column name and the description";

  // Every node is built with textContent, so game strings can never inject markup.
  function h(tag, attrs, ...children) {
    const el = document.createElement(tag);
    for (const [key, value] of Object.entries(attrs || {})) {
      if (value == null || value === false) continue;
      if (key === "class") el.className = value;
      else if (key === "style") el.style.cssText = value;
      else if (key.startsWith("on")) el.addEventListener(key.slice(2), value);
      else if (key === "dataset") Object.assign(el.dataset, value);
      else el.setAttribute(key, value === true ? "" : value);
    }
    for (const child of children.flat(Infinity)) {
      if (child == null || child === false) continue;
      el.append(child instanceof Node ? child : document.createTextNode(String(child)));
    }
    return el;
  }

  const icon = (name, cls, alt = "") => (name ? h("img", { src: `img/${name}.png`, class: cls, alt, loading: "lazy", decoding: "async" }) : null);
  const range = (n) => Array.from({ length: n }, (_, i) => i);
  // In-game names are stored in capitals; acronyms stay in capitals.
  const titleCase = (s) => s.toLowerCase().replace(/\b\w/g, (c) => c.toUpperCase()).replace(/\b(Emp|Hp|Xp|Dps)\b/g, (w) => w.toUpperCase());

  // ?extra=1 reveals the research page; the flag is remembered for the tab so links between pages keep it.
  let extra = new URLSearchParams(location.search).get("extra") === "1";
  try {
    if (extra) sessionStorage.setItem("wikiExtra", "1");
    else extra = sessionStorage.getItem("wikiExtra") === "1";
  } catch (error) {
    // Storage can be blocked; the flag then only lasts for this page view.
  }

  function starPill(code) {
    const star = SITE.stars[code];
    return h("span", { class: "star-pill", style: `--star:${star.color}`, title: star.name }, star.short);
  }

  // Shortens a plain number only when the short form is exact (25,000,000 -> 25M, 1,036,800 stays as is).
  function compactExact(text) {
    if (!/^\d{1,3}(,\d{3})+$/.test(text)) return null;
    const n = Number(text.replace(/,/g, ""));
    if (n < 10000) return null;
    if (n >= 1e6 && n % 1e5 === 0) return `${n / 1e6}M`;
    if (n % 1000 === 0) return `${n / 1000}K`;
    return null;
  }

  function linkList(links) {
    const out = [];
    links.forEach((link, i) => {
      const prev = links[i - 1];
      if (i > 0 && link.href !== undefined && prev && prev.href !== undefined) out.push(", ");
      if (link.href === undefined) out.push(h("span", { class: "sep" }, ` ${link.text} `));
      else if (link.href) out.push(h("a", { href: link.href, class: "inline-link" }, icon(link.image, "chip-img"), link.text));
      else out.push(h("span", {}, link.text));
    });
    return out;
  }

  function richCell(cell) {
    if (cell == null || cell === "") return { empty: true, nodes: ["·"] };
    if (typeof cell !== "object") return { nodes: [String(cell)] };
    const label = cell.href ? h("a", { href: cell.href, class: "cell-link" }, cell.text) : cell.text ? h("span", {}, cell.text) : null;
    const nodes = [];
    if (cell.image) nodes.push(icon(cell.image, "cell-img"));
    const body = h("span", { class: "cell-body" }, cell.links && cell.links.length ? linkList(cell.links) : label,
      cell.sub ? h("code", { class: "col-name" }, cell.sub) : null,
      cell.description ? h("span", { class: "cell-desc" }, cell.description) : null);
    nodes.push(body);
    return { nodes, rich: Boolean(cell.image) };
  }

  // ---------------------------------------------------------------- level tables (entities)

  function valueCell(v) {
    if (v === "" || v == null) return h("td", { class: "empty" }, "·");
    const short = compactExact(v);
    return short ? h("td", { title: v }, short) : h("td", {}, v);
  }

  function rowHead(row) {
    return h("th", { scope: "row", class: "stat-col" },
      h("div", { class: "row-head" },
        h("span", { class: row.inferred ? "stat-label inferred" : "stat-label", title: row.inferred ? INFERRED_HINT : null }, row.label),
        row.star ? starPill(row.star) : null),
      row.col ? h("code", { class: "col-name" }, row.col) : null);
  }

  function costRow(row, isLast) {
    return h("tr", { class: isLast ? "cost-row last-cost" : "cost-row" },
      h("th", { scope: "row", class: "stat-col" },
        h("div", { class: "row-head" }, icon(row.icon, "cost-icon"), h("span", { class: "stat-label" }, row.label)),
        row.col ? h("code", { class: "col-name" }, row.col) : null),
      row.values.map(valueCell));
  }

  function levelTable(header, costRows, statRows) {
    if (!costRows.length && !statRows.length) return null;
    return h("div", { class: "table-wrap" },
      h("table", { class: "levels" },
        h("thead", {}, h("tr", {}, h("th", { class: "stat-col", scope: "col" }, "Level"), header.map((label) => h("th", { scope: "col" }, label)))),
        h("tbody", {},
          costRows.map((row, i) => costRow(row, i === costRows.length - 1)),
          statRows.map((row) => h("tr", { dataset: { star: row.star || "base" } }, rowHead(row), range(header.length).map((i) => valueCell(row.values[i] ?? "")))))));
  }

  function fixedGrid(items) {
    if (!items || !items.length) return null;
    return h("div", { class: "fixed-grid" }, items.map((item) =>
      h("div", { class: "fixed-item", dataset: { star: item.star || "base" } },
        h("div", { class: "top" },
          h("span", { class: item.inferred ? "stat-label inferred" : "stat-label", title: item.inferred ? INFERRED_HINT : null }, item.label),
          item.star ? starPill(item.star) : null),
        h("div", { class: "val" }, item.value),
        h("code", { class: "col-name" }, item.col))));
  }

  function flagChips(flags) {
    if (!flags || !flags.length) return null;
    return h("div", { class: "flags" }, flags.map((f) => h("span", { class: "flag", title: f.col }, f.label, f.star ? starPill(f.star) : null)));
  }

  function pill(p) {
    const content = [icon(p.icon, ""), p.strong ? h("b", {}, p.strong) : null, p.text || null, p.star ? starPill(p.star) : null];
    const style = p.color ? `--cat:${p.color};color:${p.color};border-color:color-mix(in srgb, ${p.color} 45%, transparent)` : null;
    return p.href
      ? h("a", { class: "pill pill-link", href: p.href, title: p.title || null, style }, content)
      : h("span", { class: "pill", title: p.title || null, style }, content);
  }

  function subpanel(panel) {
    return h("div", { class: `q-panel ${panel.variant || "plain"}` },
      h("h5", {}, icon(panel.icon, ""), panel.title),
      panel.description ? h("p", { class: "desc" }, panel.description) : null,
      panel.link && panel.link.href ? h("a", { class: "panel-link", href: panel.link.href }, panel.link.text) : null,
      levelTable(panel.levelHeader || [], panel.costRows || [], panel.rows || []),
      flagChips(panel.flags),
      fixedGrid(panel.fixed));
  }

  function subpanelGroups(panels) {
    const groups = [];
    for (const panel of panels || []) {
      const name = panel.group || panel.title;
      const last = groups[groups.length - 1];
      if (panel.group && last && last.name === name) last.panels.push(panel);
      else groups.push({ name, title: panel.group || (panel.variant === "plain" ? "" : panel.title), panels: [panel] });
    }
    return groups.map((g) => [g.title ? h("h4", {}, g.title) : h("h4", {}, "Linked stats"), h("div", { class: "q-grid" }, g.panels.map(subpanel))]);
  }

  function entityCard(e, color) {
    const stars = e.stars && e.stars.length ? e.stars.map(starPill) : e.anyStar ? [h("span", { class: "pill", title: "AllowedStarTypes is empty for this module" }, "Any star")] : [];
    return h("article", {
      class: e.badge ? "module is-quantum" : "module",
      id: e.anchor,
      style: `--cat:${color}`,
      dataset: { facet: e.facet || "", search: [e.name, e.key, e.description].join(" ").toLowerCase() },
    },
      h("header", { class: "module-head" },
        e.image ? h("div", { class: "module-icon" }, icon(e.image, "", e.name)) : null,
        h("div", { class: "module-title" },
          h("h3", {}, e.name, e.badge ? h("span", { class: "q-badge" }, e.badge) : null,
            h("a", { class: "anchor", href: `#${e.anchor}`, "aria-label": "Link to this entry" }, "#")),
          h("div", { class: "meta" }, (e.pills || []).map(pill), stars))),
      e.description ? h("p", { class: "desc" }, e.description) : null,
      e.variants && e.variants.length
        ? h("details", { class: "variants" }, h("summary", {}, `Other descriptions (${e.variants.length})`),
            h("dl", {}, e.variants.map((v) => [h("dt", {}, v.label), h("dd", {}, v.text)])))
        : null,
      (e.notes || []).map((n) => h("div", { class: "dnc" }, h("b", {}, n.label), n.text)),
      flagChips(e.flags),
      e.gallery && e.gallery.length > 1
        ? h("div", { class: "gallery" }, e.gallery.map((g) => h("figure", {}, icon(g.image, "", g.caption), h("figcaption", {}, g.caption))))
        : null,
      (e.costRows && e.costRows.length) || (e.rows && e.rows.length)
        ? [h("h4", {}, e.costRows && e.costRows.length ? "Costs and stats per level" : "Stats per level"), levelTable(e.levelHeader, e.costRows || [], e.rows || [])]
        : null,
      e.totals
        ? h("div", { class: "totals" }, e.totalsLabel, e.totals.map((t) => h("span", {}, icon(t.icon, ""), h("b", {}, t.value), t.label)))
        : null,
      e.fixed && e.fixed.length ? [h("h4", {}, (e.rows && e.rows.length) || (e.costRows && e.costRows.length) ? "Same at every level" : "Stats"), fixedGrid(e.fixed)] : null,
      subpanelGroups(e.subpanels));
  }

  // ---------------------------------------------------------------- flat tables

  function flatTable(t) {
    const tbody = h("tbody", {}, t.rows.map((row) => {
      const tr = h("tr", { id: row.id || null });
      row.cells.forEach((cell, i) => {
        const { nodes, empty, rich } = richCell(cell);
        tr.append(h(i === 0 ? "th" : "td", { scope: i === 0 ? "row" : null, class: [empty ? "empty" : "", rich ? "rich" : "", i === 0 ? "first-col" : ""].join(" ").trim() || null }, nodes));
      });
      return tr;
    }));
    const table = h("table", { class: `flat${t.wrap ? " wrap" : ""}${t.narrow ? " narrow" : ""}` },
      h("thead", {}, h("tr", {}, t.columns.map((c, i) => h("th", { scope: "col", class: i === 0 ? "first-col" : null, title: c.col || null },
        h("span", { class: c.inferred ? "stat-label inferred" : null }, c.label), c.star ? starPill(c.star) : null,
        c.col && c.col !== c.label ? h("code", { class: "col-name" }, c.col) : null)))),
      tbody);
    const wrap = h("div", { class: `table-wrap${t.scroll ? " scroll" : ""}` }, table);
    if (!t.filterable) return wrap;
    const input = h("input", { type: "search", class: "table-filter", placeholder: `Filter ${t.rows.length} rows`, "aria-label": "Filter rows" });
    input.addEventListener("input", () => {
      const q = input.value.trim().toLowerCase();
      for (const tr of tbody.rows) tr.hidden = q !== "" && !tr.textContent.toLowerCase().includes(q);
    });
    return h("div", {}, input, wrap);
  }

  // ---------------------------------------------------------------- panels

  function block(b) {
    switch (b.kind) {
      case "p": return h("p", { class: "prose" }, b.text);
      case "note": return h("p", { class: "note" }, b.text);
      case "subhead": return h("h3", { class: "subhead" }, b.text);
      case "callout": return h("div", { class: `callout ${b.variant || ""}` }, h("b", {}, b.title), h("p", {}, b.text));
      case "table": return flatTable(b.table);
      case "legend": return h("div", { class: "legend" }, b.items.map((i) => h("div", {}, starPill(i.star), i.text)));
      case "links": return h("div", { class: "q-module-links" }, b.links.map((l) => h("a", { href: l.href }, icon(l.image, ""), l.text)));
      case "bullets":
        return h("ul", { class: "bullets" }, b.items.map((i) => h("li", {},
          i.lead ? h("b", {}, i.lead) : null, i.text ? h("span", {}, i.text) : null,
          i.links && i.links.length ? h("span", { class: "bullet-links" }, linkList(i.links)) : null)));
      case "cards":
        return h("div", { class: `artifact-grid${b.large ? " large" : ""}` }, b.cards.map((c) =>
          h(c.href ? "a" : "div", { class: "artifact-card", href: c.href || null },
            icon(c.image, ""),
            h("div", {},
              h("h3", {}, c.title),
              c.chips && c.chips.length
                ? h("div", { class: "cat-chips" }, c.chips.map((chip) => h("span", { class: "cat-chip", style: chip.color ? `--cat:${chip.color}` : null }, icon(chip.icon, ""), chip.text)))
                : null,
              c.note ? h("div", { class: "note card-note" }, c.note) : null))));
      default: return null;
    }
  }

  // ---------------------------------------------------------------- page

  function topNav() {
    const current = PAGE.parent || PAGE.key;
    const visible = SITE.pages.filter((p) => !p.parent && (!p.hidden || extra));
    const nav = h("nav", { class: "site-nav", "aria-label": "Sections" },
      h("a", { class: "brand", href: "index.html" }, icon("dark_nebula_icon", ""), "Dark Nebula Wiki"),
      h("div", { class: "site-links" }, visible.filter((p) => p.key !== "index").map((p) =>
        h("a", { href: p.href + (p.hidden ? "?extra=1" : ""), class: p.key === current ? "active" : null, "aria-current": p.key === PAGE.key ? "page" : null }, p.title))));
    const children = SITE.pages.filter((p) => p.parent === current);
    if (!children.length) return nav;
    return [nav, h("nav", { class: "sub-nav", "aria-label": "Pages in this section" },
      children.map((p) => h("a", { href: p.href, class: p.key === PAGE.key ? "active" : null }, p.title)))];
  }

  function hero() {
    return h("header", { class: PAGE.home ? "hero" : "hero compact" },
      h("div", { class: "hero-inner" },
        h("div", { class: "eyebrow" }, icon(PAGE.icon || "dark_nebula_icon", ""), "Hades' Star: Dark Nebula"),
        h("h1", {}, PAGE.title),
        PAGE.lede ? h("p", { class: "lede" }, PAGE.lede) : null,
        PAGE.counters && PAGE.counters.length
          ? h("div", { class: "counters" }, PAGE.counters.map(([n, label]) => h("div", { class: "counter" }, h("b", {}, String(n)), h("span", {}, label))))
          : null));
  }

  function toolbar(hasEntities) {
    if (!hasEntities && !PAGE.starFilter) return null;
    const bar = h("div", { class: "toolbar", role: "search" },
      h("button", { class: "nav-toggle", id: "nav-toggle", type: "button", "aria-controls": "nav" }, "Contents"));
    if (hasEntities) {
      bar.append(h("label", { class: "search" },
        h("span", { class: "search-icon", "aria-hidden": "true" }, "⌕"),
        h("input", { id: "search", type: "search", placeholder: "Search this page", title: "Press / to search", autocomplete: "off", "aria-label": "Search this page" })));
    }
    if (PAGE.facet) {
      bar.append(h("div", { class: "segmented", role: "group", "aria-label": PAGE.facet.label },
        PAGE.facet.options.map(([value, label, count], i) => h("button", { type: "button", dataset: { facet: value }, "aria-pressed": String(i === 0) }, label, h("span", { class: "n" }, count)))));
    }
    if (PAGE.starFilter) bar.append(h("div", { class: "star-filter", id: "star-filter" }, h("span", { class: "label" }, "Rows")));
    return bar;
  }

  function sidebar() {
    const nav = h("nav", { class: "sidebar", id: "nav", "aria-label": "On this page" });
    const links = h("div", { class: "intro-links" });
    for (const section of PAGE.sections) {
      if (section.type === "entities") {
        nav.append(h("div", { class: "nav-group", style: `--cat:${section.color}`, dataset: { section: section.id } },
          h("h2", {}, icon(section.icon, ""), h("a", { href: `#${section.id}` }, section.title), h("span", { class: "count" }, section.entities.length)),
          h("ul", {}, section.entities.map((e) => h("li", { dataset: { anchor: e.anchor } },
            h("a", { href: `#${e.anchor}` }, icon(e.image, ""), titleCase(e.name), e.badge ? h("span", { class: "q-badge" }, "Q") : null))))));
      } else {
        links.append(h("a", { href: `#${section.id}` }, section.title));
      }
    }
    nav.prepend(links);
    return nav;
  }

  function section(s) {
    if (s.type === "panel") return h("section", { class: "panel", id: s.id }, h("h2", {}, s.title), s.blocks.map(block));
    // A page script (fleet.js, sim.js) renders into the root once app.js has built the page.
    if (s.type === "app") return h("section", { class: "app-section", id: s.id }, h("div", { id: "app-root", dataset: { app: s.app, star: s.star || "" } }, h("p", { class: "note" }, "Loading...")));
    if (s.type === "table") {
      return h("section", { class: "panel table-section", id: s.id, style: `--cat:${s.color || "#9aa4b8"}` },
        h("div", { class: "section-head" }, icon(s.icon, ""), h("h2", {}, s.title)),
        s.intro ? h("p", { class: "prose" }, s.intro) : null,
        s.chips && s.chips.length ? h("div", { class: "cat-chips" }, s.chips.map((c) => h("a", { class: "cat-chip", href: c.href, style: `--cat:${c.color}` }, icon(c.icon, ""), c.text))) : null,
        flatTable(s));
    }
    return h("section", { class: "category", id: s.id, style: `--cat:${s.color}`, dataset: { section: s.id } },
      h("div", { class: "category-head" }, icon(s.icon, ""), h("h2", {}, s.title), s.sub ? h("div", { class: "sub" }, s.sub) : null),
      s.entities.map((e) => entityCard(e, s.color)));
  }

  function render() {
    document.title = PAGE.home ? PAGE.title : `${PAGE.title} · Dark Nebula Wiki`;
    const hasEntities = PAGE.sections.some((s) => s.type === "entities");
    const main = h("main", { id: "content" });
    if (PAGE.hidden && !extra) {
      main.append(h("section", { class: "panel" }, h("h2", {}, "Page not found"), h("p", { class: "prose" }, "This page is not part of the public wiki."),
        h("p", {}, h("a", { href: "index.html" }, "Back to the home page"))));
      document.body.append(...[topNav()].flat(), hero(), h("div", { class: "layout single" }, main));
      return { hasEntities: false };
    }
    main.append(...PAGE.sections.map(section), h("div", { class: "empty-state", id: "empty" }, "Nothing on this page matches the current filter."));
    const showSidebar = PAGE.sections.length > 1;
    document.body.append(...[topNav()].flat(), hero(), toolbar(hasEntities) || "",
      h("div", { class: showSidebar ? "layout" : "layout single" }, showSidebar ? sidebar() : "", main),
      h("footer", {}, `Extracted from ${SITE.meta.game} ${SITE.meta.version} (${SITE.meta.package}) game data. Built ${SITE.meta.built}. Not affiliated with Parallel Space.`));
    return { hasEntities, showSidebar };
  }

  function setupFilters() {
    const state = { query: "", facet: "all", hiddenStars: new Set() };
    const cards = [...document.querySelectorAll("article.module")];

    function apply() {
      let visible = 0;
      for (const card of cards) {
        const facetOk = state.facet === "all" || card.dataset.facet === state.facet;
        const queryOk = !state.query || card.dataset.search.includes(state.query);
        card.hidden = !(facetOk && queryOk);
        if (!card.hidden) visible += 1;
        const navItem = document.querySelector(`#nav li[data-anchor="${card.id}"]`);
        if (navItem) navItem.hidden = card.hidden;
      }
      for (const sectionEl of document.querySelectorAll("section.category")) {
        const any = [...sectionEl.querySelectorAll("article.module")].some((c) => !c.hidden);
        sectionEl.hidden = !any;
        const group = document.querySelector(`.nav-group[data-section="${sectionEl.id}"]`);
        if (group) group.hidden = !any;
      }
      const empty = document.getElementById("empty");
      if (empty) empty.classList.toggle("show", cards.length > 0 && visible === 0);
      for (const el of document.querySelectorAll("[data-star]")) el.hidden = state.hiddenStars.has(el.dataset.star);
    }

    const search = document.getElementById("search");
    if (search) {
      search.addEventListener("input", () => { state.query = search.value.trim().toLowerCase(); apply(); });
      document.addEventListener("keydown", (event) => {
        if (event.key === "/" && document.activeElement !== search && !(event.target instanceof HTMLInputElement)) { event.preventDefault(); search.focus(); }
      });
    }
    for (const button of document.querySelectorAll(".segmented button")) {
      button.addEventListener("click", () => {
        state.facet = button.dataset.facet;
        for (const b of document.querySelectorAll(".segmented button")) b.setAttribute("aria-pressed", String(b === button));
        apply();
      });
    }
    const starBar = document.getElementById("star-filter");
    if (starBar) {
      for (const code of STAR_ORDER) {
        const key = code || "base";
        starBar.append(h("button", {
          type: "button", class: "star-toggle", style: `--star:${SITE.stars[code].color}`, "aria-pressed": "true",
          title: `Show or hide ${SITE.stars[code].name} rows`,
          onclick: (event) => {
            const on = event.currentTarget.getAttribute("aria-pressed") === "true";
            event.currentTarget.setAttribute("aria-pressed", String(!on));
            if (on) state.hiddenStars.add(key); else state.hiddenStars.delete(key);
            apply();
          },
        }, SITE.stars[code].short));
      }
    }
  }

  function setupNav() {
    const toolbarEl = document.querySelector(".toolbar");
    const setHeight = () => document.documentElement.style.setProperty("--toolbar-h", `${toolbarEl ? toolbarEl.offsetHeight : 0}px`);
    if (toolbarEl) new ResizeObserver(setHeight).observe(toolbarEl);
    setHeight();

    const toggle = document.getElementById("nav-toggle");
    if (toggle) toggle.addEventListener("click", () => document.body.classList.toggle("nav-open"));
    const navEl = document.getElementById("nav");
    if (navEl) navEl.addEventListener("click", (event) => { if (event.target.closest("a")) document.body.classList.remove("nav-open"); });
    document.body.addEventListener("click", (event) => {
      if (document.body.classList.contains("nav-open") && !event.target.closest(".sidebar") && !event.target.closest("#nav-toggle")) document.body.classList.remove("nav-open");
    });

    const links = new Map([...document.querySelectorAll("#nav li[data-anchor] a")].map((a) => [a.getAttribute("href").slice(1), a]));
    if (!links.size) return;
    const observer = new IntersectionObserver((entries) => {
      for (const entry of entries) {
        if (!entry.isIntersecting) continue;
        for (const a of links.values()) a.classList.remove("active");
        const link = links.get(entry.target.id);
        if (link) { link.classList.add("active"); link.scrollIntoView({ block: "nearest" }); }
      }
    }, { rootMargin: "-25% 0px -65% 0px" });
    for (const article of document.querySelectorAll("article.module")) observer.observe(article);
  }

  window.WIKI_UI = { h, icon, titleCase };
  const { hasEntities } = render();
  if (hasEntities || PAGE.starFilter) setupFilters();
  setupNav();
  if (location.hash) document.getElementById(decodeURIComponent(location.hash.slice(1)))?.scrollIntoView({ behavior: "instant" });
})();
