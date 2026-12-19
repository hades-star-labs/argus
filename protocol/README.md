# The control link

How argus-service drives the pilot it runs. The service opens a socket pair and passes one end to the pilot as a
file descriptor (`argus-pilot serve … --control 3`). Each message is one line of JSON.

- **Asks**, service to pilot: `{"id": <n>, "op": "<operation>", …}`, with `id` a number the service picks.
- **Answers**, pilot to service, one per ask: `{"id": <n>, "answer": {…}}`, or `{"id": <n>, "error": "<why>"}` for an
  ask the pilot refused or failed. Most are answered at once, in order; work is answered when it is over, and other
  asks are answered meanwhile. An ask that is not an object with a numeric `id` is answered with `"id": null`.
- **Events**, pilot to service, at any time: `{"event": "<kind>", …}`.

The service keeps the requests, decides when to log in, and asks the pilot (`serve`) for each piece of work, one at a
time.

## Operations (protocol 3)

| `op` | Asked with | Answer |
|---|---|---|
| `hello` | | `{"protocol": 3}` |
| `stop` | | `{"stopping": <bool>}`: the work under way ends; whether there was any |
| `progress` | | `inGame`, `flying` (a shipment run in the air), `scan` (its progress, or null: `started`, `revealed`, `planned`, `rollsAt`, `finishAt`, `actionAt`, `brake`), and the metrics' `alerts` and `steering` |
| `duties` | `mining`, `shipments`, `drones`, `research`, `reserve` | `{}`; the switches as the service holds them |
| `force` | `action` | `{"note": …}`, a duty now while logged in; refused when not in the game |
| `order` | `order`: `kind` (`move`, `gate`, `load`, `jump`, `drone` or `rocket`), `star`, `ship`, and `to`, `gate`, `load`, `unload`, `holder`, `job` as the kind needs | `{"note": …}`, the command the user clicked for in the viewer, sent by the login under way; refused with why, the game's reason included, or when not in the game |
| `note` | `line` | `{}`; the line goes into the pilot's log |
| `scan-end` | `kept` | `{}`; the scan is over (kept for its alerts) or cancelled |
| `visit` | `number`, `mining`, `shipments`, `prep` | work: how the login ended (below), and `reload` |
| `scan` | `settings` (as the API's), `shipments` | work: how the login ended, `result`, `revealed`, `interrupted` |
| `watch` | `number`, `until`, `peek`, `white` (the corporation's White Star, watch-only, in place of the Quantum Star) | work: how the login ended, `reload`, `flareOver`, `timers` (`[ticksToReveal, ticksToConceal]` or null), `timersAt` |

How a login ended: `reason` (the connection's end code, or null), `why` (in words) and `refusal` (whether it ended for
good). Work asked for while other work waits or runs is refused.

## Events

| `event` | Fields |
|---|---|
| `log` | `line`: one of the pilot's own log lines, stamped |
| `dropped` | `lines`: how many log lines were left out because the service read too slowly |

Log lines go through a queue of at most 1,000 lines, so a service slow to read never holds up the pilot; answers are
never dropped.

## Samples

`samples/` holds an ask and its answer, or an event, per file. The pilot's tests (`engine/tests/control_link_tests.cpp`)
and the service's (`internal/pilot/link_test.go`) both check them.
