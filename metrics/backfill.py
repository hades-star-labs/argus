"""Backfills VictoriaMetrics from the watcher's recordings, at the times they were recorded.

Usage: python3 -I backfill.py --watcher <folder> [--vm http://127.0.0.1:8430] [--every <minutes>]

With --every it runs again and again, that many minutes apart, as the metrics stack's backfill container does
(compose.yaml), so a gap left while the exporter could not read the star fills itself once the documents are there.

Writes, with the exporter's own code (exporter.py beside this file), so the points join the scraped series:
- the star as each recorded home star login ended: the home-<star>*.json documents in a session folder, which the
  watcher writes as each login ends (watcher/HomeLive.cs) and capture's rebuild writes for an older session
  (capture/HomeView.cs), one point per login, with hades_home_live at 1;
- the log's running totals and stated values (watcher.log), a point at each line that changes one;
- filled in, between logins, with the label filled: the star through each time away, as the client fast-forwarded it
  at the next login (fastforward-<star>-<arrival>.json.gz, watcher/FastForwardTimeline.cs), labelled
  filled="fast-forward"; and credits and hydrogen, estimated from each login's end at its hourly income
  (LogicEconomyManager.DoHourlyDrop, up to each storage) until the next login, labelled filled="estimate". The time
  since the last login is filled at the next one.

- each flare-up the Quantum Star watch recorded (qs/flare-*.json, qs_metrics.py): its totals per player at every
  minute one changed.

A session with no home document adds nothing until it is rebuilt (tooling/dev/capture.sh rebuild).
VictoriaMetrics keeps one sample per series and timestamp (-dedup.minScrapeInterval in compose.yaml), so running it
again adds nothing twice.
"""

import argparse
import gzip
import importlib.util
import json
import re
import time
import urllib.parse
import urllib.request
from pathlib import Path

# The labels VictoriaMetrics' scrape gives the exporter's series (scrape.yml).
SCRAPE_LABELS = {"job": "hades-home", "instance": "exporter:9470"}
# Lines per request to the import API.
BATCH = 5000

spec = importlib.util.spec_from_file_location("exporter", Path(__file__).with_name("exporter.py"))
exporter = importlib.util.module_from_spec(spec)
spec.loader.exec_module(exporter)


def samples(metrics):
    """The sample lines of a Metrics, without HELP and TYPE."""
    return [line for line in metrics.text().splitlines() if line and not line.startswith("#")]


def star_points(watcher, limits):
    points = []
    documents = 0
    for path in sorted(watcher.glob("session-*/home-*.json")):
        document = exporter.read_json(path)
        if not document or not document.get("home") or not document.get("updated"):
            continue
        documents += 1
        at = document["updated"] / 1000
        out = exporter.Metrics()
        out.add("hades_home_live", 1, "1 while the watcher is in the home star and its live file is fresh")
        exporter.star_metrics(out, document, limits.get(), now=at)
        points.extend(f"{line} {int(at * 1000)}" for line in samples(out))
    return points, documents


def fast_forward_points(watcher, limits):
    """The star at each kept step of each time away, as the client fast-forwarded it."""
    points = []
    files = 0
    for path in sorted(watcher.glob("session-*/fastforward-*.json.gz")):
        try:
            with gzip.open(path, "rt", encoding="utf-8") as handle:
                timeline = json.load(handle)
        except (OSError, ValueError):
            continue
        files += 1
        replay = {"sectors": timeline.get("sectors") or []}
        for state in timeline.get("states") or []:
            out = exporter.Metrics()
            exporter.star_metrics(out, {"home": state["home"], "replay": replay}, limits.get(), now=state["at"] / 1000)
            points.extend(f"{line} {state['at']}" for line in samples(out) if not line.startswith("hades_home_replay_seconds"))
    return points, files


# A login to the home star: the watcher's home, mine and scan jobs and the service (watcher/HomeWatch.cs, MineJob.cs,
# ScanJob.cs). The Quantum Star recorder's sessions have no job in their name.
SESSION = re.compile(r"session-(\d{8})-(\d{6})-(?:home|mine|scan)-")


def arrivals(watcher):
    """When each login to the home star began, in Unix milliseconds, from its session folder's name (UTC)."""
    times = []
    for folder in watcher.glob("session-*"):
        found = SESSION.match(folder.name)
        if found:
            times.append(exporter.calendar.timegm(time.strptime(found.group(1) + found.group(2), "%Y%m%d%H%M%S")) * 1000)
    return sorted(times)


def estimate_points(watcher):
    """Credits and hydrogen from each login's end to the next login, at the hourly income the end's document gives
    (HomeView's creditsPerHour, hydrogenPerHour and nextIncomeSeconds): each payment adds the income up to the storage
    and leaves a store already over it alone (AddCredits and AddHydrogenFP3 with respectMax). A point at the login's end
    joins the estimate to what was seen."""
    starts = arrivals(watcher)
    points = []
    gaps = 0
    for path in sorted(watcher.glob("session-*/home-*.json")):
        document = exporter.read_json(path)
        player = ((document or {}).get("home") or {}).get("player") or {}
        if "creditsPerHour" not in player or not document.get("updated"):
            continue
        ended = int(document["updated"])
        following = [start for start in starts if start > ended]
        if not following:
            continue
        gaps += 1
        credits, hydrogen = player["credits"], player["hydrogen"]
        rows = [(ended, credits, hydrogen)]
        due = ended + int(min(max(player.get("nextIncomeSeconds") or 0, 0), 3600) * 1000)
        while due < following[0]:
            if credits < player["creditCap"]:
                credits = min(player["creditCap"], credits + player["creditsPerHour"])
            if hydrogen < player["hydrogenCap"]:
                hydrogen = min(player["hydrogenCap"], hydrogen + player["hydrogenPerHour"])
            rows.append((due, credits, hydrogen))
            due += 3600 * 1000
        for at, credit_value, hydrogen_value in rows:
            points.append(f"hades_player_credits {credit_value} {at}")
            points.append(f"hades_player_hydrogen {hydrogen_value} {at}")
    return points, gaps


def log_points(watcher):
    """A point for each series a log line changes, at that line's time."""
    path = watcher / "watcher.log"
    if not path.is_file():
        return [], 0
    totals = exporter.LogTotals(path)
    previous = {}
    points = []
    lines = 0
    with open(path, encoding="utf-8", errors="replace") as handle:
        for raw in handle:
            totals.count(raw.rstrip("\n"))
            if totals.last is None:
                continue
            lines += 1
            out = exporter.Metrics()
            exporter.log_metrics(out, totals, now=totals.last)
            for line in samples(out):
                key, value = line.rsplit(" ", 1)
                if previous.get(key) != value:
                    # The old value held until this line. A point 1 ms before it puts the step inside the chart's bucket,
                    # as a scrape would, where increase_prometheus can see it.
                    if key in previous:
                        points.append(f"{key} {previous[key]} {int(totals.last * 1000) - 1}")
                    previous[key] = value
                    points.append(f"{line} {int(totals.last * 1000)}")
    return points, lines


def quantum_points(watcher):
    """Each flare-up's totals per player (qs_metrics.flare_metrics) at every minute something changed, and at its
    file's last write, so a chart shows them grow through the flare-up."""
    points = []
    files = 0
    for path in sorted((watcher / "qs").glob("flare-*.json")):
        flare = exporter.read_json(path)
        if not flare:
            continue
        files += 1
        moments = {int(entry["time"] + exporter.qs_metrics.GAME_EPOCH) // 60 * 60 + 59 for entry in flare.get("log") or []}
        moments |= {int(event["time"]) // 60 * 60 + 59 for event in flare.get("events") or []}
        last = flare.get("updated", 0) / 1000
        moments = sorted(moment for moment in moments if moment < last) + [last]
        for moment in moments:
            out = exporter.Metrics()
            exporter.qs_metrics.flare_metrics(out, flare, upto=moment)
            points.extend(f"{line} {int(moment * 1000)}" for line in samples(out))
    return points, files


def send(vm, points, extra=None):
    labels = {**SCRAPE_LABELS, **(extra or {})}
    query = urllib.parse.urlencode([("extra_label", f"{key}={value}") for key, value in labels.items()])
    for start in range(0, len(points), BATCH):
        body = ("\n".join(points[start:start + BATCH]) + "\n").encode("utf-8")
        request = urllib.request.Request(f"{vm}/api/v1/import/prometheus?{query}", data=body, method="POST")
        with urllib.request.urlopen(request) as response:
            if response.status not in (200, 204):
                raise RuntimeError(f"import answered {response.status}")


def backfill(watcher, vm):
    began = time.time()
    limits = exporter.AsteroidLimits(watcher)
    star, documents = star_points(watcher, limits)
    log, lines = log_points(watcher)
    away, timelines = fast_forward_points(watcher, limits)
    estimate, gaps = estimate_points(watcher)
    quantum, flares = quantum_points(watcher)
    send(vm, star + log + quantum)
    send(vm, away, {"filled": "fast-forward"})
    send(vm, estimate, {"filled": "estimate"})
    # VictoriaMetrics caches query results for past time ranges and does not drop them when older points arrive.
    with urllib.request.urlopen(urllib.request.Request(f"{vm}/internal/resetRollupResultCache")) as response:
        if response.status != 200:
            raise RuntimeError(f"cache reset answered {response.status}")
    print(f"{time.strftime('%Y-%m-%d %H:%M:%SZ', time.gmtime())} {len(star)} points from {documents} home documents, "
          f"{len(log)} points from {lines} log lines, {len(away)} filled in from {timelines} times away, "
          f"{len(estimate)} estimated over {gaps} gaps, {len(quantum)} from {flares} flare-ups, sent in {time.time() - began:.1f} s", flush=True)


def main():
    parser = argparse.ArgumentParser(description="Backfill VictoriaMetrics from the watcher's recordings")
    parser.add_argument("--watcher", type=Path, required=True, help="the watcher's recordings folder")
    parser.add_argument("--vm", default="http://127.0.0.1:8430", help="VictoriaMetrics' address")
    parser.add_argument("--every", type=float, help="run again this many minutes after each run, for good")
    args = parser.parse_args()
    if args.every is None:
        backfill(args.watcher, args.vm)
        return
    while True:
        # A run that fails (VictoriaMetrics restarting, a document half written) is reported and tried at the next.
        try:
            backfill(args.watcher, args.vm)
        except Exception as error:
            print(f"{time.strftime('%Y-%m-%d %H:%M:%SZ', time.gmtime())} backfill failed: {error!r}", flush=True)
        time.sleep(args.every * 60)


if __name__ == "__main__":
    main()
