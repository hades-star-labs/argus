---
name: service
description: Operate the running Argus service, which plays the home account. Use when asked whether it is running or what it is doing, to pause or resume it, turn mining, shipments, drones or research on or off, ask for a scan or a Quantum Star watch, read its log, or start, stop, update or roll it back.
---

# The service

`make status` lists the stack's containers; `make service` asks the service what it is doing; `make service-logs
LINES=100` shows its log. Commands go through `DO`:

```
make service DO='pause 2h'        # no new login for that long; DO=resume ends it
make service DO='mining off'      # also shipments, drones, research; on|off
make service DO='now mining'      # also shipments, artifacts: logs in if needed
make service DO='quantum 30m'     # watch the Quantum Star, with no home visits; 'quantum stop'
make service DO='scan -hex 5 -dry-run'   # plan a scan; logs in now; without -dry-run it spends credits
make service DO='scan -hex 5 -wait 2880 -candidates 30 -dry-run'   # 30 finishes over two days, for make candidates
make service DO=help              # everything
```

## Start, stop, update

| | |
|---|---|
| `make service-up` | starts it; refuses while another service holds the login |
| `make service-down` | leaves the game, then stops; allow 30 s |
| `make pilot-build && make service-update` | rebuilds the image, waits until a restart is safe, restarts |

`service-update` waits for a gap between logins and can take a long while. Before one, keep the running image so it
can be rolled back: `docker tag argus/service:local argus/service:previous`. To roll back, tag it
`argus/service:local` again and run `make service-up`.

After a start or update, check `make service`, then the log for PROBLEM and LOCAL lines, then that the viewer updates
during the next visit. After time with nothing running, use the `metrics` skill's catch-up.

## Rules

- **One login per account at a time.** Never run two services, or the pilot by hand, on one state folder. The phone
  playing the account ends the service's login, and the service's login ends the phone's.
- Ask before anything that logs in or spends: starting the service, `now`, `quantum`, `scan`, turning a duty on.
  A scan dry run logs in too, at once, to plan from the star as it is, and so does `scan cancel` when the service
  starts its next visit straight after: ask before both. Reading status and logs and `pause` need no asking.
- The viewer's star switch logs in too (`POST /api/star`): the Quantum Star starts a watch that the page keeps while
  it shows the star, and the home star ends it with a visit. Do not click it on the user's behalf. A scan gives way
  until its scanner starts, then keeps the game in the home star; a flare-up keeps it in the Quantum Star.
- The viewer's orders (`POST /api/order`) send a game command for one of the account's ships: moves, Quantum Star
  gate loads and unloads, the fire planet's credits. Only the user clicks them; never send one on their behalf.
- Never `docker kill` it or remove its container while it is logged in: an unclean end delays the next login.
- To try a change without the account, use `make trial-up` and `make trial-down`: the whole stack on other ports,
  never logging in. Build and run its own image so the live one is not replaced:
  `make service-image SERVICE_IMAGE=argus/service:trial`, then `make trial-up SERVICE_IMAGE=argus/service:trial`.
- Never open `login.info` in the state folder.
