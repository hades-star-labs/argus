# tools

Helpers that are not part of the service.

| Path | What |
|---|---|
| `go/` | the pinned Go development tools (`make lint`, `make vuln`) |
| `lab/` | analysis on the harness, run with `make lab-tool TOOL=<name> ARGS='...'` |
| `candidates/` | pictures of a scan dry run's candidate finishes and a page to pick one (`make candidates SESSION=...`) |
| `sim-bundle/` | the wiki and the simulator in one zip for a private PHP host (`make sim-bundle`), and a probe for such a host |

## The lab's tools

| Tool | Does |
|---|---|
| `lab_compare` | plays strategies on the same stars and tabulates how each did |
| `sector_trials` | plays strategies against single planet sectors, a second or two each |
| `module_matrix` | measures modules alone and in pairs in sector trials, from a rules file |
| `strategy_search` | varies a strategy's play and loadout and ranks the variants |
| `spawn_plan` | takes the server's extra spawns out of a recorded star, for `data/spawn-plans/` |
| `analyse_star` | reports what each player and the Cerberus did in a rebuilt star, with players numbered |

Inside the container `/data` is the folder the harness reads, `/lab` is `~/hades-lab` for results and `/captures` is
`~/hades-captures`, read-only. Generated strategies go to `data/strategies/<drs|rs>/generated/`. `strategy_search` swaps
in modules from `data/strategies/modules-owned.json`, a player's researched modules. Each tool's header says what its
options mean.
