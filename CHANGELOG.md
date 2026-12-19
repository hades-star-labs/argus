# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- A White Star dashboard in Grafana: ships by side at the last watch and over time, ships destroyed, jumped out or expired while watched, and the last look-ahead's forecast.
- A look-ahead plays a recorded star on past its recording with no new orders and lists what each side would lose (`make pilot-lookahead`); each White Star watch ends with one, six hours ahead, in the service log.
- The White Star watch logs each ship lost as it happens, with its side, whether it was destroyed, jumped out or expired, and who hit it last, plus a running tally each minute.
- A rebuilt recording tells whether each ship lost was destroyed, jumped out or expired, and marks each player as on the account's corporation's side or the other.
- A watch-only visit to the corporation's White Star (`argus service whitestar <minutes>`), recorded for study.
- `make service-image SERVICE_IMAGE=<tag>`, so a trial can run its own image.
- A control link between the service and the pilot, described with sample messages in `protocol/`.
- The control API's OpenAPI description, with a generated Go server and client (`make api-gen`).
- The pilot writes a live view of the Quantum Star while it is in the star, served at `/api/qs`.
- The viewer's switch between the home star and the Quantum Star, which also puts the chosen star in the game: the Quantum Star is watched live while the viewer shows it (a scan gives way until its scanner starts), and the home star ends the watch.
- The viewer's Quantum Star panel, with the flare-up's times and the watch's figures.
- Ship controls in the live viewer: move any of your ships in the home star or the Quantum Star, jump a ship at a gate between the home star and the Quantum Star, launch the shipment drone toward a clicked planet or station, fire a Miner's rocket at a clicked ship or object, load and unload artifacts at your Quantum Star gate, and load the fire planet's Quantum Credits; the game's reason shows when it refuses.
- The viewer shows the artifacts stored at each Quantum Star link gate as the game does.
- `argus service scan -candidates <n>`: how many of a dry run's best finishes to write, 12 unless given.
- `make wiki-extract`: the wiki's tables, art, fonts and models exported from a build's Unity data.
- `make candidates`: pictures of a scan dry run's candidate finishes, taken in a headless browser container.
- `make sim-bundle`: the wiki and the simulator in one zip for a private PHP host, with a probe for the host.
- Quantum Star hydrogen mined and uploaded per player, in the leaderboard and the player view.
- The Quantum Star leaderboard lists every player in the star, those with nothing recorded included.
- Project layout: Go control plane (`cmd/`, `internal/`), C++ engine (`engine/`), engine protocol, Grafana.
- Make targets for building, testing, linting and vulnerability checks, all run in Docker.
- Go dev tools pinned in their own module.
- Changelog and contributor guidance for Claude.
- The pilot (`argus-pilot`): the C++ engine in modules with a checked layering (`make pilot-layers`).
- Pilot build, test, fast-forward, key fingerprint and repository key scan targets.
- Android userland image for building and running the pilot.
- Project README with diagrams of the system, hooks, a visit, the layers and the game-file pipeline.
- Game-file pipeline: pull from a phone or import an `.xapk`, extract the library and tables, index the names.
- Claude skill for fetching a game build and checking the pilot on it (`game-files`).
- Compose stack: the service, metrics, Grafana and a Caddy proxy serving the web pages over https.
- `argus service`: status, pause, duties, scans and Quantum Star watches from the command line.
- Trial stack that runs beside the live one without logging in.
- Metrics and their backfill are part of the service, which now starts the pilot.
- `make catch-up`: fills the metrics in for time nothing ran.
- `make scan`: looks for keys, tokens and players' names before a push.
- The harness that runs the game's own logic, its lab tools, the capture tool, the replay viewer and the simulator.
- The wiki: its generator, simulators and parity check, served behind the proxy at `wiki.<domain>`.
- `make lint-cpp` and `make format-cpp`: clang-tidy and clang-format over the pilot.
- Claude skills for the pilot, the service, metrics and publishing.

### Changed
- `make pilot-test` runs the tests over 8 processes at once (`SHARDS`), about five times faster.
- The service keeps its requests, decides its logins and answers the control API in Go; the pilot does the visits,
  scans and Quantum Star watches it is asked for over the control link.
- The service reads the pilot's status over the control link.
- The Go service serves the control API; the pilot still answers each request behind it.
- The home star viewer is served by the Go service; the pilot still answers its buttons.
- The pilot's runtime layer is split into files by concern.
- The pilot's modules follow their layers with no exception: the Miner's readers are with the star's.
- Quantum Star dashboards: "Damage dealt" is now "Damage to Cerberus", and the flare-up's damage chart shows damage to bases.
- Quantum Star leaderboard: taller, Ice boosts first in the sort, hydrogen columns together, Bases and Jumps again hidden.
- Cache and generated data live inside the project, outside version control.

### Removed
- What was left of the IL2CPP build's interface in the pilot and its tests.
- The pilot's own service loop, its HTTP API and viewer server, and the cpp-httplib library they used.

### Fixed
- Asking for a White Star watch while a scan runs no longer ends the scan's login; the watch waits for the scan, and the log says so.
- A Miner is no longer given the same program twice in a row while the game is still starting the first.
- Shipments and mining leave alone White Star-only ships and ships docked at the White Star Scanner, so the shipment run no longer replans over and over with a transport it cannot route.
- A scan's login no longer crashes as each plan is finished.
- The service no longer stops when a scan's login ends while the scan is still being planned.
- A login that lands in the Quantum Star, where the previous login left the account, goes back to the home star before its work.
- A scan whose login ended before the scan started is tried again instead of being dropped.
- The viewer's ship orders reach the game, and the viewer says so only once they are sent.
- The viewer keeps trying to load its art while the service restarts, instead of giving up.
- The home star dashboard shows the viewer again whatever port the proxy runs on; it is also at `/viewer/` under Grafana's address.
- The Quantum Star watch keeps a log entry the game reports again a second later once.
- Quantum Star flare-up totals count only that flare-up's own log entries, each once, and rushes since the previous flare-up.
