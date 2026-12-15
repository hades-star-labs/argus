# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added
- Project layout: Go control plane (`cmd/`, `internal/`), C++ engine (`engine/`), engine protocol, Grafana.
- Make targets for building, testing, linting and vulnerability checks, all run in Docker.
- Go dev tools pinned in their own module.
- Changelog and contributor guidance for Claude.

### Changed
- Cache and generated data live inside the project, outside version control.
