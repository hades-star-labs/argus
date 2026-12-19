# engine

The pilot, `argus-pilot`: a C++ program that loads the game's Android library (NativeAOT, arm64), runs the game's own
client code without a screen, logs in as the home account and acts on the game's objects. Only code that has to run
inside the game's process lives here. Scheduling, the API, the viewer and metrics belong to the Go side
(`/cmd`, `/internal`), which starts the pilot and drives it (`/protocol`).

## Layout

```
engine/
  runtime/            the NativeAOT layer: the only code that knows how the game's runtime works
  game/               the pilot's hold on the game, used by everything above it
    bindings/         the game's classes, methods and fields the pilot uses, by name
    hooks/            every patch into the game
    client/           the headless client's state
    star/             reading a star
  jobs/               what changes the game, in the home star only
    mining/
    research/
    shipments/
    scans/
  observe/            read-only: nothing here sends a command
    views/
    quantum_star/
    recording/
  control/            a visit, start to finish, and the kinds of visit
  service/            the control loop and HTTP API (moving to Go)
  common/             no game code
  app/                main and the command-line modes
  tests/              the tests, and bridge/
  third_party/        vendored libraries at fixed versions
  protocol/           the C++ side of the contract in /protocol
```

### runtime/

`game.hpp` is the interface every other module uses to reach the game, implemented for NativeAOT in `game.cpp` (the
name index, names, starting the runtime and its reports), `game_types.cpp` (generic instantiations, methods and
fields), `game_threads.cpp` (handles, and threads entering the game's code), `game_values.cpp` (strings, arrays, lists
and readers) and `game_hooks.cpp` (hooks and virtual calls). `game_internal.hpp` holds what they share and is
included only in `runtime/`.

- **Loading:** maps `libHs.App.Android.so`, starts its runtime and resolves names through the index (`names.tsv`,
  made by the pipeline from the library) to method code, field offsets and type layouts.
- **Objects and calls:** `ClassName`, `MethodName`, `FieldName`, `Method<R>` and `Handle` (a collector-safe reference),
  plus strings, arrays, lists, binary readers and delegates made the way the runtime makes them.
- **Hook mechanism:** `game::Hook` patches a method's code to jump to a replacement and keeps a trampoline to the
  original. This is the *means* to patch; which methods are patched is decided in `game/hooks/`.
- **Threads and the collector:** threads that touch game objects stay in managed mode for their whole life and block
  only inside `game::Blocking` (a transition frame like the runtime's own P/Invoke frame), so the garbage collector can
  always stop them. `LockGuard`, `Sleep` and `SafePoint` are built on it. A thread that spins without one of these
  blocks every collection.
- **Game exceptions:** an exception from game code that reaches the pilot's frames ends the process. Calls on null are
  refused before the call; the abort report names the exception the game was throwing.

### game/

- **bindings/** (`game_names`): the declared names of game classes and methods, checked against the build at start
  (`argus-pilot names` lists any the build lacks).
- **hooks/**: the only place that installs patches.
  - `tap`: every message the client sends passes the allow list; anything else is dropped. Game commands pass only
    in the home star, only for the command types the running job allows, and only if the command passes the game's
    own checks. Every message received is decrypted here and handed to the current `tap::Recorder`.
  - `callbacks_aot`, `callbacks_glue`: the game's front-end callbacks (login results, connection events), attached by
    hooks on the methods that make the calls.
  - `crypto`: the game's encryption, done with OpenSSL; the startup key is read from the game in memory, never stored.
- **client/** (`callbacks`, `outcomes`, `messages`): what the server said, what became of each command sent, and the
  message types by number and name.
- **star/** (`game_objects`, `home_star`, `miner`, `rules`): reading a star's objects, the home star's layout and hex numbers,
  and the game's rules for acting in it.

### jobs/

Each job decides what to do in the home star and sends the commands; `hooks/tap` lets through only what that job
declares.

- **mining/**: programming the Miner, boosts and the hydrogen reserve.
- **research/**: collecting research payouts.
- **shipments/**: planning and flying shipment runs, drones, and the artifact trips and brakes they carry.
- **scans/**: choosing and running scans of the home star's sectors.

### observe/

May read anything below it, never sends a command.

- **views/** (`home_view`, `home_live`, `scan_preview`): the home star as the viewer shows it, written while a visit
  runs, and the preview of the next scan. `home_live` also receives the pilot's log lines (`log::AddListener`).
- **quantum_star/** (`qs_view`): the corporation's Quantum Star as the viewer and metrics read it.
- **recording/** (`session`, `session_export`, `rebuild`, `replay`, `fast_forward`): each visit recorded decrypted,
  in the capture format (login and handshake withheld, the password never written); rebuilding a visit from its
  recording and checking the client's checksums; replay; fast-forwarding a star to the present on arrival.
  Recording is best effort: a message that cannot be written is a gap, and the rebuild runs without it.

### control/

A visit from login to leaving (`program`, `program_parts`, `home_watch`), and the kinds of visit: `mine_job` (mining
and shipments), `scan_job`, `qs_watch` (the Quantum Star watch).

### service/

The pilot's side of the service (`serve`): the Go service keeps the requests, decides when to log in and serves the
API and the viewer; it asks over the control link (`control_link`, [protocol/README.md](../protocol/README.md)) for
each visit, scan stretch or Quantum Star watch, which `service_driven` does. `service` keeps the scan's progress
across stretches and reads the alerts and steering from it.

### common/

No game code: `log`, `utc`, `pace`, `gzip`, `.NET` formatting and collections, and `service_state` (a scan's settings and
the rules for when the service comes back for one).

### app/

`main.cpp` starts the runtime and handles the offline modes (`names`, `keycheck`, `selftest`, `fastforward`);
`modes.cpp` runs the account modes (`serve`, `mine`, `home`, `scan`, `run`, `link`), each installing the hooks it needs.

## Layers

From the bottom: `runtime` → `game` → `jobs` and `observe` → `control` → `service` → `app`. `common` can be used by
all. A module may include headers from its own group, from `common`, and from the groups below it; `jobs` and
`observe` may not include each other. `make pilot-layers` (`check-layers.sh`) lists every include that breaks this,
and exits 1 on any. Its `EXCEPTIONS` list, for any known one still to be moved down, is empty.

## Build, test, run

From the repository root, all in Docker (the `android-userland` image: Termux's clang, bionic, OpenSSL and ICU):

| Command | Does |
|---|---|
| `make userland-image` | builds the image |
| `make pilot-build` | builds `argus-pilot` and `pilot-tests` into `.cache/pilot/` |
| `make pilot-test` | runs the tests over 8 processes (`SHARDS=<n>`), balanced by each test's time in the last run; `ARGS='--test-case=*mining*'` passes doctest options |
| `make pilot-layers` | checks the layers |
| `make pilot-fastforward SESSION=<folder>` | fast-forwards a recorded session and writes the result into it |
| `make pilot-keycheck` | prints a fingerprint of the game's startup encryption, never the key |

The game's files come from `.cache/game/<build>/` (library, `names.tsv`, data tables), mounted read-only. Recordings
are mounted from `~/hades-captures/watcher`, read-only except for fast-forward. Nothing runs with the network except
the service.

## Tests

`tests/*.cpp` are doctest tests that replay recorded logins and visits against the real game code. They were written
for the earlier runtime layer and run unchanged through `tests/bridge/` (`bridge.hpp` is included ahead of each test
file). They are migrated to the runtime's own interface once the pilot has proven itself, and the bridge then goes.

- `tests/run.sh` runs the suite inside the container. A game exception aborts the process, so a run that aborts
  carries on from the next test and lists the aborted ones at the end. The tests in suite "own hooks" run in a
  process of their own, since a method takes only one hook.
- `diagnostics.cpp` and `guards.cpp` check the runtime itself: the collector under load, strings, handles, threads,
  and game exceptions.

## Rules the code keeps

- Only `game/hooks/` patches the game, and only `jobs/` sends commands, only in the home star.
- The login, the handshake and the password are never recorded or printed; the startup key never leaves memory.
- Game files, decompiled code and recordings never enter the repository.
