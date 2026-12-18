# The control link

How argus-service drives the pilot it runs. The service opens a socket pair and passes one end to the pilot as a
file descriptor (`argus-pilot serve … --control 3`). Each message is one line of JSON.

- **Asks**, service to pilot: `{"id": <n>, "op": "<operation>", …}`, with `id` a number the service picks.
- **Answers**, pilot to service, one per ask, in the order asked: `{"id": <n>, "answer": {…}}`, or
  `{"id": <n>, "error": "<why>"}` for an ask the pilot refused or failed. An ask that is not an object with a numeric
  `id` is answered with `"id": null`.
- **Events**, pilot to service, at any time: `{"event": "<kind>", …}`.

## Operations (protocol 1)

| `op` | Answer |
|---|---|
| `hello` | `{"protocol": 1}`: the protocol the pilot speaks |
| `status` | the service's status, as `GET /api/status` gives it ([api/openapi.yaml](../api/openapi.yaml)) |
| `stop` | `{"stopping": true}`: the login under way ends; the pilot's loop decides what comes next |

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
