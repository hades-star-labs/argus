"""Pictures a scan dry run's candidate finishes with the game's art, for the player to pick one.
A dry run of the pilot's scan job (argus service scan ... -dry-run) writes its best finishes to
<recordings>/candidates/<session>/: one home star viewer document per finish, the star just after it, and index.json
with the job's ranking (engine/control/scan_job.cpp). This serves each document in turn to the home star viewer
(viewer/), has headless Chromium (cdp.mjs) centre the camera on the scanned hex with the HUD hidden and take a picture,
and writes candidates.html beside them: each picture with the job's figures, NZ times, and the counter value to pass as
--counter. Pictures and the page stay in that folder: screenshots of the viewer are never published.
Run in its container: make candidates SESSION=<session> [ARGS='--edges 3.5 --no-ships --page-only'].
--no-ships draws every finish with no ships, so the base and asteroids show clearly, as <rank>-noships.png on
candidates-noships.html; the pictures with ships stay as they are.
--page-only writes the page again from the pictures already in the folder, taking none.
Finishes ranked another way than the job's carry that in index.json: `heading` is the page title after "Hex <n>: ",
and `ranking` is the sentence saying how they were ranked.
"""
import argparse
import datetime
import html
import http.server
import json
import os
import pathlib
import subprocess
import sys
import threading
import urllib.parse
import zoneinfo

HERE = pathlib.Path(__file__).resolve().parent
VIEWER = HERE.parent.parent / "viewer"
CDP = HERE / "cdp.mjs"
# The viewer's art (make viewer-art): art.json, font.ttf and the art/, planet/ and tex/ folders.
ART = pathlib.Path(os.environ.get("VIEWER_ART", "/art"))
STATIC_FILES = {"/": ("home.html", "text/html"), "/home.js": ("home.js", "text/javascript"), "/home.css": ("home.css", "text/css"),
                "/viewer.js": ("viewer.js", "text/javascript"), "/viewer.css": ("viewer.css", "text/css")}
NZ = zoneinfo.ZoneInfo("Pacific/Auckland")
# The capture is square and this many hex edges across (--edges): a sector with no planet keeps its asteroids on an
# ellipse up to 2,500 from its centre (yellow_star_sectors AsteroidBeltAxis2Size), 1.25 edges across, so this frames
# them with a margin while the hex's corners fall outside. A wider view, such as 3.5, takes in the neighbouring hexes.
VIEW_EDGES = 1.6
SIZE = 900


def nz(iso):
    if iso is None:
        return None
    return datetime.datetime.fromisoformat(iso.replace("Z", "+00:00")).astimezone(NZ)


class Viewer:
    """The home star viewer on a local port, showing one document at a time (`document`)."""

    def __init__(self, port):
        self.document = None
        viewer = self

        class Handler(http.server.BaseHTTPRequestHandler):
            def send(self, body, kind):
                self.send_response(200)
                self.send_header("Content-Type", kind)
                self.send_header("Content-Length", str(len(body)))
                self.send_header("Cache-Control", "no-store")
                self.end_headers()
                self.wfile.write(body)

            def do_GET(self):
                path = self.path.partition("?")[0]
                if path in STATIC_FILES:
                    name, kind = STATIC_FILES[path]
                    return self.send((VIEWER / name).read_bytes(), kind)
                if path == "/art.json":
                    return self.send((ART / "art.json").read_bytes(), "application/json")
                if path == "/font.ttf":
                    return self.send((ART / "font.ttf").read_bytes(), "font/ttf")
                if path == "/api/home":
                    return self.send(viewer.document.read_bytes(), "application/json")
                for prefix in ("/art/", "/planet/", "/tex/"):
                    if path.startswith(prefix) and path.endswith(".png"):
                        name = urllib.parse.unquote(path[len(prefix):])
                        image = (ART / prefix.strip("/") / name).resolve()
                        if image.is_relative_to(ART.resolve()) and image.is_file():
                            return self.send(image.read_bytes(), "image/png")
                return self.send_error(404)

            def log_message(self, format, *args):
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()


def without_ships(document, copy):
    """Writes `document` to `copy` with no ship in any frame, and no shot or shield, which name ships."""
    view = json.loads(document.read_text())
    for frame in view["replay"]["frames"]:
        frame["ships"] = []
        frame["fire"] = None
        frame["headings"] = None
        frame["shields"] = None
    copy.write_text(json.dumps(view))


def capture(viewer, folder, document, name, port, centre, edge, edges=VIEW_EDGES, no_ships=False):
    """Shows one document and takes its picture as <name>.png in the folder."""
    served = pathlib.Path("/tmp") / f"{name}.served.json" if no_ships else document
    if no_ships:
        without_ships(document, served)
    viewer.document = served
    # view is the viewer's camera in its own frame, y flipped from the game's (viewer.js fit).
    aim = (f"document.getElementById('hud').hidden = true; document.getElementById('feed').hidden = true;"
           f"view.x = {centre['x']}; view.y = {-centre['y']}; view.scale = canvas.height / ({edge} * {edges});"
           f"playback.follow = false; playback.dirty = true; true")
    steps = [
        {"open": "/", "width": SIZE, "height": SIZE},
        {"wait": "typeof replay !== 'undefined' && replay !== null && replay.sectors.length > 0", "ms": 30000},
        {"eval": aim, "label": "aim"},
        {"eval": "new Promise((done) => setTimeout(() => done(true), 1500))", "label": "settle"},
        {"shot": name},
    ]
    try:
        driver = subprocess.run(["node", str(CDP), str(folder), json.dumps(steps)], env={**os.environ, "BASE": f"http://127.0.0.1:{port}"},
                                capture_output=True, text=True, timeout=120)
    except subprocess.TimeoutExpired as error:
        raise SystemExit(f"no picture of {document.name} within 120 s:\n{error.stdout}\n{error.stderr}") from None
    if driver.returncode != 0 or not (folder / f"{name}.png").exists():
        raise SystemExit(f"no picture of {document.name}:\n{driver.stdout}\n{driver.stderr}")
    errors = [line for line in driver.stdout.splitlines() if line.startswith(("EXCEPTION", "CONSOLE", "LOG"))]
    if errors:
        print(f"{document.name}: " + "; ".join(errors), file=sys.stderr)


def moment(label, iso):
    """A line naming a time in NZ, with a span DURATIONS_SCRIPT fills with how far it is from when the page is viewed."""
    when = nz(iso)
    return f'{label} {when:%a %-d %b %H:%M} NZ, <span class="until" data-at="{html.escape(iso)}"></span>'


def caption(entry, aimed, faces):
    times = [moment("Start", entry["start"])] if entry["start"] else []
    reveal = moment("Reveal", entry["finish"])
    if entry["start"]:
        reveal += (f' (<span class="length" data-from="{html.escape(entry["start"])}" data-to="{html.escape(entry["finish"])}"></span>'
                   f" after the start)")
    times.append(reveal)
    figures = ["finishes by itself" if entry["leftAlone"] else f"sped up for {entry['crystals']} crystals"]
    if aimed and entry["distance"] is not None:
        figures.append(f"{entry['distance']:.0f} from the aim")
    if faces and entry["face"] is not None:
        figures.append(f"face {entry['face']:.0f}")
    chosen = " (the job's choice)" if entry["chosen"] else ""
    return (f"<b>{entry['rank']}. counter {entry['counter']}{chosen}</b><br>{'<br>'.join(times)}<br>{html.escape(', '.join(figures))}"
            f"<br><small>{html.escape(entry['result'])}</small>")


# Durations are worked out in the browser, so "in 3 weeks 5 days" stays true however long after the dry run the page
# is opened. The two largest units are shown, so a scan weeks away does not read to the minute.
DURATIONS_SCRIPT = """<script>
function spoken(ms) {
  const units = [["week", 604800000], ["day", 86400000], ["hour", 3600000], ["minute", 60000]];
  const largest = units.findIndex(([, size]) => ms >= size);
  if (largest < 0) return "under a minute";
  return units.slice(largest, largest + 2).map(([name, size]) => {
    const count = Math.floor(ms / size);
    ms -= count * size;
    return count > 0 ? count + " " + name + (count === 1 ? "" : "s") : "";
  }).filter(Boolean).join(" ");
}
function fill() {
  const now = Date.now();
  for (const span of document.querySelectorAll(".until")) {
    const away = Date.parse(span.dataset.at) - now;
    span.textContent = away >= 0 ? "in " + spoken(away) : spoken(-away) + " ago";
  }
  for (const span of document.querySelectorAll(".length")) {
    span.textContent = spoken(Date.parse(span.dataset.to) - Date.parse(span.dataset.from));
  }
}
fill();
setInterval(fill, 60000);
</script>"""


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("folder", type=pathlib.Path)
    parser.add_argument("--port", type=int, default=7290)
    parser.add_argument("--edges", type=float, default=VIEW_EDGES, help=f"hex edges across each picture ({VIEW_EDGES} unless given)")
    parser.add_argument("--no-ships", action="store_true", help="draw no ships, as <rank>-noships.png on candidates-noships.html")
    parser.add_argument("--page-only", action="store_true", help="write the page from the pictures already taken, taking none")
    args = parser.parse_args()
    suffix = "-noships" if args.no_ships else ""
    folder = args.folder.expanduser().resolve()
    index = json.loads((folder / "index.json").read_text())
    entries = index["candidates"]
    viewer = None if args.page_only else Viewer(args.port)
    for entry in entries:
        name = pathlib.Path(entry["file"]).stem + suffix
        entry["picture"] = f"{name}.png"
        if args.page_only:
            if not (folder / entry["picture"]).exists():
                raise SystemExit(f"no {entry['picture']} in {folder} to put on the page: run without --page-only")
            continue
        capture(viewer, folder, folder / entry["file"], name, args.port, index["centre"], index["edge"], args.edges, args.no_ships)
        print(f"pictured {entry['rank']} of {len(entries)}: counter {entry['counter']}", flush=True)
    aimed = any(entry["distance"] is not None for entry in entries)
    figures = "".join(f'<figure><img src="{entry["picture"]}" alt="candidate {entry["rank"]}"><figcaption>{caption(entry, aimed, index["face"])}'
                      f"</figcaption></figure>" for entry in entries)
    page = f"""<!doctype html><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Hex {index['hex']} candidates</title>
<style>
:root {{ color-scheme: dark; }}
body {{ margin: 0; padding: 16px; background: #14171c; color: #dfe6ee; font: 13px/1.4 -apple-system, system-ui, sans-serif; }}
h1 {{ font-size: 16px; margin: 0 0 4px; }}
p {{ margin: 0 0 14px; color: #a9b4c0; max-width: 70em; }}
.grid {{ display: grid; grid-template-columns: repeat(auto-fill, minmax(280px, 1fr)); gap: 14px; }}
figure {{ margin: 0; }}
img {{ width: 100%; aspect-ratio: 1; object-fit: cover; border: 1px solid #39414d; border-radius: 6px; display: block; }}
figcaption {{ margin-top: 6px; }}
small {{ color: #8b96a3; }}
</style>
<h1>Hex {index['hex']}: {html.escape(index.get('heading', f"the job's best {len(entries)} finishes, best first"))}</h1>
<p>Each picture is the home star viewer's view of hex {index['hex']} just after that finish, with the game's art. To take one,
pass its counter to the scan job as --counter.{html.escape(" " + index['ranking']) if 'ranking' in index else f" Ranked by the aim first, then the face among those within {index['level']:.0f} of the nearest." if index['face'] else ""}</p>
<div class="grid">{figures}</div>
{DURATIONS_SCRIPT}
"""
    (folder / f"candidates{suffix}.html").write_text(page)
    print(f"wrote candidates{suffix}.html in {folder.name}")


if __name__ == "__main__":
    main()
