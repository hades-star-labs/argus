# engine

The C++ watcher: only what runs inside the game's process and touches its objects (docs/restructure.md).

| Path | What |
|---|---|
| `core/` | game-facing code: duties, jobs, plans, views, rebuild, replay, tap |
| `runtime/` | the NativeAOT layer, the only route into the game; `core/` uses it through its interface (`game.hpp`), so a later runtime is a new implementation of it |
| `app/` | the program: main, crypto, callbacks |
| `protocol/` | the C++ side of the contract in `/protocol` |
| `tests/` | the tests; `tests/bridge/` runs the unchanged IL2CPP-era tests on NativeAOT until they are migrated, then goes |
| `third_party/` | at fixed versions |

Built by its own Makefile, in Docker. The service-side code starts here and moves to Go piece by piece.
