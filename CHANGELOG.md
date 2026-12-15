# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- Repository skeleton for the restructure of the Hades' Star project out of `~/Downloads/hades`
  (`docs/restructure.md`: layout, phases, decisions and the first inventory and scan results).
- Go control-plane layout: `go.mod`, `cmd/argus-service`, `cmd/argus-exporter`, `cmd/argus`, and
  `internal/{api,scheduler,engine,state,metrics}`; a placeholder `argus-service` program.
- C++ engine layout under `engine/` (`core`, `runtime`, `app`, `protocol`, `tests` with `tests/bridge`,
  `third_party`), for only the code that runs inside the game's process.
- `protocol/` for the contract between the Go service and the C++ engine, and `grafana/`.
- Makefile targets run in Docker on a pinned `golang:1.27.5` image: `go-build`, `go-test`, `lint`
  (golangci-lint v2.16.0, `.golangci.yml`), `vuln` (govulncheck v1.11.0), `check` and `tools-update`.
- Go dev tools pinned in their own module, `tools/go/go.mod`, so the app's `go.mod` never depends on them.
- `compose.yaml` stub for the service stack.
- This changelog.

### Changed
- Cache and generated data live inside the project (`.cache/`, `data/`, ignored by git) instead of
  OS-specific locations.
- One game runtime, NativeAOT: the IL2CPP layer, program and tools are planned for the archive outside the repo.
- Go programs build into `.cache/bin`.

### Removed
- A placeholder binary committed by mistake at the repository root.
