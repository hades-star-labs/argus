# Restructure: moving the project into this repository

Decisions: everything moves here (wiki generator, harness, capture, tools, watcher stack); the remote is
the private repo https://github.com/hades-star-labs/argus (exists, clean); unused code is archived **outside** the repo
(~/hades-archive), nothing deleted; the live service keeps running from the old tree until the compose stack here is
proven, then one switch at a safe moment. Everything builds and runs in Docker; only our code goes in git.

## Layout
| Path | What |
|---|---|
| `Makefile` | every command, through Docker; builds the Go module and the pilot |
| `compose.yaml` | argus-service (with argus-pilot inside it), VictoriaMetrics, Grafana, Caddy |
| `go.mod`, `cmd/`, `internal/` | Go: `cmd/argus-service` (API, scheduler, guard, viewer, metrics, backfill, starts the pilot), `cmd/argus` (CLI: pipeline, checks); `internal/{api,scheduler,pilot,state,metrics}` |
| `engine/` | the pilot (`argus-pilot`), C++: `core/`, `runtime/` (NativeAOT, behind `game.hpp`), `app/`, `protocol/`, `tests/` (with `bridge/` until migrated), `third_party/` (engine/README.md) |
| `protocol/` | the service-pilot contract: JSON Schema per command and event, sample messages both sides test against |
| `grafana/` | dashboards and provisioning |
| `docker/` | build and tool images (`android-userland`, today's hades-il2cpp:arm64 renamed; apktool, Ghidra, ILSpy, UnityPy, Go) |
| `pipeline/` | NativeAOT only: fetch the build, unpack the library, name index, runtime-helper checks; into `.cache/`, pinned by SHA-256 |
| `site/`, `harness/`, `capture/`, `tools/` | wiki generator and front end; .NET harness; capture and viewer; helpers |
| `.claude/skills/` | agent skills: game-files, pilot, service, metrics, publish |

Inside the project, never in git (`.gitignore`): `.cache/` (re-derivable: `downloads/`, `tools/`,
`extracted/<build>/`, `build/`; every download pinned by version and SHA-256) and `data/` (generated results kept for
use: dev/measure/data, strategies/drs/generated). Both paths are set once in the Makefile (CACHE, DATA) and mounted
into the containers, so nothing depends on the host's OS layout. Recordings and state stay in `~/hades-captures`
(rule 3); the archive goes to `~/hades-archive`.

## Phases
1. Inventory and scans: **done** (below).
2. Skeleton: **done**.
3. The pilot (`engine/`), metrics, viewer, proxy and compose stack: **done**. The pilot is proven by its tests and by
   fastforward on 7 recordings; the stack by a trial beside the live one, with identical viewer files and exporter
   output. `make viewer-art` writes the viewer's art from `data/site`.
4. The game-file pipeline: **done** (`pipeline/README.md`). For 66253 the library and name index come out identical
   to the staged files. Pulling from a phone is not yet tried on a device.
5. Harness and capture: **done**, with byte-identical replays. The simulator's bundle for a PHP host is
   `make sim-bundle`, and the scan candidates' pictures `make candidates`. The port inventories (`PORTS.md`,
   `ports_check.py`) describe the retired C# watcher and are to be rewritten for the pilot; the phone DNS relay moves
   with the phone capture. The one-off measurements, model checks and pre-watch flare-up conversions stay in the old
   tree, archived whole. The site is **done**: the same pages as the old tree's generator, served by its own
   container behind Caddy at `wiki.<domain>`. Its extraction is `make wiki-extract`.
6. Archive to `~/hades-archive` (its README): **done** for the IL2CPP layer, tools and stage, the C# bridge, the
   earlier archive and the loose top-level files. Code is copied, so the old tree still runs; it is archived whole
   after the service switch.
7. Final scans, commit, push to hades-star-labs/argus.
8. Switch the service to compose: **done**, on the same login state, store and Grafana data; the old containers are
   stopped, not removed, for rollback.
9. Common scripts, `make` targets and `.claude/skills/` for recurring workflows; the analysis behind them stays
   local and the skills carry no recording details.

## IL2CPP retires
The pilot has one runtime, NativeAOT. To `~/hades-archive` (outside the repo, nothing deleted): the IL2CPP layer and
program, `tooling/dev/il2cpp` (crashinfo.c, keycheck.py), Ghidra's IL2CPP scripts, the C# bridge (`tooling/bridge`),
the 6.625 IL2CPP stage. Archived ahead of phase 3, so nothing moves twice. Until the service has run cleanly on NativeAOT
for a while, the IL2CPP build stays usable in the old tree (~/Downloads/hades) as the reference and fallback.

## Names
The system is Argus: `argus-service` (Go control plane), `argus-pilot` (C++, in `engine/`),
`argus` (CLI). "Watcher" is retired. The game account the service plays is "the home account".

## Languages: C++ only where the game is
The watcher keeps in C++ only what has to run inside the game's process and touch its objects; everything else moves
to Go where possible. From the current sources (17.7k lines in `watcher/`):
- **Stays C++ (the pilot):** the layers (il2cpp, nativeaot), login and crypto hooks, the game tick and fast-forward,
  the duties and jobs (mining, shipments, research, artifacts, scans), the plans that read game objects, the views
  that read them (home_view, qs_view, session_export), rebuild and replay, the message tap. About 16k lines.
- **Moves to Go (the control plane):** the HTTP API (`service_http`), the scheduler and pause/restart guard
  (`service`, `service_state`), the abnormal-end counter, serving the viewer, the live-view file writes, log,
  utc/pace helpers. The metrics and their backfill have moved. These use the game only through
  `game::LockGuard`/`Sleep` (the pilot's thread model) or not at all.
- **The seam:** the pilot runs as a child of the Go service and is to be driven over a local socket (JSON lines):
  visit, scan, watch QS, stop, status, and events back (progress, views, results). The pilot stays single-purpose
  and the thread model stays inside it. The view JSON is produced by the pilot and written by Go.
- **Done:** serving the viewer (`internal/viewer`), its files identical to the pilot's; the pilot answers its
  buttons through its API.
- **Done:** the API's contract (`api/openapi.yaml`), with its Go server and client generated by ogen. The Go
  service serves it and the pilot answers each operation behind it; the CLI uses the generated client.
- **Done:** the control link (`protocol/`): a socket pair the service passes the pilot, JSON lines, with samples
  both sides test against. Protocol 1 has hello, status and stop, and the pilot's log lines as events.
- **Done:** the work commands (protocol 2: visit, scan, watch, and progress, duties, force, note, scan-end) and the
  scheduler in Go (`internal/scheduler`): the requests, the rules, the loop, the heartbeat and the API, the pilot
  driven with `--driven yes`. `ARGUS_SCHEDULER` picks the side that decides; the pilot's loop stays the default
  until the Go one has run the account through a scan and a flare-up.
- **Order:** after the move (phase 3) and proven identical; one piece at a time behind the same API, the C++
  version kept until its Go replacement passes the same tests. Python tools (pipeline, site generator,
  analyses) are candidates for Go later, case by case; the site generator (build_site.py, 4.5k lines) last, if ever.

## Phase 1 results
- Other players' names (27 gathered locally from the recordings): none in the files bound for git; the only hits
  were the project's own account and two ordinary words. Scanner: name_scan.py (to move to tools/).
- Key values and key-shaped strings: none; the literals in our code are NIST test vectors. Gap: the scan held only
  1 key value; before the push it must take the full Firebase set and the startup key (read in memory, never printed;
  unchanged from 6.600 through 66253 by fingerprint, `watcher-cpp.sh aot keycheck`).
- Copied decompiled code: none (7 of 45,225 lines matched, all calls into the game's API).
- Kept out of git: cache (APKs, extracted, tool jars and zips, decoded build), build output (wiki/, hades-star.zip,
  hades-sim.zip), generated results (above), archive (above).
