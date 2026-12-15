"""Writes the Grafana dashboard grafana/dashboards/hades-home.json, which is generated: change this file and run it.

Usage: python3 -I dashboard.py

Each chart's form follows the job of its data:
- a single current value is a stat; a value the star stops sending while nobody is logged in reads the last value seen
  (last_over_time over 30 days), and a moment in the future is kept as a timestamp, so it stays right while away;
- a ratio against its own limit is a meter (bar gauge), several of them a meter list;
- a trend is a line, one unit per chart; parts of a whole over time are a stacked area;
- counts of events per hour are bars, stacked when the series are kinds of one thing;
- a small whole number per holder or hex over time is a heat strip (state timeline, one hue, darker is more, value
  shown); a yes/no or a named state over time is a timeline; a name such as a hex number is shown as text, never as a
  line, since it has no order;
- a ranking of current values is a list of bars; descriptive labels are a table;
- something that needs doing is an alert in the row under the home star viewer, calm while all is well and red (a fail) or orange (a warning) while
  it fires, and it shades every chart for as long as it does.
"""

import json
import re
from pathlib import Path

DS = {"type": "prometheus", "uid": "hades-vm"}
OUT = Path(__file__).with_name("dashboards") / "hades-home.json"
AWAY = "The star only reports while the watcher is in it: the server does not run the star while nobody is logged in."
LAST_SEEN = "The value now while the watcher is in the star; otherwise the last value seen."
# The game's own colours (render.json palette: BluePreset, AOEColor, PurplePreset_Light, GreenPreset, YellowPreset,
# RedPreset) stepped into the dark-surface lightness band and ordered so neighbouring series stay apart for colour-blind
# readers: passes every check of the dataviz skill's validate_palette.js (dark, surface #0a1120). Six slots; series of
# individual things (holders, hexes, ships) colour by name instead, so each keeps its colour whatever else is shown.
SERIES = ["#0a94bc", "#d66a03", "#806cb3", "#089d7b", "#a79306", "#c13d63"]
# The game's health colours (render.json HealthStateColors), for status only.
GOOD, WARNING, SERIOUS, CRITICAL = "#4dff39", "#febb00", "#ff7f00", "#fe4040"
# Values and labels: the game's light blue (BluePreset_Light); limits such as storage are a quiet grey.
TEXT = "#9fe5ff"
LIMIT = "#7a8494"
# The game's art and font, which Grafana serves from the folder metrics.sh fills.
ART = "/public/img/hades/"


# Series the backfill fills in between logins (internal/metrics): the star's, as fast-forwarded, and the estimated credits and
# hydrogen. Every query reads what was seen unless it asks for the filled points (_target), so a list or a timeline
# never shows a series twice.
FILLABLE = re.compile(r"\bhades_(?:home|holder|sector|asteroid|building|scan|miner|ship|planet|moon|research|player_credits\b|player_hydrogen\b)")
SERIES_NAME = re.compile(r"\b(hades_[a-z0-9_]+)(\{[^}]*\})?")
FILLED_SUFFIX = " (filled in)"
FILLED_NOTE = ("Dashed: filled in between logins by the backfill, the star as the client fast-forwarded it at the next login, and "
               "credits and hydrogen estimated from the hourly income.")


def with_filled(expr, filled):
    """expr with each series selector limited to what was seen (no filled label) or, with filled, to what was filled in."""
    matcher = 'filled!=""' if filled else 'filled=""'

    def add(found):
        inner = (found.group(2) or "{}")[1:-1].strip()
        return f"{found.group(1)}{{{matcher}{', ' + inner if inner else ''}}}"

    return SERIES_NAME.sub(add, expr)


def last(expr):
    """The last value seen, for a series the star stops sending while nobody is logged in."""
    return f"last_over_time({expr}[30d])"


def per_bucket(metric, by=None):
    """Events in each bucket; the bucket is the chart's interval (one hour unless given), so each bar is one bucket."""
    inner = f"increase_prometheus({metric}[$__interval])"
    return f"sum by ({by}) ({inner})" if by else f"sum({inner})"


class Dashboard:
    def __init__(self):
        self.panels = []
        self.y = 0

    def _id(self):
        return len(self.panels) + 1

    @staticmethod
    def _target(expr, legend, ref, instant, interval=None, filled=False):
        """A query of what was seen (no filled label), or with filled of what the backfill filled in."""
        target = {"refId": ref, "datasource": DS, "expr": with_filled(expr, filled), "legendFormat": legend}
        target.update({"instant": True, "range": False} if instant else {"range": True})
        if interval:
            target["interval"] = interval
        return target

    def _targets(self, exprs, instant=False, interval=None):
        return [self._target(expr, legend, chr(65 + i), instant, interval) for i, (expr, legend) in enumerate(exprs)]

    def _add(self, panel, x, w, h):
        panel["id"] = self._id()
        panel["gridPos"] = {"x": x, "y": self.y, "w": w, "h": h}
        panel.setdefault("datasource", DS)
        self.panels.append(panel)

    def row(self, title):
        self.panels.append({"id": self._id(), "type": "row", "title": title, "collapsed": False,
                            "gridPos": {"x": 0, "y": self.y, "w": 24, "h": 1}, "panels": []})
        self.y += 1

    def next_line(self, height):
        self.y += height

    def stat(self, title, exprs, x, w, h=4, unit="none", color=TEXT, mappings=None, description="", color_mode="value", no_value=None,
             overrides=None, min_width=None):
        """min_width: the narrowest a value may be drawn, in pixels; more values than fit across wrap onto further lines."""
        named = len(exprs) > 1 or any("{{" in legend for _, legend in exprs)
        defaults = {"unit": unit, "color": {"mode": "thresholds"}, "mappings": mappings or [],
                    "thresholds": {"mode": "absolute", "steps": [{"color": color, "value": None}]}}
        if no_value is not None:
            defaults["noValue"] = no_value
        self._add({"type": "stat", "title": title, "description": description, "targets": self._targets(exprs, instant=True),
                   "fieldConfig": {"defaults": defaults, "overrides": overrides or []},
                   "options": {"reduceOptions": {"calcs": ["lastNotNull"], "fields": "", "values": False}, "colorMode": color_mode,
                               "graphMode": "none", "textMode": "value_and_name" if named else "value", "justifyMode": "auto",
                               "orientation": "auto", "wideLayout": True, **({"minVizWidth": min_width, "minVizHeight": 60} if min_width else {})}},
                  x, w, h)

    def series(self, title, exprs, x, w, h=8, unit="none", style="line", stack=False, step=True, maximum=None,
               points=(), dashed=None, from_zero=True, colours=None, status=None, description=""):
        """style: line, bars or area (a filled line); stack stacks the series. Bars count events per bucket of an hour
        (5 minutes when the title says so); from_zero keeps 0 on the axis, which a large running number such as the
        random counter must not. colours names the series that take the game palette in order, when their names come from
        a template; status gives series a status colour; a limit (storage, slots, a ship's most or hold) is grey."""
        interval = ("5m" if "5 minutes" in title else "1h") if style == "bars" else None
        custom = {"drawStyle": "bars" if style == "bars" else "line",
                  "lineInterpolation": "stepAfter" if step else "linear",
                  "lineWidth": 1 if style != "line" else 2,
                  "fillOpacity": {"line": 0, "bars": 85, "area": 60}[style],
                  "showPoints": "never", "pointSize": 6, "spanNulls": False,
                  "stacking": {"mode": "normal" if stack else "none", "group": "A"}}
        if from_zero:
            custom["axisSoftMin"] = 0
        single = len(exprs) == 1 and "{{" not in exprs[0][1]
        defaults = {"unit": unit, "custom": custom,
                    "color": {"mode": "fixed", "fixedColor": SERIES[0]} if single else {"mode": "palette-classic-by-name"}}
        if maximum is not None:
            defaults["max"] = maximum
        overrides = [{"matcher": {"id": "byName", "options": name},
                      "properties": [{"id": "custom.drawStyle", "value": "points"}, {"id": "custom.pointSize", "value": 7}]}
                     for name in points]
        # A line of the star or of credits and hydrogen also draws what the backfill filled in between logins, dashed, in
        # its line's colour and width: the time away as the client fast-forwarded it, and the hourly income estimate.
        filled = [(expr, legend) for expr, legend in exprs if style == "line" and FILLABLE.search(expr) and "increase(" not in expr]
        named = list(colours or [legend for _, legend in exprs if "{{" not in legend])
        limits = [name for name in named if name in ("storage", "slots") or name.endswith((" most", " hold"))]
        palette = [name for name in named if name not in limits and name not in (status or {})]
        for name, colour in [*zip(palette, SERIES), *((name, LIMIT) for name in limits), *(status or {}).items()]:
            for shown in (name, f"{name}{FILLED_SUFFIX}"):
                overrides.append({"matcher": {"id": "byName", "options": shown},
                                  "properties": [{"id": "color", "value": {"mode": "fixed", "fixedColor": colour}}]})
        if filled:
            overrides.append({"matcher": {"id": "byRegexp", "options": f".*{re.escape(FILLED_SUFFIX)}$"},
                              "properties": [{"id": "custom.lineStyle", "value": {"fill": "dash", "dash": [8, 6]}},
                                             {"id": "custom.lineWidth", "value": 2}]})
        # A forecast is drawn dashed: a dashed line reads as a projection, not a measurement.
        if dashed:
            overrides.append({"matcher": {"id": "byRegexp", "options": dashed},
                              "properties": [{"id": "custom.lineStyle", "value": {"fill": "dash", "dash": [10, 6]}},
                                             {"id": "custom.lineWidth", "value": 2}]})
        targets = self._targets(exprs, interval=interval)
        targets += [self._target(expr, f"{legend}{FILLED_SUFFIX}", chr(65 + len(exprs) + i), False, interval, filled=True)
                    for i, (expr, legend) in enumerate(filled)]
        if filled:
            description = (description + " " if description else "") + FILLED_NOTE
        self._add({"type": "timeseries", "title": title, "description": description, "targets": targets,
                   "fieldConfig": {"defaults": defaults, "overrides": overrides},
                   "options": {"legend": {"displayMode": "list", "placement": "bottom", "showLegend": len(exprs) > 1 or "{{" in exprs[0][1]},
                               "tooltip": {"mode": "multi", "sort": "desc"}}}, x, w, h)

    def bars(self, title, exprs, x, w, h=8, unit="none", maximum=None, description=""):
        """Current values as horizontal bars: a meter list when a maximum is given, else a ranking."""
        steps = [{"color": SERIES[0], "value": None}]
        if unit == "percentunit":
            steps += [{"color": WARNING, "value": 0.75}, {"color": SERIOUS, "value": 1}]
        defaults = {"unit": unit, "min": 0, "color": {"mode": "thresholds"}, "thresholds": {"mode": "absolute", "steps": steps}}
        if maximum is not None:
            defaults["max"] = maximum
        self._add({"type": "bargauge", "title": title, "description": description, "targets": self._targets(exprs, instant=True),
                   "fieldConfig": {"defaults": defaults, "overrides": []},
                   "options": {"reduceOptions": {"calcs": ["lastNotNull"], "fields": "", "values": False}, "orientation": "horizontal",
                               "displayMode": "basic", "showUnfilled": True, "namePlacement": "left", "valueMode": "text",
                               "sizing": "auto"}}, x, w, h)

    def timeline(self, title, exprs, x, w, h=8, mappings=None, description=""):
        """Named states or yes/no over time, one row per series. The colour mode is fixed: Grafana 11.2's state timeline
        ignores value names in thresholds mode and shows threshold ranges instead, so each name carries its own colour."""
        self._add({"type": "state-timeline", "title": title, "description": description, "targets": self._targets(exprs),
                   "fieldConfig": {"defaults": {"color": {"mode": "fixed", "fixedColor": NEUTRAL}, "mappings": mappings or [],
                                                "custom": {"fillOpacity": 80, "lineWidth": 0}}, "overrides": []},
                   "options": {"showValue": "auto", "mergeValues": True, "alignValue": "left", "rowHeight": 0.85,
                               "legend": {"displayMode": "list", "placement": "bottom", "showLegend": False},
                               "tooltip": {"mode": "single"}}}, x, w, h)

    def heat(self, title, exprs, x, w, h=8, maximum=None, unit="none", description=""):
        """A small whole number per row over time: one hue, darker is more, the value shown on each run."""
        defaults = {"unit": unit, "min": 0, "decimals": 0, "color": {"mode": "continuous-blues"},
                    "custom": {"fillOpacity": 85, "lineWidth": 0}}
        if maximum is not None:
            defaults["max"] = maximum
        self._add({"type": "state-timeline", "title": title, "description": description, "targets": self._targets(exprs),
                   "fieldConfig": {"defaults": defaults, "overrides": []},
                   "options": {"showValue": "auto", "mergeValues": True, "alignValue": "center", "rowHeight": 0.85,
                               "legend": {"displayMode": "list", "placement": "bottom", "showLegend": False},
                               "tooltip": {"mode": "single"}}}, x, w, h)

    def names(self, title, exprs, x, w, h=8, names=None, description=""):
        """A name over time (a value with no order, such as a hex number), shown as text on one neutral colour; `names`
        maps each value to its text."""
        mappings = value_map([(value, text, "#5a6b7d") for value, text in (names or {}).items()])
        self._add({"type": "state-timeline", "title": title, "description": description, "targets": self._targets(exprs),
                   "fieldConfig": {"defaults": {"decimals": 0, "mappings": mappings,
                                                "color": {"mode": "fixed", "fixedColor": "#5a6b7d"},
                                                "custom": {"fillOpacity": 70, "lineWidth": 1}}, "overrides": []},
                   "options": {"showValue": "always", "mergeValues": True, "alignValue": "center", "rowHeight": 0.85,
                               "legend": {"displayMode": "list", "placement": "bottom", "showLegend": False},
                               "tooltip": {"mode": "single"}}}, x, w, h)

    def table(self, title, expr, x, w, h=8, description=""):
        exclude = {name: True for name in ("Time", "Value", "__name__", "instance", "job")}
        self._add({"type": "table", "title": title, "description": description,
                   "targets": [{**self._target(expr, "", "A", True), "format": "table"}],
                   "transformations": [{"id": "organize", "options": {"excludeByName": exclude}}],
                   "fieldConfig": {"defaults": {}, "overrides": []}, "options": {"showHeader": True, "cellHeight": "sm"}}, x, w, h)

    def html(self, title, content, x, w, h, transparent=False, description=""):
        """A text panel holding HTML; Grafana runs with HTML sanitising off (compose.yaml), so it may carry style."""
        self._add({"type": "text", "title": title, "description": description, "transparent": transparent,
                   "options": {"mode": "html", "content": content,
                               "code": {"language": "plaintext", "showLineNumbers": False, "showMiniMap": False}}}, x, w, h)

    def hud(self, title, items, x, w, h=4, description=""):
        """The game's top bar: for each item an icon, a label, its value and, when given, its limit, spread evenly across
        a canvas panel. items: (label, icon file, value expression, limit expression or None). Across, each element is
        placed in percent of the panel's width (the canvas "scale" constraint: left and right in percent), so the bar fits
        any width; down, in pixels. The canvas resolves an image path against Grafana's public folder itself."""
        def element(kind, name, left, right, top, height, config, image=None):
            background = {"color": {"fixed": "transparent"}}
            if image:
                background.update({"image": {"mode": "fixed", "fixed": "img/hades/" + image}, "size": "contain"})
            return {"type": kind, "name": name, "config": config, "background": background,
                    "border": {"color": {"fixed": "transparent"}}, "constraint": {"horizontal": "scale", "vertical": "top"},
                    "placement": {"left": round(left, 2), "right": round(right, 2), "top": top, "height": height}, "links": []}

        def words(text, size, colour):
            return {"text": {"mode": "fixed", "fixed": text}, "color": {"fixed": colour}, "size": size, "align": "left", "valign": "middle"}

        def field(name, size, colour):
            return {"text": {"mode": "field", "field": name, "fixed": ""}, "color": {"fixed": colour}, "size": size,
                    "align": "left", "valign": "middle"}

        exprs, elements, overrides = [], [], []
        slot = 100 / len(items)
        icon_width = slot * 0.3
        for i, (label, icon, value, limit) in enumerate(items):
            start, end = i * slot, (i + 1) * slot
            text_left, text_right = start + icon_width + slot * 0.04, 100 - end
            elements.append(element("rectangle", f"{label} icon", start + slot * 0.02, 100 - start - icon_width, 14, 40,
                                    words("", 1, "transparent"), image=icon))
            elements.append(element("text", f"{label} label", text_left, text_right, 2, 16, words(label.upper(), 11, TEXT)))
            elements.append(element("metric-value", f"{label} value", text_left, text_right, 18, 30, field(label, 26, "#e4eeff")))
            exprs.append((value, label))
            if limit:
                elements.append(element("metric-value", f"{label} limit", text_left, text_right, 48, 16, field(f"{label} limit", 12, LIMIT)))
                exprs.append((limit, f"{label} limit"))
                overrides.append({"matcher": {"id": "byName", "options": f"{label} limit"},
                                  "properties": [{"id": "unit", "value": "prefix:/ "}]})
        root = {"type": "frame", "name": "Element root", "elements": elements,
                "background": {"color": {"fixed": "transparent"}}, "border": {"color": {"fixed": "transparent"}},
                "constraint": {"horizontal": "left", "vertical": "top"}, "placement": {"left": 0, "top": 0, "width": 100, "height": 100}}
        self._add({"type": "canvas", "title": title, "description": description, "targets": self._targets(exprs, instant=True),
                   "fieldConfig": {"defaults": {"unit": "locale", "decimals": 0}, "overrides": overrides},
                   "options": {"inlineEditing": False, "showAdvancedTypes": True, "panZoom": False, "infinitePan": False, "root": root}},
                  x, w, h)

    def write(self):
        dashboard = {"uid": "hades-home", "title": "Hades home star (Argus)", "tags": ["hades"], "editable": True,
                     "schemaVersion": 39, "time": {"from": "now-24h", "to": "now"}, "refresh": "10s", "timezone": "browser",
                     "graphTooltip": 1, "panels": self.panels, "templating": {"list": []}, "annotations": {"list": ANNOTATIONS}}
        OUT.write_text(json.dumps(dashboard, indent=2) + "\n")
        return len([panel for panel in self.panels if panel["type"] != "row"])


def value_map(pairs):
    return [{"type": "value", "options": {str(value): {"text": text, "color": color, "index": index}
                                          for index, (value, text, color) in enumerate(pairs)}}]


# The colour of "nothing to see": no, away, room.
NEUTRAL = "#33373e"
LIVE = value_map([(0, "away", NEUTRAL), (1, "in the star", GOOD)])
LIVE_STAT = value_map([(0, "away", LIMIT), (1, "in the star", GOOD)])
YES = value_map([(0, "no", NEUTRAL), (1, "yes", GOOD)])
FULL = value_map([(0, "room", NEUTRAL), (1, "full", SERIOUS)])
MINER = value_map([(0, "waiting for orders", LIMIT), (1, "mining", SERIES[0]), (2, "flying to a field", SERIES[2]),
                   (3, "flying to unload", SERIES[4]), (4, "other", NEUTRAL)])
# The alerts row (internal/metrics, alertMetrics): calm while all is well, loud when something needs doing; a fail is red, a warning
# orange. The same alerts shade every chart for as long as they fire (ANNOTATIONS).
STRATEGIC = value_map([(0, "OK", NEUTRAL), (1, "MISSING", CRITICAL), (2, "AT THE RESEARCH STATION", CRITICAL)])
# internal/metrics strategicMiner, in its order.
SPEED_UP = value_map([(0, "READY", NEUTRAL), (1, "SPEEDING UP", SERIES[0]), (2, "FLYING TO A FIELD", NEUTRAL), (3, "UNLOADING", NEUTRAL),
                      (4, "OTHER", NEUTRAL), (5, "STORAGE FULL", SERIOUS), (6, "MISSING", CRITICAL), (7, "MINING", NEUTRAL)])
UNREACHABLE = value_map([(0, "OK", NEUTRAL), (1, "UNREACHABLE", CRITICAL)])
CRYSTALS = value_map([(0, "OK", NEUTRAL), (1, "SPENDING CRYSTALS", SERIOUS)])
# The scan's room to steer (internal/metrics, steeringMetrics): the planned counter loud only when out of reach, the counters
# either side calm whatever they say, since both close by themselves as the finish nears.
# A crystal count keeps its number and takes the colour of spending: orange for the planned counter, muted either side.
def spending(colour):
    return [{"type": "range", "options": {"from": 1, "to": 1000000, "result": {"color": colour, "index": 9}}}]


# Not viable yet: -2 the store short of the scan's cost before the start, -3 a speed-up dearer than the crystals in store.
# The free levers: -4 the strategic artifact's brake, -5 the Miner.
REACH_PLANNED = value_map([(-1, "OUT OF REACH", CRITICAL), (0, "free", GOOD), (-2, "needs credits", SERIOUS), (-3, "not enough crystals", SERIOUS),
                           (-4, "brake", GOOD), (-5, "Miner", GOOD)]) + spending(SERIOUS)
REACH_SIDE = value_map([(-1, "closed", LIMIT), (0, "free", TEXT), (-2, "needs credits", LIMIT), (-3, "not enough crystals", LIMIT),
                        (-4, "brake", TEXT), (-5, "Miner", TEXT)]) + spending(SERIES[4])
# The counters either side of the planned one (the service's SteeringSpan).
STEERING_SPAN = 10
REACH_OFFSETS = [(offset, "planned" if offset == 0 else f"{abs(offset)} {'back' if offset < 0 else 'forward'}") for offset in range(-STEERING_SPAN, STEERING_SPAN + 1)]
REACH_SIDES = [{"matcher": {"id": "byName", "options": name}, "properties": [{"id": "mappings", "value": REACH_SIDE}]}
               for offset, name in REACH_OFFSETS if offset != 0]
# The counters table: the planned counter marked, the rest named by their distance from it, and each one's finish free
# (green), for crystals (orange, the count shown) or closed (grey).
REACH_TABLE = value_map([(-1, "closed", LIMIT), (0, "free", GOOD), (-2, "needs credits", SERIOUS), (-3, "not enough crystals", SERIOUS),
                         (-4, "brake", GOOD), (-5, "Miner", GOOD)]) + spending(SERIOUS)
# Counters ahead's fixed column widths in pixels, so the Brake and Miner actions take the rest of the width.
# Fields are matched by the name shown, so both minute columns are "vs reveal".
COUNTER_WIDTHS = [("Which", 85), ("Counter", 95), ("Reached", 120), ("vs reveal", 90), ("Moves on", 105), ("Finish", 95), ("Brake", 205),
                  ("Brake until", 105), ("Miner until", 105)]
# Room for about 15 phone windows, a day's scan with rolls every few minutes to an hour, before the table scrolls.
PHONE_WINDOWS_HEIGHT = 17
# A time of day in the browser's time zone, and minutes before (negative) or after the planned reveal.
TIME_OF_DAY = [{"id": "unit", "value": "time:ddd HH:mm:ss"}]
MINUTES_FROM_REVEAL = [{"id": "unit", "value": "suffix: min"}, {"id": "decimals", "value": 1},
                       {"id": "mappings", "value": value_map([(0, "the reveal", TEXT)])}]
WHICH = [{"type": "value", "options": {str(offset): {"text": "TARGET" if offset == 0 else name, "color": "#ffffff" if offset == 0 else LIMIT, "index": index}
                                       for index, (offset, name) in enumerate(REACH_OFFSETS)}}]
ANNOTATIONS = [
    {"name": name, "datasource": DS, "enable": True, "hide": False, "iconColor": colour,
     "expr": f'max by (alert) (hades_alert{{level="{level}"}} == 1)', "step": "1m",
     "titleFormat": f"{label}: {{{{alert}}}}", "tagKeys": "alert", "textFormat": "", "useValueForTime": False}
    for name, level, label, colour in (("Fails", "fail", "FAIL", CRITICAL), ("Warnings", "warn", "WARNING", SERIOUS))
]
COMMANDS = ["SetStaticObjectWaypointCommand", "LoadJobOnFleetCommand", "UnloadJobFromFleetCommand", "CommandSetMinerProgram",
            "CommandActivateModule", "CommandClaimResearchedArtifactRewards"]


THEME = f"""<style>
@font-face {{ font-family: "Hades"; src: url("{ART}RobotoCondensed-Regular.ttf") format("truetype"); }}
body.theme-dark {{
  background: linear-gradient(rgba(3, 5, 11, 0.8), rgba(3, 5, 11, 0.93)), url("{ART}dark_nebula_splash.jpg") center / cover fixed, #03050b !important;
}}
body.theme-dark, body.theme-dark button, body.theme-dark input {{ font-family: "Hades", "Roboto Condensed", Inter, sans-serif !important; }}
[class*="-panel-container"] {{
  background: rgba(7, 13, 26, 0.84) !important;
  border: 1px solid rgba(96, 170, 255, 0.28) !important;
  border-radius: 3px !important;
  box-shadow: inset 0 0 18px rgba(64, 205, 254, 0.06);
}}
[class*="-panel-container"] h2 {{ color: {TEXT} !important; letter-spacing: 0.03em; }}
[data-testid^="data-testid dashboard-row-title-"] {{ color: #40cdfe !important; text-transform: uppercase; letter-spacing: 0.14em; }}
[data-testid="data-testid Nav toolbar"] {{ background: rgba(3, 5, 11, 0.75) !important; }}
.hades-banner {{ display: flex; align-items: center; gap: 16px; height: 100%; padding: 0 8px; }}
.hades-banner img {{ height: 64px; width: 64px; border-radius: 50%; box-shadow: 0 0 18px rgba(64, 205, 254, 0.45); }}
.hades-title {{ font-size: 30px; letter-spacing: 0.3em; color: #e4eeff; }}
.hades-sub {{ font-size: 13px; letter-spacing: 0.12em; color: {TEXT}; text-transform: uppercase; }}
.hades-frame {{ position: absolute; inset: 0; width: 100%; height: 100%; border: 0; }}
</style>"""

BANNER = (THEME + f'''<div class="hades-banner"><img src="{ART}dark_nebula_icon.png" alt="">'''
          '''<div><div class="hades-title">ARGUS</div><div class="hades-sub">Home star · Hades' Star: Dark Nebula · the watcher's account</div></div></div>''')

# The viewer's address behind the proxy (proxy/Caddyfile).
VIEWER = '''<iframe class="hades-frame" src="https://viewer.argus.localhost/" title="Home star viewer"></iframe>'''
# The scan plan's picture (~/hades-captures/argus-plan/argus-final.html), which metrics.sh up copies beside the art.
SCAN_PLAN = ('''<iframe class="hades-frame" src="/public/img/hades/scan-plan.html" title="Scan plan" '''
             '''style="position: absolute; inset: 0; width: 100%; height: 100%; border: 0;"></iframe>''')


def build():
    d = Dashboard()

    d.html("", BANNER, 0, 24, 3, transparent=True)
    d.next_line(3)

    d.row("Overview")
    d.hud("", [
        ("Credits", "credits_icon.png", last("hades_player_credits"), last("hades_player_credit_cap")),
        ("Hydrogen", "fuel_icon.png", last("hades_player_hydrogen"), last("hades_player_hydrogen_cap")),
        ("Crystals", "Premium%20Currency.png", last("hades_player_crystals"), None),
        ("Level", "corporationLevel_icon.png", last("hades_player_level"), None),
        ("Shipments", "Mod_ShipmentComputer_Icon.png", last("hades_home_shipments_waiting"), last("hades_home_shipment_slots")),
        ("Holders full", "Mod_TransportCapacity_Icon.png", last("hades_home_holders_full"), last("hades_home_holders")),
        ("Research ready", "Research%20icon.png", "sum(" + last('hades_research_artifacts{state="ready to collect"}') + ")", None),
    ], 0, 24, h=3, description=LAST_SEEN)
    d.next_line(3)
    d.stat("Watcher", [("hades_home_live", "")], 0, 6, h=3, mappings=LIVE_STAT, description=AWAY)
    d.stat("Random counter", [(f"{last('hades_home_counter')} or hades_watcher_last_counter", "")], 6, 6, h=3, description=LAST_SEEN)
    d.stat("Asteroid hydrogen", [(last("hades_home_asteroid_hydrogen"), "")], 12, 6, h=3, description=LAST_SEEN)
    d.stat("Asteroid fields", [(last("hades_home_asteroid_fields"), "fields"), (last("hades_home_asteroid_room"), "to grow")], 18, 6, h=3,
           description=LAST_SEEN)
    d.next_line(3)
    d.stat("Hexes explored", [(last('hades_home_hexes{state="explored"}'), "")], 0, 6, h=3, description=LAST_SEEN)
    d.stat("Problems logged", [("hades_watcher_problems_total", "")], 6, 3, h=3, color=CRITICAL,
           description="Log lines marked PROBLEM: failed or unexpected results from the server or the game's client library, such as a "
                       "command skipped or refused, an effect that did not follow, a server error, or an exception the client library logged.")
    d.stat("Local issues", [("hades_watcher_local_issues_total", "")], 9, 3, h=3, color=WARNING,
           description="Log lines marked LOCAL: the watcher's own hiccups, such as a shipment plan out of date or over its time limit, "
                       "a home watch window reached late, or the process stalling.")
    d.stat("Counter last seen", [("tlast_over_time(hades_home_counter[30d]) * 1000 or hades_watcher_last_counter_timestamp_seconds * 1000", "")],
           12, 6, h=3, unit="dateTimeFromNow",
           description="When the random counter was last seen: the watcher's last time in the star (its live file, or the star as a "
                       "login ended, which the backfill writes), else the last counter a job's log stated.")
    d.stat("Next login", [("hades_service_next_login_timestamp_seconds * 1000 or (hades_service_in_game == 1) * 0", "")],
           18, 6, h=3, unit="dateTimeFromNow", mappings=value_map([(0, "logged in", GOOD)]),
           description="When the watcher service next logs in, as \"in 25 minutes\" (its hourly visit, sooner when research finishes, "
                       "the scan's return, or the end of a pause), from its state file (watcher/Service.cs). Logged in while it is in "
                       "the star; empty while the service is down or idle.")
    d.next_line(3)

    d.row("Home star, live")
    d.html("Home star viewer", VIEWER, 0, 24, 18,
           description="The home star viewer (viewer.argus.localhost): the star as the watcher sees it, "
                       "live while it is in the star, otherwise as last seen. It needs that server running on this Mac.")
    d.next_line(18)

    d.row("Alerts")
    d.stat("Slow down: strategic artifact", [('max(hades_alert{alert="strategic_artifact_missing"}) + 2 * max(hades_alert{alert="strategic_artifact_at_research_station"})', "")],
           0, 6, h=3, mappings=STRATEGIC, color_mode="background", no_value="no data",
           description="The scan counter's brake: the level 1 artifact kept aboard a transport, to park on a planet, whose shipment timer "
                       "then skips its rolls. MISSING: it is on no ship, holder or research slot in the home star; bring one back from the "
                       "alt. AT THE RESEARCH STATION: its transport is docked there, and the station takes it into the first free slot, "
                       "or it is in a slot already, to be researched in its turn; take it back out before then. The watcher collects no "
                       "research while its transport is docked there.")
    d.stat("Speed up: strategic Miner", [("hades_strategic_miner", "")], 6, 6, h=3, mappings=SPEED_UP, color_mode="background", no_value="no data",
           description="The scan counter's speed-up: the Miner, since an asteroid sector rolls the counter each time its regrowth timer "
                       "fires while it holds fewer fields than its maximum, and a Miner at work keeps them below it. SPEEDING UP: a scan "
                       "keeps it at work (--mining yes), the hydrogen storage full or not. MINING: at work on its own, a visit's program. "
                       "READY: idle. STORAGE FULL: idle with the storage full, outside a scan, so the visits give it no program. MISSING: "
                       "no Miner in the home star.")
    d.stat("Scan counter", [('max(hades_alert{alert="counter_unreachable"})', "")], 12, 6, h=3, mappings=UNREACHABLE, color_mode="background",
           no_value="no data",
           description="The scan's wanted counter or result can no longer come, or the reveal was not as planned: choose another counter "
                       "(watch.sh scan --counter) or cancel the scan. It stays until the next scan is asked for or cancelled.")
    d.stat("Crystals", [('max(hades_alert{alert="crystals"})', "")], 18, 6, h=3, mappings=CRYSTALS, color_mode="background", no_value="no data",
           description="The scan under way plans to spend crystals on a speed-up, or has.")
    d.next_line(3)
    d.stat("Levers left", [('max(hades_scan_lever_room{lever="brake",direction="back"})', "brake: rolls it can still take out"),
                           ('max(hades_scan_lever_room{lever="brake",direction="forward"})', "brake: rolls a sooner pickup gives back"),
                           ('max(hades_scan_lever_room{lever="miner",direction="forward"})', "Miner: rolls it can still add")],
           0, 24, h=3, unit="suffix: rolls", no_value="not worked out",
           description="How far each free lever can still move the counter at the scan's finish from the planned counter: the most rolls "
                       "the strategic artifact's brake can take out (parked longer, or parked again), the most picking it up sooner or "
                       "calling it off gives back, and the most the Miner kept at work can add. Each counts down as the planet's firings "
                       "and the asteroids it needs go by, and reads 0 once that lever can do no more. Worked out by the service "
                       "on a copy of the star after each plan and every 30 minutes (ScanProgress.LeverRoom).")
    d.next_line(3)
    d.stat("Scan steering", [(f'max(hades_scan_reach{{offset="{offset}"}})', name) for offset, name in REACH_OFFSETS],
           0, 24, h=6, unit="suffix: crystals", color=LIMIT, mappings=REACH_PLANNED, no_value="no scan", overrides=REACH_SIDES, min_width=110,
           description=f"Whether the scan can still finish on its planned counter, and on the {STEERING_SPAN} counters either side of it, "
                       "worked out from the latest plan every 15 s, the cheapest way first: free (started so it finishes there by "
                       "itself, or a running scan left alone); brake (the strategic artifact parked on a planet, or the one parked "
                       "picked up sooner or kept on longer); Miner (kept at work for a while, with --mining yes); a number of crystals "
                       "for a speed-up (within the watcher's cap of 100); or out of reach. Only what can be paid for counts: needs "
                       "credits while the store holds less than the scan's cost before the start, not enough crystals for a speed-up "
                       "dearer than the crystals in store. The brake and the Miner are worked out on a copy of the star after each plan "
                       "and every 30 minutes, and drop out once their firings or fields are gone. Only the planned counter going out of "
                       "reach needs doing (the Scan counter alert).")
    d.next_line(6)
    counters = [d._target(expr, "", ref, instant=True) for ref, expr in (
        ("A", "hades_scan_counter_reached_timestamp_seconds * 1000"),
        ("B", "round((hades_scan_counter_reached_timestamp_seconds - scalar(hades_scan_finish_timestamp_seconds)) / 6) / 10"),
        ("C", "hades_scan_counter_until_timestamp_seconds * 1000"),
        ("D", "round((hades_scan_counter_until_timestamp_seconds - scalar(hades_scan_finish_timestamp_seconds)) / 6) / 10"),
        ("E", "hades_scan_reach"),
        ("F", "hades_scan_brake_until_timestamp_seconds * 1000"),
        ("G", "hades_scan_miner_until_timestamp_seconds * 1000"))]
    for target in counters:
        target["format"] = "table"
    table_height = 2 * STEERING_SPAN + 3
    d._add({"type": "table", "title": "Counters ahead", "targets": counters,
            "description": f"The planned counter (TARGET) and the {STEERING_SPAN} either side. Reached and Moves on: when the star's counter "
                           "reaches each and when the next roll takes it on, by the latest plan, as a time and in minutes before "
                           "(negative) or after the planned reveal; a scan finishing between the two reveals the hex as that counter makes "
                           "it. Finish: the cheapest way the scan can still finish on it (free, brake, Miner, crystals, or closed). Brake and "
                           "Miner: what that lever would do to bring it, and the time it can be done until.",
            "transformations": [
                {"id": "merge", "options": {}},
                {"id": "organize", "options": {"excludeByName": {"Time": True, "instance": True, "job": True, "__name__": True},
                                               "indexByName": {"offset": 0, "counter": 1, "Value #A": 2, "Value #B": 3, "Value #C": 4, "Value #D": 5,
                                                               "Value #E": 6, "brake": 7, "Value #F": 8, "miner": 9, "Value #G": 10},
                                               "renameByName": {"offset": "Which", "counter": "Counter", "Value #A": "Reached",
                                                                "Value #B": "Reached vs reveal", "Value #C": "Moves on",
                                                                "Value #D": "Moves on vs reveal", "Value #E": "Finish", "brake": "Brake",
                                                                "Value #F": "Brake until", "miner": "Miner", "Value #G": "Miner until"}}},
                {"id": "sortBy", "options": {"sort": [{"field": "Counter"}]}},
            ],
            "fieldConfig": {"defaults": {"custom": {"align": "left", "cellOptions": {"type": "auto"}}, "noValue": ""}, "overrides": [
                {"matcher": {"id": "byName", "options": "Which"},
                 "properties": [{"id": "mappings", "value": WHICH}, {"id": "custom.cellOptions", "value": {"type": "color-text"}}]},
                {"matcher": {"id": "byName", "options": "Reached"}, "properties": TIME_OF_DAY + [{"id": "noValue", "value": "after the reveal"}]},
                {"matcher": {"id": "byName", "options": "Reached vs reveal"}, "properties": MINUTES_FROM_REVEAL + [{"id": "displayName", "value": "vs reveal"}]},
                {"matcher": {"id": "byName", "options": "Moves on"}, "properties": TIME_OF_DAY + [{"id": "noValue", "value": "past the plan"}]},
                {"matcher": {"id": "byName", "options": "Moves on vs reveal"}, "properties": MINUTES_FROM_REVEAL + [{"id": "displayName", "value": "vs reveal"}]},
                {"matcher": {"id": "byName", "options": "Finish"},
                 "properties": [{"id": "unit", "value": "suffix: crystals"}, {"id": "mappings", "value": REACH_TABLE},
                                {"id": "color", "value": {"mode": "thresholds"}},
                                {"id": "thresholds", "value": {"mode": "absolute", "steps": [{"color": LIMIT, "value": None}]}},
                                {"id": "custom.cellOptions", "value": {"type": "color-text"}}]},
                {"matcher": {"id": "byName", "options": "Brake until"}, "properties": TIME_OF_DAY},
                {"matcher": {"id": "byName", "options": "Miner until"}, "properties": TIME_OF_DAY},
            ] + [{"matcher": {"id": "byName", "options": name}, "properties": [{"id": "custom.width", "value": width}]} for name, width in COUNTER_WIDTHS]},
            "options": {"showHeader": True, "cellHeight": "sm", "footer": {"show": False}}}, 0, 24, table_height)
    d.next_line(table_height)
    windows = [d._target(expr, "", ref, instant=True) for ref, expr in (
        ("A", "hades_scan_phone_window_opens_timestamp_seconds * 1000"),
        ("B", "hades_scan_phone_window_closes_timestamp_seconds * 1000"),
        ("C", "round((hades_scan_phone_window_closes_timestamp_seconds - hades_scan_phone_window_opens_timestamp_seconds) / 60)"))]
    for target in windows:
        target["format"] = "table"
    d._add({"type": "table", "title": "Phone windows", "targets": windows,
            "description": "When the account can be played on the phone during the scan, by the latest plan, for stretches of 10 minutes or "
                           "more. A phone login takes the account from the service, which comes back 5 minutes before the next roll or "
                           "the brake's next action, or 15 minutes before the finish, and logs the phone out (ServicePolicy.ScanReturn). "
                           "Each window opens now or just after a roll. Every new plan can move the rolls, so check again before logging in.",
            "transformations": [
                {"id": "merge", "options": {}},
                {"id": "organize", "options": {"excludeByName": {"Time": True, "instance": True, "job": True, "__name__": True, "window": True},
                                               "indexByName": {"Value #A": 0, "Value #B": 1, "Value #C": 2},
                                               "renameByName": {"Value #A": "Opens", "Value #B": "Closes", "Value #C": "Length"}}},
                {"id": "sortBy", "options": {"sort": [{"field": "Opens"}]}},
            ],
            "fieldConfig": {"defaults": {"custom": {"align": "left", "cellOptions": {"type": "auto"}}, "noValue": ""}, "overrides": [
                {"matcher": {"id": "byName", "options": "Opens"}, "properties": TIME_OF_DAY},
                {"matcher": {"id": "byName", "options": "Closes"}, "properties": TIME_OF_DAY},
                {"matcher": {"id": "byName", "options": "Length"}, "properties": [{"id": "unit", "value": "suffix: min"}]},
            ]},
            "options": {"showHeader": True, "cellHeight": "sm", "footer": {"show": False}}}, 0, 12, PHONE_WINDOWS_HEIGHT)
    d.next_line(PHONE_WINDOWS_HEIGHT)
    d.stat("Levers used", [("hades_watcher_speedup_programs_total", "speed-up programs"), ("hades_watcher_miner_stops_total", "Miner stops"),
                           ("hades_watcher_brakes_total", "brakes"),
                           ("hades_watcher_brake_rolls_total", "rolls braked"), ("hades_watcher_brakes_given_up_total", "brakes given up"),
                           ("hades_watcher_scan_speedups_total", "crystal speed-ups"), ("hades_watcher_scan_speedup_crystals_total", "crystals spent")],
           0, 24, h=3, color=TEXT,
           description="How often the scan counter's levers have been used, counted from the watcher's log: the strategic Miner's programs "
                       "during scans (speed up) and its stops once the counter needed no more rolls, the strategic artifact's brakes and the rolls they set out to take out (slow down), brakes "
                       "given up, and the scans' crystal speed-ups and the crystals they cost.")
    d.next_line(3)

    d.row("Scan plan")
    d.html("Scan plan", SCAN_PLAN, 0, 24, 24,
           description="The plan for the home star's scans (~/hades-captures/argus-plan, made by draw_final.py from schedule.py's "
                       "schedule): every hex's planned contents and scan number, and each scanner with the Red Star level it needs.")
    d.next_line(24)

    d.row("Research")
    d.stat("Ready to collect", [("sum(" + last('hades_research_artifacts{state="ready to collect"}') + ")", "")], 0, 4, color=GOOD,
           description="Finished artifacts waiting at the research station; a full station takes no more until they are collected. " + LAST_SEEN)
    d.stat("Under research", [("sum(" + last('hades_research_artifacts{state="under research"}') + ")", "")], 4, 4, description=LAST_SEEN)
    d.stat("Queued", [("sum(" + last('hades_research_artifacts{state="queued"}') + ")", "")], 8, 4, description=LAST_SEEN)
    d.stat("Free slots", [(f'sum({last("hades_research_free_slots")})', "")], 12, 4, color=SERIOUS, description=LAST_SEEN)
    d.stat("Credits waiting to collect", [(f'sum({last("hades_research_ready_credits")})', "")], 16, 4, color=GOOD, description=LAST_SEEN)
    d.stat("All research done", [(f'max({last("hades_research_done_timestamp_seconds")}) * 1000', "")], 20, 4, unit="dateTimeFromNow",
           description="When the last artifact at the station will be researched, one at a time, as of the last time the watcher saw it.")
    d.next_line(4)
    d.series("Research slots", [('sum by (state) (hades_research_artifacts)', "{{state}}"), ("sum(hades_research_free_slots)", "free")],
             0, 8, style="area", stack=True, colours=["under research", "queued", "free"], status={"ready to collect": GOOD}, description="The station's slots over time, stacked: they always add up to its slot count. " + AWAY)
    d.bars("Artifacts by kind", [("hades_research_artifacts_by_kind", "{{state}}: Red Star {{level}} {{module}}")], 8, 8,
           description="The artifacts at the station now. Empty while the watcher is away.")
    d.series("Research time left", [("hades_research_seconds_left", "current artifact"), ("hades_research_queue_seconds", "whole queue")],
             16, 8, unit="s", step=False, description=AWAY)
    d.next_line(8)

    d.row("Random counter")
    d.series("Random counter", [("hades_home_counter", "live"),
                                ("hades_watcher_last_counter unless on() (hades_home_live == 1)", "last seen, while away"),
                                ("max by (rule) (hades_forecast_counter)", "forecast: {{rule}}")], 0, 12,
             dashed="forecast: .*", from_zero=False,
             colours=["live", "forecast: full planets roll", "forecast: full planets skip"], status={"last seen, while away": LIMIT},
             description="Each step is a roll. " + AWAY + " The dashed lines are the full-planet test's forecast (tooling/dev/rolltest): "
                         "the counter the watcher should see during each test login if the server rolls full planets, and if it skips them. "
                         "They draw in as each login runs, since points ahead of now cannot be stored.")
    d.series("Rolls by cause (per 5 minutes)", [(per_bucket("hades_watcher_roll_causes_total", "cause"), "{{cause}}")],
             12, 12, style="bars", stack=True, colours=["shipment", "shipment, all full", "asteroid regrowth", "unexplained"],
             description="From the watch-only job's log. 'shipment, all full' is a planet whose sources were all full when its timer fired.")
    d.next_line(8)
    d.series("Rolls per hour", [(per_bucket("hades_watcher_rolls_total"), "rolls")], 0, 12, h=6, style="bars")
    d.timeline("Watcher in the home star", [("hades_home_live", "watcher")], 12, 12, h=6, mappings=LIVE)
    d.next_line(6)

    d.row("Economy")
    d.series("Credits", [("hades_player_credits", "stored"), ("hades_player_credit_cap", "storage")], 0, 6)
    d.series("Hydrogen", [("hades_player_hydrogen", "stored"), ("hades_player_hydrogen_cap", "storage")], 6, 6)
    d.series("Crystals", [("hades_player_crystals", "crystals")], 12, 6)
    d.series("Storage fill", [("hades_player_credit_fill_ratio", "credits"), ("hades_player_hydrogen_fill_ratio", "hydrogen")], 18, 6,
             unit="percentunit", maximum=1)
    d.next_line(8)
    d.series("Level progress", [("hades_player_xp", "through level {{level}}")], 0, 8, h=7, unit="percentunit", maximum=1)
    d.series("Fleet slots", [("hades_player_ships", "used"), ("hades_player_ship_slots", "slots")], 8, 8, h=7)
    d.bars("Planet levels", [(last("hades_planet_level"), "{{planet}}")], 16, 8, h=7, description=LAST_SEEN)
    d.next_line(7)

    d.row("Shipments")
    d.heat("Shipments waiting by holder", [("hades_holder_shipments", "{{holder}}")], 0, 12, h=9, maximum=8,
           description="Each row is a planet, moon or building; darker is more shipments, out of 8. " + AWAY)
    d.bars("How full each holder is", [(last("hades_holder_fill_ratio"), "{{holder}}")], 12, 12, h=9, unit="percentunit", maximum=1,
           description=LAST_SEEN)
    d.next_line(9)
    d.series("Shipments in the star", [("hades_home_shipments_waiting", "waiting"), ("hades_home_shipment_slots", "slots")], 0, 8, h=7)
    d.series("Crystal and blocked shipments", [("hades_home_crystal_shipments", "crystal"), ("hades_home_blocked_shipments", "blocked")],
             8, 8, h=7)
    d.timeline("Full holders", [("hades_holder_full", "{{holder}}")], 16, 8, h=7, mappings=FULL,
               description="A full planet's timer still rolls the counter while someone is logged in; while nobody is, the server's fast-forward skips it.")
    d.next_line(7)

    d.row("Shipment runs (from the log)")
    d.series("Legs flown per hour", [(per_bucket("hades_watcher_shipment_legs_total"), "legs")], 0, 8, h=7, style="bars")
    d.series("Hydrogen spent on legs per hour", [(per_bucket("hades_watcher_shipment_leg_hydrogen_total"), "hydrogen")], 8, 8, h=7, style="bars")
    d.series("Shipments handled per hour", [(per_bucket("hades_watcher_shipments_loaded_total"), "loaded"),
                                            (per_bucket("hades_watcher_shipments_delivering_total"), "delivered"),
                                            (per_bucket("hades_watcher_shipments_staged_total"), "staged")], 16, 8, h=7,
             description="Lines, not stacked bars: a shipment is loaded and later delivered, so stacking would count it twice.")
    d.next_line(7)
    d.series("Credits the plans pay, per hour", [(per_bucket("hades_watcher_planned_credits_total"), "credits")], 0, 8, h=7, style="bars")
    d.series("Hydrogen the plans cost, per hour", [(per_bucket("hades_watcher_planned_hydrogen_total"), "hydrogen")], 8, 8, h=7, style="bars")
    d.series("Shipment runs finished per hour", [(per_bucket("hades_watcher_shipment_runs_total"), "runs")], 16, 8, h=7, style="bars")
    d.next_line(7)
    d.stat("Latest plan", [("hades_watcher_last_plan", "{{part}}")], 0, 12)
    d.stat("Totals", [("hades_watcher_shipment_legs_total", "legs"), ("hades_watcher_shipment_leg_hydrogen_total", "hydrogen spent"),
                      ("hades_watcher_shipments_delivering_total", "delivered"), ("hades_watcher_planned_credits_total", "credits planned")],
           12, 12)
    d.next_line(4)

    d.row("Asteroids and mining")
    d.heat("Asteroid fields by hex", [("hades_sector_asteroid_fields", "hex {{hex}}")], 0, 8, maximum=4,
           description="Each row is an explored hex; darker is more fields. A hex at its most fields does not roll at its regrowth timer. " + AWAY)
    d.bars("How full each hex is", [(f'{last("hades_sector_asteroid_fields")} / {last("hades_sector_asteroid_fields_max")}', "hex {{hex}}")],
           8, 8, unit="percentunit", maximum=1, description="Asteroid fields against the most the hex's sector type grows. " + LAST_SEEN)
    d.series("Hydrogen in asteroids by hex", [("hades_sector_asteroid_hydrogen", "hex {{hex}}")], 16, 8, style="area", stack=True,
             description="Stacked: the top of the stack is all the hydrogen in the star's asteroids. " + AWAY)
    d.next_line(8)
    d.bars("Hydrogen per asteroid", [("hades_asteroid_field_hydrogen", "{{field}}, hex {{hex}}")], 0, 8, h=7,
           description="The fields now. Empty while the watcher is away, since fields come and go.")
    d.series("Miner hydrogen aboard", [("hades_miner_hydrogen", "{{miner}}"), ("hades_miner_hold", "{{miner}} hold")], 8, 8, h=7)
    d.timeline("Miner state", [("hades_miner_state_code", "{{miner}}")], 16, 8, h=7, mappings=MINER)
    d.next_line(7)
    d.series("Asteroid fields and room to grow", [("hades_home_asteroid_fields", "fields"), ("hades_home_asteroid_room", "still to grow")],
             0, 8, h=7, style="area", stack=True, description="Stacked: the top is the most fields the explored hexes can hold. " + AWAY)
    d.series("Mining job per hour", [(per_bucket("hades_watcher_miner_programs_total"), "programs"),
                                     (per_bucket("hades_watcher_miner_idle_visits_total"), "nothing to mine"),
                                     (per_bucket("hades_watcher_miner_stays_total"), "stayed while mining"),
                                     (per_bucket('hades_watcher_command_runs_total{command="CommandActivateModule"}'), "Mining Boost")],
             8, 8, h=7, style="bars", stack=True)
    d.stat("Mining job's last look", [("hades_watcher_last_survey", "{{part}}")], 16, 8, h=7)
    d.next_line(7)

    d.row("Ships")
    d.names("Hex each ship is in", [("hades_ship_hex", "{{ship}}")], 0, 8, names={n: str(n) for n in range(37)},
            description="The hex number as text: it is a name, not a quantity, so it has no line or scale. " + AWAY)
    d.series("Distance from the star", [("hades_ship_distance_from_star", "{{ship}}")], 8, 8, step=False)
    d.series("Cargo slots in use", [("hades_ship_cargo_used", "{{ship}}")], 16, 8)
    d.next_line(8)
    d.series("Hit points", [("hades_ship_hp", "{{ship}}"), ("hades_ship_hp_max", "{{ship}} most")], 0, 12, h=7)
    d.bars("Ships in the star", [("hades_home_ships", "{{type}} ({{owner}})")], 12, 12, h=7,
           description="The ships now. Empty while the watcher is away.")
    d.next_line(7)

    d.row("Buildings and scans")
    d.bars("Building levels", [(last("hades_building_level"), "{{building}}")], 0, 8, description=LAST_SEEN)
    d.timeline("Buildings at work", [("hades_building_working", "{{building}}")], 8, 8, mappings=YES)
    d.bars("Scan progress", [("hades_scan_progress", "hex {{hex}}")], 16, 8, unit="percentunit", maximum=1,
           description="Each scan in progress now. Empty while the watcher is away or nothing is being scanned.")
    d.next_line(8)
    finish = "max by ({by}) (last_over_time((timestamp({metric}) + {metric})[30d:1m])) * 1000"
    d.stat("Scan finishes", [(finish.format(by="hex", metric="hades_scan_seconds_left"), "hex {{hex}}")], 0, 8, h=7, unit="dateTimeFromNow",
           description="When each scan seen finishes, worked out from its time left, so it stays right while the watcher is away; in the past once done.")
    d.stat("Construction finishes", [(finish.format(by="building", metric="hades_building_construction_seconds_left"), "{{building}}")],
           8, 8, h=7, unit="dateTimeFromNow",
           description="When each construction or upgrade seen finishes, worked out from its time left; in the past once done.")
    d.bars("Hexes by state", [(last("hades_home_hexes"), "{{state}}")], 16, 8, h=7, description=LAST_SEEN)
    d.next_line(7)
    d.table("Explored hexes", last("hades_sector_info"), 0, 24, h=8, description="The hexes as the watcher last saw them while in the star.")
    d.next_line(8)

    d.row("Watcher")
    d.series("Commands per hour, by outcome", [(per_bucket("hades_watcher_commands_total", "outcome"), "{{outcome}}")], 0, 12, style="bars", stack=True,
             colours=[], status={"ran": GOOD, "skipped": CRITICAL, "not scheduled": SERIOUS})
    d.series("Commands the game ran per hour, by command", [(per_bucket("hades_watcher_command_runs_total", "command"), "{{command}}")],
             12, 12, style="bars", stack=True, colours=COMMANDS)
    d.next_line(8)
    d.series("Logins per hour", [(per_bucket("hades_watcher_logins_total"), "logins")], 0, 6, h=7, style="bars")
    d.series("Disconnections per hour, by reason", [(per_bucket("hades_watcher_disconnects_total", "reason"), "{{reason}}")], 6, 6, h=7,
             style="bars", stack=True, colours=["the server ends every login after 6 hours", "the account logged in on another device",
                                                "server maintenance", "no connection to the server", "out of sync with the server"])
    d.series("Problems per hour", [(per_bucket("hades_watcher_problems_total"), "server or client"),
                                   (per_bucket("hades_watcher_local_issues_total"), "local")], 12, 6, h=7, style="bars", stack=True,
             status={"server or client": CRITICAL, "local": WARNING})
    d.series("Visits per hour, by job", [(per_bucket("hades_watcher_visits_total", "watcher_job"), "{{watcher_job}}")], 18, 6, h=7,
             style="bars", stack=True, colours=["mine", "scan", "home", "record"])
    d.next_line(7)
    d.series("Notices per hour", [(per_bucket("hades_watcher_game_notices_total", "notice"), "{{notice}}"),
                                  (per_bucket("hades_watcher_push_notifications_total", "notification"), "push {{notification}}")],
             0, 8, h=7, style="bars", stack=True, colours=["ArtifactResearchComplete", "MinerNeedsOrders", "push NOTIF_MINER"])
    d.series("Stars sent per hour", [(per_bucket("hades_watcher_star_loads_total"), "stars")], 8, 8, h=7, style="bars")
    d.stat("Last star sent", [("hades_watcher_last_star_bytes", "{{form}}")], 16, 8, h=7, unit="decbytes")
    d.next_line(7)
    d.series("Exporter response time", [("hades_exporter_seconds", "seconds")], 0, 12, h=6, unit="s", step=False)
    d.series("Log lines per hour", [(per_bucket("hades_watcher_log_lines_total"), "lines")], 12, 12, h=6, style="bars")
    d.next_line(6)

    d.row("Recorded sessions")
    d.bars("Sessions by job", [("hades_session_count", "{{watcher_job}}")], 0, 6, h=7)
    d.bars("Time connected by job", [("hades_session_seconds", "{{watcher_job}}")], 6, 6, h=7, unit="s")
    d.bars("Bytes recorded", [("hades_session_bytes", "{{watcher_job}} {{direction}}")], 12, 6, h=7, unit="decbytes")
    d.stat("Latest session by job", [("hades_session_last_start_timestamp_seconds * 1000", "{{watcher_job}}")], 18, 6, h=7,
           unit="dateTimeFromNow")
    d.next_line(7)
    d.bars("Messages by class (top 20)", [("topk(20, sum by (message, direction) (hades_session_messages))", "{{direction}} {{message}}")],
           0, 16, h=12)
    d.bars("Messages withheld or blocked", [("hades_session_withheld_messages", "withheld, {{watcher_job}}"),
                                            ("hades_session_blocked_messages", "blocked, {{watcher_job}}")], 16, 8, h=12,
           description="Withheld: listed but not written by the recorder (logins and keys). Blocked: dropped by the watcher's allow list.")
    d.next_line(12)
    return d


if __name__ == "__main__":
    print(f"{build().write()} panels written to {OUT}")
