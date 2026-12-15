# engine

The C++ watcher: only what runs inside the game's process and touches its objects (docs/restructure.md).
`core/` game-facing code; `layers/{il2cpp,nativeaot}` the runtime layers; `app/{il2cpp,nativeaot}` the programs;
`protocol/` the C++ side of the contract in `/protocol`; `tests/`, `tests-aot/`; `third_party/` at fixed versions.
Built by its own Makefile, in Docker. The service-side code starts here and moves to Go piece by piece.
