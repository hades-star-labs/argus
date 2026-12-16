---
name: lab
description: Run simulated Hades' Star fights on the game's own logic, compare strategies and module choices, rebuild a recorded match, and watch replays. Use when asked how a loadout or strategy does, to simulate a Red or Dark Red Star, to test a module or a fit, to rebuild or replay a recording made with the capture tool, or to open the simulator.
---

# The lab

The harness (`harness/README.md`) runs the game's `Logic.dll` at 6.600.1. The same arguments always give the same
result. Build once, and again after changing `harness/` or `capture/`:

```
make harness-build
make capture-build && make capture-test    # expect every line to say pass
```

## Pick the tool

| Question | Command |
|---|---|
| How does this fight go? | `make harness MODE=duel ARGS='11 1 12345 --guards DarkHydra'` (level, 1 for dark, seed) |
| How does a whole star go? | `make lab SEED=12345 FLEET=solitude-regen`, then `make replay FILE=~/hades-lab/<run>.json` |
| Which strategy is better? | `make lab-tool TOOL=lab_compare ARGS='--level 11 --seeds 12345,1,2 --fleet solitude-regen --fleet rush'` |
| Which module or rule is better? | `TOOL=sector_trials` or `TOOL=module_matrix`: one sector at a time, so faster |
| What happened in a recorded star? | `make capture MODE=rebuild ARGS='--in /captures/<session> --star <id>'`, then `make replay SESSION=<session> REPLAY_STAR=<id>` |
| What if I had played it differently? | `make simulator`, port 7100 |

`tools/README.md` lists the rest. Use several seeds: one star says little.

## Reading results

- The scripted player is weaker than a person. A ranking says which strategy does better under its rules, not how often
  a person would win.
- A rebuild proves itself: it compares every checksum the client sent. Report how many matched before drawing anything
  from it.
- The harness plays 6.600.1. Say so when the question is about the current game.

## Rules

- `make replay` and `make simulator` run until stopped: `docker stop argus-replay` or `docker stop argus-simulator`.
- `make capture-record` sits between a game client and the server. Ask before running it, and before any change to the
  hosts file.
- Recordings, rebuilds and replays of them name other players. They stay in `~/hades-captures`; call other players
  Player 1, 2, 3.
- A changed strategy file is data: add a new one beside the old rather than editing one others are compared with.
