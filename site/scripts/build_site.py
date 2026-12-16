"""Build the Hades' Star: DARK NEBULA wiki data from exported game TextAssets.

Usage: python3 -I build_site.py <textassets_dir> <png_dir> <font_file> <splash_jpg> <out_dir> <decoded_base_apk_dir> <il2cppdumper_out_dir>

Writes <out_dir>/data/<page>.js (one window.WIKI_PAGE object per page) and copies every
sprite the pages reference into <out_dir>/img. The HTML, CSS and JS shell live in <out_dir>.
"""
import csv
import itertools
import json
import math
import os
import re
import shutil
import sys
from datetime import date

# Run with -I, which leaves the script's own directory off sys.path; site_labels.py sits beside this file.
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from site_labels import MODULE_LABELS, MODULE_FLAGS, GENERIC_OVERRIDES  # noqa: E402

TEXT_DIR, PNG_DIR, FONT_FILE, SPLASH, OUT_DIR, DECODED_DIR, DUMP_DIR = sys.argv[1:8]
# Optional eighth argument: a recorded star's replay folder (the viewer, its art and the replay), published under the
# folder's own name with no link from any page, so only those given its address find it. Without it the site has none.
REPLAY_DIR = sys.argv[8] if len(sys.argv) > 8 else None
# The version of the data tables (textassets), taken from the macOS Steam build; the art is the Android build's.
GAME = {"game": "Hades' Star: DARK NEBULA", "package": "com.ParallelSpace.Cerberus2", "version": "6.600.1"}

# Star types with a published simulator page. The fight engine, its data export and the parity check cover every star type.
SIM_STARS = ("quantum", "darkred")

PAGES = [
    # key, nav title, parent page, hidden unless ?extra=1
    ("index", "Home", None, False), ("modules", "Modules", None, False), ("ships", "Ships", None, False),
    ("cerberus", "Cerberus", None, False), ("stars", "Stars", None, False), ("buildings", "Buildings", None, False),
    ("planets", "Planets", None, False), ("artifacts", "Artifacts", None, False), ("projectiles", "Projectiles", None, False),
    ("progression", "Progression", None, False), ("store", "Store", None, False), ("settings", "Settings", None, False),
    ("simulator", "Simulator", None, False), ("fleet", "My fleet", "simulator", False),
    ("research", "Research", None, True),
] + [(f"sim-{k}", f"{t} simulator", "simulator", False) for k, t in (("yellow", "Yellow Star"), ("red", "Red Star"), ("darkred", "Dark Red Star"),
                                                                       ("white", "White Star"), ("blue", "Blue Star"), ("quantum", "Quantum Star"))
        if k in SIM_STARS] + [(f"star-{k}", t, "stars", False) for k, t in (("yellow", "Yellow Star"), ("red", "Red Star"), ("darkred", "Dark Red Star"),
                                                     ("white", "White Star"), ("blue", "Blue Star"), ("quantum", "Quantum Star"))] \
  + [(f"loadout-{k}", f"{t} loadouts", "stars", False) for k, t in (("yellow", "Yellow Star"), ("red", "Red Star"), ("darkred", "Dark Red Star"),
                                                                     ("white", "White Star"), ("blue", "Blue Star"), ("quantum", "Quantum Star"))]

# Star type ids in AllowedStarTypes and per-star lists. The order differs from the in-game stats toggle
# (TID_MOD_SHOWING_STAR_INFO_TYPE_<n>): Relic Drone is allowed only in star 2 and Relics exist only in White Stars,
# and Mining Boost has _YS/_RS/_WS stat columns and is allowed in stars 0, 1, 2 and 4.
STAR_TYPE_IDS = {"0": "Y", "1": "R", "2": "W", "3": "B", "4": "Q"}
# LogicModuleData.ModuleSlotType in the game code; artifact names are TID_ARTIFACT_TYPE_<slot value>.
SLOT_ORDER = ["Trade", "Mining", "Support", "Weapon", "Shield", "Drone"]
STARS = {
    "": {"name": "Base", "short": "Base", "color": "#9aa4b8"},
    "Y": {"name": "Yellow Star", "short": "Yellow", "color": "#f8e36b"},
    "R": {"name": "Red Star", "short": "Red", "color": "#ff6b6b"},
    "W": {"name": "White Star", "short": "White", "color": "#eef1f6"},
    "B": {"name": "Blue Star", "short": "Blue", "color": "#6ba8ff"},
    "Q": {"name": "Quantum Star", "short": "Quantum", "color": "#6be6b0"},
    "PvE": {"name": "PvE", "short": "PvE", "color": "#ffa07a"},
    "PvP": {"name": "PvP", "short": "PvP", "color": "#c79bff"},
}

CATEGORIES = [
    # SlotType, loc key of the in-game blueprint list heading, colour sampled from Mod_Category_<SlotType>.png
    ("Weapon", "TID_MODULE_BLUEPRINTS_LIST_CATEGORY_WEAPONS", "#f8b0c0"),
    ("Shield", "TID_MODULE_BLUEPRINTS_LIST_CATEGORY_SHIELDS", "#50d8e8"),
    ("Trade", "TID_MODULE_BLUEPRINTS_LIST_CATEGORY_TRADE", "#f8f098"),
    ("Mining", "TID_MODULE_BLUEPRINTS_LIST_CATEGORY_MINING", "#c0b0f8"),
    ("Support", "TID_MODULE_BLUEPRINTS_LIST_CATEGORY_SUPPORT", "#b0f898"),
    ("Drone", "TID_MODULE_BLUEPRINTS_LIST_CATEGORY_DRONE", "#f8a028"),
]
ARTIFACT_SPRITES = {"Combat": "Artifact_bubble", "Utility": "Artifact_cube", "Support": "Artifact_diamond"}

# Columns that hold text keys, art, effects or store identifiers rather than game values.
NON_STAT = {
    "Name", "TID", "TID_Description", "Deleted_TID", "TID_Description_RS", "TID_Description_WS",
    "TID_Description_BLS", "TID_Description_QS", "TID_Description_LG", "TID_INFO_SCREEN", "TID_UPGRADE",
    "TID_CUSTOM_TUT_SELECT", "Icon", "IconFile", "OutlineFile", "WeaponFx", "ClientActivationFx", "ActivateFX",
    "ActivateFXStaysInPlace", "ActivationTargetFX", "SustainedFX", "SustainedFX_Enemy", "ScaleEffectsWithZoom",
    "DNDiff", "SpawnedShipOffsets", "Hide", "HideSelection", "DoNotAward", "InitialBlueprints", "PreviewLevel",
    "EnableQuantum", "VFX", "ConceptImage", "Model", "ModelScale", "SortLayer", "PivotYOffset", "PrefabModel",
    "PrefabModel_BuildMenu", "PrefabModel_WithStarHarvester", "StargateModel", "SpawnFx", "UISortOrder",
    "AppearanceModels", "YSCommonVariations", "SupernovaFX", "SupernovaFXSpawnTimeSec", "ImpactFX", "DestroyedFX",
    "LaunchFX", "GooglePlayName", "ProductID", "PSNID", "PSNEntitlement", "GoogleID", "PID1", "PSNIPC",
    "SortOrder", "HideModulesOnHUD", "ClientTutorialHelper",
}
DURATION_COLUMNS = {"UnlockTime", "DesignUpgradeTime", "TimeToUpgrade", "TimeToResearch", "SectorUnlockTime"}
FLAG_PREFIXES = ("Is", "Can", "Allow", "Requires", "Req", "Has", "Disable", "Show", "Buy", "Separate", "Exclusive",
                 "Aggressive", "Prevent", "Deactivate", "Stop", "Pull", "Ignore", "Single", "Force", "Additional")
# A 0/1 value in these columns is a count or a level, not an on/off switch.
NOT_A_FLAG = re.compile(r"Level|Per|Num|Max|Min|Count|Amount|Ranges")

used_images = set()
missing_images = set()
warnings = []


# ---------------------------------------------------------------- reading

def read_csv(name):
    with open(os.path.join(TEXT_DIR, name), encoding="utf-8-sig", newline="") as fh:
        return list(csv.reader(fh))


def blocks(name):
    """Group a multi-row table. A row whose first cell is a name starts a block; '#' rows and blank rows continue it.
    Each row carries '_label': the '#' comment text, used as a level label where the game data has one."""
    rows = read_csv(name)
    header, grouped, current = rows[0], {}, None
    for row in rows[1:]:
        row = row + [""] * (len(header) - len(row))
        first = row[0]
        if first and not first.startswith("#"):
            current = first
            grouped[current] = []
        if current is not None:
            record = dict(zip(header, row))
            record["_label"] = first[1:] if first.startswith("#") else ""
            grouped[current].append(record)
    return header, grouped


def flat(name):
    rows = read_csv(name)
    header = rows[0]
    return header, [dict(zip(header, r + [""] * (len(header) - len(r)))) for r in rows[1:] if any(r)]


loc = {}
for _row in read_csv("loc_strings_en.txt"):
    if len(_row) >= 2:
        loc[_row[0]] = _row[1].replace("\\n", "\n").strip()


def text(key):
    return loc.get(key, "") if key else ""


def image(name):
    """Return a sprite name the page can use, or None when the game data holds no such sprite."""
    if not name:
        return None
    name = name.split("/")[-1]
    if os.path.exists(os.path.join(PNG_DIR, name + ".png")):
        used_images.add(name)
        return name
    missing_images.add(name)
    return None


def first_image(*names):
    for name in names:
        found = image(name)
        if found:
            return found
    return None


# ---------------------------------------------------------------- formatting

def fmt_number(raw):
    try:
        value = float(raw)
    except ValueError:
        return raw
    if value.is_integer():
        return f"{int(value):,}"
    return f"{value:,.2f}".rstrip("0").rstrip(".")


def fmt_duration(seconds):
    try:
        seconds = int(float(seconds))
    except ValueError:
        return seconds
    days, rem = divmod(seconds, 86400)
    hours, rem = divmod(rem, 3600)
    minutes, secs = divmod(rem, 60)
    parts = [f"{v}{u}" for v, u in ((days, "d"), (hours, "h"), (minutes, "m"), (secs, "s")) if v]
    return " ".join(parts) or "0s"


def fmt_value(raw, options="", module_names=None):
    if raw == "":
        return ""
    if "module" in options and module_names:
        return " / ".join(module_names.get(p, p) for p in raw.split("!"))
    if "duration" in options:
        return " / ".join(fmt_duration(p) for p in raw.split("!"))
    if "perstar" in options:
        return ", ".join(f"{STARS[STAR_TYPE_IDS[str(i)]]['short']} {fmt_number(p)}" for i, p in enumerate(raw.split("!")))
    parts = raw.split("!")
    if "x10" in options:
        parts = [fmt_number(str(float(p) / 10)) if p else p for p in parts]
    else:
        parts = [fmt_number(p) for p in parts]
    joined = " / ".join(parts)
    return joined + "%" if "pct" in options else joined


WORDS = re.compile(r"[A-Z]+(?=[A-Z][a-z])|[A-Z]?[a-z]+|[A-Z]+|\d+")
ABBREVIATIONS = {
    "BLS": "Blue Star", "BS": "Blue Star", "WS": "White Star", "RS": "Red Star", "YS": "Yellow Star",
    "QS": "Quantum Star", "DRS": "Dark Red Star", "CR": "Credit", "Hydro": "Hydrogen", "Cerb": "Cerberus",
    "Cerbs": "Cerberus", "Num": "number of", "Pct": "%", "Incr": "increase", "Dist": "distance", "Amt": "amount",
    "Fuel": "Hydrogen",
}
KEEP_CASE = {"HP", "XP", "AI", "DPS", "AOE", "EMP", "Red", "Star", "Blue", "White", "Yellow", "Quantum", "Dark",
             "Cerberus", "Credit", "Relic", "Artifact", "Artifacts", "Hydrogen", "%"}
UNDERSCORE_STAR = re.compile(r"_(YS|RS|WS|BLS|BS|QS|PvP|PVP|PvE|PVE)$")
TRAILING_STAR = re.compile(r"(?<=[a-z0-9])(YS|RS|WS|BLS|QS)$")
STAR_CODE = {"YS": "Y", "RS": "R", "WS": "W", "BLS": "B", "BS": "B", "QS": "Q",
             "PvP": "PvP", "PVP": "PvP", "PvE": "PvE", "PVE": "PvE"}


def humanise(column):
    words = []
    for word in WORDS.findall(column.replace("_", " ")):
        words.extend(ABBREVIATIONS.get(word, word).split(" "))
    out = [word if word in KEEP_CASE or (word.isupper() and len(word) > 1) else word.lower() for word in words]
    sentence = " ".join(out)
    return sentence[:1].upper() + sentence[1:]


def generic_label(column):
    """(label, star code, options) for a column outside the hand-labelled module tables."""
    if column in GENERIC_OVERRIDES:
        return GENERIC_OVERRIDES[column]
    options = "duration" if column in DURATION_COLUMNS else ""
    if column.endswith("Pct"):
        options += " pct"
    for pattern in (UNDERSCORE_STAR, TRAILING_STAR):
        match = pattern.search(column)
        if match:
            base = column[:match.start()]
            if base.endswith("Pct"):
                options += " pct"
            label = humanise(base.removesuffix("Pct"))
            return label, STAR_CODE[match.group(1)], options.strip()
    label = humanise(column.removesuffix("Pct") if column.endswith("Pct") else column)
    return label, "", options.strip()


def module_label(column):
    """Hand-written labels cover every column the researchable modules use; hidden modules fall back to generic ones."""
    return MODULE_LABELS.get(column) or generic_label(column)


def is_flag_column(column, present):
    return set(present) <= {"0", "1"} and column.startswith(FLAG_PREFIXES) and not NOT_A_FLAG.search(column)


# ---------------------------------------------------------------- stats

def level_count(rows, header):
    last = 0
    for i, row in enumerate(rows):
        if any(row.get(c, "") for c in header if c not in NON_STAT):
            last = i + 1
    return max(last, 1)


def split_stats(rows, header, count, labeller, skip=(), flag_map=None, module_names=None):
    """Per-level rows, values that never change, and on/off flags for one block of rows."""
    per_level, fixed, flags = [], [], []
    for column in header:
        if column in NON_STAT or column in skip or column == "_label":
            continue
        values = [row.get(column, "") for row in rows[:count]]
        present = [v for v in values if v != ""]
        if not present:
            continue
        if flag_map is not None and column in flag_map:
            if present[0] == "1":
                label, star = flag_map[column]
                flags.append({"label": label, "star": star, "col": column})
            continue
        if len(set(present)) == 1 and is_flag_column(column, present):
            if present[0] == "1":
                flags.append({"label": humanise(column), "star": "", "col": column})
            continue
        label, star, options = labeller(column)
        entry = {"col": column, "label": label, "star": star, "inferred": "inferred" in options}
        if len(set(present)) == 1 and (len(present) == 1 or len(present) == count):
            entry["value"] = fmt_value(present[0], options, module_names)
            fixed.append(entry)
        else:
            entry["values"] = [fmt_value(v, options, module_names) for v in values]
            per_level.append(entry)
    return per_level, fixed, flags


def cost_row(label, icon, column, values, formatter=fmt_number):
    image(icon)
    return {"label": label, "icon": icon, "col": column, "values": [formatter(v) if v != "" else "" for v in values]}


def totals_of(values):
    return sum(int(float(v)) for v in values if v not in ("", None))


def table(columns, rows, **extra):
    """columns: list of (label, col, star, inferred); rows: list of dicts with 'cells' and optional 'id'."""
    out = {"columns": [{"label": c[0], "col": c[1], "star": c[2] if len(c) > 2 else "",
                        "inferred": bool(c[3]) if len(c) > 3 else False} for c in columns],
           "rows": rows}
    out.update(extra)
    return out


def auto_table(header, records, skip=(), first=(), name_cell=None, link_cols=None):
    """A flat table with every non-empty game column, generic labels and formatted values."""
    columns, used = [], []
    for column in list(first) + [c for c in header if c not in first]:
        if column in NON_STAT or column in skip or column in used:
            continue
        if not any(r.get(column, "") for r in records):
            continue
        used.append(column)
        label, star, options = generic_label(column)
        columns.append((label, column, star, "inferred" in options, options))
    rows = []
    for record in records:
        cells = [name_cell(record)] if name_cell else []
        for label, column, star, inferred, options in columns:
            raw = record.get(column, "")
            cell = fmt_value(raw, options)
            if link_cols and column in link_cols and raw:
                cell = {"text": cell, "links": [link_cols[column](p) for p in raw.split("!") if p]}
            cells.append(cell)
        rows.append({"cells": cells, "id": record.get("_id")})
    head = ([("Name", "Name", "", False)] if name_cell else []) + [c[:4] for c in columns]
    return table(head, rows)


# ---------------------------------------------------------------- shared lookups

mod_header, MODULES = blocks("modules.txt")
dark_header, DARK = blocks("dark_modules.txt")
light_header, LIGHT = blocks("light_modules.txt")
ship_header, SHIPS = blocks("capital_ships.txt")
proj_header, PROJECTILES = blocks("projectiles.txt")
GLOBALS = {r[0]: r[1] for r in read_csv("globals.txt")[1:] if len(r) >= 2}
MODULE_NAMES = {k: text(b[0]["TID"]) or humanise(k) for k, b in MODULES.items()}
SHIP_KEYS = list(SHIPS)
SKIP_SHIPS = {"TutBattleship", "TutorialSentinel"}
SHIP_NAMES = {k: text(b[0]["TID"]) or humanise(k) for k, b in SHIPS.items()}
# Several ships share one in-game name (three Hydra stages, the Blue Star Storm, Dark variants without their own text);
# the data key tells them apart.
_name_counts = {}
for _key, _name in SHIP_NAMES.items():
    if _key not in SKIP_SHIPS:
        _name_counts[_name] = _name_counts.get(_name, 0) + 1
SHIP_NAMES = {k: f"{n} ({humanise(k)})" if _name_counts.get(n, 0) > 1 and k not in SKIP_SHIPS and humanise(k).lower() != n.lower() else n
              for k, n in SHIP_NAMES.items()}
PROJECTILE_NAMES = {k: text(b[0]["TID"]) or humanise(k) for k, b in PROJECTILES.items()}
MODULE_IS_PUBLIC = {k: b[0]["Hide"] != "1" and bool(b[0]["TID"]) and any(r["UnlockPrice"] for r in b)
                    for k, b in MODULES.items()}
PROJECTILE_LAUNCHERS = {}
for _key, _rows in MODULES.items():
    if _rows[0]["WeaponFx"] in PROJECTILES:
        PROJECTILE_LAUNCHERS.setdefault(_rows[0]["WeaponFx"], []).append(_key)
SPAWNED_BY = {}
for _key, _rows in MODULES.items():
    for _col in ("SpawnedShip", "SpawnedShip_QS"):
        if _rows[0].get(_col):
            SPAWNED_BY.setdefault(SHIP_KEYS[int(_rows[0][_col])], []).append(_key)

CERBERUS_PREFIXES = ("Cerberus", "Dark", "Quantum", "Hydraling", "TutorialSentinel")


def nice(name):
    """Title case for in-game names, which the game stores in capitals; acronyms stay in capitals."""
    return re.sub(r"\b(Emp|Hp|Xp|Dps)\b", lambda m: m.group(1).upper(), name.title())


def anchor(prefix, key):
    return f"{prefix}-{key.lower()}"


def module_href(key):
    if MODULE_IS_PUBLIC.get(key):
        return f"modules.html#{anchor('mod', key)}"
    return None


def ship_href(key):
    if key in SKIP_SHIPS:
        return None
    page = "cerberus" if key.startswith(CERBERUS_PREFIXES) or key == "BlueStarBot" else "ships"
    return f"{page}.html#{anchor('ship', key)}"


# ---------------------------------------------------------------- modules page

def module_stats_panel(key, title=None, variant="plain"):
    """A sub-panel with the full stats of a module, used for hidden modules built into ships."""
    rows = MODULES[key]
    count = level_count(rows, mod_header)
    per_level, fixed, flags = split_stats(rows, mod_header, count, module_label, flag_map=MODULE_FLAGS,
                                          module_names=MODULE_NAMES)
    href = module_href(key)
    return {
        "variant": variant,
        "title": title or MODULE_NAMES[key],
        "icon": image(rows[0]["Icon"]) or image("Mod_Undiscovered_Icon"),
        "description": text(rows[0]["TID_Description"]) or text(rows[0]["TID_Description_RS"]),
        "link": {"href": href, "text": "Open module page"} if href else None,
        "levelHeader": [str(i + 1) for i in range(count)],
        "costRows": [],
        "rows": per_level,
        "fixed": fixed,
        "flags": flags,
    }


def projectile_panel(key, title=None):
    rows = PROJECTILES[key]
    count = level_count(rows, proj_header)
    per_level, fixed, flags = split_stats(rows, proj_header, count, generic_label)
    return {
        "variant": "plain",
        "title": title or f"Launched: {PROJECTILE_NAMES[key]}",
        "icon": image(rows[0]["Model"]),
        "description": "",
        "link": {"href": f"projectiles.html#{anchor('proj', key)}", "text": "Open projectile page"},
        "levelHeader": [str(i + 1) for i in range(count)],
        "costRows": [],
        "rows": per_level,
        "fixed": fixed,
        "flags": flags,
    }


def artifact_type_name(slot):
    name = text(f"TID_ARTIFACT_TYPE_{SLOT_ORDER.index(slot)}")
    return name.title() if name else f"{slot} Artifact"


def build_modules():
    q_levels = list(zip(GLOBALS["QuantumArtifactBPReqs"].split("!"), GLOBALS["QuantumUpgradeCosts"].split("!"),
                        GLOBALS["QuantumUpgradeBaseLevels"].split("!")))
    sections_by_cat = {c[0]: [] for c in CATEGORIES}

    for key, rows in MODULES.items():
        if not MODULE_IS_PUBLIC[key]:
            continue
        first = rows[0]
        count = sum(1 for r in rows if r["UnlockPrice"])
        category = first["SlotType"]
        name = MODULE_NAMES[key]
        description = text(first["TID_Description"]) or text(first["TID_Description_RS"])
        variants = []
        for column, label in (("TID_Description_RS", "Red Star"), ("TID_Description_WS", "White Star"),
                              ("TID_Description_BLS", "Blue Star"), ("TID_Description_QS", "Quantum Star"),
                              ("TID_Description_LG", "With grace period")):
            variant = text(first[column])
            if variant and variant != description:
                variants.append({"label": label, "text": variant})
        per_level, fixed, flags = split_stats(rows, mod_header, count, module_label,
                                              skip={"UnlockBlueprints", "UnlockPrice", "UnlockTime", "SlotType",
                                                    "RSLevel", "ActivationType", "AllowedStarTypes"},
                                              flag_map=MODULE_FLAGS, module_names=MODULE_NAMES)
        unlock = rows[:count]
        cost_rows = [
            cost_row("Blueprints collected", "blueprint_icon", "UnlockBlueprints", [r["UnlockBlueprints"] for r in unlock]),
            cost_row("Credits", "credits_icon", "UnlockPrice", [r["UnlockPrice"] for r in unlock]),
            cost_row("Upgrade time", "timer_img", "UnlockTime", [r["UnlockTime"] for r in unlock], fmt_duration),
        ]
        pills = [{"text": text(next(c[1] for c in CATEGORIES if c[0] == category)), "icon": image(f"Mod_Category_{category}"),
                  "color": next(c[2] for c in CATEGORIES if c[0] == category)},
                 {"strong": artifact_type_name(category), "text": f"Red Star {first['RSLevel']}+",
                  "title": "Blueprints come from researching this artifact type, from this Red Star level up"}]
        pills.append({"text": first["ActivationType"]})
        pills.append({"strong": str(count), "text": "levels"})
        for col in ("SpawnedShip", "SpawnedShip_QS"):
            if first.get(col):
                ship_key = SHIP_KEYS[int(first[col])]
                pills.append({"text": "Spawns", "strong": SHIP_NAMES[ship_key], "href": ship_href(ship_key),
                              "star": "Q" if col.endswith("QS") else ""})
        stars = [STAR_TYPE_IDS[s] for s in first["AllowedStarTypes"].split("!") if s in STAR_TYPE_IDS]

        subpanels = []
        if first["WeaponFx"] in PROJECTILES:
            subpanels.append(projectile_panel(first["WeaponFx"]))
        quantum = False
        for kind, table_rows, header in (("dark", DARK, dark_header), ("light", LIGHT, light_header)):
            q_rows = table_rows.get(key)
            if not q_rows or q_rows[0].get("EnableQuantum") != "1":
                continue
            quantum = True
            q_count = max(sum(1 for r in q_rows if any(r[c] for c in header if c not in NON_STAT)), len(q_levels))
            q_per_level, q_fixed, _ = split_stats(q_rows, header, q_count, module_label, module_names=MODULE_NAMES)
            prefix = text("TID_DARK_MODULE" if kind == "dark" else "TID_LIGHT_MODULE") or f"{kind.upper()} {{0}}"
            subpanels.append({
                "variant": kind,
                "group": "Quantum upgrades",
                "title": prefix.replace("{0}", name),
                "icon": image("star_quantum"),
                "description": text(q_rows[0]["TID_Description"]),
                "levelHeader": [f"Q{i + 1}" for i in range(len(q_levels))],
                "costRows": [
                    cost_row(f"{kind.capitalize()} blueprints collected", "blueprint_icon", "QuantumArtifactBPReqs", [q[0] for q in q_levels]),
                    cost_row("Credits", "credits_icon", "QuantumUpgradeCosts", [q[1] for q in q_levels]),
                    cost_row(f"Needs {nice(name)} level", first["Icon"], "QuantumUpgradeBaseLevels", [str(n) for n in quantum_level_needs(key)],
                             lambda v: "Any" if v == "0" else fmt_number(v)),
                ],
                "rows": q_per_level,
                "fixed": q_fixed,
                "flags": [],
            })

        sections_by_cat[category].append({
            "key": key,
            "anchor": anchor("mod", key),
            "name": name,
            "image": image(first["Icon"]) or image("Mod_Undiscovered_Icon"),
            "badge": "QUANTUM" if quantum else None,
            "pills": pills,
            "stars": stars,
            "anyStar": not stars,
            "description": description,
            "variants": variants,
            "notes": [{"label": "DARK NEBULA", "text": text(first["DNDiff"]).lstrip("• ").strip()}] if first["DNDiff"] else [],
            "flags": flags,
            "levelHeader": [str(i + 1) for i in range(count)],
            "costRows": cost_rows,
            "rows": per_level,
            "fixed": fixed,
            "totals": [
                {"icon": "blueprint_icon", "value": fmt_number(str(max([0] + [int(float(r["UnlockBlueprints"])) for r in unlock if r["UnlockBlueprints"]]))), "label": "blueprints collected"},
                {"icon": "credits_icon", "value": fmt_number(str(totals_of(r["UnlockPrice"] for r in unlock))), "label": "credits"},
                {"icon": "timer_img", "value": fmt_duration(totals_of(r["UnlockTime"] for r in unlock)), "label": "upgrade time"},
            ],
            "totalsLabel": f"To reach level {count}:",
            "subpanels": subpanels,
            "facet": "quantum" if quantum else "standard",
            "sortKey": int(first["RSLevel"] or 0),
        })

    sections = [unlock_panel(), quantum_panel(q_levels), reading_panel(True)]
    for slot, tid, color in CATEGORIES:
        entities = sorted(sections_by_cat[slot], key=lambda e: (e["sortKey"], e["name"]))
        sections.append({
            "type": "entities", "id": f"cat-{slot}", "title": text(tid) or slot.upper(), "color": color,
            "icon": image(f"Mod_Category_{slot}"),
            "sub": f"{len(entities)} modules · Blueprints from {artifact_type_name(slot)}s",
            "entities": entities,
        })
    total = sum(len(v) for v in sections_by_cat.values())
    quantum_total = sum(1 for v in sections_by_cat.values() for e in v if e["facet"] == "quantum")
    return {
        "title": "Modules",
        "lede": "Every module you can research, grouped the way the in-game blueprint screen groups them. Each module lists its blueprint, Credit and time cost per level, every stat the game data holds for it, any rocket it launches, and its Dark and Light Quantum upgrades where it has them.",
        "counters": [(total, "Modules"), (quantum_total, "Quantum"), (len(CATEGORIES), "Categories")],
        "starFilter": True,
        "facet": {"label": "Module type", "options": [["all", "All", total], ["standard", "Standard", total - quantum_total],
                                                      ["quantum", "Quantum", quantum_total]]},
        "sections": sections,
    }


def artifact_families():
    header, records = flat("artifacts.txt")
    families = {}
    for record in records:
        family = next((f for f in ARTIFACT_SPRITES if record["Name"].startswith(f)), None)
        if not family:
            continue
        entry = families.setdefault(family, {"categories": record["BlueprintTypes"].split("!"), "levels": []})
        entry["levels"].append(record)
    for entry in families.values():
        entry["levels"].sort(key=lambda r: int(r["RSLevelRequired"]))
    return families


def category_chip(slot):
    color = next(c[2] for c in CATEGORIES if c[0] == slot)
    name = text(next(c[1] for c in CATEGORIES if c[0] == slot))
    return {"text": name, "color": color, "icon": image(f"Mod_Category_{slot}"), "href": f"modules.html#cat-{slot}"}


def artifact_type_cards(href_prefix=""):
    cards = []
    for slot, _, _ in CATEGORIES:
        keys = [k for k in MODULES if MODULE_IS_PUBLIC[k] and MODULES[k][0]["SlotType"] == slot]
        levels = sorted(int(MODULES[k][0]["RSLevel"] or 0) for k in keys)
        cards.append({"image": image(f"Mod_Category_{slot}"), "title": artifact_type_name(slot), "href": f"{href_prefix}#cat-{slot}",
                      "chips": [category_chip(slot)], "note": f"{len(keys)} modules, from Red Star {levels[0]} to {levels[-1]}"})
    return cards


def unlock_panel():
    info = "\n\n".join(p for p in text("TID_MODULE_BLUEPRINTS_INFO").split("\n\n") if not p.startswith("This screen"))
    example = next(k for k in MODULES if MODULE_IS_PUBLIC[k] and MODULES[k][0]["SlotType"] == "Drone")
    locked = (text("TID_MODULE_BLUEPRINTS_LOCKED_MODULE_INFO")
              .replace("{0}", text(f"TID_ARTIFACT_TYPE_{SLOT_ORDER.index('Drone')}"))
              .replace("{1}", MODULES[example][0]["RSLevel"]))
    return {"type": "panel", "id": "unlocking", "title": "How modules are unlocked", "blocks": [
        {"kind": "p", "text": info},
        {"kind": "p", "text": f"Every artifact carries one module type and a Red Star level. Researching it yields blueprints for modules of that type, up to that level. A locked {nice(MODULE_NAMES[example])} shows: \"{locked}\""},
        {"kind": "p", "text": "Blueprints are never spent. Each module level needs a total number of blueprints collected, so the figure for the top level is all you ever need; Credits are spent on every upgrade. Dark and Light Quantum blueprints work the same way."},
        {"kind": "cards", "cards": artifact_type_cards()},
        {"kind": "note", "text": "The artifact type names come from TID_ARTIFACT_TYPE_<n> in the game text, where n is the module slot type. The older artifacts.txt table groups artifacts into Combat, Utility and Support families and has no Drone family; the game code loads it through a class named DEPRECATED_LogicArtifactData. The Artifacts page keeps that table for reference."},
    ]}


def quantum_panel(q_levels):
    quantum_modules = [k for k in MODULES if MODULE_IS_PUBLIC[k] and DARK.get(k, [{}])[0].get("EnableQuantum") == "1"]
    shorter = {}
    for k in quantum_modules:
        if len(MODULES[k]) < MAX_MODULE_LEVEL:
            shorter.setdefault(len(MODULES[k]), []).append(k)
    shorter_text = "; ".join(
        (f"{nice(MODULE_NAMES[keys[0]])} has {count} levels, so its" if len(keys) == 1
         else f"{', '.join(nice(MODULE_NAMES[k]) for k in keys[:-1])} and {nice(MODULE_NAMES[keys[-1]])} have {count} levels, so their")
        + f" Q1 to Q{GLOBALS['MaxQuantumLevel']} need {quantum_needs_text(quantum_level_needs(keys[0]))}"
        for count, keys in sorted(shorter.items()))
    return {"type": "panel", "id": "quantum", "title": "Quantum upgrades", "blocks": [
        {"kind": "p", "text": text("TID_QSTAR_INFO_DLG_ARTIFACTS_DESCR")},
        {"kind": "p", "text": text("TID_CORP_STAR_DESCR")},
        {"kind": "p", "text": f"Only Artifacts of level {GLOBALS['MinArtifactLevelForQuantum']} or higher can be Quantum boosted. A Quantum module has a Dark and a Light variant, each with {GLOBALS['MaxQuantumLevel']} levels. Every Quantum module uses the same Dark or Light blueprint and Credit requirements, and the same module level requirement counted on a {MAX_MODULE_LEVEL}-level scale:"},
        {"kind": "table", "table": table(
            [("Quantum level", ""), ("Dark or Light blueprints collected", "QuantumArtifactBPReqs"), ("Credits", "QuantumUpgradeCosts"),
             (f"Module level needed, {MAX_MODULE_LEVEL}-level module", "QuantumUpgradeBaseLevels")],
            [{"cells": [f"Q{i + 1}", fmt_number(bp), fmt_number(cr), lv]} for i, (bp, cr, lv) in enumerate(q_levels)],
            narrow=True)},
        {"kind": "p", "text": f"The game counts the module level needed as if every module had {MAX_MODULE_LEVEL} levels (MaxModuleLevel), so a module with fewer levels needs that many fewer. "
                              + (f"{shorter_text}. " if shorter else "") + "Each module's panel below shows the levels it needs."},
        {"kind": "note", "text": "The data files hold no upgrade time for Quantum levels."},
        {"kind": "links", "links": [{"href": f"#{anchor('mod', k)}", "text": MODULE_NAMES[k], "image": image(MODULES[k][0]["Icon"])}
                                    for k in quantum_modules]},
    ]}


def reading_panel(with_x10=False, with_stars=True):
    note = ("Values are shown as stored in the game files. Durations, delays and ranges carry no units in the data. "
            "Upgrade, build and research times are seconds, shown as days, hours and minutes. ")
    if with_x10:
        note += "Effect durations are stored at ten times their value and are divided back here. "
    note += ("Large round numbers are shortened (25M, 250K) only when the short form is exact; hover a cell for the full figure. "
             "A dotted underline marks a label inferred from the column name and the description; the raw column name sits under every label. "
             "Stats that never change between levels are listed under \"Same at every level\".")
    blocks_ = [{"kind": "note", "text": note}]
    if with_stars:
        blocks_.insert(0, {"kind": "legend", "items": [
            {"star": code, "text": "No star suffix in the column name: the default value." if code == "" else f"Column applies to {STARS[code]['name']}."}
            for code in STARS]})
    return {"type": "panel", "id": "reading", "title": "Reading the tables", "blocks": blocks_}


# ---------------------------------------------------------------- ships and Cerberus

SHIP_COST_COLUMNS = {"BuildCost", "DesignUpgradeCost", "DesignUpgradeTime"}


def ship_entity(key):
    rows = SHIPS[key]
    first = rows[0]
    count = level_count(rows, ship_header)
    per_level, fixed, flags = split_stats(rows, ship_header, count, generic_label,
                                          skip=SHIP_COST_COLUMNS | {"InitialModule", "FlagshipModules", "NewModuleSlots"},
                                          module_names=MODULE_NAMES)
    cost_rows = []
    if any(r["BuildCost"] not in ("", "0") for r in rows[:count]):
        cost_rows.append(cost_row("Build cost", "credits_icon", "BuildCost", [r["BuildCost"] for r in rows[:count]]))
    if any(r["DesignUpgradeCost"] not in ("", "0") for r in rows[:count]):
        cost_rows.append(cost_row("Design upgrade cost", "credits_icon", "DesignUpgradeCost", [r["DesignUpgradeCost"] for r in rows[:count]]))
        cost_rows.append(cost_row("Design upgrade time", "timer_img", "DesignUpgradeTime", [r["DesignUpgradeTime"] for r in rows[:count]], fmt_duration))
    gallery = []
    if count > 1:
        for i, row in enumerate(rows[:count]):
            found = image(row["Model"])
            if found and (not gallery or gallery[-1]["image"] != found):
                gallery.append({"image": found, "caption": f"Level {i + 1}"})
    subpanels = []
    for module_key in [m for m in first["InitialModule"].split("!") if m in MODULES]:
        subpanels.append(dict(module_stats_panel(module_key, f"Built-in: {MODULE_NAMES[module_key]}"), group="Built-in modules"))
    for module_key in [m for m in first["FlagshipModules"].split("!") if m in MODULES]:
        subpanels.append(dict(module_stats_panel(module_key, f"Flagship module: {MODULE_NAMES[module_key]}"), group="Flagship modules"))
    pills = []
    if count > 1:
        pills.append({"strong": str(count), "text": "levels"})
    if first["RequiredPlanetLevel"] not in ("", "0"):
        pills.append({"text": "Needs planet level", "strong": first["RequiredPlanetLevel"]})
    for module_key in SPAWNED_BY.get(key, []):
        pills.append({"text": "Spawned by", "strong": MODULE_NAMES[module_key], "href": module_href(module_key),
                      "icon": image(MODULES[module_key][0]["Icon"])})
    slots = [r["NewModuleSlots"] for r in rows[:count]]
    if any(slots) and count > 1:
        per_level.insert(0, {"col": "NewModuleSlots", "label": "New module slots", "star": "", "inferred": False,
                             "values": [" + ".join(s.split("!")) for s in slots]})
    return {
        "key": key,
        "anchor": anchor("ship", key),
        "name": SHIP_NAMES[key],
        "image": first_image(first["ConceptImage"], first["Model"]),
        "pills": pills,
        "description": text(first["TID_Description"]),
        "variants": [{"label": "Info screen", "text": text(first["TID_INFO_SCREEN"])}]
        if text(first["TID_INFO_SCREEN"]) and text(first["TID_INFO_SCREEN"]) != text(first["TID_Description"]) else [],
        "notes": [],
        "flags": flags,
        "gallery": gallery,
        "levelHeader": [str(i + 1) for i in range(count)],
        "costRows": cost_rows,
        "rows": per_level,
        "fixed": fixed,
        "subpanels": subpanels,
    }


def build_ships():
    player = ["Transport", "Miner", "Battleship", "CorpFlagship"]
    drones = [k for k in SHIPS if k not in player and not k.startswith(CERBERUS_PREFIXES)
              and k not in SKIP_SHIPS and k != "BlueStarBot"]
    sections = [
        {"type": "entities", "id": "player-ships", "title": "Ships", "color": "#50d8e8", "icon": image("portrait_Battleship"),
         "sub": "Built at the Shipyard, upgraded by design level", "entities": [ship_entity(k) for k in player]},
        {"type": "entities", "id": "drones", "title": "Drones and turrets", "color": "#f8a028", "icon": image("Mod_Category_Drone"),
         "sub": "Launched by modules", "entities": [ship_entity(k) for k in drones]},
        reading_panel(),
    ]
    return {
        "title": "Ships",
        "lede": "Transports, Miners, Battleships and the Corporation Flagship, plus every drone and turret a module can launch. Each entry has its build and design upgrade costs, stats per level and the modules built into it.",
        "counters": [(len(player), "Ships"), (len(drones), "Drones")],
        "starFilter": True,
        "sections": sections,
    }


def build_cerberus():
    families = [
        ("cerb-standard", "Cerberus", "#ff6b6b", lambda k: k.startswith(("Cerberus", "Hydraling"))),
        ("cerb-dark", "Dark Cerberus", "#b678ff", lambda k: k.startswith("Dark")),
        ("cerb-quantum", "Quantum Cerberus", "#6be6b0", lambda k: k.startswith("Quantum")),
    ]
    sections = []
    counts = []
    for section_id, title, color, test in families:
        keys = [k for k in SHIPS if test(k) and k not in SKIP_SHIPS]
        counts.append((len(keys), title))
        sections.append({"type": "entities", "id": section_id, "title": title, "color": color,
                         "icon": image("portrait_Sentinel"), "sub": f"{len(keys)} ships",
                         "entities": [ship_entity(k) for k in keys]})
    sections.append({"type": "entities", "id": "bots", "title": "Blue Star bots", "color": "#6ba8ff", "icon": image("portrait_Battleship"),
                     "sub": "Computer-controlled Battleships", "entities": [ship_entity("BlueStarBot")]})
    sections[:0] = [
        {"type": "panel", "id": "where", "title": "Where they appear", "blocks": [
            {"kind": "p", "text": "Each Cerberus type by star, worked out from the spawn groups each star's sectors use and the reinforcements each star sends in. RS7+ means from Red Star level 7. Enemy stats do not change with star level in the data; stronger stars use more ships, bigger ships, and the Dark or Quantum forms."},
            {"kind": "table", "table": build_enemy_presence()},
            {"kind": "note", "text": f"Ghosts start spawning at Red Star {GHOSTS_START_LEVEL} in play, even though the sector data gives them spawn weights from level 1. The Dark Red Star start is assumed to be the same."},
            {"kind": "links", "links": [{"text": t, "href": f"star-{k}.html#enemies"} for k, t, *_ in STAR_PAGE_DEFS]},
        ]},
        {"type": "panel", "id": "compare", "title": "Standard, Dark and Quantum compared", "blocks": [
            {"kind": "table", "table": roster_table((0, 1, 2))},
            {"kind": "note", "text": "Weapons come from each ship's built-in modules at the level its row sets (InitialModuleLevels). Bomber and Storm damage comes from their projectile at the matching level."},
        ]},
    ]

    header, stations = flat("cerberus_stations.txt")
    station_images = {"CerberusStation_DrkNeb": "cerberusStation_DrkNeb_lv1", "CerberusStation_DrkNeb_lv2": "cerberusStation_DrkNeb_lv2",
                      "CerberusStation_DrkNeb_lv3": "cerberusStation_DrkNeb_lv3", "CerberusStation_DNExpedition": "cerberusStation_DrkNeb_lv3"}
    for record in stations:
        record["_id"] = anchor("base", record["Name"])
    sections.append({"type": "table", "id": "bases", "title": "Cerberus bases", "color": "#ff6b6b", "icon": image("portrait_CerberusStation"),
                     "intro": text("TID_CERB_STATION_HOME_DESCR"),
                     **auto_table(header, stations, first=("DisplayLevel",),
                                  name_cell=lambda r: {"text": text(r["TID"]) or r["Name"], "image": image(station_images.get(r["Model"], "")) or image(r["ConceptImage"]), "sub": r["Name"]},
                                  link_cols={"ShipToSpawn": lambda k: {"text": SHIP_NAMES.get(k, k), "href": ship_href(k)}})})

    header, groups = flat("cerb_groups.txt")
    for record in groups:
        record["_id"] = anchor("group", record["Name"])
    sections.append({"type": "table", "id": "spawn-groups", "title": "Spawn groups", "color": "#ff6b6b", "icon": image("portrait_CerberusSwarm"),
                     "intro": "The Cerberus fleets the game places in a sector. Sector tables on the Stars page refer to these groups by name. A value like 0 / 1 lists the possible counts the game picks from.",
                     "filterable": True, "scroll": True,
                     **auto_table(header, groups, name_cell=lambda r: {"text": r["Name"]})})
    sections.append(reading_panel())
    return {
        "title": "Cerberus",
        "lede": "Every Cerberus ship in its standard, Dark and Quantum forms, with the weapons and shields built into each, plus Cerberus bases and the spawn groups the game draws fleets from.",
        "counters": counts + [(len(stations), "Bases"), (len(groups), "Spawn groups")],
        "starFilter": True,
        "sections": sections,
    }


# ---------------------------------------------------------------- buildings

BUILDING_IMAGES = {
    "Shipyard": "shipyard", "RedStarScanner": "redStarScanner", "ResearchStation": "ResearchStation",
    "TradingStation": "trade_station", "WarpLaneHub": "warpHub_activate", "WhiteStarScanner": "whiteStarScanner",
    "TimeModulator": "TimeModulator", "BlueStarScanner": "blueStarScanner", "ShipmentRelay": "shipmentRelay",
    "Stargate": "blueStarGate01", "QuantumStarGate": "portrait_qsfire",
}


def build_buildings():
    header, buildings = blocks("spacebuildings.txt")
    entities = []
    for key, rows in buildings.items():
        if key == "DO_NOT_USE":
            continue
        first = rows[0]
        count = level_count(rows, header)
        time_cols = ("ConstructionTimeHours", "ConstructionTimeMinutes", "ConstructionTimeSeconds")
        per_level, fixed, flags = split_stats(rows, header, count, generic_label,
                                              skip={"Cost", "SectorUnlockCost", "SectorUnlockTime", *time_cols})
        build_seconds = [int(r["ConstructionTimeHours"] or 0) * 3600 + int(r["ConstructionTimeMinutes"] or 0) * 60
                         + int(r["ConstructionTimeSeconds"] or 0) for r in rows[:count]]
        cost_rows = []
        if any(r["Cost"] for r in rows[:count]):
            cost_rows.append(cost_row("Cost", "credits_icon", "Cost", [r["Cost"] for r in rows[:count]]))
        if any(build_seconds):
            cost_rows.append(cost_row("Build time", "timer_img", "ConstructionTimeHours/Minutes/Seconds",
                                      [str(s) if s else "" for s in build_seconds], fmt_duration))
        if any(r["SectorUnlockCost"] for r in rows[:count]):
            cost_rows.append(cost_row("Sector unlock cost", "credits_icon", "SectorUnlockCost", [r["SectorUnlockCost"] for r in rows[:count]]))
            cost_rows.append(cost_row("Sector unlock time", "timer_img", "SectorUnlockTime", [r["SectorUnlockTime"] for r in rows[:count]], fmt_duration))
        if count == 1 and cost_rows:
            for row in cost_rows:
                if row["values"][0]:
                    fixed.insert(0, {"col": row["col"], "label": row["label"], "star": "", "inferred": False, "value": row["values"][0]})
            cost_rows = []
        pills = [{"strong": str(count), "text": "levels" if count > 1 else "level"}]
        if first["RequiredPlanetLevel"]:
            pills.append({"text": "Needs planet level", "strong": first["RequiredPlanetLevel"]})
        info = text(first["TID_INFO_SCREEN"])
        entities.append({
            "key": key, "anchor": anchor("bld", key), "name": text(first["TID"]) or humanise(key),
            "image": first_image(BUILDING_IMAGES.get(key, ""), first["ConceptImage"]),
            "pills": pills, "description": text(first["TID_Description"]),
            "variants": [{"label": "Info screen", "text": info}] if info and info != text(first["TID_Description"]) else [],
            "notes": [{"label": "UPGRADE", "text": text(first["TID_UPGRADE"])}] if text(first["TID_UPGRADE"]) else [],
            "flags": flags, "gallery": [],
            "levelHeader": [str(i + 1) for i in range(count)], "costRows": cost_rows, "rows": per_level, "fixed": fixed,
            "subpanels": [], "sortKey": int(first["UISortOrder"] or 999),
        })
    entities.sort(key=lambda e: (e["sortKey"], e["name"]))
    return {
        "title": "Buildings",
        "lede": "Every space station you can build in your home system or a Quantum Star: costs, build times and stats per level.",
        "counters": [(len(entities), "Buildings")],
        "starFilter": False,
        "sections": [{"type": "entities", "id": "buildings", "title": "Space buildings", "color": "#9fd0ff",
                      "icon": image("portrait_SpaceBuilding"), "sub": f"{len(entities)} buildings", "entities": entities},
                     reading_panel(with_stars=False)],
    }


# ---------------------------------------------------------------- planets, stars, sectors

def planet_name(key):
    return text(PLANETS.get(key, {}).get("TID", "")) or humanise(key)


_, _planet_records = flat("planets.txt")
PLANETS = {r["Name"]: r for r in _planet_records}


def build_planets():
    header, records = flat("planets.txt")
    groups = [
        ("colonisable", "Colonisable planets", lambda k: re.match(r"(desert|lava|water|terran|gas|ice)", k)),
        ("whitestar", "White Star planets", lambda k: k.startswith("whitestar")),
        ("quantum", "Quantum Star planets", lambda k: k.startswith("qs")),
        ("destroyed", "Destroyed planets", lambda k: k.startswith(("destroyed", "ds"))),
    ]
    sections = []
    for group_id, title, test in groups:
        rows = [r for r in records if test(r["Name"])]
        for r in rows:
            r["_id"] = anchor("planet", r["Name"])
        sections.append({"type": "table", "id": group_id, "title": title, "color": "#8fd3a8", "icon": image("portrait_Planet"),
                         "intro": "", **auto_table(header, rows, skip={"CorpStar"},
                                                   name_cell=lambda r: {"text": text(r["TID"]) or r["Name"], "image": image(r["ConceptImage"]), "sub": r["Name"], "description": text(r["TID_Description"])})})
    level_header, levels = flat("planet_levels.txt")
    level_rows = []
    for i, record in enumerate(levels):
        cells = [str(i + 1)]
        for column in level_header:
            value = record[column]
            cells.append(fmt_duration(value) if column == "TimeToUpgrade" and value else fmt_number(value) if value else "")
        level_rows.append({"cells": cells})
    sections.insert(1, {"type": "table", "id": "planet-levels", "title": "Planet upgrade levels", "color": "#8fd3a8",
                        "icon": image("portrait_Planet"), "scroll": True, "filterable": True,
                        "intro": "Cost, storage and income for each planet upgrade level. A planet type's modifiers in the table above scale these base values.",
                        **table([("Level", "")] + [(generic_label(c.replace(" ", ""))[0], c) for c in level_header], level_rows)})
    shipments = [r[0] for r in read_csv("planet_shipments.txt") if r]
    sections.append({"type": "table", "id": "planet-shipments", "title": "Planet shipments table", "color": "#8fd3a8",
                     "icon": image("portrait_Planet"), "scroll": True,
                     "intro": "planet_shipments.txt is a single unlabelled column of numbers: the most shipments a planet holds at each upgrade level, from level 1 (LogicPlanet.GetMaxShipmentsForPlanetLevel). A planet above the last row uses the last row, and a planet type with a ShipmentOverride uses that number at every level.",
                     **table([("Planet level", ""), ("Most shipments", "planet_shipments.txt")], [{"cells": [str(i + 1), v]} for i, v in enumerate(shipments)], narrow=True)})
    return {"title": "Planets", "lede": "Planet types with their income, storage and shipment modifiers, and the upgrade cost, storage and income of every planet level.",
            "counters": [(len(records), "Planet types"), (len(levels), "Planet levels")], "starFilter": False, "sections": sections}


# ---------------------------------------------------------------- artifacts, projectiles

def build_artifacts():
    header, records = flat("artifacts.txt")
    families = artifact_families()
    sections = [{"type": "panel", "id": "types", "title": "Artifact types", "blocks": [
        {"kind": "p", "text": "Every artifact carries one module type and a Red Star level. Researching it yields blueprints for modules of that type, up to that level. There is one artifact type per module category:"},
        {"kind": "cards", "cards": artifact_type_cards("modules.html")},
        {"kind": "p", "text": text("TID_MODULE_BLUEPRINTS_INFO").split("\n\n", 1)[-1]},
        {"kind": "note", "text": "Type names come from TID_ARTIFACT_TYPE_<n> in the game text, where n is the module slot type (LogicModuleData.ModuleSlotType in the game code). Each saved artifact records its module type, Red Star level, research time, rewards and Quantum data (LogicArtifactDescriptionSaveData)."},
    ]}]
    sections.append({"type": "panel", "id": "legacy", "title": "Legacy artifact table", "blocks": [
        {"kind": "callout", "variant": "warning", "title": "Deprecated in Dark Nebula",
         "text": "The tables below come from artifacts.txt. The game still loads it (as artifacts.csv, one of the data files the code lists) through a class named DEPRECATED_LogicArtifactData. The code uses those rows only to convert a shipment saved in the old format, which names its artifact by its row here, into today's artifact description. The file groups artifacts into three families with no Drone family. Prices, research times and rewards here may not match what the live game uses."},
    ]})
    for family, entry in families.items():
        rows = []
        for record in entry["levels"]:
            rows.append({"cells": [
                record["RSLevelRequired"], fmt_number(record["PriceInCrystals"]), fmt_duration(record["TimeToResearch"]),
                fmt_number(record["TimeToLoad"]), fmt_number(record["CRReward"]), fmt_number(record["SalvageCRReward"]),
                fmt_number(record["XP"]), fmt_number(record["InfluencePoints"]), fmt_number(record["RushCostModifier"]),
            ]})
        sections.append({"type": "table", "id": f"art-{family.lower()}", "title": f"Legacy: {family} family",
                         "color": "#c9b8ff", "icon": image(ARTIFACT_SPRITES[family]),
                         "intro": text(entry["levels"][0]["TID_Description"]) or "",
                         "chips": [category_chip(c) for c in entry["categories"]],
                         **table([("Level", "RSLevelRequired"), ("Crystal price", "PriceInCrystals"), ("Research time", "TimeToResearch"),
                                  ("Load time", "TimeToLoad"), ("Credit reward", "CRReward"), ("Salvage Credits", "SalvageCRReward"),
                                  ("XP", "XP"), ("Influence points", "InfluencePoints"), ("Rush cost modifier", "RushCostModifier")], rows)})
    quantum_rows = [{"cells": [k, fmt_value(GLOBALS[k])]} for k in GLOBALS if "Quantum" in k or k.startswith("QS")]
    sections.insert(1, {"type": "table", "id": "quantum-settings", "title": "Quantum boost settings", "color": "#6be6b0",
                     "icon": image("star_quantum"), "intro": text("TID_QSTAR_INFO_DLG_ARTIFACTS_DESCR"),
                     **table([("Setting", "globals.txt"), ("Value", "")], quantum_rows, narrow=True)})
    return {"title": "Artifacts", "lede": "The six artifact types and the module categories they unlock, the settings that govern Quantum boosts, and the legacy artifact table for reference.",
            "counters": [(len(SLOT_ORDER), "Artifact types"), (len(records) - 1, "Legacy rows")], "starFilter": False, "sections": sections}


def build_projectiles():
    entities = []
    for key, rows in PROJECTILES.items():
        count = level_count(rows, proj_header)
        per_level, fixed, flags = split_stats(rows, proj_header, count, generic_label)
        pills = [{"strong": str(count), "text": "levels" if count > 1 else "level"}]
        for module_key in PROJECTILE_LAUNCHERS.get(key, []):
            pills.append({"text": "Launched by", "strong": MODULE_NAMES[module_key], "href": module_href(module_key),
                          "icon": image(MODULES[module_key][0]["Icon"])})
        entities.append({
            "key": key, "anchor": anchor("proj", key), "name": PROJECTILE_NAMES[key],
            "image": image(rows[0]["Model"]), "pills": pills, "description": text(rows[0]["TID_Description"]),
            "variants": [], "notes": [], "flags": flags, "gallery": [],
            "levelHeader": [str(i + 1) for i in range(count)], "costRows": [], "rows": per_level, "fixed": fixed, "subpanels": [],
        })
    return {"title": "Projectiles", "lede": "Every rocket, dart and bomb in the game: speed, HP, damage and blast range per level, with the module that launches it.",
            "counters": [(len(entities), "Projectiles")], "starFilter": True,
            "sections": [{"type": "entities", "id": "projectiles", "title": "Projectiles", "color": "#ff9e7a",
                          "icon": image("AlphaRocket_DrkNeb"), "sub": f"{len(entities)} projectiles", "entities": entities},
                         reading_panel()]}


# ---------------------------------------------------------------- progression, store, settings

def build_progression():
    _, xp = flat("xp_levels.txt")
    xp_rows = [{"cells": [str(i + 1), fmt_number(r["XPRequired"])]} for i, r in enumerate(xp)]
    corp_header, corp = flat("alliance_levels.txt")
    ach_header, achievements = blocks("achievements.txt")
    entities = []
    for key, rows in achievements.items():
        first = rows[0]
        count = sum(1 for r in rows if r["UnlockAmount"])
        amounts = [r["UnlockAmount"] for r in rows[:count]]
        description = text(first["TID_Description"]).replace("{0}", " / ".join(fmt_number(a) for a in amounts))
        entities.append({
            "key": key, "anchor": anchor("ach", key), "name": text(first["TID"]) or humanise(key),
            "image": image("ic_play_games_badge_achievements_green"),
            "pills": [{"strong": str(count), "text": "tiers"}, {"text": first["UnlockType"]}] + ([{"text": "Retired"}] if first["Retired"] == "1" else []),
            "description": description, "variants": [], "notes": [], "flags": [], "gallery": [],
            "levelHeader": [f"Tier {i + 1}" for i in range(count)],
            "costRows": [],
            "rows": [
                {"col": "UnlockAmount", "label": "Target", "star": "", "inferred": False, "values": [fmt_number(a) for a in amounts]},
                {"col": "PCReward", "label": "Crystal reward", "star": "", "inferred": True, "values": [fmt_number(r["PCReward"]) for r in rows[:count]]},
                {"col": "XPReward", "label": "XP reward", "star": "", "inferred": False, "values": [fmt_number(r["XPReward"]) for r in rows[:count]]},
            ],
            "fixed": [], "subpanels": [],
        })
    dist_header, distinctions = flat("distinctions.txt")
    dist_rows = [{"cells": [{"text": text(r["TID"]) or humanise(r["Name"]), "image": image(r["Icon"]), "sub": r["Name"],
                             "description": text(r["TID_Description"])},
                            r["ListGroupName"], r["BadgeGroupName"], r["GroupPriority"], "yes" if r["ShowOnPlayerBadge"] == "1" else ""]}
                 for r in distinctions]
    return {"title": "Progression", "lede": "Player XP levels, Corporation levels, achievements with every tier's target and reward, and distinctions.",
            "counters": [(len(xp), "Player levels"), (len(corp), "Corp levels"), (len(entities), "Achievements"), (len(distinctions), "Distinctions")],
            "starFilter": False,
            "sections": [
                {"type": "table", "id": "corp-levels", "title": "Corporation levels", "color": "#c9b8ff", "icon": image("corporationLevel_icon"),
                 "intro": "", **auto_table(corp_header, corp, first=("Name",))},
                {"type": "entities", "id": "achievements", "title": "Achievements", "color": "#8fe38f", "icon": image("ic_play_games_badge_achievements_green"),
                 "sub": f"{len(entities)} achievements", "entities": entities},
                {"type": "table", "id": "distinctions", "title": "Distinctions", "color": "#ffd98a", "icon": image("Distinction_Admiral"),
                 **table([("Distinction", "TID"), ("List group", "ListGroupName"), ("Badge group", "BadgeGroupName"),
                          ("Group priority", "GroupPriority"), ("Shown on player badge", "ShowOnPlayerBadge")], dist_rows)},
                {"type": "table", "id": "xp-levels", "title": "Player XP levels", "color": "#9fd0ff", "icon": image("corpXp_icon"),
                 "intro": "XP required for each player level, as stored in xp_levels.txt.", "scroll": True, "filterable": True,
                 **table([("Level", ""), ("XP required", "XPRequired")], xp_rows, narrow=True)},
            ]}


def build_store():
    header, packs = flat("iap.txt")
    _, steam = flat("steam_prices.txt")
    steam_by_key = {r["Name"]: r for r in steam}
    currencies = [c for c in steam[0] if c != "Name"] if steam else []
    images = {"crystal_pack_1": "crystals_1", "crystal_pack_2": "crystals_2", "crystal_pack_3": "crystals_2",
              "crystal_pack_4": "crystals_2", "crystal_pack_5": "crystals_2", "credit_pack_3": "credit_pack_2"}
    rows = []
    for record in packs:
        price = steam_by_key.get(record["SteamPrice"])
        kind = ", ".join(label for col, label in (("IsMonthlySubscription", "Subscription"), ("IsHydroPack", "Hydrogen pack"),
                                                  ("IsStarterPack1", "Starter pack 1"), ("IsStarterPack2", "Starter pack 2"))
                         if record[col] == "1")
        rows.append({"cells": [
            {"text": text(record["TID"]) or record["Name"], "image": first_image(record["Model"], images.get(record["Model"], ""), "crystals_1"),
             "sub": record["Name"], "description": text(record["TID_Description"])},
            kind, fmt_number(record["PremiumCurrencyAmount"]),
            f"{record['CrystalShipmentAmount']} for {record['CrystalShipmentNumDays']} days" if record["CrystalShipmentAmount"] else "",
            fmt_value(record["CreditsFillPct"], "pct"), fmt_value(record["FuelFillPct"], "pct"),
            f"US$ {record['RefPrice']}" if record["RefPrice"] else "",
            f"US$ {int(price['USD']) / 100:.2f}" if price else "", f"NZ$ {int(price['NZD']) / 100:.2f}" if price else "",
        ]})
    steam_rows = [{"cells": [r["Name"]] + [f"{int(r[c]) / 100:,.2f}" for c in currencies]} for r in steam]
    return {"title": "Store", "lede": "Crystal packs, resource packs and subscriptions as defined in the game data, with the Steam price list for every currency.",
            "counters": [(len(packs), "Packs"), (len(currencies), "Currencies")], "starFilter": False,
            "sections": [
                {"type": "table", "id": "packs", "title": "Packs", "color": "#ffd98a", "icon": image("crystals_1"),
                 "intro": "Prices are the reference and Steam prices stored in the game files. Store prices in other shops can differ.",
                 **table([("Pack", "TID"), ("Type", ""), ("Crystals", "PremiumCurrencyAmount"), ("Crystal shipments", "CrystalShipmentAmount"),
                          ("Credits fill", "CreditsFillPct"), ("Hydrogen fill", "FuelFillPct"), ("Reference price", "RefPrice"),
                          ("Steam price (USD)", "SteamPrice"), ("Steam price (NZD)", "SteamPrice")], rows)},
                {"type": "table", "id": "steam-prices", "title": "Steam prices", "color": "#ffd98a", "icon": image("credits_icon"),
                 "intro": "steam_prices.txt stores each price in hundredths of the currency unit. Values here are divided by 100.",
                 **table([("Price tier", "Name")] + [(c, c) for c in currencies], steam_rows)},
            ]}


def build_settings():
    rows = [{"cells": [k, fmt_value(v)]} for k, v in GLOBALS.items()]
    return {"title": "Game settings", "lede": "Every global setting in globals.txt: limits, multipliers, timers and costs the game reads at start-up.",
            "counters": [(len(rows), "Settings")], "starFilter": False,
            "sections": [{"type": "table", "id": "globals", "title": "Global settings", "color": "#9aa4b8", "icon": image("Modules_icon"),
                          "intro": "Names are the raw setting names. Lists separated by \" / \" usually hold one value per level or per star type.",
                          "filterable": True, **table([("Setting", "Name"), ("Value", "Value")], rows, narrow=True)}]}


def build_home(pages):
    entries = sum(len(s.get("entities", [])) + len(s.get("rows", [])) for p in pages.values() for s in p["sections"])
    cards = []
    blurbs = {
        "modules": ("Mod_Laser_Icon", "Every researchable module, its costs, stats and Quantum upgrades"),
        "ships": ("portrait_Battleship", "Transports, Miners, Battleships, the Flagship and every drone"),
        "cerberus": ("portrait_Sentinel", "Cerberus ships, Dark and Quantum variants, bases and spawn groups"),
        "buildings": ("portrait_SpaceBuilding", "Space stations with costs, build times and stats per level"),
        "planets": ("portrait_Planet", "Planet types and every planet upgrade level"),
        "stars": ("star_red", "Star types, star system generation and sector templates"),
        "artifacts": ("Artifact_bubble", "Artifact families, research times, prices and Quantum boosts"),
        "projectiles": ("DeltaRocket_DrkNeb", "Rockets, darts and bombs with damage per level"),
        "progression": ("corporationLevel_icon", "Player XP, Corporation levels, achievements and distinctions"),
        "store": ("crystals_2", "Crystal packs, subscriptions and Steam prices"),
        "settings": ("Modules_icon", "Every global game setting"),
    }
    blurbs["stars"] = ("star_red", "How each star type works, its enemies, and loadout guides")
    blurbs["simulator"] = ("portrait_Battleship", f"Load your fleet and test loadouts against every {sim_star_titles()} level")
    blurbs["artifacts"] = ("Artifact_bubble", "The six artifact types, Quantum boosts and the legacy artifact table")
    top_level = [(key, title) for key, title, parent, hidden in PAGES if key != "index" and not parent and not hidden]
    for key, title in top_level:
        icon, note = blurbs[key]
        counters = pages[key]["counters"]
        cards.append({"image": image(icon), "title": title, "href": f"{key}.html", "note": note,
                      "chips": [{"text": f"{n} {label}"} for n, label in counters[:3]]})
    return {"title": "Dark Nebula Wiki", "home": True,
            "lede": "A reference for Hades' Star: DARK NEBULA built straight from the game's own data files: modules, ships, Cerberus, buildings, planets, stars, artifacts, projectiles, progression and more.",
            "counters": [(f"{entries:,}", "Entries"), (len(top_level), "Sections"), (GAME["version"], "Game version")],
            "starFilter": False,
            "sections": [{"type": "panel", "id": "sections", "title": "Sections", "blocks": [{"kind": "cards", "cards": cards, "large": True}]}]}


# ---------------------------------------------------------------- enemies

_, CERB_GROUP_ROWS = flat("cerb_groups.txt")
CERB_GROUPS = {g["Name"]: g for g in CERB_GROUP_ROWS}
GROUP_COLUMNS = [("NumSentinels", "Sentinel"), ("NumGuardians", "Guardian"), ("NumInterceptors", "Interceptor"),
                 ("NumColossus", "Colossus"), ("NumPhoenix", "Phoenix"), ("NumBomber", "Bomber"), ("NumStorm", "Storm"),
                 ("NumHydra", "Hydra"), ("NumCarrier", "Carrier")]
# Standard, Dark and Quantum forms; Dark and Quantum rows link back through BaseCerbShipDataIdx.
ENEMY_VARIANTS = {
    "Sentinel": ("CerberusSentinel", "DarkSentinel", "QuantumSentinel"),
    "Guardian": ("CerberusGuardian", "DarkGuardian", "QuantumGuardian"),
    "Interceptor": ("CerberusInterceptor", "DarkInterceptor", "QuantumInterceptor"),
    "Colossus": ("CerberusColossus", "DarkColossus", "QuantumColossus"),
    "Destroyer": ("CerberusDestroyer", "DarkDestroyer", "QuantumDestroyer"),
    "Phoenix": ("CerberusPhoenix", "DarkPhoenix", "QuantumPhoenix"),
    "Bomber": ("CerberusBomber", "DarkBomber", "QuantumBomber"),
    "Storm": ("CerberusStorm", "DarkStorm", "QuantumStorm"),
    "Hydra": ("CerberusHydra", "DarkHydra", "QuantumHydra"),
    "Carrier": ("CerberusCarrier", "DarkCarrier", "QuantumCarrier"),
    "Ghosts": ("CerberusGhosts", "DarkGhosts", None),
}
PLURALS = {"Sentinel": "Sentinels", "Guardian": "Guardians", "Interceptor": "Interceptors", "Colossus": "Colossus",
           "Destroyer": "Destroyers", "Phoenix": "Phoenix", "Bomber": "Bombers", "Storm": "Storms", "Hydra": "Hydras",
           "Carrier": "Carriers", "Ghosts": "Ghosts"}
_, STAR_ROWS = flat("stars.txt")
STAR_BY_NAME = {r["Name"]: r for r in STAR_ROWS}
SYS_HEADER, SYSTEMS = blocks("solar_system_gen_data.txt")
_, STATION_ROWS = flat("cerberus_stations.txt")
_, RED_SECTORS = flat("red_star_sectors.txt")
_, DARK_SECTORS = flat("dark_red_star_sectors.txt")
_, WHITE_SECTORS = flat("white_star_sectors.txt")
_, BLUE_SECTORS = flat("blue_star_sectors.txt")
_, YELLOW_SECTORS = flat("yellow_star_sectors.txt")


def count_max(value):
    return max(int(x) for x in value.split("!") if x) if value else 0


def group_mix(names):
    mix = []
    for column, label in GROUP_COLUMNS:
        n = max((count_max(CERB_GROUPS[g][column]) for g in names if g in CERB_GROUPS), default=0)
        if n:
            mix.append((label, n))
    return mix


def enemy_link(label, n=None, variant=0):
    keys = ENEMY_VARIANTS[label]
    key = keys[variant] or keys[0]
    word = label if n == 1 else PLURALS[label]
    return {"text": f"{n} {word}" if n is not None else word, "href": ship_href(key)}


def mix_cell(names, variant=0, extra=()):
    links = [enemy_link(label, n, variant) for label, n in group_mix(names)] + list(extra)
    return {"text": "", "links": links} if links else ""


def merged_level_row(rows, level):
    merged = dict(rows[0])
    if 0 < level < len(rows):
        merged.update({c: v for c, v in rows[level].items() if v})
    return merged


def weapon_summary(key, level, quantum=False):
    m = merged_level_row(MODULES[key], level)
    parts = []
    if m.get("RampDPS0"):
        parts.append(f"{fmt_number(m['RampDPS0'])} / {fmt_number(m['RampDPS1'])} / {fmt_number(m['RampDPS2'])} DPS by stage")
    elif m.get("DPS"):
        parts.append(f"{fmt_number(m['DPS'])} DPS")
    if m.get("MaxTargets") and int(m["MaxTargets"]) > 1:
        parts.append(f"{'at up to' if m.get('NumProjectiles') else 'on'} {m['MaxTargets']} targets")
    if m.get("AddDPSPerTarget"):
        parts.append(f"+{fmt_number(m['AddDPSPerTarget'])} DPS per extra target")
    if m.get("AOEDamage"):
        when = " when destroyed" if m.get("ApplyAOEDamageOnDestroy") == "1" else ""
        parts.append(f"{fmt_number(m['AOEDamage'])} area damage{when}, radius {fmt_number(m['EffectRadius'])}")
    shield = (m.get("ShieldStrengthQS") if quantum else "") or m.get("ShieldStrengthPVE")
    if shield:
        parts.append(f"{fmt_number(shield)} {'area ' if m.get('IsAreaShield') == '1' else ''}shield")
    if m.get("NumProjectiles") and m.get("WeaponFx") in PROJECTILES:
        p = merged_level_row(PROJECTILES[m["WeaponFx"]], level)
        damage = (p.get("DamageQS") if quantum else "") or p.get("DamagePvE")
        parts.append(f"{m['NumProjectiles']} × {fmt_number(damage)} damage per volley")
    name = nice(MODULE_NAMES[key])
    if m.get("IsTeleport") == "1" and "teleport" not in name.lower():
        parts.append("teleports")
    if m.get("SalvageAmountRS"):
        parts.append(f"{fmt_number(m['SalvageAmountRS'])} (SalvageAmountRS)")
    return f"{name}: {', '.join(parts)}" if parts else name


def enemy_lines(key, quantum=False):
    first = SHIPS[key][0]
    levels = first["InitialModuleLevels"].split("!") if first["InitialModuleLevels"] else []
    lines = [f"{fmt_number(first['HP'])} HP"]
    for i, module_key in enumerate(m for m in first["InitialModule"].split("!") if m):
        if module_key in MODULES:
            level = int(levels[i]) if i < len(levels) and levels[i] else 0
            lines.append(weapon_summary(module_key, level, quantum))
    if first.get("OnDestroySpawn"):
        spawn = first["OnDestroySpawn"]
        lines.append(f"Releases {first['OnDestroySpawnCount']} × {nice(SHIP_NAMES[spawn])} ({fmt_number(SHIPS[spawn][0]['HP'])} HP) when destroyed")
    if first.get("PeriodSpawnType"):
        spawn = first["PeriodSpawnType"]
        lines.append(f"Launches {first['PeriodSpawnCount']} × {nice(SHIP_NAMES[spawn])} every {first['PeriodSpawnTicks']} ticks")
    if first.get("EMPResist"):
        lines.append(f"{first['EMPResist']}% EMP resistance")
    if first.get("StealthCoverShip"):
        lines.append(f"Cannot be damaged while a {nice(SHIP_NAMES[first['StealthCoverShip']])} is in the sector")
    return lines


def enemy_sentence(key, quantum=False):
    return f"{nice(SHIP_NAMES[key])}: " + "; ".join(enemy_lines(key, quantum)) + "."


def roster_table(variants=(0, 1, 2), only=None):
    names = ["Standard", "Dark", "Quantum"]
    rows = []
    for label, keys in ENEMY_VARIANTS.items():
        if only is not None and label not in only:
            continue
        if all(keys[v] is None for v in variants):
            continue
        cells = [{"text": label, "image": image(SHIPS[keys[0]][0]["ConceptImage"]), "href": ship_href(keys[0])}]
        for v in variants:
            key = keys[v]
            cells.append({"text": "\n".join(enemy_lines(key, quantum=(v == 2))), "href": ship_href(key)} if key else "")
        rows.append({"cells": cells})
    return table([("Ship", "")] + [(names[v], "") for v in variants], rows, wrap=True)


def red_groups(level, dark=False):
    names = [n for n in CERB_GROUPS if re.fullmatch(rf"RSP{level}(_\w+)?", n) or re.fullmatch(rf"RSM\dL{level}(_\d+)?", n)]
    if level == 1:
        names.append("RS0")
    return [n for n in names if dark or CERB_GROUPS[n]["DRSOnly"] != "1"]


def red_artifact_groups(level, dark=False):
    names = [n for n in red_groups(level, dark) if n.startswith("RSP") or n == "RS0"]
    return names


def red_mining_groups(level):
    return [n for n in red_groups(level) if n.startswith("RSM")]


# Ghosts start spawning at Red Star 10 in play. The sector data carries Ghost spawn weights from level 1, so the
# weights alone do not show the start level; Dark Red Stars are assumed to follow the same rule.
GHOSTS_START_LEVEL = 10


def first_level_with(label, levels, dark=False):
    """First Red Star level in `levels` where a Cerberus type turns up in a sector group or as a reinforcement."""
    system = SYSTEMS["DarkRedStar" if dark else "RedStar"]
    sectors = DARK_SECTORS if dark else RED_SECTORS
    for level in levels:
        if label in dict(group_mix(red_groups(level, dark))):
            return level
        if label == "Interceptor" and int(system[level]["InterceptorsToSpawn"] or 0):
            return level
        if label == "Destroyer" and int(system[level]["DestroyersToSpawn"] or 0):
            return level
        if label == "Ghosts" and level >= GHOSTS_START_LEVEL and any(s["GhostsSpawnWeight"] for s in sectors if s["Name"].endswith(f"ArtifactPlanet_Lv{level}")):
            return level
    return None


def module_allowed(key, code):
    allowed = MODULES[key][0]["AllowedStarTypes"]
    return not allowed or STAR_ID_OF[code] in allowed.split("!")


STAR_ID_OF = {code: sid for sid, code in STAR_TYPE_IDS.items()}
STAR_DESC_COLUMN = {"R": "TID_Description_RS", "W": "TID_Description_WS", "B": "TID_Description_BLS", "Q": "TID_Description_QS"}


def module_star_description(key, code):
    first = MODULES[key][0]
    column = STAR_DESC_COLUMN.get(code)
    return (text(first[column]) if column else "") or text(first["TID_Description"]) or text(first["TID_Description_RS"])


def first_sentences(value, count=2):
    parts = re.split(r"(?<=[.!?])\s+", value.replace("\n", " ").strip())
    return " ".join(parts[:count])


def mlink(key):
    return {"text": nice(MODULE_NAMES[key]), "href": module_href(key) or f"modules.html#{anchor('mod', key)}"}


def build_enemy_presence():
    """Where each Cerberus type turns up, per star type, computed from spawn groups and system settings."""
    rows = []
    yellow = dict(group_mix([n for n in CERB_GROUPS if n.startswith("YS")]))
    white = dict(group_mix([n for n in CERB_GROUPS if n.startswith("WS")]))
    blue = dict(group_mix([n for n in CERB_GROUPS if n.startswith("BSR")]))
    station_ships = {s["ShipToSpawn"] for s in STATION_ROWS if s["ShipToSpawn"]}
    for label, keys in ENEMY_VARIANTS.items():
        red = first_level_with(label, range(1, 13))
        dark = first_level_with(label, range(int(GLOBALS["MinDarkRSLevel"]), 13), dark=True)
        in_yellow = label in yellow or keys[0] in station_ships
        cells = [{"text": label, "image": image(SHIPS[keys[0]][0]["ConceptImage"]), "href": ship_href(keys[0])},
                 "yes" if in_yellow else "", f"RS{red}+" if red else "", f"DRS{dark}+" if dark else "",
                 "yes" if label in white else "", "yes" if label in blue else "",
                 "variant exists" if keys[2] else ""]
        rows.append({"cells": cells})
    return table([("Ship", ""), ("Yellow", "yellow_star_sectors / cerberus_stations"), ("Red", "red_star_sectors"),
                  ("Dark Red", "dark_red_star_sectors"), ("White", "white_star_sectors"), ("Blue", "blue_star_sectors"),
                  ("Quantum", "capital_ships")], rows)


# ---------------------------------------------------------------- star pages

STAR_PAGE_DEFS = [
    # key, title, stars.txt row, solar_system_gen_data block, sector file, star code for module rules, icon
    ("yellow", "Yellow Star", "YellowStar", "Home", "yellow_star_sectors.txt", "Y", "star_yellow"),
    ("red", "Red Star", "RedStar", "RedStar", "red_star_sectors.txt", "R", "star_red"),
    ("darkred", "Dark Red Star", "DarkRedStar", "DarkRedStar", "dark_red_star_sectors.txt", "R", "star_dark"),
    ("white", "White Star", "WhiteStar", "WhiteStar", "white_star_sectors.txt", "W", "star_white"),
    ("blue", "Blue Star", "BlueStar", "BlueStar", "blue_star_sectors.txt", "B", "star_blue"),
    ("quantum", "Quantum Star", "Corp", "QuantumStar", None, "Q", "star_quantum"),
]
DERIVED_NOTE = ("These notes pair what each enemy does, from its stats, with module descriptions from the game text. "
                "They come from the game data, not from tested play, so treat them as options to try rather than proven builds.")


def bullets(*items):
    return {"kind": "bullets", "items": [i for i in items if i]}


def item(lead, body, links=()):
    return {"lead": lead, "text": body, "links": list(links)}


def system_entity(system_key, star_row):
    rows = SYSTEMS[system_key]
    count = level_count(rows, SYS_HEADER)
    per_level, fixed, flags = split_stats(rows, SYS_HEADER, count, generic_label, skip={"HydrogenSearchCost"})
    labels = [r["_label"] or ("Base" if i == 0 else str(i)) for i, r in enumerate(rows[:count])]
    cost_rows = []
    if any(r["HydrogenSearchCost"] for r in rows[:count]):
        cost_rows.append(cost_row("Hydrogen to scan", "fuel_icon", "HydrogenSearchCost", [r["HydrogenSearchCost"] for r in rows[:count]]))
    return {"key": system_key, "anchor": anchor("system", system_key), "name": "Star system settings",
            "image": image(star_row["Icon"]) or image(star_row["ConceptImage"]),
            "pills": [{"strong": str(count), "text": "levels" if count > 1 else "level"}, {"text": f"solar_system_gen_data: {system_key}"}],
            "description": "How the game generates this star system. Each column is one star level where the star has levels.",
            "variants": [], "notes": [], "flags": flags, "gallery": [], "levelHeader": labels,
            "costRows": cost_rows, "rows": per_level, "fixed": fixed, "subpanels": []}


def sector_table(file_name, title, icon):
    sector_header, sectors = flat(file_name)
    group_link = {"CerbGroup": lambda g: {"text": g, "href": f"cerberus.html#{anchor('group', g)}"}}
    for col in ("CerbGroup_VeryLow", "CerbGroup_Low", "CerbGroup_Mid", "CerbGroup_High"):
        group_link[col] = group_link["CerbGroup"]
    group_link["PlanetTypes"] = lambda p: {"text": planet_name(p), "href": f"planets.html#{anchor('planet', p)}"}
    return {"type": "table", "id": "sectors", "title": title, "color": "#f8e36b", "icon": image(icon),
            "filterable": len(sectors) > 15, "scroll": len(sectors) > 15,
            "intro": "Sector templates the game uses when it generates this star. Cerberus groups link to the Cerberus page and planet types to the Planets page.",
            **auto_table(sector_header, sectors, name_cell=lambda r: {"text": r["Name"]}, link_cols=group_link)}


def red_level_table(dark=False):
    system_key = "DarkRedStar" if dark else "RedStar"
    rows_out = []
    levels = range(int(GLOBALS["MinDarkRSLevel"]), 13) if dark else range(1, 13)
    sectors = DARK_SECTORS if dark else RED_SECTORS
    system = SYSTEMS[system_key]
    for level in levels:
        row = system[level]
        artifact_sector = next((s for s in sectors if s["Name"].endswith(f"ArtifactPlanet_Lv{level}")), {})
        rows_out.append({"cells": [
            f"{'DRS' if dark else 'RS'}{level}", row["NumPlayersWithAccess"], row["MaxBattleshipsPerPlayer"],
            fmt_number(row["HydrogenSearchCost"]), row["HexGridMaxRadius"],
            f"{artifact_sector.get('MinArtifacts', '')} to {artifact_sector.get('MaxArtifacts', '')}" if artifact_sector else "",
            row["InterceptorsToSpawn"] or "", row["DestroyersToSpawn"] or "",
            f"{fmt_number(row['MinInfluence'])} to {fmt_number(row['MaxInfluence'])}" if row["MaxInfluence"] else "",
        ] + ([row["ArtifactDRSPoints"]] if dark else [])})
    columns = [("Level", ""), ("Players", "NumPlayersWithAccess"), ("Battleships each", "MaxBattleshipsPerPlayer"),
               ("Hydrogen to scan", "HydrogenSearchCost"), ("Map radius", "HexGridMaxRadius"),
               ("Artifacts per artifact sector", "MinArtifacts / MaxArtifacts"), ("Interceptors sent in", "InterceptorsToSpawn"),
               ("Destroyers sent in", "DestroyersToSpawn"), ("Influence range", "MinInfluence / MaxInfluence")]
    if dark:
        columns.append(("DRS points", "ArtifactDRSPoints"))
    return table(columns, rows_out)


def red_enemy_table(dark=False):
    variant = 1 if dark else 0
    levels = range(int(GLOBALS["MinDarkRSLevel"]), 13) if dark else range(1, 13)
    sectors = DARK_SECTORS if dark else RED_SECTORS
    system = SYSTEMS["DarkRedStar" if dark else "RedStar"]
    rows_out = []
    for level in levels:
        row = system[level]
        extra = []
        if int(row["InterceptorsToSpawn"] or 0):
            extra.append(enemy_link("Interceptor", int(row["InterceptorsToSpawn"]), variant))
        if int(row["DestroyersToSpawn"] or 0):
            extra.append(enemy_link("Destroyer", int(row["DestroyersToSpawn"]), variant))
        ghost = next((s["GhostsSpawnWeight"] for s in sectors if s["Name"].endswith(f"ArtifactPlanet_Lv{level}")), "")
        alternatives, seen_mixes = [], set()
        for group in red_artifact_groups(level, dark):
            mix = tuple(group_mix([group]))
            if mix and mix not in seen_mixes:
                seen_mixes.add(mix)
                alternatives.append(mix_cell([group], variant))
        rows_out.append({"cells": [
            f"{'DRS' if dark else 'RS'}{level}",
            {"text": "", "links": [link for cell in alternatives if cell for link in cell["links"] + [{"text": "or"}]][:-1]} if any(alternatives) else "",
            mix_cell(red_mining_groups(level), variant),
            {"text": "", "links": extra} if extra else "",
            {"text": "", "links": [enemy_link("Ghosts", None, variant)], "description": f"Spawn weight {ghost}"} if ghost and level >= GHOSTS_START_LEVEL else "",
        ]})
    return table([("Level", ""), ("Artifact sector guards (one group per sector)", "CerbGroup"),
                  ("Mining sector guards (largest)", "CerbGroup"), ("Sent in during the star", "InterceptorsToSpawn / DestroyersToSpawn"),
                  (f"Ghosts (from level {GHOSTS_START_LEVEL})", "GhostsSpawnWeight")], rows_out, wrap=True)


def star_overview_cards():
    cards = []
    for key, title, star_name, _, _, _, icon in STAR_PAGE_DEFS:
        star = STAR_BY_NAME[star_name]
        cards.append({"image": image(icon), "title": title, "href": f"star-{key}.html",
                      "note": first_sentences(text(star["TID_Description"]) or text("TID_CORP_STAR_DESCR"), 1),
                      "chips": [{"text": "Loadouts", "href": f"loadout-{key}.html"}]})
    return cards


def guide_yellow():
    stations = [s for s in STATION_ROWS if s["Name"].startswith("HomeSystem")]
    scanner_levels = sorted({int(s["MinScannerLevel"] or 0) for s in YELLOW_SECTORS})
    only_here = [k for k in MODULES if MODULE_IS_PUBLIC[k] and MODULES[k][0]["AllowedStarTypes"] == STAR_ID_OF["Y"]]
    return [
        {"kind": "p", "text": text(STAR_BY_NAME["YellowStar"]["TID_Description"])},
        bullets(
            item("Your home", "Every Empire has its own Yellow Star. It has no lifetime, and no other players enter it."),
            item("Sectors", f"The star has {len(YELLOW_SECTORS)} sector templates. Short Range Scanner levels {scanner_levels[0]} to {scanner_levels[-1]} reveal them."),
            item("Cerberus bases", f"Bases come in {len(stations)} strengths. Each spawns Guardians every {fmt_duration(stations[0]['SpawnFleetIntervalSeconds'])}; the table below has their stats."),
            item("Only here", "These modules work only in Yellow Stars:", [mlink(k) for k in only_here]),
        ),
    ]


def enemies_yellow():
    stations = [s for s in STATION_ROWS if s["Name"].startswith("HomeSystem")]
    station_rows = [{"cells": [{"text": text(s["TID"]), "image": image("cerberusStation_DrkNeb_lv" + s["Model"][-1]) if s["Model"][-1].isdigit() else image("cerberusStation_DrkNeb_lv1")},
                               fmt_number(s["MaxHP"]), fmt_number(s["MaxShield"]), fmt_number(s["DPS"]), fmt_number(s["AttackRange"]),
                               {"text": "", "links": [{"text": f"{s['MaxShips']} {PLURALS['Guardian'] if s['MaxShips'] != '1' else 'Guardian'}", "href": ship_href(s["ShipToSpawn"])}]},
                               fmt_duration(s["SpawnFleetIntervalSeconds"]), fmt_number(s["ShieldRegenPerMinute"])]}
                    for s in stations]
    by_level = []
    for level in sorted({int(s["MinScannerLevel"] or 0) for s in YELLOW_SECTORS}):
        names = [s["CerbGroup"] for s in YELLOW_SECTORS if int(s["MinScannerLevel"] or 0) == level and s["CerbGroup"]]
        by_level.append({"cells": [str(level), str(sum(1 for s in YELLOW_SECTORS if int(s["MinScannerLevel"] or 0) == level)), mix_cell(names)]})
    return [
        {"kind": "subhead", "text": "Cerberus bases"},
        {"kind": "table", "table": table([("Base", "TID"), ("HP", "MaxHP"), ("Shield", "MaxShield"), ("DPS", "DPS"), ("Range", "AttackRange"),
                                          ("Spawns", "ShipToSpawn / MaxShips"), ("Every", "SpawnFleetIntervalSeconds"), ("Shield regen per minute", "ShieldRegenPerMinute")], station_rows)},
        {"kind": "subhead", "text": "Sector guards by scanner level"},
        {"kind": "table", "table": table([("Scanner level", "MinScannerLevel"), ("Sectors", ""), ("Largest guard counts", "CerbGroup")], by_level, wrap=True)},
        {"kind": "subhead", "text": "The ships"},
        {"kind": "table", "table": roster_table((0,), only={"Sentinel", "Guardian", "Colossus"})},
    ]


def guide_red():
    system = SYSTEMS["RedStar"]
    extender = [r["RSLESec"] for r in MODULES["RedStarExtender"] if r["RSLESec"]]
    lifetime = system[1]["Lifetime"]
    first_interceptor = first_level_with("Interceptor", range(1, 13))
    first_destroyer = first_level_with("Destroyer", range(1, 13))
    risk2 = [s for s in RED_SECTORS if s["Name"].startswith("Mine_Risk2")]
    risk0 = [s for s in RED_SECTORS if s["Name"].startswith("Mine_Risk0")]
    artifact_counts = sorted({(s["MinArtifacts"], s["MaxArtifacts"]) for s in RED_SECTORS if s["Name"].startswith("ArtifactPlanet")})
    return [
        {"kind": "p", "text": text(STAR_BY_NAME["RedStar"]["TID_Description"])},
        bullets(
            item("Time limit", f"A Red Star lasts {lifetime} seconds ({fmt_duration(lifetime)}), then goes supernova. Ships still inside are lost. The Red Star Life Extender adds {extender[0]} to {extender[-1]} seconds per use.", [mlink("RedStarExtender")]),
            item("Levels", f"Red Stars run from level 1 to 12. Scanning one costs {fmt_number(system[1]['HydrogenSearchCost'])} to {fmt_number(system[12]['HydrogenSearchCost'])} hydrogen. Higher levels allow more players and more Battleships each; the table below has every level."),
            item("Artifacts", f"Each artifact sector holds {artifact_counts[0][0]} artifacts ({artifact_counts[-1][0]} to {artifact_counts[-1][1]} at the top level). Researching them yields module blueprints."),
            item("Mining", f"Mining sectors come in three risk levels. {'None' if not any(s['CerbGroup'] for s in risk0) else 'Some'} of the Risk 0 sectors are guarded; {'every' if all(s['CerbGroup'] for s in risk2) else 'most'} Risk 2 sector is, and Risk 2 sectors hold the most asteroids."),
            item("Reinforcements", f"From level {first_interceptor} the star sends in Interceptors, and from level {first_destroyer} Destroyers as well."),
            item("Joining late", f"RSJoinInProgressWindowSec is {GLOBALS['RSJoinInProgressWindowSec']} and RSPublicLateJoin_MinStarLevel is {GLOBALS['RSPublicLateJoin_MinStarLevel']}. The names suggest players can join a public Red Star of that level or higher during its first {GLOBALS['RSJoinInProgressWindowSec']} seconds."),
        ),
        {"kind": "table", "table": red_level_table()},
    ]


def enemies_red(dark=False):
    blocks_ = [{"kind": "table", "table": red_enemy_table(dark)}]
    if dark:
        extra = [n for n in CERB_GROUPS if CERB_GROUPS[n]["DRSOnly"] == "1"]
        blocks_.append({"kind": "note", "text": "Groups marked DRSOnly appear only in Dark Red Stars: " + ", ".join(extra) + ". They are included in the table above."})
    blocks_ += [{"kind": "subhead", "text": "The ships"}, {"kind": "table", "table": roster_table((0, 1) if dark else (0,))}]
    return blocks_


def guide_darkred():
    system = SYSTEMS["DarkRedStar"]
    low = int(GLOBALS["MinDarkRSLevel"])
    points = [system[i]["ArtifactDRSPoints"] for i in range(low, 13)]
    return [
        {"kind": "p", "text": "The game reuses the Red Star description for Dark Red Stars, but the data sets them apart:"},
        bullets(
            item("Levels", f"MinDarkRSLevel is {low}, so Dark Red Stars run from level {low} to 12. Levels below {low} exist in the tables but are zeroed out."),
            item("Group size", f"Always {system[low]['NumPlayersWithAccess']} players, each with up to {system[low]['MaxBattleshipsPerPlayer']} Battleships."),
            item("Hydrogen", f"Scanning costs {fmt_number(system[low]['HydrogenSearchCost'])} to {fmt_number(system[12]['HydrogenSearchCost'])} hydrogen, the same as Red Star {low} to 12."),
            item("DRS points", f"Each level awards ArtifactDRSPoints: {', '.join(points)} for levels {low} to 12. DRSArtifactBonus is {GLOBALS['DRSArtifactBonus']}; the data does not say what that bonus applies to."),
            item("Dark Cerberus", "Every standard Cerberus ship has a Dark twin with more HP and a stronger weapon row. The table below compares them."),
            item("Reinforcements", f"{system[low]['DestroyersToSpawn']} Destroyers at every level, plus {system[low]['InterceptorsToSpawn']} Interceptors at level {low} and {system[low + 1]['InterceptorsToSpawn']} after that."),
            item("Supernova", text("TID_RED_STAR_INFO").split("\n\n")[-1]),
        ),
        {"kind": "callout", "title": "How Dark ships get in",
         "text": "The sector tables name standard groups. In a Dark Red Star the game code puts in the Dark version of each ship instead: every ship of a sector's group, and the Interceptors and Destroyers the star adds, is looked up as the Dark ship (DarkSentinel for a Sentinel, DarkDestroyer for a Destroyer, and so on). Dark ships also carry DarkRS = 1 and name their standard ship in BaseCerbShipDataIdx, which counts a destroyed Dark ship towards goals for its standard ship."},
        {"kind": "table", "table": red_level_table(dark=True)},
    ]


def guide_white():
    star = STAR_BY_NAME["WhiteStar"]
    system = SYSTEMS["WhiteStar"][0]
    total = int(system["Lifetime"]) * int(star["TimeSlowdownFactor"])
    wins = GLOBALS["WSDistinctionWins"].split("!")
    return [
        {"kind": "p", "text": text(star["TID_Description"])},
        {"kind": "p", "text": text("TID_BLD_WHITESTAR_SCANNER_DESCR")},
        bullets(
            item("Corporation vs Corporation", f"Two Corporations fight over the star. SecurityRating is {star['SecurityRating']} (Yellow and Red Stars are 0, Blue Stars 2)."),
            item("Timing", f"Preparation takes {star['PreparationTimeHours']} hours (PreparationTimeHours). The star then lasts {system['Lifetime']} game seconds at a TimeSlowdownFactor of {star['TimeSlowdownFactor']}: {fmt_number(total)} seconds, or {fmt_duration(total)}."),
            item("Fleet", f"Each player brings {GLOBALS['WSMaxBSPerPlayer']} Battleship and {GLOBALS['WSMaxOtherPerPlayer']} other ship (WSMaxBSPerPlayer, WSMaxOtherPerPlayer). A destroyed ship cannot return for {fmt_duration(GLOBALS['WSLostShipTimeCooldown'])} (WSLostShipTimeCooldown)."),
            item("Slower time", "Time in a White Star runs slower, which is likely why many modules carry separate White Star values for delays, durations and ranges."),
            item("Relics", "White Stars are the only source of Relics. Relic Drone and Dispatch are built around them, Rush speeds up a Transport carrying them, and Cargo Repair uses one per activation.",
                 [mlink(k) for k in ("RelicDrone", "Dispatch", "Rush", "RemoteRepair")]),
            item("Distinctions", f"Winning {', '.join(wins[:-1])} or {wins[-1]} seasons earns a White Star distinction (WSDistinctionWins)."),
        ),
    ]


def enemies_white():
    rows = []
    for s in WHITE_SECTORS:
        names = [n for n in CERB_GROUPS if s["CerbGroup"] and n.startswith(s["CerbGroup"])]
        rows.append({"cells": [s["Name"], fmt_number(s["HydrogenPerDay"]), f"{s['AsteroidsMin']} to {s['AsteroidsMax']}", mix_cell(names) or "None"]})
    return [{"kind": "table", "table": table([("Sector", "Name"), ("Hydrogen per day", "HydrogenPerDay"), ("Asteroids", "AsteroidsMin / AsteroidsMax"),
                                             ("Largest guard counts", "CerbGroup")], rows, wrap=True)},
            {"kind": "note", "text": "The opposing Corporation is the main threat. Cerberus guards hold the sectors above."},
            {"kind": "subhead", "text": "The ships"},
            {"kind": "table", "table": roster_table((0,), only={label for label, _ in group_mix([n for n in CERB_GROUPS if n.startswith("WS")])})}]


def guide_blue():
    star = STAR_BY_NAME["BlueStar"]
    system = SYSTEMS["BlueStar"][0]
    ends = system["CycleEndTimes"].split("!")
    sizes = system["CycleEndCollapseAreaSize"].split("!")
    shrink = ", ".join(f"{fmt_number(size)} at {end} seconds" for end, size in zip(ends, sizes))
    places = lambda key: " / ".join(GLOBALS[key].split("!"))
    trade_or_mining = [k for k in MODULES if MODULE_IS_PUBLIC[k] and MODULES[k][0]["SlotType"] in ("Trade", "Mining") and module_allowed(k, "B")]
    return [
        {"kind": "p", "text": text(star["TID_Description"])},
        bullets(
            item("Free for all", f"{system['NumPlayersWithAccess']} players, each with up to {system['MaxBattleshipsPerPlayer']} Battleships. Joining costs {fmt_number(system['HydrogenSearchCost'])} hydrogen. SecurityRating is {star['SecurityRating']}."),
            item("Shrinking map", f"The star lasts {system['Lifetime']} seconds. The playable area starts at {fmt_number(system['InitialCollapseAreaSize'])} and shrinks to {shrink}. The star's own sector does {system['StarSectorDPS']} damage per second."),
            item("Battleships only", "No Transport or Mining module lists Blue Stars as allowed, so only Battleships take part." if not trade_or_mining else "Some Transport and Mining modules also work here."),
            item("Rewards by place", f"Credits {places('BlueStar_CreditPctPerPos')} percent, hydrogen {places('BlueStar_HydroPctPerPos')} percent and fragments {places('BlueStar_Fragments')} for first to fifth place."),
            item("Limits", f"{GLOBALS['BlueStar_RankedMatchesPerDay']} ranked matches per day. Hydrogen winnings are capped at {GLOBALS['BlueStar_MaxHydroPerDayPct']}% of storage or {fmt_number(GLOBALS['BlueStar_MaxHydroPerDayAbsolute'])} per day. BlueStar_CRRewardWinLimit is {GLOBALS['BlueStar_CRRewardWinLimit']} per {fmt_duration(GLOBALS['BlueStar_CRRewardWinLimitPeriod'])}, which suggests one Credit-paying win per day."),
            item("Bots", "Blue Stars include computer-controlled Battleships.", [{"text": nice(SHIP_NAMES["BlueStarBot"]), "href": ship_href("BlueStarBot")}]),
        ),
    ]


def enemies_blue():
    tiers = ("CerbGroup_VeryLow", "CerbGroup_Low", "CerbGroup_Mid", "CerbGroup_High")
    rows = [{"cells": [s["Name"], f"{s['AsteroidsMin']} to {s['AsteroidsMax']}"] + [mix_cell([s[t]]) if s[t] else "" for t in tiers]} for s in BLUE_SECTORS]
    return [{"kind": "table", "table": table([("Sector", "Name"), ("Asteroids", "AsteroidsMin / AsteroidsMax"), ("Very low", tiers[0]), ("Low", tiers[1]),
                                             ("Mid", tiers[2]), ("High", tiers[3])], rows, wrap=True)},
            {"kind": "note", "text": "Each sector picks a guard group by difficulty tier. Empty cells mean that tier's group holds no ships. Blue Stars also have their own Storm variant:"},
            {"kind": "links", "links": [{"text": nice(SHIP_NAMES["CerberusStormBLS"]) + " (Blue Star)", "href": ship_href("CerberusStormBLS")},
                                        {"text": nice(SHIP_NAMES["BlueStarBot"]) + " (bot)", "href": ship_href("BlueStarBot")}]},
            {"kind": "subhead", "text": "The ships"},
            {"kind": "table", "table": roster_table((0,), only={label for label, _ in group_mix([n for n in CERB_GROUPS if n.startswith("BSR")])})}]


def guide_quantum():
    system = SYSTEMS["QuantumStar"]
    waves = [r["CerbWaveSec"] for r in system if r["CerbWaveSec"]]
    darkness = [fmt_duration(r["DarknessSec"]) for r in system if r["DarknessSec"]]
    return [
        {"kind": "p", "text": text("TID_CORP_STAR_DESCR")},
        {"kind": "p", "text": text("TID_SCAN_QS_PROMPT")},
        bullets(
            item("Getting in", text("TID_JUMP_SHIPS_QS_INFO").replace("\n\n", " ")),
            item("Flare-ups", text("TID_QSTAR_INFO_DLG_NEXT_FLAREUP_DESCR").replace("\n\n", " ")),
            item("Quantum Bases", text("TID_QSTAR_INFO_DLG_CERB_BASES_DESCR") + " " + text("TID_QUANTUM_BASE_VULNERABLE_STAT_DESCR")),
            item("Quantum boosts", f"{text('TID_QSTAR_INFO_DLG_ARTIFACTS_DESCR')} Only Artifacts of level {GLOBALS['MinArtifactLevelForQuantum']} or higher qualify.", [{"text": "Quantum upgrades", "href": "modules.html#quantum"}]),
            item("Ice Planet", f"{text('TID_QSTAR_INFO_DLG_ICE_PLANET_DESCR').replace(chr(10) + chr(10), ' ')} The number of bases needed is {GLOBALS['QSIcePlanetBasesReq']} (QSIcePlanetBasesReq)."),
        ),
        {"kind": "callout", "variant": "inferred", "title": "Three unlabelled phases",
         "text": f"The Quantum Star system has three unlabelled rows. Cerberus waves come every {', '.join(waves)} seconds, and DarknessSec is {', '.join(darkness)}. These read as the gaps between flare-ups at three stages of the star's life, but the data does not label them."},
    ]


def enemies_quantum():
    bases = [s for s in STATION_ROWS if s["Name"].startswith("DN_")]
    rows = [{"cells": [s["DisplayLevel"], fmt_number(s["MaxHP"]), fmt_number(s["MaxShield"]), fmt_number(s["DPS"]), s["NumCustomWeapons"],
                       fmt_number(s["AttackRange"]), fmt_number(s["ShieldRegenPerMinute"]), fmt_number(s["AwardXP"])]} for s in bases]
    return [{"kind": "subhead", "text": text("TID_CERB_STATION_DN").title() + "s"},
            {"kind": "table", "table": table([("Level", "DisplayLevel"), ("HP", "MaxHP"), ("Shield", "MaxShield"), ("DPS", "DPS"), ("Weapons", "NumCustomWeapons"),
                                             ("Range", "AttackRange"), ("Shield regen per minute", "ShieldRegenPerMinute"), ("XP", "AwardXP")], rows)},
            {"kind": "note", "text": "The data gives every Quantum ship's stats but not which ships make up each wave; that is likely set in the game code."},
            {"kind": "subhead", "text": "The ships"},
            {"kind": "table", "table": roster_table((0, 2))}]


STAR_GUIDES = {"yellow": (guide_yellow, enemies_yellow), "red": (guide_red, enemies_red), "darkred": (guide_darkred, lambda: enemies_red(True)),
               "white": (guide_white, enemies_white), "blue": (guide_blue, enemies_blue), "quantum": (guide_quantum, enemies_quantum)}


def star_counters(key, star, system_key):
    system = SYSTEMS[system_key]
    lifetime = int(system[-1]["Lifetime"] or 0) * int(star["TimeSlowdownFactor"] or 1)
    players = sorted({int(r["NumPlayersWithAccess"]) for r in system[1:] or system if r["NumPlayersWithAccess"] not in ("", "0")})
    counters_ = [(fmt_duration(lifetime) if lifetime else "Permanent", "Lasts")]
    if players:
        counters_.append((f"{players[0]} to {players[-1]}" if len(players) > 1 else str(players[0]), "Players"))
    if key == "red":
        counters_.append(("1 to 12", "Levels"))
    if key == "darkred":
        counters_.append((f"{GLOBALS['MinDarkRSLevel']} to 12", "Levels"))
    counters_.append((star["SecurityRating"] or "0", "Security rating"))
    return counters_


def build_star_page(definition):
    key, title, star_name, system_key, sector_file, code, icon = definition
    star = STAR_BY_NAME[star_name]
    guide, enemies = STAR_GUIDES[key]
    sections = [
        {"type": "panel", "id": "how-it-works", "title": "How it works", "blocks": guide()},
        {"type": "panel", "id": "enemies", "title": "Enemies here", "blocks": enemies()},
        {"type": "panel", "id": "loadouts", "title": "Loadouts", "blocks": [
            {"kind": "cards", "cards": [{"image": image(icon), "title": f"{title} loadouts", "href": f"loadout-{key}.html",
                                         "note": "Which ships you can bring, the modules that work here, and threats with counters from the data."}]}]},
        {"type": "entities", "id": "system", "title": "Star system settings", "color": "#f8e36b", "icon": image(icon),
         "sub": "solar_system_gen_data.txt", "entities": [system_entity(system_key, star)]},
    ]
    if sector_file:
        sections.append(sector_table(sector_file, f"{title} sectors", icon))
    sections.append(reading_panel(with_stars=False))
    return {"title": title, "parent": "stars", "icon": image(icon),
            "lede": first_sentences(text(star["TID_Description"]) or text("TID_CORP_STAR_DESCR"), 2),
            "counters": star_counters(key, star, system_key),
            "starFilter": False, "sections": sections}


# ---------------------------------------------------------------- loadout pages

def slot_table():
    names = {slot: text(tid).title() for slot, tid, _ in CATEGORIES}
    rows = []
    for ship in ("Transport", "Miner", "Battleship"):
        counts, cells = {}, [{"text": nice(SHIP_NAMES[ship]), "image": image(SHIPS[ship][0]["ConceptImage"]), "href": ship_href(ship)}]
        for row in SHIPS[ship][:level_count(SHIPS[ship], ship_header)]:
            for slot in filter(None, row["NewModuleSlots"].split("!")):
                counts[slot] = counts.get(slot, 0) + 1
            cells.append(", ".join(f"{counts[s]} {names[s]}" for s in SLOT_ORDER if s in counts))
        rows.append({"cells": cells})
    levels = max(len(r["cells"]) for r in rows) - 1
    return table([("Ship", "NewModuleSlots")] + [(f"Level {i + 1}", "") for i in range(levels)], rows, wrap=True)


def module_table_for(code, slots):
    keys = [k for k in MODULES if MODULE_IS_PUBLIC[k] and MODULES[k][0]["SlotType"] in slots and module_allowed(k, code)]
    keys.sort(key=lambda k: (SLOT_ORDER.index(MODULES[k][0]["SlotType"]), int(MODULES[k][0]["RSLevel"] or 0)))
    names = {slot: text(tid).title() for slot, tid, _ in CATEGORIES}
    rows = [{"cells": [{"text": nice(MODULE_NAMES[k]), "image": image(MODULES[k][0]["Icon"]), "href": module_href(k)},
                       names[MODULES[k][0]["SlotType"]], f"Red Star {MODULES[k][0]['RSLevel']}+",
                       first_sentences(module_star_description(k, code), 2)]} for k in keys]
    return table([("Module", "Name"), ("Category", "SlotType"), ("Unlocks from", "RSLevel"), ("What it does here", "TID_Description")], rows, wrap=True), len(keys)


def counters(entries):
    """entries: (ship key or None, lead, situation, options text, module keys)."""
    items = []
    for ship, lead, situation, options, module_keys in entries:
        facts = enemy_sentence(ship, quantum=ship.startswith("Quantum")) if ship else ""
        body = " ".join(part for part in (situation, facts, options) if part)
        items.append(item(lead, body, [mlink(k) for k in module_keys]))
    return bullets(*items)


def counters_red(dark=False):
    variant = 1 if dark else 0
    levels = range(int(GLOBALS["MinDarkRSLevel"]), 13) if dark else range(1, 13)
    prefix = "Dark Red Star" if dark else "Red Star"

    def seen(label):
        level = first_level_with(label, levels, dark)
        return f"Appears from {prefix} {level}." if level else ""

    def key(label):
        return ENEMY_VARIANTS[label][variant]

    return counters([
        (key("Destroyer"), "Destroyers", seen("Destroyer"), "Blast Shield reduces incoming area damage by its remaining strength, Area Shield absorbs damage for other friendly ships in its area, and Alpha Shield blocks all damage while active.", ["BlastShield", "AreaShield", "AlphaShield"]),
        (key("Bomber"), "Bombers", seen("Bomber"), "EMP disables rockets, Barrier stops most rocket types moving inside its field, and Mirror Shield and Suspend act on enemy projectiles.", ["EMP", "Barrier", "MirrorShield", "Suspend"]),
        (key("Storm"), "Storms", seen("Storm"), "Storm darts are projectiles, so the options for Bomber rockets apply.", ["EMP", "MirrorShield", "Suspend"]),
        (key("Phoenix"), "Phoenix", seen("Phoenix"), "Weapons that hit several targets, and area damage, deal with the ships it releases.", ["MassBattery", "DualLaser", "Pulse", "DeltaRocket"]),
        (key("Hydra"), "Hydra", seen("Hydra"), "Its EMP resistance makes EMP a weak choice. Barrage does more damage while other enemies share the sector, which suits a Hydra that keeps splitting.", ["Barrage", "MassBattery"]),
        (key("Carrier"), "Carrier", seen("Carrier"), "", []),
        (key("Ghosts"), "Ghosts", seen("Ghosts"), "Mass Battery hits several targets at once, and Pulse damages every enemy around the ship.", ["MassBattery", "Pulse"]),
        (None, "Supernova", "Ships still inside when the star ends are lost.", "The Red Star Life Extender on a Transport adds time; Stealth stops a Transport being targeted directly but not area damage.", ["RedStarExtender", "Stealth"]),
        (None, "Support from other ships", "", "Cargo Repair lets a Transport heal a Battleship, and Artifact Boost lets a Miner add a research bonus to this star's artifacts.", ["RemoteRepair", "ArtifactBoost"]),
    ])


def counters_white():
    ws_types = {label for label, _ in group_mix([n for n in CERB_GROUPS if n.startswith("WS")])}
    entries = [(None, "The other Corporation", "Its Battleships are the main threat.", "Module tables list PvP and White Star values on separate rows; use the row filter on the Modules page to show only those.", [])]
    for label, options, keys in (("Bomber", "EMP disables rockets and Barrier stops most rocket types moving inside its field.", ["EMP", "Barrier"]),
                                 ("Phoenix", "Weapons that hit several targets deal with the ships it releases.", ["MassBattery", "DualLaser"]),
                                 ("Interceptor", "Fast, and fires at several targets at once.", [])):
        if label in ws_types:
            entries.append((ENEMY_VARIANTS[label][0], f"Cerberus {PLURALS[label]}", "Guards some White Star sectors.", options, keys))
    entries += [
        (None, "One Battleship", f"Each player brings {GLOBALS['WSMaxBSPerPlayer']} Battleship and {GLOBALS['WSMaxOtherPerPlayer']} other ship, so a single Battleship carries every combat slot.", "The second ship is a Transport for Relics or a Miner for hydrogen.", []),
        (None, "Relics", "", "Relic Drone collects Relics on its own, Dispatch teleports a Transport to the planet with the most Relics, and Rush speeds up a Transport carrying them.", ["RelicDrone", "Dispatch", "Rush"]),
        (None, "Hydrogen", "", "Hydrogen Replicator adds a bonus to delivered hydrogen, and Hydrogen Upload sends collected hydrogen to the nearest planet from anywhere in the star.", ["HydroReplicator", "HydrogenUpload", "Genesis"]),
    ]
    return counters(entries)


def counters_blue():
    system = SYSTEMS["BlueStar"][0]
    return counters([
        (None, "Other players", f"Up to {int(system['NumPlayersWithAccess']) - 1} opponents, each with up to {system['MaxBattleshipsPerPlayer']} Battleships.", "Module tables list Blue Star values on separate rows.", []),
        (None, "Shrinking map", f"The playable area closes in over {system['Lifetime']} seconds and the star's own sector does {system['StarSectorDPS']} damage per second.", "Teleport, Leap and Impulse Shield move the Battleship. Motion Shield only works while the Battleship is moving.", ["Teleport", "Leap", "ImpulseShield", "MotionShield"]),
        (None, "Fighting alone", module_star_description("Solitude", "B"), "", ["Solitude"]),
        (None, "Light Cerberus", "Sector guard groups hold at most two of any ship.", "", []),
    ])


def counters_yellow():
    stations = [s for s in STATION_ROWS if s["Name"].startswith("HomeSystem")]
    strongest = stations[-1]
    return counters([
        (None, "Cerberus bases", f"The strongest base has {fmt_number(strongest['MaxHP'])} HP and as much shield, does {strongest['DPS']} DPS at range {fmt_number(strongest['AttackRange'])}, and spawns {strongest['MaxShips']} Guardians every {fmt_duration(strongest['SpawnFleetIntervalSeconds'])}.", "Ships lost to Cerberus in a Yellow Star return to a colonised planet.", []),
        (ENEMY_VARIANTS["Guardian"][0], "Guardians", "Bases spawn them.", "", []),
        (None, "Trade", "", "Shipment Computer, Shipment Drone and Trade Burst work only in Yellow Stars.", ["ShipmentComputer", "ShipmentDrone", "TradeBurst"]),
        (None, "Mining", "", "Genesis creates new asteroid fields, Hydrogen Replicator adds a delivery bonus, and Mining Boost and Mass Mining speed up collection.", ["Genesis", "HydroReplicator", "MiningBoost", "MassMining"]),
    ])


def counters_quantum():
    regen = MODULES["PassiveShield"][0]
    multi = [k for k in MODULES if MODULE_IS_PUBLIC[k] and MODULES[k][0].get("QSMultiUse") == "1"]
    return counters([
        ("QuantumSentinel", "Quantum Sentinels", text("TID_SHIP_CERB_QUANTUM_SENTINEL_DESCR"), "Destroying the Quantum Guardians first makes the Sentinels vulnerable.", []),
        ("QuantumGuardian", "Quantum Guardians", "", "", []),
        ("QuantumPhoenix", "Quantum Phoenix", "Its shield is stronger in Quantum Stars.", "", []),
        ("QuantumBomber", "Quantum Bombers", "", "EMP disables rockets and Barrier stops most rocket types moving inside its field.", ["EMP", "Barrier"]),
        (None, "Shields recover slowly", f"Passive Shield waits {regen['ShieldRegenDelay_QS']} before regenerating here, against {regen['ShieldRegenDelay']} elsewhere (ShieldRegenDelay_QS).", "", ["PassiveShield"]),
        (None, "Reusing modules", "Ships pay extra hydrogen to reuse most activated modules in a Quantum Star. These modules are marked for multiple use:", "", multi),
        (None, "Cargo Repair", module_star_description("RemoteRepair", "Q"), "", ["RemoteRepair"]),
        (None, "Hydrogen Upload", module_star_description("HydrogenUpload", "Q"), "", ["HydrogenUpload"]),
    ])


def fleet_rules(key):
    if key == "yellow":
        return bullets(item("Your whole fleet", "Every ship you own operates in your Yellow Star. Combat is with Cerberus only."))
    if key in ("red", "darkred"):
        system = SYSTEMS["DarkRedStar" if key == "darkred" else "RedStar"]
        low = int(GLOBALS["MinDarkRSLevel"]) if key == "darkred" else 1
        return bullets(item("Battleships", f"{system[low]['MaxBattleshipsPerPlayer']} to {system[12]['MaxBattleshipsPerPlayer']} Battleships per player, depending on level (MaxBattleshipsPerPlayer)."),
                       item("Other ships", "Transports carry artifacts out; Miners collect hydrogen. Both can carry support modules for the Battleships."))
    if key == "white":
        return bullets(item("One of each", f"{GLOBALS['WSMaxBSPerPlayer']} Battleship and {GLOBALS['WSMaxOtherPerPlayer']} other ship per player (WSMaxBSPerPlayer, WSMaxOtherPerPlayer)."))
    if key == "blue":
        system = SYSTEMS["BlueStar"][0]
        return bullets(item("Battleships", f"Up to {system['MaxBattleshipsPerPlayer']} Battleships per player. No Transport or Mining module lists Blue Stars as allowed."))
    return bullets(item("One of each type", first_sentences(text("TID_JUMP_SHIPS_QS_INFO").split("\n\n")[0], 2)),
                   item("Roles", text("TID_JUMP_SHIPS_QS_INFO").split("\n\n")[1] if "\n\n" in text("TID_JUMP_SHIPS_QS_INFO") else ""))


LOADOUT_COUNTERS = {"yellow": counters_yellow, "red": counters_red, "darkred": lambda: counters_red(True),
                    "white": counters_white, "blue": counters_blue, "quantum": counters_quantum}


def build_loadout_page(definition):
    key, title, star_name, system_key, sector_file, code, icon = definition
    sections = [{"type": "panel", "id": "fleet", "title": "Fleet rules", "blocks": [
        fleet_rules(key),
        {"kind": "links", "links": [{"text": f"How {title}s work", "href": f"star-{key}.html"}, {"text": "Enemies here", "href": f"star-{key}.html#enemies"}]},
    ]}]
    sections += strategy_sections(key, code)
    sections.append({"type": "table", "id": "slots", "title": "Module slots by ship level", "color": "#9fd0ff", "icon": image("Modules_icon"),
                     "intro": "Total slots of each kind a ship has at each design level (NewModuleSlots, added up level by level). The same in every star.",
                     **slot_table()})
    if key == "darkred":
        sections.append({"type": "panel", "id": "module-rules", "title": "Module rules", "blocks": [
            {"kind": "callout", "title": "Red Star rules",
             "text": "The game code counts a Dark Red Star as a Red Star (star type 1), and AllowedStarTypes has no separate id for Dark Red Stars, so the module lists below are the Red Star ones."}]})
    total_modules = 0
    for section_id, label, slots, ship in (("battleship", "Battleship modules", ("Weapon", "Shield", "Support", "Drone"), "Battleship"),
                                           ("transport", "Transport modules", ("Trade",), "Transport"),
                                           ("miner", "Miner modules", ("Mining",), "Miner")):
        module_table, count = module_table_for(code, slots)
        if not count:
            continue
        total_modules += count
        sections.append({"type": "table", "id": section_id, "title": label, "color": "#c9b8ff", "icon": image(SHIPS[ship][0]["ConceptImage"]),
                         "intro": f"{count} modules that work in {title}s. \"What it does here\" uses the {title} description where the game has one.",
                         **module_table})
    sections.append({"type": "panel", "id": "counters", "title": "Threats and counters", "blocks": [
        {"kind": "callout", "variant": "inferred", "title": "Derived from the data", "text": DERIVED_NOTE},
        LOADOUT_COUNTERS[key](),
    ]})
    return {"title": f"{title} loadouts", "parent": "stars", "icon": image(icon),
            "lede": f"What you can bring into a {title}, the modules that work there, and the threats you will face, with counters drawn from the game data.",
            "counters": [(total_modules, "Modules allowed")], "starFilter": False, "sections": sections}


def build_stars():
    unreleased = [r for r in STAR_ROWS if text(r["TID"]) in ("", "TID_TODO") or r["TID"] == text(r["TID"])]
    return {"title": "Stars", "lede": "Every star type, how it works, the enemies in it and the loadouts that suit it.",
            "counters": [(len(STAR_PAGE_DEFS), "Star types"), (len(STAR_PAGE_DEFS), "Loadout guides")], "starFilter": False,
            "sections": [
                {"type": "panel", "id": "star-types", "title": "Star types", "blocks": [{"kind": "cards", "cards": star_overview_cards(), "large": True}]},
                {"type": "panel", "id": "compare", "title": "At a glance", "blocks": [{"kind": "table", "table": star_compare_table()}]},
                {"type": "panel", "id": "unreleased", "title": "Unused and unfinished stars", "blocks": [
                    {"kind": "p", "text": "stars.txt also lists these entries. Their names and descriptions are placeholders (TID_TODO) or missing from the English text:"},
                    {"kind": "table", "table": table([("Entry", "Name"), ("Name text", "TID"), ("Generation settings", "solar_system_gen_data")],
                                                     [{"cells": [r["Name"], text(r["TID"]) or r["TID"], "yes" if r["Name"] in SYSTEMS else ""]} for r in unreleased])},
                    {"kind": "note", "text": "OrangeStar has generation settings and its own scanner building, so it may be an unreleased mode. RedStarLarge reuses the Red Star description."},
                ]},
            ]}


def star_compare_table():
    rows = []
    for key, title, star_name, system_key, _, _, icon in STAR_PAGE_DEFS:
        star = STAR_BY_NAME[star_name]
        system = SYSTEMS[system_key]
        top = system[-1]
        lifetime = int(top["Lifetime"] or 0) * int(star["TimeSlowdownFactor"] or 1)
        players = sorted({r["NumPlayersWithAccess"] for r in system if r["NumPlayersWithAccess"] not in ("", "0")}, key=int)
        rows.append({"cells": [{"text": title, "image": image(icon), "href": f"star-{key}.html"}, star["SecurityRating"] or "",
                               fmt_duration(lifetime) if lifetime else "Permanent",
                               " to ".join([players[0], players[-1]]) if len(players) > 1 else (players[0] if players else ""),
                               top["MaxBattleshipsPerPlayer"] or "", {"text": "Loadouts", "href": f"loadout-{key}.html"}]})
    return table([("Star", ""), ("Security rating", "SecurityRating"), ("Lasts", "Lifetime × TimeSlowdownFactor"),
                  ("Players", "NumPlayersWithAccess"), ("Battleships each (top level)", "MaxBattleshipsPerPlayer"), ("", "")], rows)


# ---------------------------------------------------------------- strategy model
#
# A small, explicit model of combat built only from game data. It ranks options; it does not reproduce the
# game's simulation.

WEAPON_KEYS = ["Battery", "Laser", "MassBattery", "DualLaser", "Barrage", "DartLauncher", "ChainRay", "PlayerRocketLauncher", "Pulse"]
STAR_MODE = {"Y": "pve", "R": "pve", "W": "pvp", "B": "pvp", "Q": "qs"}
STAT_SUFFIXES = {"W": ("_WS", "WS"), "B": ("_BS", "BS", "_BLS", "BLS"), "Q": ("_QS", "QS")}


def max_level(key):
    return sum(1 for r in MODULES[key] if r["UnlockPrice"]) or len(MODULES[key])


def level_value(rows, column, level):
    index = level - 1
    if index < len(rows) and rows[index].get(column, ""):
        return rows[index][column]
    if rows[0].get(column, "") and not any(r.get(column, "") for r in rows[1:]):
        return rows[0][column]
    return ""


def num(value):
    return float(value) if value not in ("", None) else None


def stat(key, column, level, star):
    """A module stat for one star: the star-specific column where it exists, else the default column."""
    rows = MODULES[key]
    for suffix in STAT_SUFFIXES.get(star, ()):
        value = level_value(rows, column + suffix, level)
        if value != "":
            return num(value)
    return num(level_value(rows, column, level))


def mode_stat(key, columns, level, star):
    """Columns given as {"pve": ..., "pvp": ..., "qs": ...}; Quantum falls back to PvE."""
    mode = STAR_MODE[star]
    for column in (columns.get(mode), columns.get("pve")):
        if column:
            value = num(level_value(MODULES[key], column, level))
            if value is not None:
                return value
    return None


def ramp_stats(key, level, star):
    suffix = {"W": "_WS", "B": "_BLS"}.get(star, "")
    stages = [num(level_value(MODULES[key], f"RampDPS{suffix}{i}", level)) or num(level_value(MODULES[key], f"RampDPS{i}", level)) for i in range(3)]
    times_raw = level_value(MODULES[key], f"DPSRampTimes{suffix}", level) or level_value(MODULES[key], "DPSRampTimes", level)
    times = [float(t) for t in times_raw.split("!")]
    return stages, times


def projectile_damage(projectile, level, star):
    rows = PROJECTILES[projectile]
    column = {"pve": "DamagePvE", "pvp": "DamagePvP", "qs": "DamageQS"}[STAR_MODE[star]]
    value = num(level_value(rows, column, level)) or num(level_value(rows, "DamagePvE", level))
    return value or 0.0


def projectile_hp(projectile, level, star):
    """HP of one rocket or dart, which a weapon can shoot down."""
    column = "HP_PvP" if STAR_MODE[star] == "pvp" else "HP_PvE"
    return num(level_value(PROJECTILES[projectile], column, level)) or 0.0


def projectile_neutral(projectile, level, star):
    """[damage, radius] of the smaller blast a projectile makes where it is shot down (LogicProjectile.DestroyProjectile)."""
    rows = PROJECTILES[projectile]
    column = {"pve": "DamageWhenNeutralizedPvE", "pvp": "DamageWhenNeutralizedPvP", "qs": "DamageWhenNeutralizedQS"}[STAR_MODE[star]]
    damage = num(level_value(rows, column, level)) or num(level_value(rows, "DamageWhenNeutralizedPvE", level)) or 0.0
    return [damage, num(level_value(rows, "DamageRangeWhenNeutralized", level)) or 0.0]


def activation_delay(key, level, star):
    column = {"W": "ActivationDelayWS", "B": "ActivationDelayBLS"}.get(star)
    return num(level_value(MODULES[key], column, level)) if column and level_value(MODULES[key], column, level) else num(level_value(MODULES[key], "ActivationDelay", level))


def weapon_model(key, star, level=None):
    level = level or max_level(key)
    model = {"key": key, "level": level, "beams": 1, "area": False}
    if key in ("Laser", "DualLaser"):
        model["stages"], model["times"] = ramp_stats(key, level, star)
        model["beams"] = int(stat(key, "MaxTargets", level, star) or 1)
        model["kind"] = "ramp"
    elif key == "Barrage":
        model.update(kind="barrage", dps=stat(key, "DPS", level, star), add=stat(key, "AddDPSPerTarget", level, star))
    elif key in ("DartLauncher", "PlayerRocketLauncher"):
        projectile = MODULES[key][0]["WeaponFx"]
        model.update(kind="projectile", damage=projectile_damage(projectile, level, star),
                     interval=activation_delay(key, level, star), area=key == "PlayerRocketLauncher")
    elif key == "Pulse":
        model.update(kind="pulse", dps=stat(key, "DPS", level, star), interval=activation_delay(key, level, star) or 12.0, area=True)
    else:
        model.update(kind="dps", dps=stat(key, "DPS", level, star))
        model["beams"] = int(stat(key, "MaxTargets", level, star) or 1)
    return model


def ramp_dps(stages, times, seconds_on_target):
    if seconds_on_target < times[0]:
        return stages[0]
    if seconds_on_target < times[1]:
        return stages[1]
    return stages[2]


def single_target_dps(model, window=60.0):
    """Average damage per second against one target over `window` seconds."""
    if model["kind"] == "ramp":
        stages, (t1, t2) = model["stages"], model["times"]
        return (min(window, t1) * stages[0] + max(0, min(window, t2) - t1) * stages[1] + max(0, window - t2) * stages[2]) / window
    if model["kind"] == "projectile":
        return model["damage"] / model["interval"]
    return model["dps"]


def ship_target(key):
    first = SHIPS[key][0]
    spawns = []
    if first.get("OnDestroySpawn"):
        spawns = [ship_target(first["OnDestroySpawn"]) for _ in range(int(first["OnDestroySpawnCount"] or 0))]
    guard = first.get("StealthCoverShip") or ""
    return (SHIP_NAMES[key], float(first["HP"]), spawns, guard)


def fmt_seconds(value):
    if value is None:
        return "over 30m"
    if value < 1:
        return "under 1s"
    return fmt_duration(round(value)) if value >= 60 else f"{value:.0f}s"


def total_hp(entries):
    return sum(hp + total_hp(spawns) for _, hp, spawns, _ in entries)


def shield_rows(code):
    rows = []
    for key in ("AlphaShield", "ImpulseShield", "OmegaShield", "PassiveShield", "MirrorShield", "AreaShield", "BlastShield", "MotionShield"):
        if not MODULE_IS_PUBLIC.get(key) or not module_allowed(key, code):
            continue
        level = max_level(key)
        strength = mode_stat(key, {"pve": "ShieldStrengthPVE", "pvp": "ShieldStrengthPvP", "qs": "ShieldStrengthQS"}, level, code)
        duration = stat(key, "EffectDurationx10", level, code)
        duration = duration / 10 if duration else None
        delay = activation_delay(key, level, code)
        per_minute, note = None, ""
        if key == "AlphaShield":
            block = stat(key, "QSAlphaShieldPct", level, code) if code == "Q" else 100
            note = f"Blocks {block:.0f}% of damage for {duration:.0f} s" + (" (Quantum Star value)" if code == "Q" else "")
            share = duration / delay if delay else 0
            summary = f"{share * 100:.0f}% of the time"
        elif key == "PassiveShield":
            regen = stat(key, "ShieldRegenDelay", level, code)
            summary = f"{fmt_number(str(strength))} once per fight"
            note = f"Always on; regenerates fully over {fmt_number(level_value(MODULES[key], 'TimeToFullyRegen', level))} s after {fmt_number(str(regen))} s without damage"
        elif key == "MotionShield":
            pct = stat(key, "MotionShieldPct", level, code)
            summary = f"{pct:.0f}% while moving"
            note = "Only works while the Battleship is moving"
        else:
            per_minute = strength * 60 / delay if strength and delay else None
            summary = f"{fmt_number(str(round(per_minute)))} per minute" if per_minute else ""
            extras = {"AreaShield": "Protects other friendly ships, not the Battleship using it",
                      "BlastShield": "Only reduces area damage",
                      "MirrorShield": f"Reflects {fmt_number(str(stat(key, 'MirrorDamageAsAOE', level, code)))}% of absorbed damage as area damage",
                      "ImpulseShield": f"Also deals {fmt_number(str(mode_stat(key, {'pve': 'ImpulseDPS_RS', 'pvp': 'ImpulseDPS_PVP', 'qs': 'ImpulseDPS_QS'}, level, code)))} impulse DPS while active"}
            note = extras.get(key, "Absorbs damage until depleted or the timer runs out")
        rows.append({"key": key, "level": level, "strength": strength, "duration": duration, "delay": delay,
                     "per_minute": per_minute, "summary": summary, "note": note})
    return rows


def shield_table(code):
    rows = shield_rows(code)
    self_shields = sorted([r for r in rows if r["per_minute"] and r["key"] not in ("AreaShield", "BlastShield")], key=lambda r: -r["per_minute"])
    others = [r for r in rows if r not in self_shields]
    ordered = self_shields + others
    table_rows = [{"cells": [
        {"text": nice(MODULE_NAMES[r["key"]]), "image": image(MODULES[r["key"]][0]["Icon"]), "href": module_href(r["key"])},
        str(r["level"]), fmt_number(str(r["strength"])) if r["strength"] and r["strength"] < 900000 else ("Immune" if r["strength"] else ""),
        f"{r['duration']:.0f} s" if r["duration"] else "", f"{r['delay']:.0f} s" if r["delay"] else "", r["summary"], r["note"]]}
        for r in ordered]
    return table([("Shield", ""), ("Level", ""), ("Strength here", "ShieldStrength"), ("Lasts", "EffectDurationx10"),
                  ("Activation delay", "ActivationDelay"), ("Protection", ""), ("Notes", "")], table_rows, wrap=True), self_shields


def combat_rows(code):
    out = []

    def add(key, kind, value, effect, condition=False):
        if MODULE_IS_PUBLIC.get(key) and module_allowed(key, code):
            delay = activation_delay(key, max_level(key), code)
            per_minute = value * 60 / delay if value and delay and kind == "damage" and not condition else None
            out.append({"key": key, "kind": kind, "value": value, "effect": effect, "delay": delay, "per_minute": per_minute, "condition": condition})

    level = lambda k: max_level(k)
    dur = lambda k: (stat(k, "EffectDurationx10", level(k), code) or 0) / 10
    fortify = mode_stat("Fortify", {"pve": "FortifyDamageAmpFactor_RS", "pvp": "FortifyDamageAmpFactor_PVP"}, level("Fortify"), code)
    add("Fortify", "multiplier", fortify, f"+{fortify:.0f}% weapon damage for {dur('Fortify'):.0f} s")
    amp = mode_stat("DamageAmplifier", {"pve": "DamageAmplifyFactor_PVE", "pvp": "DamageAmplifyFactor_PVP", "qs": "DamageAmplifyFactor_QS"}, level("DamageAmplifier"), code)
    add("DamageAmplifier", "multiplier", amp, f"Damage taken in range becomes {amp:.0f}% for {dur('DamageAmplifier'):.0f} s, for your ships too", condition=True)
    solitude = mode_stat("Solitude", {"pve": "SolitudeDPSBoost_RS", "pvp": "SolitudeDPSBoost_PVP", "qs": "SolitudeDPSBoost_QS"}, level("Solitude"), code)
    add("Solitude", "multiplier", solitude, f"+{solitude:.0f}% weapon damage while no other Battleship shares the sector (passive)", condition=True)
    destiny = stat("Destiny", "AOEDamage", level("Destiny"), code)
    add("Destiny", "damage", destiny, f"{fmt_number(str(destiny))} area damage in {fmt_number(level_value(MODULES['Destiny'], 'EffectRadius', 1))} range, then the ship jumps away")
    leap = mode_stat("Leap", {"pve": "LeapAOEAmtPvE", "pvp": "LeapAOEAmtPvP"}, level("Leap"), code)
    add("Leap", "damage", leap, f"{fmt_number(str(leap))} area damage on arrival; needs a friendly drone in combat", condition=True)
    vengeance = stat("Vengeance", "AOEDamage", level("Vengeance"), code)
    add("Vengeance", "damage", vengeance, f"{fmt_number(str(vengeance))} area damage once hull drops below {fmt_number(level_value(MODULES['Vengeance'], 'AutoActivateHealth', 1))}", condition=True)
    for key in ("DeltaRocket", "OmegaRocket", "RemoteBomb"):
        projectile = MODULES[key][0]["WeaponFx"]
        damage = projectile_damage(projectile, level(key), code)
        add(key, "damage", damage, f"{fmt_number(str(damage))} damage from one {PROJECTILE_NAMES[projectile].title()}")
    barrier = stat("Barrier", "TINDMG", level("Barrier"), code)
    add("Barrier", "control", barrier, f"Holds enemies and most rockets in place for {dur('Barrier'):.0f} s; {fmt_number(str(barrier))} damage to ships teleporting in")
    add("EMP", "control", dur("EMP"), f"Disables enemy ships, rockets and drones for {dur('EMP'):.0f} s (Hydra resists most of it)")
    suspend = stat("Suspend", "DamageAmplifyFactor_PVE", level("Suspend"), code)
    add("Suspend", "control", suspend, f"Enemy damage drops to {suspend:.0f}% and speed to {stat('Suspend', 'MovementSlowdown', level('Suspend'), code):.0f}% for {dur('Suspend'):.0f} s")
    add("Bond", "control", dur("Bond"), f"Ties an enemy ship to yours for {dur('Bond'):.0f} s")
    add("Teleport", "mobility", None, f"Teleports up to {fmt_number(str(stat('Teleport', 'EffectRadius', level('Teleport'), code)))} away")
    return out


def combat_table(code):
    rows = combat_rows(code)
    order = {"damage": 0, "multiplier": 1, "control": 2, "mobility": 3}
    rows.sort(key=lambda r: (order[r["kind"]], r["condition"], -(r["per_minute"] or r["value"] or 0)))
    kinds = {"damage": "Burst damage", "multiplier": "Damage boost", "control": "Control", "mobility": "Mobility"}
    table_rows = [{"cells": [
        {"text": nice(MODULE_NAMES[r["key"]]), "image": image(MODULES[r["key"]][0]["Icon"]), "href": module_href(r["key"])},
        kinds[r["kind"]], r["effect"], f"{r['delay']:.0f} s" if r["delay"] else "",
        fmt_number(str(round(r["per_minute"]))) if r["per_minute"] else ""]} for r in rows]
    return table([("Module", ""), ("Role", ""), ("Effect here, at max level", ""), ("Activation delay", "ActivationDelay"),
                  ("Damage per minute", "")], table_rows, wrap=True), rows


def drone_rows(code):
    out = []
    for key in MODULES:
        if not MODULE_IS_PUBLIC[key] or MODULES[key][0]["SlotType"] != "Drone" or not module_allowed(key, code):
            continue
        level = max_level(key)
        ship_key = SHIP_KEYS[int(MODULES[key][0]["SpawnedShip"])] if MODULES[key][0]["SpawnedShip"] else None
        lifetime = stat(key, "SpawnLifetime", level, code)
        dps = 0.0
        if ship_key:
            ship_row = merged_level_row(SHIPS[ship_key], level - 1)
            weapons = [m for m in ship_row["InitialModule"].split("!") if m in MODULES]
            levels = ship_row["InitialModuleLevels"].split("!") if ship_row["InitialModuleLevels"] else []
            for i, weapon in enumerate(weapons):
                m = merged_level_row(MODULES[weapon], int(levels[i]) if i < len(levels) and levels[i] else 0)
                if m.get("RampDPS2"):
                    times = [float(t) for t in (m.get("DPSRampTimes") or "8!20").split("!")]
                    stages = [float(m["RampDPS0"]), float(m["RampDPS1"]), float(m["RampDPS2"])]
                    dps += single_target_dps({"kind": "ramp", "stages": stages, "times": times}, lifetime or 60)
                elif m.get("DPS"):
                    dps += float(m["DPS"]) * int(m.get("MaxTargets") or 1)
                elif m.get("WeaponFx") in PROJECTILES and m.get("ActivationDelay"):
                    dps += projectile_damage(m["WeaponFx"], int(levels[i]) + 1 if i < len(levels) and levels[i] else 1, code) / float(m["ActivationDelay"])
        offsets = [p for p in MODULES[key][0]["SpawnedShipOffsets"].split("!") if p.strip()]
        drones = max(1, len(offsets) // 2)
        dps *= drones
        out.append({"key": key, "level": level, "ship": ship_key, "dps": dps, "lifetime": lifetime, "count": drones,
                    "per_launch": dps * lifetime if dps and lifetime else None, "delay": activation_delay(key, level, code)})
    out.sort(key=lambda r: -(r["per_launch"] or 0))
    return out


def drone_table(code):
    rows = drone_rows(code)
    table_rows = [{"cells": [
        {"text": nice(MODULE_NAMES[r["key"]]), "image": image(MODULES[r["key"]][0]["Icon"]), "href": module_href(r["key"])},
        str(r["level"]), (fmt_number(str(round(r["dps"]))) + (f" ({r['count']} drones)" if r["count"] > 1 else "")) if r["dps"] else "No weapon",
        f"{r['lifetime']:.0f} s" if r["lifetime"] else "", fmt_number(str(round(r["per_launch"]))) if r["per_launch"] else "",
        f"{r['delay']:.0f} s" if r["delay"] else "", first_sentences(module_star_description(r["key"], code), 1)]} for r in rows]
    return table([("Drone", ""), ("Level", ""), ("Drone weapon DPS", ""), ("Lifetime", "SpawnLifetime"), ("Damage per launch", ""),
                  ("Activation delay", "ActivationDelay"), ("What it does", "")], table_rows, wrap=True), rows


# ---------------------------------------------------------------- two-sided fight model
#
# One Battleship with a loadout fights a group of enemies that shoot back. Both sides use the game's own stats for
# the star. Positioning is reduced to distances along one line: the Battleship flies to each fight and stops at its
# weapon range; mobile enemies then fly in to their own weapon range; bases stay put, so a longer-ranged weapon can hit
# them without being hit; Storms circle the sector centre. FIGHT_ASSUMPTIONS lists the rest.

TICKS_PER_SECOND = float(GLOBALS.get("TicksPerSecond", "20"))
FIGHT_STEP = 0.5
FIGHT_CAP = 900.0
MOBILE_SPEED = 20
DRONE_TRAVEL = 1200.0
REINFORCEMENT_TIME = float(GLOBALS.get("MinDestroyerSpawnTime", "90"))
SHIELD_POOL = ["OmegaShield", "PassiveShield", "ImpulseShield", "MirrorShield", "BlastShield", "AlphaShield"]
SUPPORT_POOL = ["Fortify", "Solitude", "EMP", "Suspend", "DeltaRocket", "OmegaRocket", "RemoteBomb", "Vengeance",
                "Destiny", "Teleport", "Leap", "Barrier", "Bond", "DamageAmplifier"]
SECTOR_DISTANCE = 2500.0
SURVIVAL_TIME = 120.0
ESCAPE_HULL = 0.4
# Hull share below which "when hurt" tactics act: control modules at the first real damage, support drones later.
CONTROL_HURT = 0.75
DRONES_HURT = 0.5
DEPART_TIME = float(GLOBALS.get("FleetDepartTimeInSeconds", "9"))
# Every flight order waits DEPART_TIME before the ship moves (LogicWaypointTravelComponent.CalculateDepartTimeInTicks):
# the harness travel mode measured 9.00 s before every Battleship flight, then distance over speed. Cerberus ships
# wait it in full. Players skip it with Depart now (LogicCommandFleetDepartNow, which starts the flight at once): in a
# recorded Dark Red Star 11 all three players pressed it on most moves, a median of about 1 s after the order, so a
# player's flight waits PLAYER_DEPART_TIME instead.
PLAYER_DEPART_TIME = 1.0
# A Teleport lands after its prep alone and must reach a dock in the target sector. TELEPORT_REACH[k - 1] is the
# median distance from a sector's main dock to the nearest dock k sectors away, as a share of k centre-to-centre
# steps (the last value for 4 or more), measured with the harness travel mode over 12 maps each of Red Star 3, 6,
# 9 and 12 and Dark Red Star 7, 11 and 12 (32,760 pairs).
TELEPORT_REACH = (0.77, 0.81, 0.83, 0.84)
# Seconds a crossed sector's guards fire at a Battleship flying through it. the harness cross mode flew a
# Battleship 7 with the harness's default loadout, using no activated modules, through 216 placements each of three
# Dark Red Star 11 mining groups; their mean damage (1,396 for 5 Guardians, 3,124 for 7 Sentinels and 4 Guardians, 5,612 with a Colossus too)
# is matched within about a third by this long a fight with those guards.
CROSS_EXPOSURE = 5.0
# Ways of dealing with a Destroyer, whose death blast (DestroyerVengeance, ApplyAOEDamageOnDestroy) hits everything
# within its radius: "stay" fights it where you are, so one that dies beside you blasts you; "standoff" docks where it
# is inside weapon range and its blast is not, and where no dock sits in that band, skims it at the edge of range.
DESTROYER_TACTICS = ("standoff", "stay")
# Share of a Destroyer's dock spots with another dock between its blast radius and a weapon range, by weapon range.
# Measured with the harness (map mode) over 1,020 dock spots of artifact planets in Red and Dark Red Stars, with
# 30 of clearance at each end of the band.
STANDOFF_CHANCE = ((1030.0, 0.0), (1100.0, 0.18), (1200.0, 0.58), (1300.0, 0.77), (1500.0, 0.95), (2000.0, 1.0))
# A skim, as it played out for a Battleship 7 with Mass Battery in the harness duels: about 10 seconds to back out
# of reach, then the Destroyer is in reach for about 4 seconds of every 20.
SKIM_FIRST, SKIM_WINDOW, SKIM_PERIOD = 10.0, 4.0, 20.0
# A ship docked at the same planet as your Battleship sits about this far from it.
DOCKED_DISTANCE = 300.0
FIGHT_ASSUMPTIONS = [
    "Each Battleship fights on its own at the HP of its level. Its modules are at the level whose Credit price matches that Battleship upgrade, and only modules whose blueprints come from Red Stars up to that level are used (see the progression table). Stats use this star's rows, PvP rows in White and Blue Stars.",
    "Distances run along one line out from your Battleship. You fly to each fight at your Battleship's speed and stop at your weapon's range; mobile enemies then fly in at their own speed and fire once they reach their own range. Every flight starts with about a second before the ship moves: the game makes a ship wait 9 seconds (FleetDepartTimeInSeconds), but players skip that with Depart now, about a second after the order in recorded play. Bases stay put, so a weapon that reaches further than a base hits it without being hit back. Storms circle the sector centre once a minute (RadialMoveRadius, turning Speed degrees a second). You wait on their orbit, so a Storm is in reach only while it passes near you, and it fires its darts only while you are within its own range.",
    "Your weapon fires at the nearest enemy it can target and keeps that target until it is gone, as the game does. After losing a target, Battery and Barrage wait 2 seconds and Chain Ray 3 seconds before firing again (TargetSwitchTicks). Enemies keep their target, which is your Battleship. Only a Decoy makes them re-pick, as the game makes every enemy target a taunting ship, so it draws their direct fire until it is shot down; other drones are not fired at. A Decoy shot down stops counting as a target.",
    "Your weapon also shoots at enemy rockets and darts within its range, but only with a target slot that no ship holds: Mass Battery has 3, Dual Laser 2 and the others 1. A rocket or dart is shot down if that slot destroys it before it lands, and Pulse destroys any in range when it fires. Battery and Barrage then pause as they do after any target.",
    "Enemies shoot down your projectiles by the same rule: Rocket Launcher rockets, Dart Launcher darts, Delta Rocket, Omega Rocket and Remote Bomb. An enemy weapon that does not launch projectiles fires at one while it is within that enemy's range, with a slot (MaxTargets) not held by your Battleship or one of your drones. Most guards have one slot, so they only do this while they are not yet firing at you; Interceptors have 4 or 6 and the Phoenix 2. A Destroyer's pulse hits every projectile in range. A projectile shot down makes the smaller blast the game gives it (DamageWhenNeutralized) where it was destroyed.",
    "Damage bonuses add up the way the game adds them: the base is 100%, or the Weapon Amplifier factor while it is active and in range, and Solitude, Fortify and Dark Laser are added as percentage points. Fortify uses its PvP column in White, Blue and Quantum Stars. Solitude counts as active, since each fight here has no other Battleship of yours.",
    "A Laser climbs its damage stages on one target and starts again on the next. Dual Laser and the Phoenix's laser only climb while they have more than one target in range, so against a lone ship they stay on their first stage.",
    "Area weapons and rockets hit every enemy within their blast radius (DamageRange) of the impact. Pulse fires a burst every 12 seconds to everything in its range, whether or not anything is there; its timer runs all the time, so the fixed run starts half way through the cycle. Dart Launcher and Storm darts hit one target only. Projectiles take distance divided by speed to arrive. Remote Bomb is dropped where you are, arms when an enemy ship comes within its blast radius, and explodes 15 seconds later.",
    "Shields switch on when the first fight starts and again after each activation delay; Alpha Shield waits while your EMP holds the enemies. Regenerating Shield regenerates only after its delay without damage. Blast Shield stops area damage only. In Quantum Stars, Alpha Shield lets through the share of damage QSAlphaShieldPct gives. Motion Shield and Ally Shield are left out, and Impulse Shield's damage is not counted, because it only works while flying.",
    "EMP stops enemy fire within its range while active, Cerberus bases included; an enemy's EMPResist shortens that. An enemy hit by EMP also stops moving (IsOwnerMovementDisabled), so one flying in waits where it is. Suspend weakens enemy fire within its range. EMP, Alpha Shield and Suspend each blunt the enemy's attack, so they go off one at a time where overlapping would waste one, as players use them: EMP waits while Alpha Shield is up, Alpha Shield while EMP holds the enemies, and Suspend while either is on. Weapon Amplifier raises weapon damage for ships on both sides in range, but not for bases.",
    "Destiny fires as soon as enemy ships are near and blasts them after its prep time. It and Teleport, which you use below 40% hull, take you to the next sector; the guards stay put, so you fly one hex back and the fight resumes. Rockets already in flight miss.",
    "In Red and Dark Red Stars you also Teleport between sectors whenever Teleport is ready and reaches: that leg takes Teleport's 5 second prep instead of the flight, and Teleport goes on cooldown, so it may not be ready for an escape. Teleport must reach a dock in the target sector (EffectRadius); measured on the game's own maps, the nearest dock k sectors away is a median 77% of k sector widths away for one sector and 81% to 84% for two or more (TELEPORT_REACH).",
    "A flight of two or more sectors passes the sectors between. If one of them still has guards, you take a way of the same length round them if there is one, or one sector longer if that is clear; otherwise you fly past the guards with the least HP. Those guards fight you for 5 seconds as you pass (CROSS_EXPOSURE), the length that matches the damage a Battleship took flying through mining sectors in the game's own logic. Guards you destroy on the way are back if a ship fights in that sector later.",
    "Leap needs one of your drones to be firing; turrets do not count. Barrier stops enemy rockets and darts launched while it is up (only Delta Rocket ignores Barrier). Bond ties the most dangerous enemy that cannot reach as far as your weapon: it stays at your weapon's range and cannot fire until the Bond ends. Teleport and Destiny break Bond (TeleportBreaksBond).",
    "A Red or Dark Red Star run is played on maps made by the game's own generator, 12 for each level, with as many Battleships as the level allows (MaxBattleshipsPerPlayer, 3 in a Dark Red Star), all carrying your loadout. Each ship is alone in its sectors, so Solitude stays on, and each flight is the real hex distance between sectors. What depends on the other ships (when a sector is cleared and when a Bomber dies) comes from a first run of every ship; a second run adds the Bombers and guards below. The run is won when every ship has cleared its sectors; the fixed run uses the level's most typical map. The supernova (Lifetime) counts from entering the star.",
    "From level 7, the map generator places Bombers near every artifact sector (HPBC), often in mining sectors that also hold 4 to 6 Guardians or more. They fire rockets every 20 to 24 seconds at the planet or asteroid you are docked at, in their own sector or the one next door, at one of your ships at a time: one in their own sector, else the one next door that comes first in the run. In the game's own logic, a Dark Bomber next door landed 6,400 every 20.5 seconds on a docked Battleship, each volley about 21 seconds after launch, and a Mass Battery with no other target shot every rocket down. The fixed run kills every Bomber first, as players do. In each round every ship, the one with the least enemy HP so far first, takes the nearest Bomber sector left and destroys everything in it; the Bombers run as you chase them, and their own rockets miss while you do. Until a Bomber dies, it fires at a ship fighting in the sector next door. The ships then take the artifact sectors at the star's top level in the same rounds. The simulator can also skip the Bombers and dodge their rockets, or stand and take them.",
    "Destroyers do not hunt you. Each leaves the star at 90 seconds (MinDestroyerSpawnTime), flies from the star to an artifact planet of its own (the top level ones first, as the game's AI picks them) and starts destroying the planet, which takes 180 seconds. If you have not cleared that sector and killed the Destroyer by then, the artifact is lost and the run counts as lost.",
    "A Destroyer's death blast (DestroyerVengeance, 5,000 within 1,000 for a Dark Destroyer) hits you if it dies that close, and one left to dock at the planet beside you will. The fixed run deals with Destroyers as players do. You dock where the Destroyer is in weapon range but its blast cannot reach. A 1,200-range weapon finds such a dock at 58% of Destroyer dock spots (STANDOFF_CHANCE, measured in the game's own logic). Otherwise you skim it: about 10 seconds to back out of reach, then passes at the edge of range that keep it in reach about 4 seconds in every 20. EMP also stops a Destroyer where it is.",
    "When the last enemy in a sector is a Destroyer that will die within Teleport's wind-up (5 seconds) and Teleport reaches the next sector, you start Teleport for it then rather than after the Destroyer dies. The Destroyer still dies before you jump, so the jump does not dodge its blast.",
    "Interceptors are on the map from the start and move between artifact sectors every 15 seconds (AIUpdateIntervalSeconds). The run puts each one in a ship's first artifact sector for its first 15 seconds there, sharing them out between the ships.",
    "Lower level artifact planets are left alone unless a Bomber sits in their sector. Guards of the sectors you do not fight in only meet you when a flight passes through them.",
    "Quantum Bases are fought alone. The game spawns Cerberus waves in some Quantum Star sectors, in stages whose ships the server chooses, so they are left out until they can be measured. The server also generates a base's weapons; the model uses the base's DPS and AttackRange columns, so how far a base really reaches is not certain.",
    "In Quantum Stars each activated module works once per attack: reusing it needs a Refresh at your gate (TID_MODULE_ALREADY_ACTIVATED_QS), which also restores the Battleship's HP. So shields other than Regenerating Shield switch on once, drones deploy once, rockets fire once, and Destiny, Teleport, Leap, Bond and Vengeance go off once. Weapons, Regenerating Shield and Solitude are always on. Quantum Stars use the Yellow Star speed column (Speed_YS) for every ship, as the game does.",
    "Drones act only after reaching the fight: turrets after their setup time, other drones after flying 1,200 at their speed. While a Hydra is in the fight, only Decoy and turrets launch, because every other drone in the sector adds to the Hydra's damage (AddDPSPerTarget). A Repair Drone that expires heals its OnDeathHealAmount. In Quantum Stars the Decoy is the stronger DecoyDrone_QS. The Cerberus Drone fights for Cerberus, so it is never part of a loadout.",
    "A fight still running when time runs out counts as lost: at the supernova in Red and Dark Red Stars, when a Blue Star finishes collapsing (Lifetime), and after 15 minutes elsewhere.",
    "The loadout search ranks a won fight by its time, then hull left, and a lost one by the damage it dealt, then how long it lasted. So a loadout that clears most of a map ranks above one that only stays alive.",
    "The survival ranking runs the same fights for 2 minutes from the first shot and scores staying alive, then hull left, then damage dealt. It does not need anything destroyed, so escapes and damage reduction count for more.",
]


def standoff_chance(weapon_range):
    """STANDOFF_CHANCE at a weapon range, interpolated between the measured ranges."""
    points = STANDOFF_CHANCE
    if weapon_range <= points[0][0]:
        return 0.0
    for (low, low_share), (high, high_share) in zip(points, points[1:]):
        if weapon_range <= high:
            return low_share + (high_share - low_share) * (weapon_range - low) / (high - low)
    return points[-1][1]


def single_use_in_quantum(key):
    """Modules that go off work once per attack in a Quantum Star: reusing one needs a Refresh at the gate
    (TID_MODULE_ALREADY_ACTIVATED_QS). That covers activated modules and the self-triggering Vengeance
    (AutoActivateHealth); QSMultiUse marks the few that are exempt."""
    first = MODULES[key][0]
    goes_off = first["ActivationType"] == "Activated" or bool(first.get("AutoActivateHealth"))
    return goes_off and first.get("QSMultiUse") != "1"


QUANTUM_BASE_LEVELS = [int(x) for x in GLOBALS["QuantumUpgradeBaseLevels"].split("!")]
MAX_MODULE_LEVEL = int(GLOBALS["MaxModuleLevel"])


def quantum_level_needs(key):
    """The module level each Quantum level needs, on the site's numbering (table rows from 1); 0 means any level.
    The game compares QuantumUpgradeBaseLevels with the module's level plus MaxModuleLevel less its NumLevels (the
    rows in its block), so a module with fewer rows needs that many fewer
    (LogicTechManager.CheckBaseLevelRequirementForQuantumUpgrade)."""
    offset = MAX_MODULE_LEVEL - len(MODULES[key])
    return [max(0, needed - offset) for needed in QUANTUM_BASE_LEVELS]


def quantum_needs_text(needs):
    shown = ["any level" if needed == 0 else str(needed) for needed in needs]
    return ", ".join(shown[:-1]) + " and " + shown[-1]


def quantum_profile(key, kind, level):
    """Combat numbers of one Dark or Light Quantum upgrade level, as fight() reads them. An upgrade the fight model
    does not represent (enemy shield effects, drone shields, economy modules) gives {}."""
    rows = (DARK if kind == "dark" else LIGHT).get(key)
    if not rows or rows[0].get("EnableQuantum") != "1" or level < 1:
        return {}
    level = min(level, int(GLOBALS["MaxQuantumLevel"]))

    def value(column):
        return num(level_value(rows, column, level)) or 0.0

    if key == "Laser":
        profile = {"duration": value("ActiveDuration"), "cooldown": value("Cooldown")}
        if kind == "dark":
            profile["damage_mod"] = value("WeaponDamageMod") / 100
        else:
            profile["heal_pct"] = value("WeaponHealRate") / 100
        return profile
    if key == "PlayerRocketLauncher":
        if kind == "dark":
            return {"extra": sum(float(x) for x in level_value(rows, "ExtraProjectileStrengths", level).split("!") if x) / 100}
        return {}
    if key == "OmegaShield" and kind == "light":
        return {"hp_pct": value("EquipHPBoostPct") / 100}
    if key == "Fortify":
        return {"range_pct": value("ActiveWRangeIncrPct") / 100} if kind == "dark" else {"unity": value("UnityPct") / 100}
    if key == "DeltaRocket":
        if kind == "dark":
            return {"damage_pct": value("DeltaDamageIncr") / 100, "speed_pct": value("DeltaSpeedIncr") / 100}
        return {"speed_pct": value("ProjectileSpeedIncrPct") / 100}
    if key == "RocketDrone" and kind == "light":
        # Every projectile the Battleship launches gets this much more HP (LogicProjectile.Initialize).
        return {"hp_pct": value("RocketHPBoostPct") / 100}
    return {}


class ShieldState:
    """A shield module's absorption over time for one Battleship."""

    def __init__(self, key, star, level=None, single_use=False):
        self.key = key
        self.single_use = single_use and single_use_in_quantum(key)
        level = level or max_level(key)
        self.level = level
        self.strength = mode_stat(key, {"pve": "ShieldStrengthPVE", "pvp": "ShieldStrengthPvP", "qs": "ShieldStrengthQS"}, level, star) or 0.0
        duration = stat(key, "EffectDurationx10", level, star)
        self.duration = duration / 10 if duration else None
        self.delay = activation_delay(key, level, star) or 0.0
        self.through = (stat(key, "QSAlphaShieldPct", level, star) or 100.0) / 100 if star == "Q" else 0.0
        self.regen_delay = stat(key, "ShieldRegenDelay", level, star) or 0.0
        regen_time = num(level_value(MODULES[key], "TimeToFullyRegen", level))
        self.regen_rate = self.strength / regen_time if regen_time else 0.0
        self.mirror_pct = (stat(key, "MirrorDamageAsAOE", level, star) or 0.0) / 100
        self.impulse = (mode_stat(key, {"pve": "ImpulseDPS_RS", "pvp": "ImpulseDPS_PVP", "qs": "ImpulseDPS_QS"}, level, star) or 0.0) if key == "ImpulseShield" else 0.0
        self.impulse_time = num(level_value(MODULES[key], "ImpulseDuration", level)) or 0.0
        self.pool, self.active_until, self.next_activation = 0.0, -1.0, 0.0
        self.last_hit, self.reflect = -999.0, 0.0
        if key == "PassiveShield":
            self.pool = self.strength

    def update(self, now, step, hold=False):
        """`hold` keeps an activated shield from going off this step (Alpha Shield waits while EMP holds the enemies)."""
        if self.key == "PassiveShield":
            if now - self.last_hit >= self.regen_delay:
                self.pool = min(self.strength, self.pool + self.regen_rate * step)
            return
        if now >= self.next_activation and not hold:
            self.active_until = now + (self.duration or self.delay)
            self.next_activation = math.inf if self.single_use else now + max(self.delay, step)
            if self.key != "AlphaShield":
                self.pool = self.strength
        if now >= self.active_until and self.key != "AlphaShield":
            self.pool = 0.0

    def absorb(self, now, amount, area):
        self.last_hit = now
        if self.key == "AlphaShield":
            return amount * self.through if now < self.active_until else amount
        if self.key == "BlastShield" and not area:
            return amount
        taken = min(self.pool, amount)
        self.pool -= taken
        if self.key == "MirrorShield":
            self.reflect += taken
        return amount - taken


def drone_weapon_dps(key, level, star, lifetime):
    first = MODULES[key][0]
    ship_key = SHIP_KEYS[int(first["SpawnedShip"])] if first["SpawnedShip"] else None
    dps = 0.0
    if ship_key:
        ship_row = merged_level_row(SHIPS[ship_key], level - 1)
        weapons = [m for m in ship_row["InitialModule"].split("!") if m in MODULES]
        levels = ship_row["InitialModuleLevels"].split("!") if ship_row["InitialModuleLevels"] else []
        for i, weapon in enumerate(weapons):
            m = merged_level_row(MODULES[weapon], int(levels[i]) if i < len(levels) and levels[i] else 0)
            if m.get("RampDPS2"):
                times = [float(t) for t in (m.get("DPSRampTimes") or "8!20").split("!")]
                stages = [float(m["RampDPS0"]), float(m["RampDPS1"]), float(m["RampDPS2"])]
                dps += single_target_dps({"kind": "ramp", "stages": stages, "times": times}, lifetime or 60)
            elif m.get("DPS"):
                dps += float(m["DPS"]) * int(m.get("MaxTargets") or 1)
            elif m.get("WeaponFx") in PROJECTILES and m.get("ActivationDelay"):
                dps += projectile_damage(m["WeaponFx"], int(levels[i]) + 1 if i < len(levels) and levels[i] else 1, star) / float(m["ActivationDelay"])
    offsets = [p for p in first["SpawnedShipOffsets"].split("!") if p.strip()]
    return dps * max(1, len(offsets) // 2)


def drone_profile(key, star, level=None):
    level = level or max_level(key)
    first = MODULES[key][0]
    spawned = first.get("SpawnedShip_QS") if star == "Q" and first.get("SpawnedShip_QS") else first["SpawnedShip"]
    ship = SHIP_KEYS[int(spawned)] if spawned else None
    lifetime = stat(key, "SpawnLifetime", level, star) or 0.0
    delay = activation_delay(key, level, star) or 0.0
    profile = {"key": key, "lifetime": lifetime, "delay": delay, "dps": 0.0, "taunt_hp": 0.0, "heal": 0.0, "deploy": 0.0, "turret": False,
               "hp": 0.0, "combat_heal": 0.0, "taunts": False}
    if not ship:
        return profile
    row = merged_level_row(SHIPS[ship], level - 1)
    speed = float(SHIPS[ship][0].get(speed_column(star)) or 0)
    setup = float(row.get("TurretSetupTime") or 0)
    profile["turret"] = setup > 0
    profile["deploy"] = setup if setup else (DRONE_TRAVEL / speed if speed else 0.0)
    ships = max(1, len([p for p in first["SpawnedShipOffsets"].split("!") if p.strip()]) // 2)
    profile["hp"] = float(row.get("HP") or 0) * ships
    if row.get("HasTaunt") == "1":
        profile["taunt_hp"], profile["taunts"] = float(row["HP"]), True
    # A drone that expires heals OnDeathHealAmount; one shot down heals the larger OnDeathHealAmount_Combat.
    mode = "PvP" if STAR_MODE[star] == "pvp" else "PvE"
    profile["heal"] = float(row.get(f"OnDeathHealAmount_{mode}") or 0)
    profile["combat_heal"] = float(row.get(f"OnDeathHealAmount_Combat_{mode}") or 0)
    profile["dps"] = drone_weapon_dps(key, level, star, lifetime)
    return profile


_DRONE_DPS = {}


def enemy_from_ship(key, star):
    first = SHIPS[key][0]
    speed = float(first.get(speed_column(star)) or 0)
    # Storms circle the sector centre at RadialMoveRadius, turning `speed` degrees a second
    # (LogicTravelComponentCustomMovement), so one lap takes 360 / speed seconds.
    radius = float(first.get("RadialMoveRadius") or 0)
    unit = {"name": SHIP_NAMES[key], "key": key, "hp": float(first["HP"]), "mobile": speed >= MOBILE_SPEED, "speed": speed,
            "orbits": radius > 0, "orbit": {"radius": radius, "period": 360.0 / speed} if radius > 0 and speed > 0 else None,
            "station": False, "weapons": [], "range": 0.0, "blast": None, "ally_shield": 0.0, "pool": 0.0,
            "spawns": [], "period": None, "guard": first.get("StealthCoverShip") or "", "emp_resist": float(first.get("EMPResist") or 0) / 100,
            "shield": None, "bonus": None}
    levels = first["InitialModuleLevels"].split("!") if first["InitialModuleLevels"] else []
    for i, module_key in enumerate(m for m in first["InitialModule"].split("!") if m):
        if module_key not in MODULES:
            continue
        level = (int(levels[i]) if i < len(levels) and levels[i] else 0) + 1
        m = merged_level_row(MODULES[module_key], level - 1)
        radius = float(m.get("EffectRadius") or 0)
        if m.get("RampDPS0"):
            stages, times = ramp_stats(module_key, level, star)
            unit["weapons"].append({"kind": "ramp", "stages": stages, "times": times, "beams": int(m.get("MaxTargets") or 1)})
            unit["range"] = max(unit["range"], radius)
        elif m.get("DPS"):
            # "slots" is MaxTargets: a slot no ship holds targets your projectiles (LogicCombatComponent); a pulse
            # hits every projectile in range.
            unit["weapons"].append({"kind": "dps", "dps": float(m["DPS"]), "add": float(m.get("AddDPSPerTarget") or 0), "cap": barrage_cap(star),
                                    "slots": int(m.get("MaxTargets") or 1), "pulse": m.get("WeaponEffectType") == "pulse"})
            unit["range"] = max(unit["range"], radius)
        if m.get("NumProjectiles") and m.get("WeaponFx") in PROJECTILES:
            damage = float(m["NumProjectiles"]) * projectile_damage(m["WeaponFx"], level, star)
            unit["weapons"].append({"kind": "projectile", "damage": damage, "interval": activation_delay(module_key, level, star) or 10.0, "next": 0.0,
                                    "speed": projectile_speed(m["WeaponFx"], star), "hp": projectile_hp(m["WeaponFx"], level, star),
                                    "ignore_barrier": PROJECTILES[m["WeaponFx"]][0].get("IgnoreBarrier") == "1",
                                    "area": PROJECTILES[m["WeaponFx"]][0].get("SingleTarget") != "1"})
            unit["range"] = max(unit["range"], radius)
        if m.get("AOEDamage") and m.get("ApplyAOEDamageOnDestroy") == "1":
            unit["blast"] = (float(m["AOEDamage"]), radius)
        if m.get("IsAreaShield") == "1" and m.get("ShieldStrengthPVE"):
            unit["ally_shield"] = float((m.get("ShieldStrengthQS") if star == "Q" else "") or m["ShieldStrengthPVE"])
            unit["pool"] = unit["ally_shield"]
    if first.get("OnDestroySpawn"):
        unit["spawns"] = [first["OnDestroySpawn"]] * int(first["OnDestroySpawnCount"] or 0)
    if first.get("PeriodSpawnType"):
        unit["period"] = {"key": first["PeriodSpawnType"], "count": int(first["PeriodSpawnCount"] or 0),
                          "every": float(first["PeriodSpawnTicks"]) / TICKS_PER_SECOND, "next": float(first["PeriodSpawnTicks"]) / TICKS_PER_SECOND}
    unit["distance"] = unit["rest"] = max(unit["range"], 300.0)
    unit["uid"] = next(_UNIT_IDS)
    return unit


def enemy_station(label, hp, dps, weapons_count, attack_range):
    return {"name": label, "key": label, "hp": float(hp), "mobile": False, "orbits": False, "orbit": None, "station": True, "speed": 0.0,
            "weapons": [{"kind": "dps", "dps": float(dps) * weapons_count, "add": 0.0, "slots": 1, "pulse": False}], "range": float(attack_range),
            "blast": None, "ally_shield": 0.0, "pool": 0.0, "spawns": [], "period": None, "guard": "", "emp_resist": 0.0,
            "shield": None, "bonus": None, "distance": float(attack_range), "rest": float(attack_range)}


def opponent_battleship(loadout, star, bs_level):
    """An opposing player's Battleship, for White and Blue Star duels."""
    weapon = player_weapon(loadout["weapon"], star, module_level_for(loadout["weapon"], bs_level))
    shield = ShieldState(loadout["shield"], star, module_level_for(loadout["shield"], bs_level)) if loadout.get("shield") else None
    unit = {"name": "Enemy Battleship", "key": "EnemyBattleship", "hp": battleship_hp(bs_level), "mobile": True, "orbits": False, "orbit": None, "station": False,
            "speed": battleship_speed(star),
            "weapons": [], "range": weapon["range"], "blast": None, "ally_shield": 0.0, "pool": 0.0, "spawns": [], "period": None,
            "guard": "", "emp_resist": 0.0, "shield": shield, "bonus": damage_bonus_fn(loadout, star, bs_level), "distance": weapon["range"],
            "rest": weapon["range"]}
    if weapon["kind"] == "ramp":
        unit["weapons"].append({"kind": "ramp", "stages": weapon["stages"], "times": weapon["times"], "beams": weapon["beams"]})
    elif weapon["kind"] == "projectile":
        unit["weapons"].append({"kind": "projectile", "damage": weapon["damage"], "interval": weapon["interval"], "next": 0.0, "speed": weapon["speed"],
                                "hp": projectile_hp(MODULES[loadout["weapon"]][0]["WeaponFx"], module_level_for(loadout["weapon"], bs_level), star),
                                "ignore_barrier": PROJECTILES[MODULES[loadout["weapon"]][0]["WeaponFx"]][0].get("IgnoreBarrier") == "1",
                                "area": PROJECTILES[MODULES[loadout["weapon"]][0]["WeaponFx"]][0].get("SingleTarget") != "1"})
    else:
        unit["weapons"].append({"kind": "dps", "dps": weapon["dps"], "add": weapon.get("add", 0.0), "slots": weapon["beams"], "pulse": weapon["kind"] == "pulse"})
    return unit


SPEED_COLUMNS = {"R": "Speed_RS", "W": "Speed_WS", "B": "Speed_BLS"}


def speed_column(star):
    """The ship speed column a star uses: Yellow and Quantum Stars share Speed_YS (LogicCapitalShipData.GetSpeed)."""
    return SPEED_COLUMNS.get(star, "Speed_YS")


def battleship_speed(star):
    column = speed_column(star)
    return float(SHIPS["Battleship"][0][column] or 250)


def battleship_hp(bs_level):
    return float(SHIPS["Battleship"][bs_level - 1]["HP"])


def battleship_slots(bs_level):
    counts = {}
    for row in SHIPS["Battleship"][:bs_level]:
        for slot in filter(None, row["NewModuleSlots"].split("!")):
            counts[slot] = counts.get(slot, 0) + 1
    return counts


def battleship_upgrade_cost(bs_level):
    return float(SHIPS["Battleship"][bs_level - 1]["DesignUpgradeCost"] or 0)


def priced_level(key, cost):
    prices = [float(r["UnlockPrice"]) for r in MODULES[key] if r["UnlockPrice"]]
    return max([1] + [i + 1 for i, price in enumerate(prices) if price <= cost])


def progression_level(bs_level):
    """The module level whose Credit price matches this Battleship level's upgrade price, on the standard price curve."""
    return priced_level("Laser", battleship_upgrade_cost(bs_level))


def module_level_for(key, bs_level):
    if not MODULE_IS_PUBLIC.get(key):
        return 1
    return priced_level(key, battleship_upgrade_cost(bs_level))


def module_available(key, bs_level):
    if not MODULE_IS_PUBLIC.get(key):
        return key == "WeakBattery"
    return int(MODULES[key][0]["RSLevel"] or 0) <= min(12, progression_level(bs_level))


def projectile_speed(projectile, star):
    row = PROJECTILES[projectile][0]
    return float(row["SpeedPVP"] if STAR_MODE[star] == "pvp" else row["SpeedPVE"]) or 0.0


def player_weapon(key, star, level=None):
    level = level or (max_level(key) if MODULE_IS_PUBLIC.get(key) else 1)
    model = weapon_model(key, star, level)
    model["range"] = stat(key, "EffectRadius", level, star) or 1200.0
    model["min_range"] = stat(key, "MinEffectRadius", level, star) or 0.0
    if model["kind"] == "projectile":
        model["speed"] = projectile_speed(MODULES[key][0]["WeaponFx"], star)
    return model


def damage_bonus_fn(loadout, star, bs_level=7, single_use=False, solitude_on=True):
    """Weapon damage bonus over time, as a fraction added to the damage modifier: Solitude, plus Fortify while it is
    active. The game adds these as percentage points to a base that is 100%, or the Weapon Amplifier factor."""
    supports = loadout.get("supports", ())
    fortify = support_profile("Fortify", star, module_level_for("Fortify", bs_level)) if "Fortify" in supports else None
    fortify_once = single_use and single_use_in_quantum("Fortify")
    solitude = support_profile("Solitude", star, module_level_for("Solitude", bs_level))["pct"] if "Solitude" in supports and solitude_on else 0.0

    def bonus(now):
        extra = solitude
        if fortify and now >= 0 and (now < fortify["duration"] if fortify_once else (now % fortify["delay"]) < fortify["duration"]):
            extra += fortify["pct"]
        return extra
    return bonus


def barrage_cap(star):
    """Most extra enemies AddDPSPerTarget counts (Barrage, Hydra)."""
    column = {"W": "BarrageMaxAdditionalEnemies_WS", "B": "BarrageMaxAdditionalEnemies_BLS"}.get(star, "BarrageMaxAdditionalEnemies_Base")
    return int(GLOBALS.get(column, "8"))


def combat_drone(key):
    """A drone that fights for its owner. ForceCerbDrone drones belong to Cerberus (LogicModule), so they never help."""
    return MODULES[key][0]["SlotType"] == "Drone" and MODULES[key][0].get("ForceCerbDrone") != "1"


def gun_profile(key, star):
    """A Bomber covering a sector from out of reach: its rocket, how often it fires and how far the rocket flies."""
    unit = enemy_from_ship(key, star)
    weapon = next(w for w in unit["weapons"] if w["kind"] == "projectile")
    return {"damage": weapon["damage"], "interval": weapon["interval"], "speed": weapon["speed"], "area": weapon["area"],
            "ignore_barrier": weapon["ignore_barrier"], "distance": unit["range"], "hp": weapon["hp"]}


_UNIT_IDS = itertools.count()


def fresh_enemy(spec, star):
    if isinstance(spec, dict):
        unit = dict(spec)
        unit["uid"] = next(_UNIT_IDS)
        unit["weapons"] = [dict(w) for w in spec["weapons"]]
        if spec.get("period"):
            unit["period"] = dict(spec["period"])
        if spec.get("orbit"):
            unit["orbit"] = dict(spec["orbit"])
        if spec.get("shield"):
            unit["shield"] = ShieldState(spec["shield"].key, star, spec["shield"].level)
        return unit
    return enemy_from_ship(spec, star)


def enemy_dps_against(unit, now, drones_out):
    total = 0.0
    for weapon in unit["weapons"]:
        if weapon["kind"] == "dps":
            total += weapon["dps"] + weapon.get("add", 0.0) * drones_out
        elif weapon["kind"] == "ramp":
            total += ramp_dps(weapon["stages"], weapon["times"], now - weapon.get("ramp_from", unit.get("engaged", now)))
        else:
            total += weapon["damage"] / weapon["interval"]
    return total


def fight(bs_level, loadout, scenario, star, stats=None):
    """(won, seconds, hull left, damage dealt) for one Battleship with `loadout` against a scenario:
    {"stages": [[specs], ...], "legs": [distance, ...], "hex": distance, "cap": seconds, "survive": bool, "single_use": bool, "pulse_phase": 0 to 1,
     "arrivals": ((time, ship key, count), ...), "visitors": [[visitor, ...], ...], "artillery": [[gun, ...], ...]}.

    Stages are fought one after another. Before stage i the Battleship waits PLAYER_DEPART_TIME and flies legs[i] less its
    weapon range; the enemies there start at that range and fly in to their own. With "teleport_travel", a ready
    Teleport that reaches the sector (TELEPORT_REACH) replaces that leg by its prep and goes on cooldown. routes[i],
    when given, is the way flown instead: {"distance", "cross": [{"at": seconds into the flight, "guards": [specs]}]},
    each crossing a sector whose guards fight the Battleship for CROSS_EXPOSURE seconds as it passes. The clock, the cap
    and every time in the scenario count from the start of the first flight, except in a survival scenario, whose
    clock starts at the first engagement and whose cap is the time to stay alive. Module timers start at the first
    engagement.

    A visitor {"key", "at", "stay", "deadline"} joins its own stage once that stage is under way and its time has come.
    It leaves after `stay` seconds (an Interceptor moving on), and if it is still alive at `deadline` the fight is lost
    (a Destroyer finishing off the artifact planet). A gun {"key", "offset", "until", "busy"} is a covering Bomber out
    of reach that fires at the Battleship while its stage is under way, until it is killed at "until", except during
    the [from, to] spans in "busy", when it fires at another ship; its rockets fly "distance" when given. Destiny and Teleport take the Battleship one hex
    ("hex") away; it flies back and the fight resumes.

    With "single_use", modules that go off work once (Quantum Stars). loadout["quantum"] maps a fitted module key to
    (kind, level) for its Dark or Light upgrade. A `stats` dict receives "station_dealt", the damage done to bases,
    which keep it between attacks, "stages", [start, end or None] of each stage reached, and "hunted", [stage, time]
    of each hunted ship's death. Distances are along one line out from the Battleship; area damage hits every enemy
    within its radius of the impact on that line. A scenario with "ships" is several Battleships at once (fight_fleet)."""
    if scenario.get("ships"):
        return fight_fleet(bs_level, loadout, scenario, star, stats)
    stages = list(scenario["stages"])
    total_stages = len(stages)
    visitors = [[dict(v) for v in group] for group in (scenario.get("visitors") or [])]
    artillery = list(scenario.get("artillery") or [])
    arrivals = scenario.get("arrivals", ())
    cap = scenario.get("cap", FIGHT_CAP)
    survive = scenario.get("survive", False)
    quantum_rule = scenario.get("single_use", False)
    hex_distance = scenario.get("hex", 0.0)
    legs = list(scenario.get("legs", ()))
    routes = list(scenario.get("routes") or [])
    teleport_travel = scenario.get("teleport_travel", False)
    save_modules = scenario.get("save_modules", False)
    # Non-turret drones other than a Decoy never launch while an enemy gains damage from extra targets (AddDPSPerTarget,
    # the Hydras), because every such drone in the sector adds to that damage. "launch" sends the others out as soon
    # as they are ready, "hurt" holds Repair Drone and Decoy until hull falls below hurt_at.
    drone_tactic = scenario.get("drones", "launch")
    # "escort": a team-mate's ship draws the bases' fire, and as a second Battleship in the sector it turns Solitude off.
    escorted = scenario.get("escort", False)
    # "retreat_at": the attack ends, alive, once hull falls below this share; the ship flies back to refresh.
    retreat_at = scenario.get("retreat_at", 0.0)
    # Tactics the simulator searches: when Teleport escapes, when EMP and Suspend first go off ("open" with the first
    # fight, "hurt" once hull falls below CONTROL_HURT), and support drones ("hurt": Repair Drone and Decoy wait until
    # hull falls below hurt_at, as players launch them when they need repair).
    escape_hull = scenario.get("escape_hull", ESCAPE_HULL)
    control_tactic = scenario.get("control", "open")
    hurt_at = scenario.get("hurt_at", DRONES_HURT)
    bases_only = scenario.get("objective_bases", False)
    hunt_from = scenario.get("hunt_from", 0.0)
    # "destroyers" (DESTROYER_TACTICS): with "standoff", a dock in the band is there when standoff_roll falls below
    # standoff_chance() of your weapon range; otherwise you skim. "tele_finish": once the last enemy in a sector is a
    # Destroyer that will die within Teleport's prep, Teleport starts for the next sector, so that flight is saved.
    destroyer_tactic = scenario.get("destroyers", "standoff")
    tele_finish = scenario.get("tele_finish", True)
    standoff_roll = scenario.get("standoff_roll", 0.5)
    # Where the Storms of a sector are on their lap when you arrive, as a share of it.
    orbit_phase = scenario.get("orbit_phase", 0.5)
    dealt, station_dealt = [0.0], [0.0]
    stage_log, hunted_log = [], []
    step = FIGHT_STEP

    def spent(key):
        return quantum_rule and single_use_in_quantum(key)

    def again(key, now, delay):
        return math.inf if spent(key) else now + delay

    def finish(result):
        if stats is not None:
            stats["station_dealt"] = station_dealt[0]
            stats["stages"] = stage_log
            stats["hunted"] = hunted_log
        return result

    def lv(key):
        return module_level_for(key, bs_level)

    def P(key):
        return support_profile(key, star, lv(key))

    fitted = loadout_keys(loadout)
    quantum = {k: (choice[0], quantum_profile(k, choice[0], choice[1])) for k, choice in dict(loadout.get("quantum") or {}).items() if choice and k in fitted}

    def q(key, kind):
        entry = quantum.get(key)
        return entry[1] if entry and entry[0] == kind and entry[1] else None

    supports = loadout.get("supports", ())
    own_projectile_speed = 1.0 + (q("DeltaRocket", "light") or {}).get("speed_pct", 0.0)
    own_projectile_hp = 1.0 + (q("RocketDrone", "light") or {}).get("hp_pct", 0.0)
    unity = (q("Fortify", "light") or {}).get("unity", 0.0)
    fortify_dark = q("Fortify", "dark")
    weapon = dict(weapon_profile(loadout["weapon"], star, lv(loadout["weapon"])))
    if q("PlayerRocketLauncher", "dark"):
        weapon["damage"] *= 1.0 + q("PlayerRocketLauncher", "dark")["extra"]
    if weapon["kind"] == "projectile":
        weapon["speed"] *= own_projectile_speed
        weapon["hp"] *= own_projectile_hp
    laser_q = None
    if loadout["weapon"] == "Laser" and quantum.get("Laser") and quantum["Laser"][1]:
        laser_q = dict(quantum["Laser"][1], kind=quantum["Laser"][0], ready=0.0, until=-1.0)
    shield = ShieldState(loadout["shield"], star, lv(loadout["shield"]), quantum_rule) if loadout.get("shield") else None
    bonus = damage_bonus_fn(loadout, star, bs_level, quantum_rule, not escorted)
    hp = max_hp = battleship_hp(bs_level) * (1.0 + (q("OmegaShield", "light") or {}).get("hp_pct", 0.0))
    emp = P("EMP") if "EMP" in supports else None
    suspend = P("Suspend") if "Suspend" in supports else None
    rockets = [dict(P(key), key=key, next=0.0) for key in ROCKET_SUPPORTS if key in supports]
    for rocket in rockets:
        rocket["speed"] *= own_projectile_speed
        rocket["hp"] *= own_projectile_hp
        if rocket["key"] == "DeltaRocket" and q("DeltaRocket", "dark"):
            rocket["damage"] *= 1.0 + q("DeltaRocket", "dark")["damage_pct"]
            rocket["speed"] *= 1.0 + q("DeltaRocket", "dark")["speed_pct"]
    vengeance = dict(P("Vengeance"), armed_at=None, ready=0.0) if "Vengeance" in supports else None
    drones = [dict(drone_profile(k, star, lv(k)), next=0.0, until=-1.0, hp_left=0.0, start=0.0, active=False) for k in loadout.get("drones", ())]
    impacts, incoming = [], []

    def timed(key):
        return dict(P(key), ready=0.0, fire_at=None, once=spent(key)) if key in supports else None

    destiny = timed("Destiny")
    teleport = timed("Teleport")
    leap = timed("Leap")
    barrier = timed("Barrier")
    fortify_cfg = timed("Fortify")
    bond = dict(timed("Bond"), until=-1.0, unit=None) if "Bond" in supports else None
    amp = timed("DamageAmplifier")
    own_speed = battleship_speed(star)
    away_until = -1.0
    transits = []
    now = 0.0

    def reaches(index):
        hexes = max(1, round(legs[index] / hex_distance)) if hex_distance else 1
        return TELEPORT_REACH[min(hexes, len(TELEPORT_REACH)) - 1] * legs[index] <= teleport["radius"]

    def can_jump(index):
        return teleport_travel and teleport is not None and teleport["fire_at"] is None and now >= teleport["ready"] and reaches(index)

    def depart(index, jump):
        """When the Battleship reaches stage `index`'s fight, leaving now: after Teleport's prep with `jump`, else
        after the flight, through the guards of any sector its route crosses."""
        if index >= len(legs):
            return now
        if jump:
            teleport["ready"] = again("Teleport", now, teleport["delay"])
            return now + teleport["prep"]
        route = routes[index] if index < len(routes) and routes[index] else None
        start = now + PLAYER_DEPART_TIME
        for crossing in (route["cross"] if route else ()):
            transits.append({"at": start + crossing["at"], "until": start + crossing["at"] + CROSS_EXPOSURE, "guards": crossing["guards"]})
        return start + max(0.0, (route["distance"] if route else legs[index]) - weapon["range"]) / own_speed

    # Saved modules include Teleport, so the first flight is flown.
    jumped_first = not survive and not save_modules and bool(legs) and can_jump(0)
    engage_at = 0.0 if survive else depart(0, jumped_first)

    def start_modules(at):
        """Activated modules start their cycles at `at`: the first engagement, or the first guard fight when saved."""
        if shield:
            shield.next_activation = at
        for timer in drones + rockets:
            timer["next"] = at
        for cfg in (destiny, teleport, leap, bond):
            if cfg:
                cfg["ready"] = at
        return at

    modules_at = start_modules(math.inf if save_modules else engage_at)
    if jumped_first:
        teleport["ready"] = again("Teleport", 0.0, teleport["delay"])
    control_at = math.inf

    def return_time():
        # Guards stay in their own sector, so after a jump the Battleship flies back to them.
        if hex_distance:
            return PLAYER_DEPART_TIME + hex_distance / own_speed
        speeds = [e["speed"] for e in enemies if e["mobile"] and e["speed"] > 0]
        return SECTOR_DISTANCE / (sum(speeds) / len(speeds)) if speeds else SECTOR_DISTANCE / own_speed

    def in_window(cfg):
        since = now - modules_at
        if cfg is None or cfg["duration"] <= 0 or since < 0:
            return False
        return since < cfg["duration"] if cfg["once"] else (since % cfg["delay"]) < cfg["duration"]

    def dock_destroyer(unit):
        """A Destroyer flies to the planet and docks beside you, unless the tactic keeps you out of its blast."""
        radius = unit["blast"][1]
        if destroyer_tactic == "stay":
            unit["rest"] = DOCKED_DISTANCE
        elif standoff_roll < standoff_chance(weapon["range"]):
            unit["rest"] = (radius + weapon["range"]) / 2
        else:
            unit["rest"] = weapon["range"]
            unit["skim_from"] = now + SKIM_FIRST

    def placed(unit, start):
        if unit["blast"]:
            dock_destroyer(unit)
        if unit["mobile"]:
            unit["distance"] = max(unit["rest"], start)
        return unit

    def in_reach(unit):
        """A skimmed Destroyer is within reach only while you pass it."""
        since = now - unit["skim_from"] if unit.get("skim_from") is not None else None
        return since is None or (since >= 0 and since % SKIM_PERIOD < SKIM_WINDOW)

    def orbit_distance(unit):
        """How far a circling Storm is from you. You wait on its orbit, so the distance is a chord of that circle."""
        lap = unit["orbit"]["start"] + (now - unit["orbit"]["t0"]) / unit["orbit"]["period"]
        return 2.0 * unit["orbit"]["radius"] * abs(math.sin(math.pi * lap))

    # EMP, Alpha Shield and Suspend each blunt the enemy's attack, so one waits while another would make it wasted:
    # EMP while Alpha Shield is up, Alpha Shield while EMP holds the enemies, Suspend while either is on. Each goes
    # off as soon as it is ready and not held back, from the first fight ("open") or the first real damage ("hurt").
    control = {"emp_until": -1.0, "emp_ready": 0.0, "suspend_until": -1.0, "suspend_ready": 0.0}

    def control_started():
        return now >= (modules_at if control_tactic == "open" else control_at)

    def alpha_on():
        return shield is not None and shield.key == "AlphaShield" and now < shield.active_until

    def emp_update():
        if emp is not None and control_started() and now >= control["emp_ready"] and not alpha_on():
            control["emp_until"] = now + emp["duration"]
            control["emp_ready"] = again("EMP", now, emp["delay"])

    def suspend_update():
        if suspend is not None and control_started() and now >= control["suspend_ready"] and not emp_active() and not alpha_on():
            control["suspend_until"] = now + suspend["duration"]
            control["suspend_ready"] = again("Suspend", now, suspend["delay"])

    def emp_active():
        return now < control["emp_until"]

    def disabled(unit):
        """An enemy hit by EMP cannot move (LogicWaypointTravelComponent.IsOwnerMovementDisabled)."""
        return emp_active() and unit["emp_resist"] < 1.0 and position(unit) <= emp["radius"] + 300

    def shot_down(distance, speed, projectile_hp_left, impact, busy, mult):
        """Whether your weapon destroys an incoming rocket or dart before it lands. A weapon that is not a launcher also
        targets enemy projectiles within its range, nearest first, but only with a target slot no ship holds: each slot
        keeps its target until that target is gone (LogicCombatComponent). Pulse hits every projectile in range."""
        if not projectile_hp_left or not speed or weapon["kind"] == "projectile":
            return False
        exposed = min(distance, range_now) / speed
        if weapon["kind"] == "pulse":
            start = impact - exposed
            pulse = next_pulse if next_pulse >= start else next_pulse + math.ceil((start - next_pulse) / weapon["interval"]) * weapon["interval"]
            return pulse <= impact and weapon["dps"] * weapon["interval"] * mult >= projectile_hp_left
        if busy >= weapon["beams"]:
            return False
        per_slot = (weapon["stages"][0] if weapon["kind"] == "ramp" else weapon["dps"]) * mult
        kill = projectile_hp_left / per_slot if per_slot > 0 else math.inf
        if kill > exposed:
            return False
        if weapon["switch"]:
            pauses.append(impact - exposed + kill + weapon["switch"])
        return True

    def weapon_range():
        if fortify_dark and in_window(fortify_cfg):
            return weapon["range"] * (1.0 + fortify_dark["range_pct"])
        return weapon["range"]

    def position(unit):
        # The Battleship stops at its weapon range from a base.
        return range_now if unit["station"] else unit["distance"]

    enemies, guns = [], []
    stage_index, next_stage_at = -1, engage_at
    pending = sorted(arrivals, key=lambda a: a[0])
    target, ramp_target, ramp_seconds, next_shot, hold_until = None, None, 0.0, 0.0, 0.0
    # When the weapon may fire again after shooting down a projectile (Battery and Barrage pause after losing a target).
    pauses = []
    finish_at = None
    # Pulse's timer runs all the time, so a fight can start anywhere in its cycle; "pulse_phase" is how far through.
    next_pulse, mirror_next = engage_at + weapon.get("interval", 0.0) * scenario.get("pulse_phase", 0.5), engage_at + 2.0
    now = 0.0
    range_now = weapon["range"]

    def protected(unit):
        return unit["guard"] and any(e["key"] == unit["guard"] for e in enemies if e is not unit)

    def start_orbits():
        circling = [e for e in enemies if e.get("orbit") and "t0" not in e["orbit"]]
        for i, unit in enumerate(circling):
            unit["orbit"].update(t0=now, start=(orbit_phase + i / len(circling)) % 1.0)

    def can_target(unit):
        if protected(unit):
            return False
        if unit.get("hunted") and unit["distance"] > range_now:
            return False
        if (unit.get("orbit") and unit["distance"] > range_now) or not in_reach(unit):
            return False
        return unit["station"] or not unit["mobile"] or unit["distance"] >= weapon["min_range"]

    def spawn(spec):
        if isinstance(spec, dict) and spec.get("hunt"):
            # A hunted Bomber flees across its sector at its own speed, so the Battleship closes in at the difference;
            # its rockets, aimed at a fixed point, miss a Battleship that is on the move.
            unit = enemy_from_ship(spec["hunt"], star)
            unit.update(weapons=[], hunted=True, mobile=True, speed=max(own_speed - unit["speed"], 1.0), rest=range_now, distance=max(hunt_from, range_now))
            return unit
        return placed(fresh_enemy(spec, star), range_now)

    def threat(unit):
        dps = enemy_dps_against(unit, now, 0)
        if unit.get("period"):
            spawn = enemy_from_ship(unit["period"]["key"], star)
            dps += unit["period"]["count"] * enemy_dps_against(spawn, now, 0) * 5
        reaches = unit["mobile"] or unit["range"] >= range_now
        score = dps / max(unit["hp"], 1.0) if reaches else 0.0
        if unit["ally_shield"] and len(enemies) > 1:
            score += 1.0
        return score

    def damage_enemy(unit, amount):
        if amount <= 0:
            return
        if unit.get("shield"):
            amount = unit["shield"].absorb(now, amount, False)
        if not unit["ally_shield"]:
            for guard in enemies:
                if guard["ally_shield"] and guard["pool"] > 0 and guard is not unit:
                    taken = min(guard["pool"], amount)
                    guard["pool"] -= taken
                    amount -= taken
                    break
        dealt[0] += max(0.0, min(amount, unit["hp"]))
        if unit["station"]:
            station_dealt[0] += max(0.0, min(amount, unit["hp"]))
        unit["hp"] -= amount

    def cluster(primary, count):
        others = [e for e in enemies if e is not primary and can_target(e)]
        return [primary] + others[:max(0, count - 1)]

    def around(centre, radius):
        return [e for e in enemies if not protected(e) and abs(position(e) - centre) <= radius]

    def fires_at_you(unit):
        """Whether an enemy fires at your Battleship, or the Decoy drawing its fire, this step."""
        if away or (bond and now < bond["until"] and unit is bond["unit"]):
            return False
        if not unit["mobile"] and not unit["orbits"] and not (attacking_station and unit["range"] >= range_now):
            return False
        if escorted and unit["station"]:
            return False
        if unit["mobile"] and unit["distance"] > unit["rest"]:
            return False
        return not ((unit.get("orbit") and unit["distance"] > unit["range"]) or not in_reach(unit))

    def suspend_active():
        return now < control["suspend_until"]

    def fire_factors(unit, emp_on, suspend_on, amp_on):
        """EMP's factor on an enemy's damage, and the multiplier: Weapon Amplifier times Suspend is the base, and an
        opponent's own Solitude and Fortify are added to it."""
        factor = unit["emp_resist"] if emp_on and position(unit) <= emp["radius"] + 300 else 1.0
        base = 1.0
        if amp_on and not unit["station"] and (unit["mobile"] or unit["distance"] <= amp["radius"]):
            base = amp["factor"]
        if suspend_on and not unit["station"] and position(unit) <= suspend["radius"]:
            base *= suspend["factor"]
        return factor, base + (unit["bonus"](now) if unit.get("bonus") else 0.0)

    def interceptors():
        """(position, reach, damage per second) of each enemy weapon that shoots at your projectiles: one with a target
        slot (MaxTargets) that neither your Battleship nor a drone holds, or a pulse."""
        if away:
            return []
        flags = (emp_active(), suspend_active(), in_window(amp))
        out = []
        for unit in enemies:
            held = 1 + drones_out if fires_at_you(unit) else 0
            for w in unit["weapons"]:
                if w["kind"] == "projectile" or (not w.get("pulse") and w.get("slots", w.get("beams", 1)) <= held):
                    continue
                factor, unit_mult = fire_factors(unit, *flags)
                rate = (w["stages"][0] if w["kind"] == "ramp" else w["dps"]) * factor * unit_mult
                if rate > 0:
                    out.append((position(unit), unit["range"], rate))
        return out

    def intercepted(distance, speed, projectile_hp_left, linger):
        """(seconds after launch, position) where enemies destroy your projectile on its way out to `distance`, or None.
        Each enemy weapon fires at it while it is within that enemy's range. A projectile with no speed (Remote Bomb)
        sits where you are for `linger` seconds."""
        shooters = interceptors()
        if not speed:
            rate = sum(r for p, reach, r in shooters if p <= reach)
            return (projectile_hp_left / rate, 0.0) if rate > 0 and projectile_hp_left / rate <= linger else None
        windows = [(max(0.0, p - reach), min(distance, p + reach), r) for p, reach, r in shooters]
        windows = [w for w in windows if w[1] > w[0]]
        points = sorted({0.0, distance} | {x for w in windows for x in w[:2]})
        left = projectile_hp_left
        for a, b in zip(points, points[1:]):
            rate = sum(r for low, high, r in windows if low <= a and high >= b)
            if rate <= 0:
                continue
            need = left * speed / rate
            if need <= b - a:
                return ((a + need) / speed, a + need)
            left -= rate * (b - a) / speed
        return None

    def launch(unit, damage, speed, radius, single, extra=0.0, centre=None, hp=0.0, neutral=(0.0, 0.0)):
        """A projectile at `unit`. If enemies shoot it down, it makes its smaller `neutral` blast (damage, radius)
        where it was destroyed."""
        distance = position(unit)
        downed = intercepted(distance, speed, hp, extra) if hp else None
        if downed is None:
            impacts.append({"time": now + extra + (distance / speed if speed else 0.0), "damage": damage, "target": unit,
                            "radius": radius, "single": single, "centre": centre})
        elif neutral[0] > 0:
            impacts.append({"time": now + downed[0], "damage": neutral[0], "target": unit, "radius": neutral[1], "single": False, "centre": downed[1]})

    while now < cap:
        range_now = weapon_range()
        if next_stage_at is not None and now >= next_stage_at and stages:
            stage_index += 1
            stage = stages.pop(0)
            if modules_at == math.inf and not any(isinstance(spec, dict) and spec.get("hunt") for spec in stage):
                modules_at = start_modules(now)
            enemies.extend(spawn(spec) for spec in stage)
            start_orbits()
            guns = [dict(gun_profile(g["key"], star), next=now + g["offset"], until=g.get("until", math.inf), busy=g.get("busy", ()),
                         **({"distance": g["distance"]} if g.get("distance") else {}))
                    for g in (artillery[stage_index] if stage_index < len(artillery) else [])]
            stage_log.append([now, None])
            next_stage_at, target = None, None
        if next_stage_at is None and 0 <= stage_index < len(visitors):
            for visitor in visitors[stage_index]:
                if not visitor.get("joined") and now >= visitor["at"]:
                    unit = placed(enemy_from_ship(visitor["key"], star), range_now)
                    unit["leave_at"] = now + visitor["stay"] if visitor.get("stay") else math.inf
                    unit["deadline"] = visitor.get("deadline")
                    enemies.append(unit)
                    visitor["joined"] = True
        for crossing in transits:
            if not crossing.get("joined") and now >= crossing["at"]:
                for spec in crossing["guards"]:
                    unit = placed(fresh_enemy(spec, star), range_now)
                    unit["leave_at"] = crossing["until"]
                    enemies.append(unit)
                crossing["joined"] = True
                start_orbits()
        while pending and pending[0][0] <= now:
            _, key, count = pending.pop(0)
            enemies.extend(placed(enemy_from_ship(key, star), range_now) for _ in range(count))
        emp_update()
        for unit in enemies:
            held = bond and now < bond["until"] and unit is bond["unit"]
            if unit["mobile"] and unit["distance"] > unit["rest"] and not held and (unit.get("hunted") or not disabled(unit)):
                unit["distance"] = max(unit["rest"], unit["distance"] - unit["speed"] * step)
            if unit.get("orbit") and "t0" in unit["orbit"]:
                unit["distance"] = orbit_distance(unit)
        if shield:
            shield.update(now, step, shield.key == "AlphaShield" and emp_active())
        for unit in enemies:
            if unit.get("shield"):
                unit["shield"].update(now, step)
        drones_out = 0
        hydras = any(w.get("add") for e in enemies for w in e["weapons"])
        if control_tactic == "hurt" and control_at == math.inf and modules_at != math.inf and hp < max_hp * CONTROL_HURT:
            control_at = now
        suspend_update()
        for drone in drones:
            support = drone["heal"] or drone["taunts"]
            waiting = (hydras and not drone["taunts"] and not drone["turret"]) or (drone_tactic == "hurt" and support and hp >= max_hp * hurt_at)
            if now >= drone["next"] and not waiting:
                drone["start"], drone["until"] = now + drone["deploy"], now + max(drone["lifetime"], drone["deploy"])
                drone["next"] = again(drone["key"], now, max(drone["delay"], drone["lifetime"]))
                drone["hp_left"] = drone["hp"]
            if drone["until"] > 0 and now >= drone["until"] and drone["heal"]:
                hp = min(max_hp, hp + drone["heal"])
                drone["until"] = -1.0
            drone["active"] = drone["start"] <= now < drone["until"]
            if drone["active"]:
                drones_out += 1

        away = now < away_until
        candidates = [e for e in enemies if can_target(e)] if not away else []
        if target not in candidates:
            if target is not None and weapon["switch"]:
                hold_until = now + weapon["switch"]
            target = min(candidates, key=position) if candidates else None
        if pauses:
            hold_until = max([hold_until] + [p for p in pauses if p - weapon["switch"] <= now])
            pauses = [p for p in pauses if p - weapon["switch"] > now]
        landed = [i for i in impacts if i["time"] <= now]
        if landed:
            impacts = [i for i in impacts if i["time"] > now]
            for impact in landed:
                primary = impact["target"] if impact["target"] in enemies else None
                if impact["single"]:
                    if primary is not None:
                        damage_enemy(primary, impact["damage"])
                    continue
                if impact["centre"] is not None:
                    hits = around(impact["centre"], impact["radius"])
                else:
                    primary = primary if primary is not None else target
                    hits = around(position(primary), impact["radius"]) if primary is not None else []
                for unit in hits:
                    damage_enemy(unit, impact["damage"])
        arrived = [i for i in incoming if i[0] <= now]
        if arrived:
            incoming = [i for i in incoming if i[0] > now]
            for arrival in arrived:
                hp -= shield.absorb(now, arrival[1], arrival[2]) if shield else arrival[1]
        attacking_station = bool(target and not target["mobile"])
        amp_on = in_window(amp)
        amp_base = amp["factor"] if amp_on else 1.0
        laser_dark = laser_q is not None and laser_q["kind"] == "dark" and now < laser_q["until"]
        mult = amp_base + bonus(now - modules_at) + (laser_q["damage_mod"] - 1.0 if laser_dark else 0.0)
        if weapon["kind"] == "pulse" and now >= next_pulse:
            if not away:
                for unit in [e for e in enemies if not protected(e) and position(e) <= weapon["range"]]:
                    damage_enemy(unit, weapon["dps"] * weapon["interval"] * mult)
            next_pulse = now + weapon["interval"]
        if target and now >= hold_until:
            if weapon["kind"] == "projectile":
                if now >= next_shot:
                    launch(target, weapon["damage"] * mult, weapon["speed"], weapon["radius"], weapon["single"], hp=weapon["hp"],
                           neutral=(weapon["neutral"][0] * mult, weapon["neutral"][1]))
                    next_shot = now + weapon["interval"]
            elif weapon["kind"] == "ramp":
                hits = [target] if weapon["beams"] == 1 else cluster(target, weapon["beams"])
                if weapon["beams"] == 1 and target is not ramp_target:
                    ramp_target, ramp_seconds = target, 0.0
                # A multi-beam laser only charges while it has more than one target in range (LogicModule.GetDamagePerFrame).
                if weapon["beams"] == 1 or len(candidates) > 1:
                    stage_dps = ramp_dps(weapon["stages"], weapon["times"], ramp_seconds)
                    ramp_seconds += step
                else:
                    stage_dps, ramp_seconds = weapon["stages"][0], 0.0
                base_damage = stage_dps * step
                for unit in hits:
                    damage_enemy(unit, base_damage * mult)
                # The Laser's Quantum effect is switched on once the beam reaches full charge.
                if laser_q and now >= laser_q["ready"] and ramp_seconds - step >= weapon["times"][1]:
                    laser_q["until"] = now + laser_q["duration"]
                    laser_q["ready"] = math.inf if quantum_rule else now + laser_q["cooldown"]
                if laser_q and laser_q["kind"] == "light" and now < laser_q["until"]:
                    hp = min(max_hp, hp + laser_q["heal_pct"] * base_damage * len(hits))
            elif weapon["kind"] == "barrage":
                extra = min(max(0, sum(1 for e in enemies if not e["station"]) - 1), weapon["cap"])
                damage_enemy(target, (weapon["dps"] + weapon["add"] * extra) * mult * step)
            elif weapon["kind"] == "dps":
                for unit in cluster(target, weapon["beams"]):
                    damage_enemy(unit, weapon["dps"] * mult * step)
        if target:
            drone_mult = amp_base + (unity if unity and in_window(fortify_cfg) else 0.0)
            for drone in drones:
                if drone["active"] and drone["dps"]:
                    damage_enemy(target, drone["dps"] * step * drone_mult)
            for rocket in rockets:
                if now >= rocket["next"]:
                    if rocket["key"] == "RemoteBomb":
                        # Dropped where the Battleship is; it arms once an enemy ship is within its blast radius.
                        if not any(not e["station"] and position(e) <= rocket["radius"] for e in enemies):
                            continue
                        launch(target, rocket["damage"], 0.0, rocket["radius"], False, rocket["trigger"], centre=0.0, hp=rocket["hp"], neutral=rocket["neutral"])
                    else:
                        launch(target, rocket["damage"], rocket["speed"], rocket["radius"], False, rocket["trigger"], hp=rocket["hp"], neutral=rocket["neutral"])
                    rocket["next"] = again(rocket["key"], now, rocket["delay"])
        if shield and shield.key == "MirrorShield" and now >= mirror_next:
            for unit in [e for e in enemies if e["mobile"] and e["distance"] <= 1200]:
                damage_enemy(unit, shield.reflect * shield.mirror_pct)
            shield.reflect, mirror_next = 0.0, now + 2.0

        mobiles = [e for e in enemies if e["mobile"]]
        if destiny and not away and mobiles and now >= destiny["ready"]:
            if destiny["fire_at"] is None:
                destiny["fire_at"] = now + destiny["prep"]
            elif now >= destiny["fire_at"]:
                for unit in [e for e in mobiles if e["distance"] <= destiny["radius"] + 400]:
                    damage_enemy(unit, destiny["damage"])
                away_until, destiny["ready"], destiny["fire_at"] = now + return_time(), again("Destiny", now, destiny["delay"]), None
                incoming = []
                if bond:
                    bond["until"] = -1.0
        if teleport and not away and enemies and hp < max_hp * escape_hull and now >= teleport["ready"]:
            if teleport["fire_at"] is None:
                teleport["fire_at"] = now + teleport["prep"]
            elif now >= teleport["fire_at"]:
                away_until, teleport["ready"], teleport["fire_at"] = now + return_time(), again("Teleport", now, teleport["delay"]), None
                incoming = []
                if bond:
                    bond["until"] = -1.0
        # Leap needs one of the Battleship's drones that is firing, and turrets do not count.
        firing = any(d["active"] and d["dps"] and not d["turret"] for d in drones)
        if leap and not away and firing and enemies and now >= leap["ready"]:
            if leap["fire_at"] is None:
                leap["fire_at"] = now + leap["prep"]
            elif now >= leap["fire_at"]:
                hits = [e for e in mobiles] + ([target] if target is not None and not target["mobile"] else [])
                for unit in hits:
                    damage_enemy(unit, leap["damage"])
                leap["ready"], leap["fire_at"] = again("Leap", now, leap["delay"]), None
        if bond and bond["unit"] is not None and now >= bond["until"] and "bond_saved" in bond["unit"]:
            bond["unit"]["distance"] = bond["unit"].pop("bond_saved")
        if bond and not away and now >= bond["ready"]:
            reachable = [e for e in mobiles if e["range"] < range_now and not e["station"]]
            if reachable:
                bond["unit"] = max(reachable, key=threat)
                bond["unit"]["bond_saved"] = bond["unit"]["distance"]
                bond["unit"]["distance"] = range_now
                bond["until"], bond["ready"] = now + bond["duration"], again("Bond", now, bond["delay"])
        barrier_on = in_window(barrier)

        emp_on = emp_active()
        busy = min(weapon["beams"], len(candidates))
        suspend_on = suspend_active()
        non_turret = sum(1 for d in drones if d["active"] and not d["turret"])
        single = 0.0
        for unit in enemies:
            if not fires_at_you(unit):
                continue
            unit.setdefault("engaged", now)
            factor, unit_mult = fire_factors(unit, emp_on, suspend_on, amp_on)
            for w in unit["weapons"]:
                if w["kind"] == "projectile":
                    if now >= w["next"]:
                        travel = unit["distance"] / w["speed"] if w.get("speed") else 0.0
                        blocked = barrier_on and not w.get("ignore_barrier")
                        if not blocked and not shot_down(unit["distance"], w.get("speed"), w.get("hp"), now + travel, busy, mult):
                            incoming.append((now + travel, w["damage"] * factor * unit_mult, w.get("area", True)))
                        w["next"] = now + w["interval"]
                elif w["kind"] == "ramp":
                    # A multi-beam laser stays uncharged while the Battleship is its only target.
                    if w.get("beams", 1) > 1 and not drones_out:
                        w["ramp_from"] = now
                    ramp_from = w.setdefault("ramp_from", unit["engaged"])
                    single += ramp_dps(w["stages"], w["times"], now - ramp_from) * factor * unit_mult * step
                else:
                    extra = min(non_turret, w.get("cap", 8)) if w.get("add") else 0
                    single += (w["dps"] + w.get("add", 0.0) * extra) * factor * unit_mult * step
        if not away and next_stage_at is None:
            for gun in guns:
                if now >= gun["next"]:
                    impact = now + gun["distance"] / gun["speed"]
                    blocked = barrier_on and not gun["ignore_barrier"]
                    aimed = now < gun["until"] and not any(start <= now < end for start, end in gun["busy"])
                    if aimed and not blocked and not shot_down(gun["distance"], gun["speed"], gun.get("hp"), impact, busy, mult):
                        incoming.append((impact, gun["damage"], gun["area"]))
                    gun["next"] = now + gun["interval"]
        # Enemies keep their target; only a taunting drone (the Decoy) makes them re-pick, so it draws their direct
        # fire until it is shot down. A drone shot down stops counting as a target, and heals its combat amount if any.
        for drone in drones:
            if single > 0 and drone["active"] and drone["taunts"] and drone["hp"] > 0:
                soaked = min(drone["hp_left"], single)
                drone["hp_left"] -= soaked
                single -= soaked
                if drone["hp_left"] <= 0:
                    drone["active"], drone["until"] = False, -1.0
                    hp = min(max_hp, hp + drone["combat_heal"])
        if single > 0:
            hp -= shield.absorb(now, single, False) if shield else single

        dead = [e for e in enemies if e["hp"] <= 0]
        if dead:
            enemies = [e for e in enemies if e["hp"] > 0]
            for unit in dead:
                if unit.get("hunted"):
                    hunted_log.append([stage_index, now])
                if unit["blast"] and not away and unit.get("skim_from") is None and position(unit) <= unit["blast"][1]:
                    hp -= shield.absorb(now, unit["blast"][0], True) if shield else unit["blast"][0]
                enemies.extend(placed(enemy_from_ship(k, star), unit["distance"]) for k in unit["spawns"])
        for unit in list(enemies):
            period = unit.get("period")
            if period and now >= period["next"]:
                enemies.extend(placed(enemy_from_ship(period["key"], star), unit["distance"]) for _ in range(period["count"]))
                period["next"] = now + period["every"]
        if any(e.get("leave_at", math.inf) <= now for e in enemies):
            enemies = [e for e in enemies if e.get("leave_at", math.inf) > now]
        for unit in enemies:
            if unit["blast"]:
                marks = unit.setdefault("marks", [])
                marks.append((now, unit["hp"]))
                while now - marks[0][0] > 2.0:
                    marks.pop(0)
        next_leg = total_stages - len(stages)
        if tele_finish and teleport and finish_at is None and stages and not away and teleport["fire_at"] is None and now >= teleport["ready"] \
                and len(enemies) == 1 and enemies[0]["blast"] and (next_leg >= len(legs) or reaches(next_leg)):
            first_time, first_hp = enemies[0]["marks"][0]
            rate = (first_hp - enemies[0]["hp"]) / (now - first_time) if now > first_time else 0.0
            if rate > 0 and enemies[0]["hp"] / rate <= teleport["prep"]:
                finish_at = now + teleport["prep"]
                teleport["ready"] = again("Teleport", now, teleport["delay"])
        if vengeance:
            if hp <= vengeance["threshold"] and vengeance["armed_at"] is None and now >= vengeance["ready"]:
                vengeance["armed_at"] = now
            if vengeance["armed_at"] is not None and now - vengeance["armed_at"] >= vengeance["prep"]:
                for unit in [e for e in enemies if e["mobile"] or e["distance"] <= vengeance["radius"]]:
                    damage_enemy(unit, vengeance["damage"])
                vengeance["armed_at"], vengeance["ready"] = None, again("Vengeance", now, vengeance["delay"])
        if hp <= 0:
            return finish((False, now, 0.0, dealt[0]))
        if retreat_at and enemies and hp < max_hp * retreat_at:
            return finish((False, now, hp, dealt[0]))
        if any(e.get("deadline") is not None and now >= e["deadline"] for e in enemies):
            return finish((False, now, hp, dealt[0]))
        # A Quantum attack is won once its base is destroyed, whatever else is still in the sector.
        if bases_only and next_stage_at is None and not stages and not any(e["station"] for e in enemies):
            return finish((True, now, hp, dealt[0]))
        if not enemies and next_stage_at is None:
            if stage_log:
                stage_log[-1][1] = now
            if not stages:
                return finish((True, now, hp, dealt[0]))
            if finish_at is not None:
                next_stage_at, finish_at, guns = finish_at, None, []
            else:
                index = total_stages - len(stages)
                next_stage_at, guns = depart(index, can_jump(index)), []
        if finish_at is not None and now >= finish_at:
            # The jump goes ahead; anything still alive is left behind, as with an escape, and you fly back to it.
            if enemies:
                away_until, incoming = now + return_time(), []
                if bond:
                    bond["until"] = -1.0
            finish_at = None
        now += step
    return finish((bool(survive), now, hp, dealt[0]))


def fight_score(result):
    """Wins rank by time, then hull left; lost fights by the damage they dealt, the progress made, then time lasted."""
    won, seconds, hull, dealt = result[:4]
    return (1, -seconds, hull) if won else (0, dealt, seconds)


def survival_score(result):
    alive, seconds, hull, dealt = result
    if not alive:
        return (0, seconds, dealt, 0)
    finished = seconds < SURVIVAL_TIME
    return (1, round(hull), 1 if finished else 0, -seconds if finished else dealt)


def describe_survival(result, max_hp):
    alive, seconds, hull, dealt = result
    if not alive:
        return f"Destroyed after {fmt_seconds(seconds)}"
    if seconds < SURVIVAL_TIME:
        return f"Wins in {fmt_seconds(seconds)}, {hull / max_hp * 100:.0f}% hull left"
    return f"Alive after {fmt_seconds(SURVIVAL_TIME)}, {hull / max_hp * 100:.0f}% hull left"


def survival_scenario(scenario):
    return dict(scenario, cap=SURVIVAL_TIME, survive=True)


def describe_result(result, max_hp):
    won, seconds, hull, dealt = result[:4]
    if won:
        return f"Wins in {fmt_seconds(seconds)}, {hull / max_hp * 100:.0f}% hull left"
    progress = f"{fmt_number(str(round(dealt)))} damage dealt"
    if hull > 0:
        return f"Not finished in time ({fmt_seconds(seconds)}), {progress}"
    return f"Destroyed after {fmt_seconds(seconds)}, {progress}"


def module_allowed_here(key, code):
    return MODULE_IS_PUBLIC.get(key) and module_allowed(key, code)


def best_loadout(bs_level, scenario, star, keep=2, exclude=(), score=fight_score, seeds=()):
    """Greedy search: best weapon and shield pairs first, then combat modules and drones one slot at a time.
    Loadouts in `seeds` are scored too, since a greedy search can miss a combination found another way."""
    slots = battleship_slots(bs_level)
    ok = lambda k: module_allowed_here(k, star) and module_available(k, bs_level) and k not in exclude
    weapons = [w for w in WEAPON_KEYS if ok(w)] + ["WeakBattery"]
    shields = [s for s in SHIELD_POOL if ok(s)] if slots.get("Shield") else []
    supports = [s for s in SUPPORT_POOL if ok(s)]
    drones = [d for d in MODULES if ok(d) and combat_drone(d)]
    cache = {}

    def run(loadout):
        key = (loadout["weapon"], loadout.get("shield"), tuple(sorted(loadout.get("supports", ()))), tuple(sorted(loadout.get("drones", ()))))
        if key not in cache:
            cache[key] = fight(bs_level, loadout, scenario, star)
        return cache[key]

    pairs = []
    for weapon in weapons:
        for shield in shields or [None]:
            loadout = {"weapon": weapon, "shield": shield, "supports": (), "drones": ()}
            pairs.append((score(run(loadout)), loadout))
    pairs.sort(key=lambda p: p[0], reverse=True)
    best = None
    for _, loadout in pairs[:keep]:
        for slot_name, pool, count in (("supports", supports, slots.get("Support", 0)), ("drones", drones, slots.get("Drone", 0))):
            for _ in range(count):
                options = [m for m in pool if m not in loadout[slot_name]]
                if not options:
                    break
                trial = max(options, key=lambda m: score(run(dict(loadout, **{slot_name: loadout[slot_name] + (m,)}))))
                loadout = dict(loadout, **{slot_name: loadout[slot_name] + (trial,)})
        result = run(loadout)
        if best is None or score(result) > score(best[1]):
            best = (loadout, result)
    for seed in seeds:
        result = run(seed)
        if score(result) >= score(best[1]):
            best = (seed, result)
    return best[0], best[1], cache


def guard_keys(level, dark=False):
    """Ship keys of the strongest artifact guard group at a Red or Dark Red Star level."""
    variant = 1 if dark else 0
    best, best_hp = None, -1.0
    for group in red_artifact_groups(level, dark):
        keys = []
        for column, label in GROUP_COLUMNS:
            keys += [ENEMY_VARIANTS[label][variant] or ENEMY_VARIANTS[label][0]] * count_max(CERB_GROUPS[group][column])
        hp = total_hp([ship_target(k) for k in keys])
        if keys and hp > best_hp:
            best, best_hp = keys, hp
    return best or []


def hex_step(system_row):
    """Centre-to-centre distance between neighbouring sectors of a star map."""
    return math.sqrt(3) * float(system_row["HexCellEdgeSize"] or 0)


def red_star_plan(level, dark=False):
    """What a Red or Dark Red Star level holds besides the artifact guards, from the map generator and the Cerberus AI:
    - flights of at least 2 hexes, because artifact sectors are never next to a gate (SpawnPctPerGateDistance);
    - covering Bombers near every artifact sector from level 7 (HPBC, a minimum and a maximum);
    - Destroyers, each flying from the star at MinDestroyerSpawnTime to MaxDestroyerSpawnTime to its own planet sector,
      artifact sectors first, then destroying the planet (planet MaxHealth against PlanetDamagePerSecFP);
    - Interceptors on the map from the start, moving between artifact sectors every AIUpdateIntervalSeconds."""
    variant = 1 if dark else 0
    row = SYSTEMS["DarkRedStar" if dark else "RedStar"][level]
    sector_rows = DARK_SECTORS if dark else RED_SECTORS
    pick = lambda label: ENEMY_VARIANTS[label][variant] or ENEMY_VARIANTS[label][0]
    destroyer, interceptor, bomber = pick("Destroyer"), pick("Interceptor"), pick("Bomber")
    artifact_row = next((s for s in sector_rows if s["Name"].endswith(f"ArtifactPlanet_Lv{level}")), None)
    planet = PLANETS.get((artifact_row or {}).get("PlanetTypes", "").split("!")[0], {})
    planet_hp_fp = 10000 * float(planet.get("MaxHealth") or 1000)
    hpbc = [int(x) for x in (row.get("HPBC") or "").split("!") if x]
    return {"sectors": max(1, int(row["NumMaxPlanets"] or 1)), "hex": hex_step(row), "edge": float(row["HexCellEdgeSize"] or 0),
            "ships": max(1, int(row["MaxBattleshipsPerPlayer"] or 1)),
            "hexes": [2, max(2, int(row["MaxSectorDistanceToMaxPlanet"] or 2))],
            "lifetime": float(row["Lifetime"] or FIGHT_CAP),
            "destroyer": {"key": destroyer, "count": int(row["DestroyersToSpawn"] or 0), "speed": float(SHIPS[destroyer][0]["Speed_RS"]),
                          "destroy_time": planet_hp_fp / float(SHIPS[destroyer][0].get("PlanetDamagePerSecFP") or 55550)},
            "interceptor": {"key": interceptor, "count": int(row["InterceptorsToSpawn"] or 0),
                            "stay": float(SHIPS[interceptor][0].get("AIUpdateIntervalSeconds") or 15)},
            "bomber": {"key": bomber, "min": hpbc[0] if hpbc else 0, "max": hpbc[-1] if hpbc else 0}}


BOMBER_TACTICS = ("hunt", "dodge", "stand")
# Maps the game's own generator made, written by the harness in export mode: one JSON object a line per map.
MAPS_DIR = os.path.join(os.path.dirname(os.path.abspath(TEXT_DIR)), "maps")


def red_star_maps(level, dark=False):
    """The exported maps of a Red or Dark Red Star level, the most typical first: the map whose number of Bomber
    sectors is nearest the median, then by seed. Empty when no maps were exported."""
    path = os.path.join(MAPS_DIR, f"{'darkred' if dark else 'red'}-{level}.jsonl")
    if not os.path.exists(path):
        return []
    with open(path, encoding="utf-8") as fh:
        maps = [json.loads(line) for line in fh if line.strip()]
    bomber = red_star_plan(level, dark)["bomber"]["key"]
    counts = [sum(1 for sector in m["sectors"] if bomber in sector["ships"]) for m in maps]
    median = sorted(counts)[len(counts) // 2]
    return [m for _, m in sorted(zip(counts, maps), key=lambda pair: (abs(pair[0] - median), pair[1]["seed"]))]


def hex_apart(a, b):
    """Sectors between two hex cells (q, r), as LogicSector.HexDistance counts them."""
    return (abs(a[0] - b[0]) + abs(a[0] + a[1] - b[0] - b[1]) + abs(a[1] - b[1])) // 2


def red_run(star_map, plan, ships, tactic="hunt"):
    """One Red or Dark Red Star on an exported map, cleared by `ships` Battleships at once, each alone in its sectors so
    Solitude stays on. With "hunt" every Bomber is killed first: in each round every ship, the one with the least enemy
    HP so far first, takes the nearest Bomber sector left and destroys everything in it. Then, in the same rounds, the
    ships take the artifact sectors at the star's top level. Each flight is the hex distance between sectors. Destroyers
    leave the star at MinDestroyerSpawnTime for the planets the game's own AI picks (the highest SectorDataIndex not
    already taken, LogicDestroyerAIHandler). Interceptors join a ship's first artifact sector for their stay. Ships
    Teleport between sectors when they can (fight()'s "teleport_travel"). The "map" entry lets fight_fleet() add what
    depends on the other ships: Bombers next to a ship's sector firing at it until they are killed (none with
    "dodge", and with "stand" none are killed), and the guards of the sectors a flight crosses."""
    bomber, interceptor = plan["bomber"]["key"], plan["interceptor"]["key"]
    sectors = star_map["sectors"]
    top = max([sector["level"] for sector in sectors] + [0])
    tops = [sector for sector in sectors if top > 0 and sector["level"] == top]
    routes = [{"at": tuple(star_map["entry"]), "load": 0.0, "sectors": []} for _ in range(ships)]

    def weight(sector):
        return sum(float(SHIPS[key][0]["HP"]) for key in sector["ships"] if key != interceptor)

    def deal(pool):
        pool = list(pool)
        while pool:
            for route in sorted(routes, key=lambda r: r["load"]):
                if not pool:
                    break
                sector = min(pool, key=lambda c: hex_apart(route["at"], (c["q"], c["r"])))
                pool.remove(sector)
                route["sectors"].append(sector)
                route["at"], route["load"] = (sector["q"], sector["r"]), route["load"] + weight(sector)

    if tactic == "hunt":
        deal([sector for sector in sectors if bomber in sector["ships"] and sector not in tops])
    deal(tops)
    planets = sorted([sector for sector in sectors if sector["level"] > 0], key=lambda c: -c["index"])
    targeted = planets[:plan["destroyer"]["count"]]
    d = plan["destroyer"]
    parts, interceptors = [], plan["interceptor"]["count"]
    for number, route in enumerate(routes):
        if not route["sectors"]:
            continue
        stages, legs, visitors, cells = [], [], [], []
        at = tuple(star_map["entry"])
        first_top = True
        for sector in route["sectors"]:
            here = (sector["q"], sector["r"])
            cells.append(here)
            stages.append([{"hunt": key} if key == bomber else key for key in sector["ships"] if key != interceptor])
            legs.append(hex_apart(at, here) * plan["hex"])
            at = here
            group = []
            if sector in targeted:
                arrive = REINFORCEMENT_TIME + DEPART_TIME + hex_apart((0, 0), here) * plan["hex"] / d["speed"]
                group.append({"key": d["key"], "at": arrive, "stay": None, "deadline": arrive + d["destroy_time"]})
            if sector in tops and first_top:
                first_top = False
                group += [{"key": interceptor, "at": 0.0, "stay": plan["interceptor"]["stay"], "deadline": None}
                          for k in range(interceptors) if k % ships == number]
            visitors.append(group)
        parts.append({"stages": stages, "legs": legs, "visitors": visitors, "cells": cells})
    offsets = [[0.0] * sector["ships"].count(bomber) for sector in sectors]
    return {"ships": parts, "hex": plan["hex"], "hunt_from": plan["edge"], "teleport_travel": True,
            "map": {"entry": tuple(star_map["entry"]), "sectors": sectors, "bomber": bomber, "interceptor": interceptor,
                    "tactic": tactic, "offsets": offsets}}


# LogicHexGridMap.AdjacentCellIndices, in the game's order.
HEX_DIRECTIONS = ((0, 1), (1, 0), (1, -1), (0, -1), (-1, 0), (-1, 1))


def hex_routes(start, end, length, grid):
    """Every way from one hex cell to another in `length` steps through the cells of `grid`, as the cells passed on
    the way, found in HEX_DIRECTIONS order."""
    found = []

    def walk(at, path):
        left = length - len(path)
        if left == 0:
            if at == end:
                found.append(path[:-1])
            return
        for dq, dr in HEX_DIRECTIONS:
            cell = (at[0] + dq, at[1] + dr)
            if cell in grid and cell != start and cell not in path and hex_apart(cell, end) <= left - 1:
                walk(cell, path + [cell])

    walk(start, [])
    return found


def fleet_second_pass(star_map, parts, firsts, hex_step, speed):
    """What fight_fleet() adds to each ship's part from a first run of all of them, or None when it adds nothing.
    `firsts` holds each part's (result, stats) from that run.
    - Covering Bombers: every Bomber in a sector next to the one a ship fights in fires at it until the first run
      killed it, except while it fires at another ship: one in its own sector, or one next to it that comes earlier in
      `parts` (LogicBomberAIHandler fires one volley a player, at that player's nearest ship).
    - Routes: a flight of two or more hexes passes the sectors between. Guards in a sector the first run had not
      cleared by the time this flight left fight the ship as it passes. The ship takes a shortest way round them if
      there is one, else a way one hex longer, else the shortest way past the guards with the least HP."""
    sectors, bomber, interceptor = star_map["sectors"], star_map["bomber"], star_map["interceptor"]
    by_cell = {(sector["q"], sector["r"]): sector for sector in sectors}
    radius = max(max(abs(q), abs(r), abs(q + r)) for q, r in list(by_cell) + [tuple(star_map["entry"])])
    grid = {(q, r) for q in range(-radius, radius + 1) for r in range(-radius, radius + 1) if abs(q + r) <= radius}
    cleared, killed, presence = {}, {}, []
    for number, (part, (result, first)) in enumerate(zip(parts, firsts)):
        for index, (start, end) in enumerate(first["stages"]):
            cell = tuple(part["cells"][index])
            presence.append((number, cell, start, result[1] if end is None else end))
            if end is not None:
                cleared[cell] = min(cleared.get(cell, math.inf), end)
        deaths = {}
        for index, when in first["hunted"]:
            deaths.setdefault(index, []).append(when)
        for index, times in deaths.items():
            for j, when in enumerate(times):
                killed[(tuple(part["cells"][index]), j)] = when

    def guards(cell):
        return [key for key in by_cell[cell]["ships"] if key not in (bomber, interceptor)] if cell in by_cell else []

    def weight(cell):
        return sum(float(SHIPS[key][0]["HP"]) for key in guards(cell))

    def route(start, end, leave):
        hexes = hex_apart(start, end)
        if hexes <= 1:
            return None
        guarded = lambda cell: bool(guards(cell)) and cleared.get(cell, math.inf) > leave
        shortest = hex_routes(start, end, hexes, grid)
        if any(not any(guarded(cell) for cell in way) for way in shortest):
            return None
        if any(not any(guarded(cell) for cell in way) for way in hex_routes(start, end, hexes + 1, grid)):
            return {"distance": (hexes + 1) * hex_step, "cross": []}
        way = min(shortest, key=lambda w: sum(weight(cell) for cell in w if guarded(cell)))
        return {"distance": hexes * hex_step, "cross": [{"at": (j + 1) * hex_step / speed - CROSS_EXPOSURE / 2, "guards": guards(cell)}
                                                         for j, cell in enumerate(way) if guarded(cell)]}

    def covering(number, here):
        guns = []
        if star_map["tactic"] == "dodge":
            return guns
        for i, sector in enumerate(sectors):
            cell = (sector["q"], sector["r"])
            if hex_apart(cell, here) != 1:
                continue
            busy = [[start, end] for who, place, start, end in presence
                    if who != number and (place == cell or (who < number and hex_apart(place, cell) == 1))]
            # the harness cross mode with --stay: rockets from the sector next door land a median 21 s after
            # launch, a sector width at rocket speed.
            for j in range(sector["ships"].count(bomber)):
                guns.append({"key": bomber, "offset": star_map["offsets"][i][j], "until": killed.get((cell, j), math.inf), "busy": busy,
                             "distance": hex_step})
        return guns

    second, adds = [], False
    for number, (part, (_, first)) in enumerate(zip(parts, firsts)):
        routes, artillery = [], []
        at = tuple(star_map["entry"])
        for index, cell in enumerate(part["cells"]):
            cell = tuple(cell)
            ended = first["stages"][index - 1][1] if 0 < index <= len(first["stages"]) else None
            routes.append(route(at, cell, 0.0 if index == 0 else (math.inf if ended is None else ended)))
            artillery.append(covering(number, cell))
            adds = adds or routes[-1] is not None or bool(artillery[-1])
            at = cell
        second.append(dict(part, routes=routes, artillery=artillery))
    return second if adds else None


def fight_fleet(bs_level, loadout, scenario, star, stats=None):
    """fight() for a scenario with "ships": each part is one Battleship's own run on the same clock. Won if every ship
    wins; the time is the slowest ship's, the hull the lowest any ship has left, the damage all of theirs. With a "map"
    (red_run), the parts run twice: the first run gives when sectors were cleared and Bombers killed, and the second
    adds the covering Bombers and the crossed guards that depend on them (fleet_second_pass)."""
    shared = {key: value for key, value in scenario.items() if key not in ("ships", "map")}

    def run(parts):
        out = []
        for part in parts:
            part_stats = {}
            out.append((fight(bs_level, loadout, dict(shared, **part), star, part_stats), part_stats))
        return out

    runs = run(scenario["ships"])
    if scenario.get("map"):
        second = fleet_second_pass(scenario["map"], scenario["ships"], runs, scenario.get("hex", 0.0), battleship_speed(star))
        if second is not None:
            runs = run(second)
    results = [result for result, _ in runs]
    station = sum(part_stats["station_dealt"] for _, part_stats in runs)
    if stats is not None:
        stats["station_dealt"] = station
    return (all(r[0] for r in results), max(r[1] for r in results), min(r[2] for r in results), sum(r[3] for r in results))


def red_scenario(plan, groups, tactic="hunt"):
    """A Red or Dark Red Star run under one way of dealing with the covering Bombers (BOMBER_TACTICS):
    - hunt: before each artifact sector, fly to its Bombers' sector next door, run them down and kill them, then fly
      the last hex to the guards. Activated modules are saved for the first guard fight.
    - dodge: keep moving whenever a Bomber rocket is coming, so none land.
    - stand: stay put and take every rocket.
    `groups` holds the guard ships of each artifact sector, in the order they are fought. The fixed run flies 2 hexes
    to each artifact sector, sends the Destroyers at the earliest time, uses the fewest Bombers, and puts every
    Interceptor in the first sector."""
    hexes = 2
    arrive = REINFORCEMENT_TIME + DEPART_TIME + hexes * plan["hex"] / plan["destroyer"]["speed"]
    bombers = plan["bomber"]["min"]
    hunting = tactic == "hunt" and bombers > 0
    stages, legs, visitors, artillery = [], [], [], []
    for i, guards in enumerate(groups):
        group = []
        if i < plan["destroyer"]["count"]:
            group.append({"key": plan["destroyer"]["key"], "at": arrive, "stay": None, "deadline": arrive + plan["destroyer"]["destroy_time"]})
        if i == 0:
            group += [{"key": plan["interceptor"]["key"], "at": 0.0, "stay": plan["interceptor"]["stay"], "deadline": None}
                      for _ in range(plan["interceptor"]["count"])]
        if hunting:
            stages.append([{"hunt": plan["bomber"]["key"]} for _ in range(bombers)])
            legs.append((hexes - 1) * plan["hex"])
            visitors.append([])
            artillery.append([])
            stages.append(guards)
            legs.append(plan["hex"])
        else:
            stages.append(guards)
            legs.append(hexes * plan["hex"])
        visitors.append(group)
        artillery.append([{"key": plan["bomber"]["key"], "offset": 0.0} for _ in range(bombers)] if tactic == "stand" else [])
    return {"stages": stages, "legs": legs, "hex": plan["hex"], "visitors": visitors, "artillery": artillery,
            "save_modules": hunting, "hunt_from": plan["edge"], "teleport_travel": True}


def duel_scenario(unit, star):
    """A one-on-one fight with another Battleship. A Blue Star collapses completely at its Lifetime."""
    cap = float(SYSTEMS["BlueStar"][0]["Lifetime"] or FIGHT_CAP) if star == "B" else FIGHT_CAP
    return {"stages": [[unit]], "arrivals": (), "cap": cap}


def fight_ladder(key, base_reading="per weapon", tactic="hunt", ships=None):
    """Scenarios of rising difficulty for a star, as fight() scenario dicts with a "label". `tactic` is how a Red or
    Dark Red Star run deals with the covering Bombers (BOMBER_TACTICS), and `ships` how many Battleships clear it (the
    star's MaxBattleshipsPerPlayer when not given), on the level's most typical exported map (red_run)."""
    if key in ("red", "darkred"):
        dark = key == "darkred"
        levels = range(int(GLOBALS["MinDarkRSLevel"]), 13) if dark else range(1, 13)
        rungs = []
        for lv in levels:
            plan = red_star_plan(lv, dark)
            maps = red_star_maps(lv, dark)
            run = red_run(maps[0], plan, min(ships or plan["ships"], plan["ships"]), tactic) if maps \
                else red_scenario(plan, [guard_keys(lv, dark)] * plan["sectors"], tactic)
            rungs.append(dict({"label": f"{'DRS' if dark else 'RS'}{lv}", "cap": plan["lifetime"], "sectors": plan["sectors"]}, **run))
        return rungs
    if key == "yellow":
        rungs = []
        home = hex_step(SYSTEMS["Home"][0])
        for s in [s for s in STATION_ROWS if s["Name"].startswith("HomeSystem")]:
            base = enemy_station(text(s["TID"]).title(), float(s["MaxHP"]) + float(s["MaxShield"]), s["DPS"], 1, s["AttackRange"])
            rungs.append({"label": text(s["TID"]).title(), "stages": [[base] + [s["ShipToSpawn"]] * int(s["MaxShips"] or 0)], "arrivals": (),
                          "legs": [home], "hex": home})
        return rungs
    if key == "quantum":
        rungs = []
        quantum_hex = hex_step(SYSTEMS["QuantumStar"][0])
        for s in [s for s in STATION_ROWS if s["Name"].startswith("DN_")]:
            weapons = int(s["NumCustomWeapons"] or 1) if base_reading == "per weapon" else 1
            base = enemy_station(f"Quantum Base level {s['DisplayLevel']}", float(s["MaxHP"]) + float(s["MaxShield"]), s["DPS"], weapons, s["AttackRange"])
            rungs.append({"label": f"Quantum Base level {s['DisplayLevel']}", "stages": [[base]], "arrivals": (), "single_use": True, "objective_bases": True,
                          "legs": [quantum_hex], "hex": quantum_hex})
        return rungs
    return []


def loadout_text(loadout):
    parts = [nice(MODULE_NAMES[loadout["weapon"]])]
    if loadout.get("shield"):
        parts.append(nice(MODULE_NAMES[loadout["shield"]]))
    parts += [nice(MODULE_NAMES[k]) for k in loadout.get("supports", ())]
    parts += [nice(MODULE_NAMES[k]) for k in loadout.get("drones", ())]
    return ", ".join(parts)


def loadout_links(loadout):
    keys = [loadout["weapon"]] + ([loadout["shield"]] if loadout.get("shield") else []) + list(loadout.get("supports", ())) + list(loadout.get("drones", ()))
    return [mlink(k) for k in keys]


SUPPORT_SHIPS = {
    "red": ("Transport and Miner", "A Transport with Red Star Life Extender buys time before the supernova, and Cargo Repair heals the Battleship. A Miner with Artifact Boost adds research bonus to this star's artifacts.", ["RedStarExtender", "RemoteRepair", "ArtifactBoost"]),
    "darkred": ("Transport and Miner", "As in Red Stars: Red Star Life Extender and Cargo Repair on the Transport, Artifact Boost on the Miner.", ["RedStarExtender", "RemoteRepair", "ArtifactBoost"]),
    "white": ("Second ship", "A Transport with Relic Drone, Dispatch and Rush gathers Relics; a Miner with Hydrogen Replicator and Hydrogen Upload banks hydrogen.", ["RelicDrone", "Dispatch", "Rush", "HydroReplicator", "HydrogenUpload"]),
    "quantum": ("Transport and Miner", "The Transport moves artifacts in and out and can heal with Cargo Repair; the Miner gathers hydrogen and sends it home with Hydrogen Upload.", ["RemoteRepair", "HydrogenUpload"]),
    "yellow": ("Economy ships", "Shipment Computer, Trade Burst and Shipment Drone work only here; Genesis and Hydrogen Replicator lift hydrogen income.", ["ShipmentComputer", "TradeBurst", "ShipmentDrone", "Genesis", "HydroReplicator"]),
}
ALT_EXCLUDE = ("Pulse", "Solitude")
DUEL_STARS = ("white", "blue")


def slots_text(bs_level):
    slots = battleship_slots(bs_level)
    names = {"Weapon": "weapon", "Shield": "shield", "Support": "combat", "Drone": "drone"}
    return ", ".join(f"{slots[s]} {names[s]}" for s in ("Weapon", "Shield", "Support", "Drone") if slots.get(s))


def loadout_cell(loadout):
    return {"text": "", "links": [dict(link, image=image(MODULES[k][0]["Icon"])) for link, k in zip(loadout_links(loadout), loadout_keys(loadout))]}


def loadout_keys(loadout):
    return [loadout["weapon"]] + ([loadout["shield"]] if loadout.get("shield") else []) + list(loadout.get("supports", ())) + list(loadout.get("drones", ()))


def highest_rung(ladder, bs_level, loadout, star):
    for i in range(len(ladder) - 1, -1, -1):
        result = fight(bs_level, loadout, ladder[i], star)
        if result[0]:
            return i, result
    return -1, None


# Weapon and shield pairs best_loadout extends for Red and Dark Red Star runs. Several Battleships on a whole map lose
# with a bare weapon and shield whatever the pair, so pairs rank by the damage their lost runs dealt, and the pair
# that leads to a win is often not among the top two. On both ladders, with and without ALT_EXCLUDE, 7 is the fewest
# pairs that find every win 8 finds.
RED_STAR_SEARCH_PAIRS = 7


def ladder_plan(key, star, exclude=()):
    ladder = fight_ladder(key)
    keep = RED_STAR_SEARCH_PAIRS if key in ("red", "darkred") else 2
    rows = []
    for bs in range(1, 8):
        chosen = None
        for i in range(len(ladder) - 1, -1, -1):
            loadout, result, _ = best_loadout(bs, ladder[i], star, keep=keep, exclude=exclude)
            if result[0]:
                chosen = (i, loadout, result)
                break
        if chosen is None:
            loadout, result, _ = best_loadout(bs, ladder[0], star, keep=keep, exclude=exclude)
            chosen = (-1, loadout, result)
        reach, reach_result = highest_rung(ladder, bs, chosen[1], star)
        if reach > chosen[0]:
            chosen = (reach, chosen[1], reach_result)
        upper = None
        if chosen[0] + 1 < len(ladder):
            upper = (ladder[chosen[0] + 1]["label"], fight(bs, chosen[1], ladder[chosen[0] + 1], star))
        rows.append({"bs": bs, "rung": chosen[0], "label": ladder[chosen[0]]["label"] if chosen[0] >= 0 else None,
                     "loadout": chosen[1], "result": chosen[2], "upper": upper})
    return ladder, rows


_DUEL_PLANS = {}


def duel_plan(star, exclude=()):
    cache_key = (star, tuple(exclude))
    if cache_key not in _DUEL_PLANS:
        _DUEL_PLANS[cache_key] = _duel_plan(star, exclude)
    return _DUEL_PLANS[cache_key]


def _duel_plan(star, exclude=()):
    rows = []
    for bs in range(1, 8):
        opponent = {"weapon": "Laser", "shield": "OmegaShield", "supports": (), "drones": ()}
        loadout = result = None
        for _ in range(2):
            loadout, result, _ = best_loadout(bs, duel_scenario(opponent_battleship(opponent, star, bs), star), star, exclude=exclude)
            previous, opponent = opponent, loadout
        rows.append({"bs": bs, "loadout": loadout, "result": result, "opponent": previous})
    return rows


def ranking_rows(key, star, base, ladder, opponent_unit, pool, slot, reference=None):
    """Each option in a stripped-down level 7 build, so its own effect shows: weapon or shield with the recommended
    partner only, or the recommended weapon and shield plus one combat module or drone."""
    rows = []
    for option in pool:
        if not module_allowed_here(option, star):
            continue
        loadout = {"weapon": base["weapon"], "shield": base.get("shield"), "supports": (), "drones": ()}
        if slot == "weapon":
            loadout["weapon"] = option
        elif slot == "shield":
            loadout["shield"] = option
        else:
            loadout[slot] = (option,)
        if opponent_unit is not None:
            result = fight(7, loadout, duel_scenario(opponent_unit, star), star)
            rows.append((fight_score(result), option, describe_result(result, battleship_hp(7)), ""))
        else:
            rung, _ = highest_rung(ladder, 7, loadout, star)
            reference_rung = ladder[reference if reference is not None else -1]
            top = fight(7, loadout, reference_rung, star)
            rows.append(((rung, fight_score(top)), option, ladder[rung]["label"] if rung >= 0 else "None", describe_result(top, battleship_hp(7))))
    rows.sort(key=lambda r: r[0], reverse=True)
    return rows


def ranking_table(rows, ladder, opponent_unit, first_label, reference=None):
    if opponent_unit is not None:
        columns = [(first_label, ""), ("Result against the level 7 opponent", "")]
        body = [{"cells": [{"text": nice(MODULE_NAMES[o]), "image": image(MODULES[o][0]["Icon"]), "href": module_href(o)}, r]} for _, o, r, _ in rows]
    else:
        columns = [(first_label, ""), ("Toughest fight won", ""), (f"Result against {ladder[reference if reference is not None else -1]['label']}", "")]
        body = [{"cells": [{"text": nice(MODULE_NAMES[o]), "image": image(MODULES[o][0]["Icon"]), "href": module_href(o)}, won, top]} for _, o, won, top in rows]
    return table(columns, body, wrap=True)


def progression_table():
    rows = [{"cells": [str(bs), fmt_number(str(battleship_upgrade_cost(bs))), str(progression_level(bs)), f"Red Star {min(12, progression_level(bs))}",
                       fmt_number(str(battleship_hp(bs))), slots_text(bs)]} for bs in range(1, 8)]
    return table([("Battleship level", ""), ("Upgrade cost (Credits)", "DesignUpgradeCost"), ("Module level assumed", "UnlockPrice"),
                  ("Blueprints available up to", "RSLevel"), ("HP", "HP"), ("Slots", "NewModuleSlots")], rows, narrow=True)


def survival_plan(star, plan, ladder):
    """For each Battleship level, the loadout that best survives 2 minutes of the first fight it cannot win."""
    rows = []
    for row in plan:
        bs = row["bs"]
        if ladder is not None:
            index = min(row["rung"] + 1, len(ladder) - 1)
            scenario, label = survival_scenario(ladder[index]), ladder[index]["label"]
        else:
            scenario = survival_scenario(duel_scenario(opponent_battleship(row["loadout"], star, bs), star))
            label = "the strongest same-level build found"
        loadout, result, _ = best_loadout(bs, scenario, star, score=survival_score, seeds=(row["loadout"],))
        rows.append({"bs": bs, "label": label, "scenario": scenario, "loadout": loadout, "result": result,
                     "win_loadout_result": fight(bs, row["loadout"], scenario, star)})
    return rows


def survival_comparison(star, base, scenario):
    rows = []
    groups = (("Weapon", "weapon", ["WeakBattery"] + WEAPON_KEYS), ("Shield", "shield", SHIELD_POOL), ("Combat module", "supports", SUPPORT_POOL),
              ("Drone", "drones", [d for d in MODULES if MODULE_IS_PUBLIC[d] and combat_drone(d)]))
    for label, slot, pool in groups:
        group = []
        for option in pool:
            if not module_allowed_here(option, star):
                continue
            loadout = {"weapon": base["weapon"], "shield": base.get("shield"), "supports": (), "drones": ()}
            if slot in ("weapon", "shield"):
                loadout[slot] = option
            else:
                loadout[slot] = (option,)
            result = fight(7, loadout, scenario, star)
            group.append((survival_score(result), option, result))
        group.sort(key=lambda g: g[0], reverse=True)
        rows += [{"cells": [label, {"text": nice(MODULE_NAMES[o]), "image": image(MODULES[o][0]["Icon"]), "href": module_href(o)},
                            describe_survival(r, battleship_hp(7)), fmt_number(str(round(r[3])))]} for _, o, r in group]
    return table([("Category", "SlotType"), ("Module", ""), (f"After {fmt_seconds(SURVIVAL_TIME)}", ""), ("Damage dealt", "")], rows, wrap=True)


def strategy_sections(key, code):
    title = next(d[1] for d in STAR_PAGE_DEFS if d[0] == key)
    sections = []
    picks = []
    if key in DUEL_STARS:
        plan = duel_plan(code)
        alt = duel_plan(code, ALT_EXCLUDE)
        body = []
        for row, alt_row in zip(plan, alt):
            body.append({"cells": [str(row["bs"]), fmt_number(str(battleship_hp(row["bs"]))), slots_text(row["bs"]), loadout_cell(row["loadout"]),
                                   describe_result(row["result"], battleship_hp(row["bs"])), loadout_text(row["opponent"]),
                                   loadout_cell(alt_row["loadout"])]})
        level_table = table([("Battleship level", ""), ("HP", "HP"), ("Slots", "NewModuleSlots"), ("Recommended loadout", ""),
                             ("Against the strongest same-level opponent found", ""), ("That opponent's loadout", ""),
                             ("Without Pulse or Solitude", "")], body, wrap=True)
        top = plan[-1]
        stripped = {"weapon": top["opponent"]["weapon"], "shield": top["opponent"].get("shield"), "supports": (), "drones": ()}
        opponent_unit = opponent_battleship(stripped, code, 7)
        base = top["loadout"]
        picks.append(item("Battleship level 7", f"{loadout_text(base)}. Against an opponent running {loadout_text(top['opponent'])}: {describe_result(top['result'], battleship_hp(7)).lower()}.", loadout_links(base)))
        picks.append(item("Without Pulse or Solitude", f"{loadout_text(alt[-1]['loadout'])}: {describe_result(alt[-1]['result'], battleship_hp(7)).lower()}.", loadout_links(alt[-1]["loadout"])))
        ladder = None
        intro = (f"For each Battleship level, the loadout that does best in a one-on-one fight with an enemy Battleship of the same level in a {title}. "
                 "The opponent's loadout is the best answer to a plain Laser and Omega Shield build; the recommended loadout is the best answer to that opponent. "
                 "Fight times are game seconds" + (", and White Star time runs slower than real time (TimeSlowdownFactor)." if key == "white" else "."))
    else:
        ladder, plan = ladder_plan(key, code)
        _, alt = ladder_plan(key, code, ALT_EXCLUDE)
        reading_b = fight_ladder(key, "single") if key == "quantum" else None
        body = []
        for row, alt_row in zip(plan, alt):
            hp = battleship_hp(row["bs"])
            won = f"{row['label']}: {describe_result(row['result'], hp).lower()}" if row["label"] else f"None. Against {ladder[0]['label']}: {describe_result(row['result'], hp).lower()}"
            upper = f"{row['upper'][0]}: {describe_result(row['upper'][1], hp).lower()}" if row["upper"] else "Top level already"
            cells = [str(row["bs"]), fmt_number(str(hp)), slots_text(row["bs"]), loadout_cell(row["loadout"]), won, upper,
                     f"{loadout_text(alt_row['loadout'])} (toughest won: {alt_row['label'] or 'none'})"]
            if reading_b:
                rung, _ = highest_rung(reading_b, row["bs"], row["loadout"], code)
                cells.append(reading_b[rung]["label"] if rung >= 0 else "None")
            body.append({"cells": cells})
        columns = [("Battleship level", ""), ("HP", "HP"), ("Slots", "NewModuleSlots"), ("Recommended loadout", ""),
                   ("Toughest fight won", ""), ("One level up", ""), ("Without Pulse or Solitude", "")]
        if reading_b:
            columns += [("Toughest won if base DPS is not per weapon", "NumCustomWeapons")]
        level_table = table(columns, body, wrap=True)
        top = plan[-1]
        opponent_unit = None
        base = top["loadout"]
        picks.append(item("Battleship level 7", f"{loadout_text(base)}. Toughest fight won: {top['label'] or 'none'} ({describe_result(top['result'], battleship_hp(7)).lower()}).", loadout_links(base)))
        picks.append(item("Without Pulse or Solitude", f"{loadout_text(alt[-1]['loadout'])}. Toughest fight won: {alt[-1]['label'] or 'none'}.", loadout_links(alt[-1]["loadout"])))
        weapon_range = player_weapon(base["weapon"], code)["range"]
        stations = [e for e in (ladder[-1].get("stages") or [[]])[0] if isinstance(e, dict) and e.get("station")]
        if stations and weapon_range > stations[0]["range"]:
            picks.append(item("Range", f"{nice(MODULE_NAMES[base['weapon']])} reaches {fmt_number(str(weapon_range))}, beyond the {fmt_number(str(stations[0]['range']))} the base's AttackRange gives, so in this model the base cannot hit back." + (" Quantum Bases fire weapons the server generates, so their real reach is not certain." if key == "quantum" else "")))
        intro = (f"For each Battleship level, the loadout that wins the toughest {title} fight the model can find, and how it does one step harder. "
                 "Higher levels add slots and better modules, so the loadouts grow.") + {
            "red": " A Red Star run means clearing a map made by the game's own generator with as many Battleships as the level allows (MaxBattleshipsPerPlayer), each alone in its sectors: first every covering Bomber with the guards of its sector, then the artifact sectors at that level, before the supernova and before the Destroyers finish off the artifact planets.",
            "darkred": " A Dark Red Star run means clearing a map made by the game's own generator with three Battleships, each alone in its sectors: first every covering Bomber with the guards of its sector, then the artifact sectors at that level, before the supernova and before the Destroyers finish off the artifact planets.",
            "quantum": " Quantum Bases are fought alone: the Cerberus waves in a Quantum Star are chosen by the server, so they are left out until they can be measured.",
            "yellow": " Each Cerberus base is fought together with the Guardians it holds.",
        }.get(key, "")
    survival = survival_plan(code, plan, ladder)
    top_survival = survival[-1]
    if loadout_keys(top_survival["loadout"]) == loadout_keys(base) or sorted(loadout_keys(top_survival["loadout"])) == sorted(loadout_keys(base)):
        picks.append(item("To survive at level 7", f"The loadout above is also the best found for staying alive against {top_survival['label']}: "
                                                    f"{describe_survival(top_survival['result'], battleship_hp(7)).lower()}."))
    else:
        picks.append(item("To survive at level 7",
                          f"{loadout_text(top_survival['loadout'])}. Against {top_survival['label']}: {describe_survival(top_survival['result'], battleship_hp(7)).lower()}, "
                          f"where the loadout above is {describe_survival(top_survival['win_loadout_result'], battleship_hp(7)).lower()}.",
                          loadout_links(top_survival["loadout"])))
    if "Solitude" in loadout_keys(base):
        picks.append(item("About Solitude", "Solitude only works while your Battleship is the only Battleship in its sector. In White Stars only friendly ones count; elsewhere any player's Battleship does (GetNumNonCerberusShipsInSectorForSolitude), so your own Battleships keep it while each has a sector to itself. With teammates beside you, take the 'without Pulse or Solitude' loadout or swap Solitude for Fortify."))
    if base["weapon"] == "Pulse":
        picks.append(item("About Pulse", "Pulse lists a DPS value and fires every 12 seconds. The model reads it as damage per second; if each pulse only deals that amount once, Pulse is far weaker, so the 'without Pulse' loadout is the safe choice."))
    if key in SUPPORT_SHIPS:
        lead, text_, keys = SUPPORT_SHIPS[key]
        picks.append(item(lead, text_, [mlink(k) for k in keys]))

    sections.append({"type": "panel", "id": "strategy", "title": "Strongest picks", "blocks": [
        {"kind": "callout", "variant": "inferred", "title": "From a fight model of the game data",
         "text": "These loadouts come from simulating fights in which the enemies shoot back, with the game's own stats for this star. They are not play-tested. The assumptions are listed at the bottom of this section."},
        bullets(*picks),
        {"kind": "subhead", "text": "Assumed progression"},
        {"kind": "table", "table": progression_table()},
        {"kind": "subhead", "text": "Model assumptions"},
        bullets(*[item("", a) for a in FIGHT_ASSUMPTIONS]),
    ]})
    sections.append({"type": "table", "id": "by-battleship-level", "title": "Loadouts by Battleship level", "color": "#50d8e8",
                     "icon": image("portrait_Battleship"), "intro": intro, **level_table})
    survival_body = []
    for row in survival:
        hp = battleship_hp(row["bs"])
        survival_body.append({"cells": [str(row["bs"]), row["label"], loadout_cell(row["loadout"]), describe_survival(row["result"], hp),
                                         describe_survival(row["win_loadout_result"], hp)]})
    sections.append({"type": "table", "id": "survival-by-level", "title": "Survival loadouts by Battleship level", "color": "#6be6b0",
                     "icon": image("Mod_Category_Shield"),
                     "intro": (f"For each Battleship level, the loadout that does best at staying alive for {fmt_seconds(SURVIVAL_TIME)} in the first fight it cannot win "
                               "(the hardest fight, if it wins them all). It is ranked on being alive, then hull left, then damage dealt, and does not have to destroy anything. "
                               "Use it when a fight goes wrong or you need to hold out."),
                     **table([("Battleship level", ""), ("Fight", ""), ("Survival loadout", ""), (f"After {fmt_seconds(SURVIVAL_TIME)}", ""),
                              ("Clear-it-all loadout in the same fight", "")], survival_body, wrap=True)})
    for section_id, slot, pool, label, color, icon_name in (
            ("weapons", "weapon", ["WeakBattery"] + WEAPON_KEYS, "Weapon", "#f8b0c0", "Mod_Category_Weapon"),
            ("shields", "shield", SHIELD_POOL, "Shield", "#50d8e8", "Mod_Category_Shield"),
            ("combat", "supports", SUPPORT_POOL, "Combat module", "#b0f898", "Mod_Category_Support"),
            ("drones", "drones", [d for d in MODULES if MODULE_IS_PUBLIC[d] and combat_drone(d)], "Drone", "#f8a028", "Mod_Category_Drone")):
        reference = plan[-1]["rung"] if ladder is not None and plan[-1]["rung"] >= 0 else None
        rows = ranking_rows(key, code, base, ladder, opponent_unit, pool, slot, reference)
        how = {"weapon": "the level 7 shield and this weapon, nothing else",
               "shield": "the level 7 weapon and this shield, nothing else",
               "supports": "the level 7 weapon and shield plus only this combat module",
               "drones": "the level 7 weapon and shield plus only this drone"}[slot]
        sections.append({"type": "table", "id": section_id, "title": f"{label} comparison", "color": color, "icon": image(icon_name),
                         "intro": f"Each option tried in {how}, at Battleship level 7. Sorted best first; a lost fight ranks by the damage it dealt.",
                         **ranking_table(rows, ladder, opponent_unit, label, reference)})
    sections.append({"type": "table", "id": "survival-comparison", "title": "Survival comparison", "color": "#6be6b0", "icon": image("Mod_Category_Shield"),
                     "intro": (f"Each option tried for {fmt_seconds(SURVIVAL_TIME)} against {top_survival['label']} at Battleship level 7: a weapon with the level 7 survival shield, "
                               "a shield with the survival weapon, or the survival weapon and shield plus one combat module or drone. Sorted best first within each category."),
                     "filterable": True, **survival_comparison(code, top_survival["loadout"], top_survival["scenario"])})
    shield_tab, _ = shield_table(code)
    combat_tab, _ = combat_table(code)
    drone_tab, _ = drone_table(code)
    sections += [
        {"type": "table", "id": "shield-stats", "title": "Shield stats here", "color": "#50d8e8", "icon": image("Mod_Category_Shield"),
         "intro": "Shields with this star's values at maximum level. Absorption per minute is strength over activation delay.", **shield_tab},
        {"type": "table", "id": "combat-stats", "title": "Combat module stats here", "color": "#b0f898", "icon": image("Mod_Category_Support"),
         "intro": "Combat modules with this star's values at maximum level.", **combat_tab},
        {"type": "table", "id": "drone-stats", "title": "Drone stats here", "color": "#f8a028", "icon": image("Mod_Category_Drone"),
         "intro": "Drone weapon damage comes from the drone ship's built-in weapon at the drone's level.", **drone_tab},
    ]
    return sections


# ---------------------------------------------------------------- simulator data
#
# The browser simulator (sim-engine.js) runs the same fight loop as fight() above. It does not resolve stats itself:
# every module's stats are precomputed here per star and per level, from the same helpers fight() uses.

ROCKET_SUPPORTS = ("DeltaRocket", "OmegaRocket", "RemoteBomb")


def support_profile(key, star, level):
    """Stats fight() reads for a combat module, at one level in one star."""
    profile = {"duration": (stat(key, "EffectDurationx10", level, star) or 0) / 10,
               "delay": activation_delay(key, level, star) or 1e9,
               "prep": stat(key, "ActivationPrep", level, star) or 0.0}
    if key == "Fortify":
        # Fortify reads its PvP column in every star whose CustomStarType is 2 or more, Quantum Stars (6) included.
        profile["pct"] = (mode_stat("Fortify", {"pve": "FortifyDamageAmpFactor_RS", "pvp": "FortifyDamageAmpFactor_PVP", "qs": "FortifyDamageAmpFactor_PVP"}, level, star) or 0) / 100
    elif key == "Solitude":
        profile["pct"] = (mode_stat("Solitude", {"pve": "SolitudeDPSBoost_RS", "pvp": "SolitudeDPSBoost_PVP", "qs": "SolitudeDPSBoost_QS"}, level, star) or 0) / 100
    elif key == "EMP":
        profile["radius"] = stat("EMP", "EffectRadius", level, star) or 0.0
    elif key == "Suspend":
        profile["factor"] = (stat("Suspend", "DamageAmplifyFactor_PVE", level, star) or 100) / 100
        profile["radius"] = stat("Suspend", "EffectRadius", level, star) or 0.0
    elif key in ROCKET_SUPPORTS:
        projectile = MODULES[key][0]["WeaponFx"]
        profile.update(damage=projectile_damage(projectile, level, star), speed=projectile_speed(projectile, star),
                       trigger=float(PROJECTILES[projectile][0].get("ProximityTriggerSec") or 0),
                       radius=num(level_value(PROJECTILES[projectile], "DamageRange", level)) or 0.0,
                       hp=projectile_hp(projectile, level, star), neutral=projectile_neutral(projectile, level, star))
    elif key == "Teleport":
        profile["radius"] = stat("Teleport", "EffectRadius", level, star) or 0.0
    elif key == "Vengeance":
        profile.update(damage=stat("Vengeance", "AOEDamage", level, star) or 0, radius=stat("Vengeance", "EffectRadius", level, star) or 0,
                       threshold=num(level_value(MODULES["Vengeance"], "AutoActivateHealth", level)) or 0,
                       prep=stat("Vengeance", "ActivationPrep", level, star) or 5, delay=activation_delay("Vengeance", level, star) or 300)
    elif key == "Destiny":
        profile.update(damage=stat("Destiny", "AOEDamage", level, star) or 0.0, radius=stat("Destiny", "EffectRadius", level, star) or 1000.0)
    elif key == "Leap":
        profile.update(damage=mode_stat("Leap", {"pve": "LeapAOEAmtPvE", "pvp": "LeapAOEAmtPvP"}, level, star) or 0.0,
                       radius=num(level_value(MODULES["Leap"], "LeapAOERange", level)) or 2000.0)
    elif key == "DamageAmplifier":
        profile.update(factor=(mode_stat("DamageAmplifier", {"pve": "DamageAmplifyFactor_PVE", "pvp": "DamageAmplifyFactor_PVP", "qs": "DamageAmplifyFactor_QS"}, level, star) or 100) / 100,
                       radius=stat("DamageAmplifier", "EffectRadius", level, star) or 1600.0)
    return profile


def shield_profile(key, star, level):
    s = ShieldState(key, star, level)
    return {k: getattr(s, k) for k in ("key", "strength", "duration", "delay", "through", "regen_delay", "regen_rate", "mirror_pct", "impulse", "impulse_time")}


def weapon_profile(key, star, level):
    w = player_weapon(key, star, level)
    # After losing a target the weapon waits TargetSwitchTicks before it fires again (LogicCombatComponent).
    w["switch"] = float(stat(key, "TargetSwitchTicks", level, star) or 0) / TICKS_PER_SECOND
    if w["kind"] == "projectile":
        projectile = PROJECTILES[MODULES[key][0]["WeaponFx"]]
        w["ignore_barrier"] = projectile[0].get("IgnoreBarrier") == "1"
        w["single"] = projectile[0].get("SingleTarget") == "1"
        w["radius"] = num(level_value(projectile, "DamageRange", level)) or 0.0
        w["hp"] = projectile_hp(MODULES[key][0]["WeaponFx"], level, star)
        w["neutral"] = projectile_neutral(MODULES[key][0]["WeaponFx"], level, star)
    if w["kind"] == "barrage":
        w["cap"] = barrage_cap(star)
    return w


def sim_module_keys(star):
    keys = {"Weapon": ["WeakBattery"] + [w for w in WEAPON_KEYS if module_allowed_here(w, star)],
            "Shield": [s for s in SHIELD_POOL if module_allowed_here(s, star)],
            "Support": [s for s in SUPPORT_POOL if module_allowed_here(s, star)],
            "Drone": [d for d in MODULES if module_allowed_here(d, star) and combat_drone(d)]}
    return keys


def jsonable(value):
    if isinstance(value, dict):
        return {k: jsonable(v) for k, v in value.items() if k != "uid" and not (k in ("bonus", "shield") and v is None)}
    if isinstance(value, (list, tuple)):
        return [jsonable(v) for v in value]
    if isinstance(value, float) and value >= 1e9:
        return 1e9
    return value


def typical_levels():
    """Module levels a player at each Battleship level typically has, from the Credit price pairing."""
    out = {}
    for bs in range(1, 8):
        out[bs] = {k: (module_level_for(k, bs) if module_available(k, bs) else 0) for k in MODULES if MODULE_IS_PUBLIC[k]}
    return out


def build_sim_data(key, code):
    title = next(d[1] for d in STAR_PAGE_DEFS if d[0] == key)
    slots = sim_module_keys(code)
    modules = {}
    for slot, keys in slots.items():
        for module_key in keys:
            top = max_level(module_key) if MODULE_IS_PUBLIC.get(module_key) else 1
            if slot == "Weapon":
                profiles = [weapon_profile(module_key, code, lv) for lv in range(1, top + 1)]
            elif slot == "Shield":
                profiles = [shield_profile(module_key, code, lv) for lv in range(1, top + 1)]
            elif slot == "Support":
                profiles = [support_profile(module_key, code, lv) for lv in range(1, top + 1)]
            else:
                profiles = [drone_profile(module_key, code, lv) for lv in range(1, top + 1)]
            modules[module_key] = {"name": nice(MODULE_NAMES[module_key]), "icon": image(MODULES[module_key][0]["Icon"]) or image("Mod_Undiscovered_Icon"),
                                   "slot": slot, "rs": int(MODULES[module_key][0]["RSLevel"] or 0), "max": top,
                                   "public": bool(MODULE_IS_PUBLIC.get(module_key)), "profiles": jsonable(profiles), "once": single_use_in_quantum(module_key),
                                   "quantum": quantum_export(module_key),
                                   "summary": first_sentences(module_star_description(module_key, code), 1)}
    ship_keys = set()

    def collect(ship_key):
        if ship_key in ship_keys or ship_key not in SHIPS:
            return
        ship_keys.add(ship_key)
        first = SHIPS[ship_key][0]
        if first.get("OnDestroySpawn"):
            collect(first["OnDestroySpawn"])
        if first.get("PeriodSpawnType"):
            collect(first["PeriodSpawnType"])

    rungs = []
    mode = "duel" if key in DUEL_STARS else "ladder"
    if key in ("red", "darkred"):
        dark = key == "darkred"
        system = SYSTEMS["DarkRedStar" if dark else "RedStar"]
        levels = range(int(GLOBALS["MinDarkRSLevel"]), 13) if dark else range(1, 13)
        variant = 1 if dark else 0
        for lv in levels:
            groups = []
            for group in red_artifact_groups(lv, dark):
                keys = []
                for column, label in GROUP_COLUMNS:
                    keys += [ENEMY_VARIANTS[label][variant] or ENEMY_VARIANTS[label][0]] * count_max(CERB_GROUPS[group][column])
                if keys:
                    groups.append({"name": group, "ships": keys, "hp": total_hp([ship_target(k) for k in keys])})
            groups.sort(key=lambda g: -g["hp"])
            plan = red_star_plan(lv, dark)
            for g in groups:
                for k in g["ships"]:
                    collect(k)
            for k in (plan["destroyer"]["key"], plan["interceptor"]["key"], plan["bomber"]["key"]):
                collect(k)
            maps = red_star_maps(lv, dark)
            for star_map in maps:
                for sector in star_map["sectors"]:
                    for k in sector["ships"]:
                        collect(k)
            rungs.append({"label": f"{'DRS' if dark else 'RS'}{lv}", "level": lv, "sectors": plan["sectors"], "groups": groups, "cap": plan["lifetime"],
                          "maps": [{"entry": m["entry"], "sectors": m["sectors"]} for m in maps] or None, "shipLimit": plan["ships"],
                          "hexDistance": plan["hex"], "edge": plan["edge"], "hexes": plan["hexes"],
                          "destroyer": {"key": plan["destroyer"]["key"], "count": plan["destroyer"]["count"], "speed": plan["destroyer"]["speed"],
                                        "destroyTime": plan["destroyer"]["destroy_time"]},
                          "interceptor": {"key": plan["interceptor"]["key"], "count": plan["interceptor"]["count"], "stay": plan["interceptor"]["stay"]},
                          "bomber": plan["bomber"]})
    elif key in ("yellow", "quantum"):
        for rung in fight_ladder(key):
            stage = []
            for spec in rung["stages"][0]:
                if isinstance(spec, dict):
                    stage.append(jsonable(spec))
                else:
                    stage.append(spec)
                    collect(spec)
            entry = {"label": rung["label"], "stages": [stage], "cap": FIGHT_CAP, "persistent": True, "hexDistance": rung["hex"],
                     "targetHp": sum(spec["hp"] for spec in stage if isinstance(spec, dict) and spec.get("station"))}
            if key == "quantum":
                entry["singleUse"] = True
                entry["objectiveBases"] = True
            rungs.append(entry)
    else:
        for row in duel_plan(code):
            opponent = row["loadout"]
            rungs.append({"label": f"Level {row['bs']} Battleship", "cap": duel_scenario(None, code)["cap"],
                          "opponent": {"bs": row["bs"], "loadout": {"weapon": opponent["weapon"], "shield": opponent.get("shield"),
                                                                      "supports": list(opponent.get("supports", ())), "drones": list(opponent.get("drones", ()))},
                                       "levels": {k: module_level_for(k, row["bs"]) for k in loadout_keys(opponent)}}})
    enemies = {k: jsonable(enemy_from_ship(k, code)) for k in sorted(ship_keys)}
    for k in enemies:
        enemies[k]["portrait"] = image(SHIPS[k][0]["ConceptImage"])
    bs_rows = SHIPS["Battleship"][:7]
    return {
        "key": key, "star": code, "title": title, "mode": mode, "trials": SIM_TRIALS, "modules": modules, "slots": slots,
        "enemies": enemies, "rungs": rungs,
        "battleship": {"hp": [battleship_hp(b) for b in range(1, 8)], "speed": battleship_speed(code),
                       "slots": [battleship_slots(b) for b in range(1, 8)],
                       "images": [image(r["Model"]) for r in bs_rows]},
        "typical": typical_levels(),
        "quantumJumpCost": [float(SYSTEMS["RedStar"][lv]["QSJumpCosts_B"] or 0) for lv in range(1, 13)] if code == "Q" else None,
        "constants": {"step": FIGHT_STEP, "cap": FIGHT_CAP, "sector": SECTOR_DISTANCE, "escapeHull": ESCAPE_HULL, "controlHurt": CONTROL_HURT, "dronesHurt": DRONES_HURT, "depart": DEPART_TIME, "playerDepart": PLAYER_DEPART_TIME,
                      "survival": SURVIVAL_TIME, "mobileSpeed": MOBILE_SPEED,
                      "reinforceMin": float(GLOBALS.get("MinDestroyerSpawnTime", "90")), "reinforceMax": float(GLOBALS.get("MaxDestroyerSpawnTime", "120")),
                      "standoff": [list(point) for point in STANDOFF_CHANCE], "skim": [SKIM_FIRST, SKIM_WINDOW, SKIM_PERIOD], "docked": DOCKED_DISTANCE,
                      "redStarSearchPairs": RED_STAR_SEARCH_PAIRS, "teleportReach": list(TELEPORT_REACH), "crossExposure": CROSS_EXPOSURE},
        "assumptions": FIGHT_ASSUMPTIONS + SIM_ASSUMPTIONS,
    }


def quantum_export(key):
    """A module's Dark and Light upgrades for the simulator: combat numbers per Quantum level and the game's description."""
    if DARK.get(key, [{}])[0].get("EnableQuantum") != "1":
        return None
    top = int(GLOBALS["MaxQuantumLevel"])
    return {kind: [quantum_profile(key, kind, level) for level in range(1, top + 1)] for kind in ("dark", "light")} | {
        "darkText": text(DARK[key][0]["TID_Description"]), "lightText": text(LIGHT[key][0]["TID_Description"]), "needs": quantum_level_needs(key)}


SIM_TRIALS = 24
SIM_ASSUMPTIONS = [
    f"The simulator runs each fight {SIM_TRIALS} times. Each run varies what the game leaves to chance: which of the level's 12 maps a Red or Dark Red Star run is played on, when each Destroyer leaves (MinDestroyerSpawnTime to MaxDestroyerSpawnTime), when each Bomber first fires at a ship next door, whether a stand-off dock is there for each Destroyer, where the Storms are on their lap, where Pulse's 12-second timer stands when a fight starts, and in White and Blue Stars how soon the other Battleship opens fire (up to 2 seconds). The chance shown is the share of runs won.",
    "Quantum Star tactics: you can fight on, or retreat once your hull falls to 25% or 50%. A retreat ends the attack with the ship intact; the base keeps its damage, and a Refresh at your gate restores your hull and every module for the same Hydrogen as the jump in (QSJumpCosts_B, by your highest Red Star level). A team-mate can draw the base's fire instead of you, but their Battleship in the sector turns your Solitude off.",
    "Win means every enemy in every sector destroyed in time, before any artifact planet is lost; in a Quantum Star, the base destroyed. Survive means still alive after 2 minutes of the same fight, counted from the first shot.",
    "For each loadout the simulator works out the best timing and shows it: whether Teleport escapes below 25%, 40% or 60% hull, whether EMP and Suspend start as the fight starts or when you are first hurt (with Alpha Shield they then go off one at a time), and whether drones launch at once or (Repair Drone and Decoy) wait until your hull falls below 30%, 50% or 70%, as players launch them when they need repair. While a Hydra is in the fight, only Decoy and turrets launch. Each choice is tried on 8 randomised runs. Where Destroyers come, it then checks whether standing off is better than fighting them where you are, and with Teleport fitted, whether the Teleport finish helps. In Red and Dark Red Stars with Teleport fitted, it last checks whether keeping Teleport for escapes beats using it between sectors.",
    "Quantum Bases and Yellow Star Cerberus bases keep their damage between attacks: their HP never regenerates, and their shield only after an hour without damage (ShieldRegenTimeAfterDamage). Attacks needed counts the attacks that take, each starting on full hull with every module ready. Guards a Yellow Star attack destroys are counted again in the next attack, although the base only replaces them once a day.",
    "Quantum upgrades come from My fleet. Each fitted Quantum module runs its Dark or its Light track, never both, at the level My fleet gives, limited by the module level each Quantum level needs (QuantumUpgradeBaseLevels, counted as if every module had MaxModuleLevel levels, so a module with fewer levels needs that many fewer). The Laser's Quantum effect switches on once its beam reaches full charge, which is when a player would use it.",
    "Dark Laser adds 200 percentage points to your damage bonus while it is active. Light Laser heals that percentage of the beam's damage before any bonus. Light Fortify's bonus boosts your drones and other ships, never the Battleship carrying it.",
    "Some Quantum upgrades have no effect in these fights. Light Rocket Launcher heals ships near the impact, and your Battleship always fires from further away. Dark Omega Shield and Dark Rocket Drone weaken enemy ship shields, and no enemy here has one. Light Rocket Drone does count: it gives every projectile your Battleship launches more HP (RocketHPBoostPct), so enemies take longer to shoot them down.",
]


def fleet_module_list():
    out = []
    for slot, tid, color in CATEGORIES:
        for key in sorted((k for k in MODULES if MODULE_IS_PUBLIC[k] and MODULES[k][0]["SlotType"] == slot),
                          key=lambda k: (int(MODULES[k][0]["RSLevel"] or 0), MODULE_NAMES[k])):
            quantum = DARK.get(key, [{}])[0].get("EnableQuantum") == "1"
            out.append({"key": key, "name": nice(MODULE_NAMES[key]), "icon": image(MODULES[key][0]["Icon"]), "slot": slot,
                        "slotName": text(tid).title(), "color": color, "rs": int(MODULES[key][0]["RSLevel"] or 0), "max": max_level(key),
                        "quantum": quantum, "quantumNeeds": quantum_level_needs(key) if quantum else None})
    return out


def sim_definitions():
    return [d for d in STAR_PAGE_DEFS if d[0] in SIM_STARS]


def sim_star_titles():
    titles = [d[1] for d in sim_definitions()]
    return titles[0] if len(titles) == 1 else ", ".join(titles[:-1]) + " and " + titles[-1]


def build_simulator_hub():
    cards = [{"image": image("portrait_Battleship"), "title": "My fleet", "href": "fleet.html",
              "note": "Enter your ship levels and module levels. The simulator pages read them from here."}]
    for key, title, _, _, _, _, icon in sim_definitions():
        cards.append({"image": image(icon), "title": f"{title} simulator", "href": f"sim-{key}.html",
                      "note": "Your chance to win and to survive at every level, with your loadout."})
    count = len(sim_definitions())
    return {"title": "Simulator", "lede": f"Load your fleet, then test loadouts against every {sim_star_titles()} level. Drag modules onto your Battleship and watch the odds change.",
            "counters": [(count, "Simulator" if count == 1 else "Simulators")], "starFilter": False,
            "sections": [{"type": "panel", "id": "start", "title": "Start here", "blocks": [
                {"kind": "cards", "cards": cards, "large": True},
                {"kind": "note", "text": "Each simulator uses the fight model described on the loadout pages. Results are estimates from the game data, not play-tested. Your fleet is saved in this browser only; the My fleet page has an export code to move it to another device."},
            ]}]}


def build_fleet_page():
    return {"title": "My fleet", "parent": "simulator", "lede": "Your ship levels and module levels. Everything here stays in this browser.",
            "counters": [], "starFilter": False, "scripts": ["fleet-store.js", "fleet.js"],
            "fleet": {"modules": fleet_module_list(), "typical": typical_levels(), "quantumBaseLevels": QUANTUM_BASE_LEVELS, "maxModuleLevel": MAX_MODULE_LEVEL,
                      "maxQuantum": int(GLOBALS["MaxQuantumLevel"]), "scannerMax": len(SYSTEMS["RedStar"]) - 1,
                      "ships": [{"key": k, "name": SHIP_NAMES[k].title(), "image": image(SHIPS[k][0]["ConceptImage"]), "max": len(SHIPS[k])}
                                for k in ("Battleship", "Transport", "Miner")],
                      "stars": [{"key": d[0], "title": d[1], "icon": image(d[6])} for d in sim_definitions()]},
            "sections": [{"type": "app", "id": "fleet-app", "app": "fleet", "title": "My fleet"}]}


def build_sim_page(definition):
    key, title, _, _, _, code, icon = definition
    return {"title": f"{title} simulator", "parent": "simulator", "icon": image(icon),
            "lede": f"Your Battleship against every {title} level. Start from the recommended loadout for your fleet, then drag modules in and out.",
            "counters": [], "starFilter": False, "scripts": [f"data/sim-{key}.js", "fleet-store.js", "sim-engine.js", "sim.js"],
            "sections": [{"type": "app", "id": "sim-app", "app": "sim", "title": f"{title} simulator", "star": key}]}


# ---------------------------------------------------------------- research page (shown with ?extra=1)


def dump_classes(dump_path, base):
    with open(dump_path, encoding="utf-8") as fh:
        return sorted(set(re.findall(rf"class ([A-Za-z_]+) : {base}\b", fh.read())))


FIELD_MODIFIERS = {"public", "private", "protected", "internal", "static", "const", "readonly", "new", "volatile", "unsafe", "fixed"}
CLASS_HEADER = re.compile(r"^(?:public|internal|private|protected)?\s*(?:sealed |abstract |static )*(class|enum|struct|interface) ([^ ]+)(?: : (.+?))? // TypeDefIndex: \d+")


def parse_field(line):
    s = line.strip()
    if not s or s.startswith(("//", "[")) or ";" not in s:
        return None
    offset = None
    if "; //" in s:
        s, offset = s.split("; //", 1)
        offset = offset.strip()
    else:
        s = s.rstrip(";")
    value = None
    if " = " in s:
        s, value = s.split(" = ", 1)
    words = s.split(" ")
    modifiers = []
    while words and words[0] in FIELD_MODIFIERS:
        modifiers.append(words.pop(0))
    if len(words) < 2 or "(" in s:
        return None
    return {"name": words[-1], "type": " ".join(words[:-1]), "value": value, "offset": offset,
            "const": "const" in modifiers, "static": "static" in modifiers}


def parse_dump(text):
    """Classes, structs and enums from an Il2CppDumper dump.cs: name, base type, namespace and fields."""
    types, namespace = {}, ""
    lines = text.split("\n")
    i = 0
    while i < len(lines):
        line = lines[i]
        if line.startswith("// Namespace:"):
            namespace = line[len("// Namespace:"):].strip()
        match = CLASS_HEADER.match(line)
        if match:
            kind, name, bases = match.groups()
            fields, section = [], None
            i += 1
            while i < len(lines) and lines[i] != "}":
                stripped = lines[i].strip()
                if stripped.startswith("// Fields"):
                    section = "fields"
                elif stripped.startswith(("// Properties", "// Methods")):
                    section = None
                elif section == "fields":
                    parsed = parse_field(lines[i])
                    if parsed:
                        fields.append(parsed)
                i += 1
            types[name] = {"kind": kind, "base": (bases or "").split(",")[0].strip(), "namespace": namespace, "fields": fields}
        i += 1
    return types


def descendants(types, root):
    found, frontier = set(), {root}
    while frontier:
        children = {n for n, t in types.items() if t["base"] in frontier and n not in found}
        found |= children
        frontier = children
    return sorted(found)


def layout_rows(types, names):
    rows = []
    for name in names:
        t = types[name]
        type_id = next((f["value"] for f in t["fields"] if f["const"] and f["name"] == "TYPE"), "")
        fields = [f for f in t["fields"] if not f["const"] and not f["static"]]
        layout = "\n".join(f"{f['name']}: {f['type']}" + (f" @{f['offset']}" if f["offset"] else "") for f in fields)
        rows.append({"cells": [name, type_id, t["base"], layout or "(no instance fields)"]})
    rows.sort(key=lambda r: (int(r["cells"][1]) if r["cells"][1].lstrip("-").isdigit() else 1 << 30, r["cells"][0]))
    return rows


def flatbuffer_rows(text):
    rows = []
    for name, params in re.findall(r"public static Offset<([A-Za-z0-9_]+)> Create\1\(FlatBufferBuilder builder(?:, ([^)]*))?\)", text):
        fields = [p.strip() for p in params.split(", ")] if params else []
        rows.append({"cells": [name, "\n".join(fields) or "(no fields)"]})
    rows.sort(key=lambda r: r["cells"][0])
    return rows


def game_enum_rows(types):
    rows = []
    for name, t in sorted(types.items()):
        if t["kind"] != "enum" or not (name.startswith("Logic") or t["namespace"] == "Logic"):
            continue
        values = [f"{f['name']} = {f['value']}" for f in t["fields"] if f["const"] and f["value"] is not None]
        rows.append({"cells": [name, "\n".join(values)]})
    return rows


def embedded_secrets(decoded_dir):
    """Every value from the bundled Firebase configuration, longest first, so no download republishes them."""
    values = set()
    strings_xml = os.path.join(decoded_dir, "res", "values", "strings.xml")
    if os.path.exists(strings_xml):
        xml = open(strings_xml, encoding="utf-8").read()
        for name in ("google_api_key", "google_crash_reporting_api_key", "google_app_id", "gcm_defaultSenderId",
                     "firebase_database_url", "google_storage_bucket", "default_web_client_id"):
            match = re.search(rf'<string name="{name}">([^<]+)</string>', xml)
            if match:
                values.add(match.group(1))
    services = os.path.join(decoded_dir, "assets", "google-services-desktop.json")
    if os.path.exists(services):
        def walk(node):
            if isinstance(node, dict):
                for key, value in node.items():
                    if key in ("current_key", "client_id", "certificate_hash", "mobilesdk_app_id", "project_number", "firebase_url", "storage_bucket"):
                        values.add(str(value))
                    walk(value)
            elif isinstance(node, list):
                for value in node:
                    walk(value)
        walk(json.load(open(services, encoding="utf-8")))
    return sorted((v for v in values if len(v) >= 10), key=len, reverse=True)


def redact(text, secrets):
    for value in secrets:
        text = text.replace(value, "[redacted]")
    return text


def write_research_files(out_dir, dump_dir, scripts_dir, decoded_dir):
    """Downloads offered on the research page: raw data tables, the code dump, string literals and this tooling.
    Values from the bundled Firebase configuration are replaced with [redacted] in every text download."""
    import gzip
    import zipfile
    secrets = embedded_secrets(decoded_dir)
    target = os.path.join(out_dir, "research-files")
    os.makedirs(target, exist_ok=True)
    with zipfile.ZipFile(os.path.join(target, "game-data-tables.zip"), "w", zipfile.ZIP_DEFLATED) as zf:
        for name in sorted(os.listdir(TEXT_DIR)):
            with open(os.path.join(TEXT_DIR, name), encoding="utf-8", errors="surrogateescape") as fh:
                zf.writestr(name, redact(fh.read(), secrets).encode("utf-8", "surrogateescape"))
    for source, name in (("dump.cs", "il2cpp-dump.cs.gz"), ("stringliteral.json", "string-literals.json.gz")):
        with open(os.path.join(dump_dir, source), encoding="utf-8") as fin:
            content = redact(fin.read(), secrets)
        with gzip.open(os.path.join(target, name), "wt", encoding="utf-8", compresslevel=9) as fout:
            fout.write(content)
    tooling_root = os.path.dirname(scripts_dir)
    with zipfile.ZipFile(os.path.join(target, "site-tooling.zip"), "w", zipfile.ZIP_DEFLATED) as zf:
        for folder in ("scripts", "site-src", "docker"):
            for name in sorted(os.listdir(os.path.join(tooling_root, folder))):
                if name.endswith((".py", ".js", ".css")) or name.startswith("Dockerfile"):
                    zf.write(os.path.join(tooling_root, folder, name), f"{folder}/{name}")
        readme = os.path.join(tooling_root, "README.md")
        if os.path.exists(readme):
            zf.write(readme, "README.md")
    return {name: os.path.getsize(os.path.join(target, name)) for name in os.listdir(target)}


def build_research(decoded_dir, dump_dir):
    dump_path = os.path.join(dump_dir, "dump.cs")
    with open(dump_path, encoding="utf-8") as fh:
        dump = fh.read()
    literals = [entry["value"] for entry in json.load(open(os.path.join(dump_dir, "stringliteral.json"), encoding="utf-8"))]
    apktool = open(os.path.join(decoded_dir, "apktool.yml"), encoding="utf-8").read()
    data_dir = os.path.join(decoded_dir, "assets", "bin", "Data")
    lib_dir = os.path.join(os.path.dirname(decoded_dir), "config.armeabi_v7a", "lib", "armeabi-v7a")

    def yml(key):
        match = re.search(rf"{key}:\s*'?([^'\n]+)'?", apktool)
        return match.group(1).strip() if match else ""

    with open(os.path.join(data_dir, "Managed", "Metadata", "global-metadata.dat"), "rb") as fh:
        header = fh.read(8)
    metadata_version = int.from_bytes(header[4:8], "little")
    libraries = sorted((f, os.path.getsize(os.path.join(lib_dir, f))) for f in os.listdir(lib_dir)) if os.path.isdir(lib_dir) else []
    assemblies = json.load(open(os.path.join(data_dir, "ScriptingAssemblies.json"), encoding="utf-8")).get("names", [])
    build_rows = [{"cells": [k, v]} for k, v in [
        ("Package", GAME["package"]), ("Version name", yml("versionName")), ("Version code", yml("versionCode")),
        ("Min SDK", yml("minSdkVersion")), ("Target SDK", yml("targetSdkVersion")),
        ("Scripting backend", "IL2CPP"), ("IL2CPP metadata version", f"{metadata_version} (Unity 2022.3 or later)"),
        ("Native ABI in this bundle", "armeabi-v7a (32-bit ARM)"),
        ("Managed assemblies", f"{len(assemblies)}"),
        ("Data tables", f"{GAME['version']}, from the macOS Steam build"),
    ]] + [{"cells": [f"lib/{name}", f"{size / 1048576:,.1f} MB" if size >= 1048576 else f"{size / 1024:,.0f} KB"]} for name, size in libraries]

    skip_hosts = ("w3.org", "microsoft.com", "xmlsoap.org", "newtonking.com", "localhost")
    # The game server host names sit in ServerConnectionManager.ServerHostnames, in the game's own domain or on a local
    # network; other bare host names among the literals belong to bundled services.
    endpoint_rows = [{"cells": [v, "Code string literal: ServerConnectionManager host list"]}
                     for v in sorted({v for v in literals if re.fullmatch(r"[A-Za-z0-9-]+\.(hadesstar\.com|local)", v)})]
    endpoint_rows += [{"cells": [v, "Code string literal"]} for v in sorted({v for v in literals if re.match(r"https?://.", v)})
                      if not any(h in v for h in skip_hosts)]
    endpoint_rows += [{"cells": [GLOBALS[k], f"globals.txt: {k}"]} for k in GLOBALS
                      if re.search(r"URL|Url", k) and GLOBALS[k].startswith("http")]
    if "ConnectionPortOrders" in GLOBALS:
        endpoint_rows.append({"cells": [fmt_value(GLOBALS["ConnectionPortOrders"]), "globals.txt: ConnectionPortOrders"]})

    commands = dump_classes(dump_path, "LogicCommand")
    messages = dump_classes(dump_path, "LogicMessage")
    goals = dump_classes(dump_path, "LogicPlayerGoal")
    loaders, current_class = set(), None
    for line in dump.split("\n"):
        class_match = re.match(r"(?:public|internal|private)?\s*(?:sealed |abstract |static )*class ([A-Za-z_]+)", line)
        if class_match:
            current_class = class_match.group(1)
        elif "override void Load(CsvRow row)" in line and current_class:
            loaders.add(current_class)
    loaders = sorted(loaders)
    csv_names = sorted({v for v in literals if v.endswith(".csv")})
    debug_block = re.search(r"public class LogicDebugCommand : LogicCommand.*?\n\}", dump, re.S)
    debug_methods = sorted(set(re.findall(r"(?:public|private|internal)[^\n(]* ([A-Za-z_]+)\(", debug_block.group(0)))) if debug_block else []

    hidden_modules = [{"cells": [k, text(b[0]["TID"]) or "(no name)", b[0]["SlotType"],
                                 ", ".join(f for f in ("Hide", "HideSelection", "DoNotAward") if b[0][f] == "1") or ("no unlock costs" if not any(r["UnlockPrice"] for r in b) else "no name")]}
                      for k, b in MODULES.items() if not MODULE_IS_PUBLIC[k]]
    cut_rows = [{"cells": [r["Name"], "stars.txt", text(r["TID"]) or r["TID"]]} for r in STAR_ROWS if text(r["TID"]) in ("", "TID_TODO")]
    cut_rows += [{"cells": [name, "planets.txt / spacebuildings.txt", "DO_NOT_USE row"]} for name in ("DO_NOT_USE",)]
    cut_rows += [{"cells": [k, "capital_ships.txt", "Tutorial ship"]} for k in SKIP_SHIPS]
    _, distinctions = flat("distinctions.txt")
    cut_rows += [{"cells": [r["Name"], "distinctions.txt", "Legacy distinction"]} for r in distinctions if r["Name"].startswith("LEGACY_")]
    _, achievements = flat("achievements.txt")
    cut_rows += [{"cells": [r["Name"], "achievements.txt", "Retired"]} for r in achievements if r.get("Retired") == "1"]
    cut_rows += [{"cells": [name, "sprite reference", "Named in the data, no sprite in the build"]} for name in sorted(missing_images)]

    platform_rows = [
        {"cells": ["PlayStation", "iap.txt and achievements.txt carry PSNID, PSNEntitlement and PSNIPC columns; assets include PS4SessionImage.jpg"]},
        {"cells": ["Xbox", "Sprites named Xbox-Button*@4x exist for controller prompts"]},
        {"cells": ["Steam", "steam_prices.txt prices every pack in 20 currencies; the code links store.steampowered.com/app/755800"]},
        {"cells": ["Google Play and App Store", "iap.txt GooglePlayName ids; globals carry GooglePlayDownloadURL_dn and AppleDownloadURL_dn"]},
    ]
    enum_rows = [{"cells": ["LogicModuleData.ModuleSlotType", ", ".join(f"{i} {s}" for i, s in enumerate(SLOT_ORDER))]},
                 {"cells": ["Artifact type names", ", ".join(f"{i} {text(f'TID_ARTIFACT_TYPE_{i}').title()}" for i in range(len(SLOT_ORDER)))]},
                 {"cells": ["Star type ids (AllowedStarTypes)", ", ".join(f"{k} {STARS[v]['name']}" for k, v in STAR_TYPE_IDS.items())]},
                 {"cells": ["In-game stats toggle order", ", ".join(f"{i} {text(f'TID_MOD_SHOWING_STAR_INFO_TYPE_{i}')}" for i in range(5))]}]

    def names_table(names):
        return table([("Name", "")], [{"cells": [n]} for n in names])

    sections = [
        {"type": "panel", "id": "about", "title": "About this page", "blocks": [
            {"kind": "p", "text": "Notes for developers and game researchers: how the client is built, what it talks to, how its data is organised, and content that never shipped. Everything here comes from the Android build and the IL2CPP metadata recovered with Il2CppDumper."},
            {"kind": "callout", "variant": "warning", "title": "Not access control",
             "text": "This page only appears with ?extra=1 in the address, but its data ships with the site like every other page. Treat everything here as public."}]},
        {"type": "table", "id": "build", "title": "Build", "color": "#9aa4b8", "icon": image("dark_nebula_icon"), **table([("Item", ""), ("Value", "")], build_rows)},
        {"type": "table", "id": "endpoints", "title": "Endpoints and links in the client", "color": "#9aa4b8", "icon": image("dark_nebula_icon"),
         "intro": "The game server host names are string constants in the code, held in ServerConnectionManager's host list (ServerHostnames) and listed first below. The data files order the ports the client tries (ConnectionPortOrders). The table also lists every web address in the code and the data files.",
         **table([("URL or value", ""), ("Found in", "")], endpoint_rows, wrap=True)},
        {"type": "panel", "id": "credentials", "title": "Embedded configuration", "blocks": [
            {"kind": "p", "text": "The client bundles Firebase and Unity Services configuration in res/values/strings.xml, assets/google-services-desktop.json and assets/UnityServicesProjectConfiguration.json. Values are not reproduced here."}]},
        {"type": "table", "id": "commands", "title": f"Client commands ({len(commands)})", "color": "#c9b8ff", "icon": image("Modules_icon"),
         "intro": "Classes deriving from LogicCommand: the actions the game simulation accepts. Names only; field layouts are in the IL2CPP dump.", "scroll": True, "filterable": True, **names_table(commands)},
        {"type": "table", "id": "messages", "title": f"Messages ({len(messages)})", "color": "#c9b8ff", "icon": image("Modules_icon"),
         "intro": "Classes deriving from LogicMessage.", "scroll": True, "filterable": True, **names_table(messages)},
        {"type": "table", "id": "goals", "title": f"Player goals ({len(goals)})", "color": "#c9b8ff", "icon": image("Modules_icon"),
         "intro": "Classes deriving from LogicPlayerGoal: the objectives the game tracks.", "scroll": True, "filterable": True, **names_table(goals)},
        {"type": "table", "id": "data-tables", "title": "Data tables and loaders", "color": "#8fd3a8", "icon": image("Modules_icon"),
         "intro": "Classes that read a CSV row (Load(CsvRow)), and the .csv names the code refers to. The exported TextAssets carry the same tables as .txt. artifacts.csv is among them; its loader is DEPRECATED_LogicArtifactData.",
         **table([("Loader class", ""), ("", "")], [{"cells": [name, ""]} for name in loaders] + [{"cells": ["", n]} for n in csv_names])},
        {"type": "table", "id": "enums", "title": "Enums and id orders", "color": "#8fd3a8", "icon": image("Modules_icon"), **table([("Name", ""), ("Values", "")], enum_rows, wrap=True)},
        {"type": "table", "id": "hidden-modules", "title": f"Hidden modules ({len(hidden_modules)})", "color": "#ffd98a", "icon": image("Mod_Undiscovered_Icon"),
         "intro": "Modules in modules.txt that are hidden, have no name, or cannot be unlocked: enemy weapons, flagship parts and retired modules.", "scroll": True, "filterable": True,
         **table([("Key", "Name"), ("Name", "TID"), ("Slot", "SlotType"), ("Why hidden", "")], hidden_modules)},
        {"type": "table", "id": "cut-content", "title": "Unused, legacy and cut content", "color": "#ffd98a", "icon": image("Mod_Undiscovered_Icon"),
         "scroll": True, "filterable": True, **table([("Entry", ""), ("Source", ""), ("Note", "")], cut_rows)},
        {"type": "table", "id": "platforms", "title": "Platform traces", "color": "#9fd0ff", "icon": image("dark_nebula_icon"), **table([("Platform", ""), ("Evidence", "")], platform_rows, wrap=True)},
        {"type": "table", "id": "debug", "title": f"Debug command ({len(debug_methods)} methods)", "color": "#9aa4b8", "icon": image("Modules_icon"),
         "intro": "The client ships LogicDebugCommand, a developer test command with fixed loadouts per Red Star level and helpers to set modules, levels and planets.",
         "scroll": True, **names_table(debug_methods)},
    ]
    types = parse_dump(dump)
    command_names = descendants(types, "LogicCommand")
    message_names = descendants(types, "LogicMessage")
    goal_names = descendants(types, "LogicPlayerGoal")
    fb_rows = flatbuffer_rows(dump)
    enums = game_enum_rows(types)
    files = write_research_files(OUT_DIR, dump_dir, os.path.dirname(os.path.abspath(__file__)), decoded_dir)
    download_rows = [{"cells": [{"text": name, "href": f"research-files/{name}"}, f"{size / 1048576:,.1f} MB" if size >= 1048576 else f"{size / 1024:,.0f} KB", what]}
                     for name, what in (("game-data-tables.zip", "All 52 exported data tables (TextAssets), including every language's strings"),
                                        ("il2cpp-dump.cs.gz", "The full Il2CppDumper dump.cs: every class, field, method signature and address. Embedded Firebase values are replaced with [redacted]."),
                                        ("string-literals.json.gz", "Every string constant in the code, with embedded Firebase values replaced by [redacted]"),
                                        ("site-tooling.zip", "The scripts that extract the data and build this site"))
                     for size in [files.get(name, 0)]]
    layout_columns = [("Class", ""), ("Type id", "const TYPE"), ("Base class", ""), ("Fields (name: type @offset)", "")]
    sections[sections.index(next(s for s in sections if s["id"] == "commands"))] = {
        "type": "table", "id": "commands", "title": f"Client commands ({len(command_names)})", "color": "#c9b8ff", "icon": image("Modules_icon"),
        "intro": "Every class deriving from LogicCommand, with its type id and instance fields in declaration order. Commands write and read themselves with Package(BinaryWriter) and Unpackage(BinaryReader); field order here is declaration order, which the dump does not guarantee matches the wire order.",
        "scroll": True, "filterable": True, **table(layout_columns, layout_rows(types, command_names), wrap=True)}
    sections[sections.index(next(s for s in sections if s["id"] == "messages"))] = {
        "type": "table", "id": "messages", "title": f"Messages ({len(message_names)})", "color": "#c9b8ff", "icon": image("Modules_icon"),
        "intro": "Every class deriving from LogicMessage, with its type id and instance fields. Like commands, messages serialise through Package and Unpackage.",
        "scroll": True, "filterable": True, **table(layout_columns, layout_rows(types, message_names), wrap=True)}
    sections[sections.index(next(s for s in sections if s["id"] == "goals"))] = {
        "type": "table", "id": "goals", "title": f"Player goals ({len(goal_names)})", "color": "#c9b8ff", "icon": image("Modules_icon"),
        "intro": "Every class deriving from LogicPlayerGoal, with its fields.",
        "scroll": True, "filterable": True, **table(layout_columns, layout_rows(types, goal_names), wrap=True)}
    sections.insert(next(i for i, s in enumerate(sections) if s["id"] == "goals") + 1, {
        "type": "table", "id": "flatbuffers", "title": f"FlatBuffers tables ({len(fb_rows)})", "color": "#c9b8ff", "icon": image("Modules_icon"),
        "intro": "Save and sync data uses FlatBuffers. Each table's fields, with their defaults, come from its generated Create method.",
        "scroll": True, "filterable": True, **table([("Table", ""), ("Fields (type name = default)", "")], fb_rows, wrap=True)})
    sections.insert(next(i for i, s in enumerate(sections) if s["id"] == "enums") + 1, {
        "type": "table", "id": "game-enums", "title": f"Game enums ({len(enums)})", "color": "#8fd3a8", "icon": image("Modules_icon"),
        "scroll": True, "filterable": True, **table([("Enum", ""), ("Values", "")], enums, wrap=True)})
    sections.insert(1, {"type": "table", "id": "downloads", "title": "Downloads", "color": "#9fd0ff", "icon": image("dark_nebula_icon"),
                        "intro": "Raw material behind this page and the rest of the wiki.", **table([("File", ""), ("Size", ""), ("Contents", "")], download_rows, wrap=True)})
    sections.append({"type": "panel", "id": "pipeline", "title": "How this site is built", "blocks": [
        bullets(
            item("1. Unpack", "The XAPK bundle is unzipped and each APK decoded with apktool 3.0.3 in a Java container."),
            item("2. Export data", "UnityPy reads assets/bin/Data in a Python container and exports every TextAsset, sprite and font."),
            item("3. Recover code structure", "Il2CppDumper 6.7.46 reads libil2cpp.so and global-metadata.dat (version 31) in a .NET container and writes dump.cs, string literals and type headers."),
            item("4. Build", "build_site.py turns the tables into one data file per page, runs the loadout model, writes these research tables and copies the sprites the pages use. The page script and stylesheet render everything in the browser."),
        ),
        {"kind": "note", "text": "site-tooling.zip in Downloads holds the scripts and a README with the exact commands."},
    ]})
    return {"title": "Research notes", "hidden": True, "lede": "Client internals for developers and game researchers.",
            "counters": [(len(commands), "Commands"), (len(messages), "Messages"), (len(goals), "Player goals")],
            "starFilter": False, "sections": sections}


# ---------------------------------------------------------------- main

HTML_SHELL = """<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>{title} · Dark Nebula Wiki</title>
  <meta name="description" content="{description}">
  <link rel="icon" href="img/dark_nebula_icon.png">
  <link rel="preload" href="fonts/RobotoCondensed-Regular.ttf" as="font" type="font/ttf" crossorigin>
  <link rel="stylesheet" href="style.css">
</head>
<body data-page="{key}">
  <noscript><p style="padding:24px">This wiki needs JavaScript to render its tables.</p></noscript>
  <script src="{data_file}"></script>
  <script src="app.js"></script>{extra_scripts}
</body>
</html>
"""


def main():
    builders = {"modules": build_modules, "ships": build_ships, "cerberus": build_cerberus, "buildings": build_buildings,
                "planets": build_planets, "stars": build_stars, "artifacts": build_artifacts, "projectiles": build_projectiles,
                "progression": build_progression, "store": build_store, "settings": build_settings}
    for definition in STAR_PAGE_DEFS:
        builders[f"star-{definition[0]}"] = lambda d=definition: build_star_page(d)
        builders[f"loadout-{definition[0]}"] = lambda d=definition: build_loadout_page(d)
    builders["research"] = lambda: build_research(DECODED_DIR, DUMP_DIR)
    builders["simulator"] = build_simulator_hub
    builders["fleet"] = build_fleet_page
    for definition in sim_definitions():
        builders[f"sim-{definition[0]}"] = lambda d=definition: build_sim_page(d)
    pages = {key: build() for key, build in builders.items()}
    pages["index"] = build_home({k: v for k, v in pages.items() if not v.get("hidden") and not v.get("parent")})
    for name in ("credits_icon", "blueprint_icon", "timer_img", "star_quantum", "dark_nebula_icon", "fuel_icon"):
        image(name)

    os.makedirs(os.path.join(OUT_DIR, "data"), exist_ok=True)
    os.makedirs(os.path.join(OUT_DIR, "img"), exist_ok=True)
    os.makedirs(os.path.join(OUT_DIR, "fonts"), exist_ok=True)
    site = {"pages": [{"key": k, "title": t, "parent": p, "hidden": h, "href": "index.html" if k == "index" else f"{k}.html"}
                      for k, t, p, h in PAGES],
            "stars": STARS, "meta": {**GAME, "built": date.today().isoformat()}}
    sim_files = {f"sim-{d[0]}" for d in sim_definitions()}
    for stale in os.listdir(os.path.join(OUT_DIR, "data")):
        page_key = stale[:-len(".page.js")] if stale.endswith(".page.js") else stale[:-3]
        if stale.endswith(".js") and page_key not in pages and page_key not in sim_files:
            os.remove(os.path.join(OUT_DIR, "data", stale))
    for stale in os.listdir(OUT_DIR):
        if stale.endswith(".html") and stale[:-len(".html")] not in pages:
            os.remove(os.path.join(OUT_DIR, stale))
    for key, page in pages.items():
        page["key"] = key
        with open(os.path.join(OUT_DIR, "data", f"{key}.page.js" if key.startswith("sim-") else f"{key}.js"), "w", encoding="utf-8") as fh:
            fh.write("window.WIKI_SITE = ")
            json.dump(site, fh, ensure_ascii=False, separators=(",", ":"))
            fh.write(";\nwindow.WIKI_PAGE = ")
            json.dump(page, fh, ensure_ascii=False, separators=(",", ":"))
            fh.write(";\n")
        if key.startswith("sim-"):
            with open(os.path.join(OUT_DIR, "data", f"{key}.js"), "w", encoding="utf-8") as fh:
                definition = next(d for d in STAR_PAGE_DEFS if f"sim-{d[0]}" == key)
                fh.write("window.SIM_DATA = ")
                json.dump(build_sim_data(definition[0], definition[5]), fh, ensure_ascii=False, separators=(",", ":"))
                fh.write(";\n")
        html_name = "index.html" if key == "index" else f"{key}.html"
        with open(os.path.join(OUT_DIR, html_name), "w", encoding="utf-8") as fh:
            extra = "".join(f'\n  <script src="{s}"></script>' for s in page.get("scripts", []))
            data_file = f"data/{key}.page.js" if key.startswith("sim-") else f"data/{key}.js"
            fh.write(HTML_SHELL.format(title=page["title"] if key != "index" else "Home", key=key, data_file=data_file, extra_scripts=extra,
                                       description=page.get("lede", "").replace('"', "&quot;")))

    img_dir = os.path.join(OUT_DIR, "img")
    for stale in os.listdir(img_dir):
        if stale.endswith(".png") and stale[:-4] not in used_images:
            os.remove(os.path.join(img_dir, stale))
    for name in sorted(used_images):
        shutil.copyfile(os.path.join(PNG_DIR, name + ".png"), os.path.join(img_dir, name + ".png"))
    shutil.copyfile(SPLASH, os.path.join(img_dir, "dark_nebula_splash.jpg"))
    site_src = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "site-src")
    for name in ("app.js", "style.css", "sim-engine.js", "sim.js", "fleet.js", "fleet-store.js"):
        shutil.copyfile(os.path.join(site_src, name), os.path.join(OUT_DIR, name))
    shutil.copyfile(FONT_FILE, os.path.join(OUT_DIR, "fonts", os.path.basename(FONT_FILE)))
    # A replay folder is one holding the viewer and its replay, compressed whole (replay.json.gz) or split into an index
    # and parts (replay/index.json.gz). Every one is removed, then this build's copied.
    replay_name = os.path.basename(os.path.normpath(REPLAY_DIR)) if REPLAY_DIR else None
    for stale in os.listdir(OUT_DIR):
        folder = os.path.join(OUT_DIR, stale)
        replay_file = any(os.path.isfile(os.path.join(folder, name)) for name in ("replay.json.gz", os.path.join("replay", "index.json.gz")))
        if replay_file and os.path.isfile(os.path.join(folder, "viewer.js")):
            shutil.rmtree(folder)
    if REPLAY_DIR:
        shutil.copytree(REPLAY_DIR, os.path.join(OUT_DIR, replay_name), ignore=shutil.ignore_patterns(".DS_Store"))

    for key, page in pages.items():
        entities = sum(len(s.get("entities", [])) for s in page["sections"])
        rows = sum(len(s.get("rows", [])) for s in page["sections"])
        print(f"{key:12} sections={len(page['sections']):2} entities={entities:3} table_rows={rows:4}")
    print(f"images used: {len(used_images)}; referenced but not exported: {len(missing_images)}")
    print("missing:", ", ".join(sorted(missing_images)))
    for warning in sorted(set(warnings)):
        print("WARN", warning)


if __name__ == "__main__":
    main()
