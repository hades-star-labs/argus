# Third-party code

Each library is kept as published, at one fixed version, with its licence. None is changed here;
the changes the watcher needs to BNM (its settings and three fixes) are made at build time by
`bnm-patch.py`.

| Folder | Library | Version | Licence | What the watcher uses it for |
|---|---|---|---|---|
| `bnm/` | [BNM-Android](https://github.com/ByNameModding/BNM-Android) | v2.5.2, commit `502928771983d29e37f28c78f28823dfb775a3aa` (2025-10-10); `include/`, `src/`, `external/`, `LICENSE` and `README.md` | MIT | Finding the game's classes, methods and fields by name, calls, strings, arrays, collections, classes deriving from game classes, delegates |
| `doctest/` | [doctest](https://github.com/doctest/doctest) | v2.4.12, commit `1da23a3e8119ec5cce4f9388e91b065e20bf06f5` (2025-04-28); `doctest.h` (SHA-256 `94029a7d32da24a56249658147dbd2b33ff0b9ed665295cbbaf19aafff5b0ced`) and `LICENSE.txt` | MIT | The test suite |
| `json/` | [JSON for Modern C++](https://github.com/nlohmann/json) | v3.12.0, commit `55f93686c01528224f448c19128836e7df245f72` (2025-04-11); `single_include/nlohmann/json.hpp` as `json.hpp` (SHA-256 `aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63`) and `LICENSE.MIT` | MIT | The service's requests and state, the live home star document, the API's answers |
| `httplib/` | [cpp-httplib](https://github.com/yhirose/cpp-httplib) | v0.70.0, commit `1f59c57662156cc07bd7638b68534d90b430dff1` (2026-12-05); `httplib.h` (SHA-256 `afeedaf2711c84793bfd09c9a20abf1b67747163f9b0be72f860e93de8ddba55`) and `LICENSE` | MIT | The service's API and the live viewer's server |
| `and64inlinehook/` | [And64InlineHook](https://github.com/Rprop/And64InlineHook) | The copy the bridge carries (`tooling/bridge/Native/hooks`) | MIT | Hooks on the game's compiled methods, behind BNM's `BasicHook` |

BNM has no release tags on GitHub, so the commit is the version. It was checked against game
6.625.0's 64-bit `libil2cpp.so` by the trial in `tooling/dev/bnm-trial.sh` (`HANDOVER.md`
section 2). A newer commit is taken only after that trial passes on it.
