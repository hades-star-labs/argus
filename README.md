# Argus

Argus looks after a Hades' Star: DARK NEBULA account without a phone. It runs the game's own Android client code
headless on a server, logs in as the home account on a schedule, does the routine work in the home star (mining,
shipments, research, scans), watches the corporation's Quantum Star during flare-ups, records every visit, and feeds
the results to a viewer and to Grafana.

Everything builds and runs in Docker; the host needs only `docker`, `make` and `git`.

## How it works

The game's Android build is a .NET NativeAOT library (`libHs.App.Android.so`). Argus does not reimplement the game's
logic or protocol: the **pilot** loads that library in an Android userland container, starts the game's own client
(`ClientApplication`) without its front end, and drives it. The server sees the game's own client, sending the game's
own messages.

```mermaid
flowchart LR
  subgraph host[Docker host]
    subgraph svc[argus-service container]
      service[argus-service<br/>Go: runs the pilot, metrics, backfill]
      pilot[argus-pilot<br/>C++]
      lib[(game library<br/>libHs.App.Android.so)]
      service -- "commands / events<br/>(protocol/)" --> pilot
      pilot -- "loads and drives" --> lib
    end
    vm[(VictoriaMetrics)]
    grafana[Grafana]
    rec[(recordings<br/>~/hades-captures)]
  end
  server[(game server)]
  lib <-- "the game's own<br/>encrypted protocol" --> server
  pilot -- "decrypted messages,<br/>views" --> rec
  service -- reads --> rec
  service -- "metrics now,<br/>history filled in" --> vm --> grafana
  proxy[Caddy<br/>https]
  user((you)) --> proxy
  proxy -- viewer --> service
  proxy -- dashboards --> grafana
  user -- "control API,<br/>this machine only" --> service
```

| Part | Language | Where | Does |
|---|---|---|---|
| `argus-service` | Go | `cmd/argus-service`, `internal/` | starts and stops the pilot, decides when it logs in and what it does, serves the control API, the viewer and the metrics, fills in their history |
| `argus-pilot` | C++ | `engine/` | runs inside the game's process: login, jobs, recording, views ([engine/README.md](engine/README.md)) |
| `argus` | Go | `cmd/argus` | command line: the service's API, the game-file pipeline, metrics, checks |
| Grafana, VictoriaMetrics | | `grafana/`, `compose.yaml` | dashboards |

The C++ is kept to what must touch the game's objects. The service side currently still runs inside the pilot
(`engine/service/`) and moves to Go module by module.

## Hooks: how the pilot stays in control

The pilot patches a small set of the game's methods (`engine/game/hooks/`). The mechanism lives in
`engine/runtime/` (`game::Hook`); the decisions live in `hooks/`, in one place.

```mermaid
flowchart TB
  subgraph game[game code]
    send[TcpConnection.SendMessage]
    dec[LogicSymmetricalEncryption.Decrypt]
    cb[front-end callbacks<br/>login result, connection lost]
    enc[encryption setup]
  end
  subgraph hooks[engine/game/hooks]
    tap{{tap: allow list}}
    rx[tap: receive]
    glue[callbacks_aot / glue]
    crypto[crypto: OpenSSL]
  end
  job[jobs/: declares the command types it may send]
  recorder[(recording/session<br/>tap::Recorder)]
  client[client/: callbacks, outcomes]

  send --> tap
  job -. "allowed types,<br/>home star only" .-> tap
  tap -- "allowed" --> wire[(to server)]
  tap -- "anything else: dropped" --> drop[/dropped and logged/]
  tap --> recorder
  dec --> rx --> recorder
  rx --> client
  cb --> glue --> client
  enc --> crypto
```

- **Sending:** every message the client sends passes the allow list. A game command passes only when the client is
  in its own home star, its type is one the running job declared, and it passes the game's own checks. Everything
  else is dropped, whichever code asked to send it.
- **Receiving:** every message from the server is decrypted by the game, seen by the tap, recorded and handed to the
  client state.
- **Recording:** the login, the handshake and the password are never written. Recording is best effort; a lost
  message is a gap the rebuild works around.

## A visit

```mermaid
sequenceDiagram
  participant S as argus-service
  participant P as argus-pilot
  participant G as game client (in-process)
  participant X as game server
  S->>P: visit (mine / scan / watch Quantum Star)
  P->>G: start ClientApplication, connect
  G->>X: login (game's own messages)
  X-->>G: account, star state
  G-->>P: callbacks (login result)
  P->>P: catch up: fast-forward the star to now
  loop the job
    P->>G: game commands (through the allow list)
    G->>X: commands
    X-->>G: scheduled ticks, results
    G-->>P: outcomes, notices
    P-->>S: progress, home view
  end
  P->>G: leave
  P-->>S: result, recording folder
  S->>S: schedule the next visit
```

Each visit is recorded decrypted. A recording can be rebuilt offline: the game's own logic replays the server's
messages and must reproduce every checksum the client sent, which proves the recording and the pilot's reading of it.

## The engine's layers

```mermaid
flowchart BT
  runtime[runtime<br/>NativeAOT layer, hook mechanism]
  game[game<br/>bindings, hooks, client, star]
  jobs[jobs<br/>mining, research, shipments, scans]
  observe[observe<br/>views, quantum star, recording]
  control[control<br/>visits]
  service[service]
  app[app]
  common[common]
  runtime --> game
  game --> jobs
  game --> observe
  jobs --> control
  observe --> control
  control --> service
  service --> app
  common -.- game
```

A module uses only its own group, `common`, and the groups below it; `jobs` and `observe` never use each other, so
nothing that only observes can send a command. `make pilot-layers` checks this.

## The game's files

The game's files are never committed. They are fetched and derived into `.cache/`, pinned by checksum:

```mermaid
flowchart LR
  phone[phone with the game installed] -- "adb, in a container:<br/>pm path, pull" --> apks[split APKs<br/>.cache/downloads/&lt;build&gt;]
  xapk[or an .xapk / .apks file] --> apks
  apks -- "unzip lib/arm64-v8a" --> lib[libHs.App.Android.so]
  apks -- "assets" --> tables[data tables]
  lib -- "index" --> names[names.tsv]
  lib --> game[.cache/game/&lt;build&gt;]
  tables --> game
  names --> game
```

`make game-pull` or `make game-import` fetches a build and `make game-files` derives the rest
([pipeline/README.md](pipeline/README.md)).

## Using it

| Command | Does |
|---|---|
| `make help` | lists the targets |
| `make game-import FILE=<.xapk>`, `make game-files BUILD=<n>` | fetches and derives the game's files |
| `make userland-image` | builds the Android userland image the pilot runs in |
| `make pilot-build`, `make pilot-test` | builds and tests the pilot |
| `make lint-cpp`, `make format-cpp` | clang-tidy and clang-format over the pilot |
| `make pilot-fastforward SESSION=<folder>` | fast-forwards a recorded session offline |
| `make check`, `make scan` | Go linting, vulnerabilities and tests; keys, tokens and players' names |
| `make api-gen` | generates the API's Go server and client from [api/openapi.yaml](api/openapi.yaml) |
| `make viewer-art` | exports the game art the viewer draws with, needed once by `service-image` |
| `make service-image`, `make service-up`, `make service-update` | builds, starts, and safely restarts the service |
| `make service DO='pause 2h'` | commands to the running service; `DO=help` lists them |
| `make metrics-up`, `make dashboards` | starts VictoriaMetrics and Grafana; regenerates the dashboards |
| `make catch-up` | fills the metrics in for time nothing ran, offline from the recordings |
| `make proxy-up`, `make proxy-trust` | starts the web proxy; shows how to trust its local certificate |
| `make wiki-build`, `make wiki-up` | builds the wiki; serves it behind the proxy ([site/README.md](site/README.md)) |
| `make lab`, `make replay`, `make simulator` | simulated stars on the game's own logic ([harness/README.md](harness/README.md), [capture/README.md](capture/README.md)) |
| `make trial-up`, `make trial-down` | the whole stack beside a running one, on other ports, never logging in |

## Metrics while nobody is logged in

The server does not tick an empty star. At each login the game's own code ticks it forward from the last logout, and
the pilot records every step. The service stores those steps at the times they describe, so the charts show the star
as it was while logged out. Time the service was down fills in the same way at the next login.

## Claude skills

`.claude/skills/`: `game-files` (fetch and check a build), `pilot` (change the C++), `service` (operate it), `metrics`
(catch up, series, dashboards, proxy), `wiki` (build and check it), `lab` (simulate, compare, rebuild and replay) and `publish` (check, commit, push).

## Web pages

Caddy (`proxy/Caddyfile`) serves the pages over https and sends http there:

| Address | What |
|---|---|
| `https://grafana.argus.localhost` | dashboards |
| `https://viewer.argus.localhost` | the home star as the pilot sees it; its switch puts the Quantum Star in the game and shows it live (`#qs`); a selected ship of yours takes orders while logged in: Move, then a click on where to, artifacts in and out at your Quantum Star gate, and the fire planet's credits |
| `https://wiki.argus.localhost` | the wiki, once built |

Certificates come from Caddy's own local authority until `ARGUS_DOMAIN` names a public domain, then from Let's
Encrypt. Everything is bound to this machine. The control API stays on `127.0.0.1:7300`, outside the proxy. The viewer
can start visits and has no login, so it needs one before it is exposed.

## Repository layout

| Path | What |
|---|---|
| `engine/` | the pilot (C++) |
| `cmd/`, `internal/` | Go programs and packages |
| `api/` | the control API's OpenAPI description, from which its server and client are generated |
| `protocol/` | the contract between the service and the pilot |
| `metrics/` | VictoriaMetrics' scrape configuration |
| `grafana/` | dashboards, their generators and provisioning |
| `viewer/` | the star viewer's pages: the home star and the Quantum Star |
| `proxy/` | the web proxy's configuration |
| `docker/` | build and tool images |
| `pipeline/` | fetching and deriving the game's files |
| `site/`, `harness/`, `capture/`, `tools/` | the wiki generator, the fight-model harness, capture tools, helpers |
| `docs/` | design notes |
| `.cache/`, `data/`, `build/` | derived files, generated results and build output; not in git |

## Rules

- No game files, decompiled game code, keys or tokens in the repository or anything published.
- Recordings stay in `~/hades-captures`; they hold other players' details.
- The pilot acts only in the home account's own home star, and only through the allow list.
- One login per account at a time.
