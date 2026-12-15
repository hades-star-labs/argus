---
name: metrics
description: Argus's metrics, history and dashboards. Use when charts have gaps or missing data, the service was not running and the time needs catching up or backfilling, a series is added or changed, Grafana dashboards are edited, or the web proxy and its certificate need attention.
---

# Metrics and dashboards

The service serves `/metrics` (port 9470, inside the stack), and VictoriaMetrics scrapes it. Every 10 minutes it also
sends the recorded history that is new. Grafana: `https://grafana.argus.localhost`.

## Filling gaps

The server does not tick an empty star. At each login the game's own code ticks it forward from the last logout, and
the pilot records every step. The backfill stores those steps at the times they describe, labelled
`filled="fast-forward"`, with hourly credit and hydrogen income as `filled="estimate"`. The charts draw both dashed.

So time the service was down fills itself: the first login after it covers the whole time away, and the next backfill
stores it. The time since the last logout stays empty until the next login.

```
make catch-up                     # every login with no record of its time away, then the whole history
make catch-up SINCE=2026-12-14    # only logins from that day on; the history is still sent whole
```

Use it when a gap stays after a login: the record was not made at the time, or VictoriaMetrics was down or lost data.
It works offline from the recordings, never logs in, and is safe to repeat. "nothing to keep" is normal for a login
with no time away before it, or whose rebuilt star does not match the game's checksums. "no star" is a login that
ended before the star arrived.

What it cannot fill: time with no later login, and the star's state while the phone played, beyond what the next
login's save shows.

To look without changing anything: `argus metrics show` prints what the service would serve, and `argus metrics
backfill -print` prints the history's points (`cmd/argus/metrics.go`).

## Changing a series

The code is `internal/metrics`: `star.go`, `log.go`, `service.go`, `sessions.go`, `quantum.go`, `backfill.go`. Keep names and
labels: changing one splits it from its stored history. `make go-test`, then `make trial-up` to see it on the real
recordings without the account.

## Dashboards

Edit the generators, `grafana/dashboard.py` and `grafana/qs_dashboard.py`, never the JSON. Then `make dashboards
dashboards-test`. Grafana reads the new files by itself.

## The proxy

`make proxy-up` starts Caddy. The certificates are its own until a public domain is set, so a browser refuses the
viewer embedded in Grafana until `make proxy-trust` is followed; it prints the command for the user to run. Do not
expose the stack beyond this machine: the viewer can start visits and has no login.
