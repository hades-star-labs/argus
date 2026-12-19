---
name: pilot
description: Change, build and prove argus-pilot, the C++ program in engine/ that runs the game's library. Use when editing anything under engine/, adding a hook, job, plan or view, reading pilot test results, or rebuilding a recorded session offline.
---

# The pilot

Read `engine/README.md` first: the modules, what each layer may use, the threads, the garbage collector's rules.

```
make pilot-build       # argus-pilot and pilot-tests
make pilot-layers      # includes that break the layering: expect no new ones
make format-cpp lint-cpp   # lay it out, then clang-format and clang-tidy: expect no findings
make pilot-names       # game names used that the build lacks: expect 0
make pilot-test        # 8 processes at once (SHARDS=<n>; 1 for one); ARGS=--test-case='*mining*' for some
make pilot-fastforward SESSION=<folder>   # rebuild a recorded login; the game's checksums must match
```

**Reading the tests.** Compare with the run before the change, not with zero failures: a few differ by platform on
purpose, and one aborts by design, after which the runner goes on. Record a baseline before starting. Every test's
name and time is in the log, so compare the failing ones: the `TEST CASE` line before each `ERROR`. The tests share
one process per shard, in an order that changes from run to run: a test that changes shared state (duty switches, the
reserve) puts it back.

**A test is presumed right.** Fix the code; change a test only once the fault is shown to be in it.

**Prove behaviour offline.** The recordings replay real logins. Pick sessions that cover the change, and compare the
files `pilot-fastforward` writes before and after. It writes into the session's folder.

**Before it goes live**: `service` skill, with the user's agreement.

## Rules

- What the pilot may send is the allow list in `engine/game/hooks/`. Never widen it without asking.
- C++ is for what touches the game's objects. Anything else belongs in Go (`internal/`).
- Never print the startup key, and never commit the library, `names.tsv`, tables or decompiled code.
- Recordings hold other players' details: keep them in `~/hades-captures`, and say Player 1, 2, 3.
