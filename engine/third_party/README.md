# Third-party code

Each library is kept as published, at one fixed version, with its licence. None is changed here.

| Folder | Library | Version | Licence | What the pilot uses it for |
|---|---|---|---|---|
| `doctest/` | [doctest](https://github.com/doctest/doctest) | v2.4.12, commit `1da23a3e8119ec5cce4f9388e91b065e20bf06f5` (2025-04-28); `doctest.h` (SHA-256 `94029a7d32da24a56249658147dbd2b33ff0b9ed665295cbbaf19aafff5b0ced`) and `LICENSE.txt` | MIT | The test suite |
| `json/` | [JSON for Modern C++](https://github.com/nlohmann/json) | v3.12.0, commit `55f93686c01528224f448c19128836e7df245f72` (2025-04-11); `single_include/nlohmann/json.hpp` as `json.hpp` (SHA-256 `aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63`) and `LICENSE.MIT` | MIT | The control link's messages, a scan's settings, the live documents |
| `and64inlinehook/` | [And64InlineHook](https://github.com/Rprop/And64InlineHook) | The copy the earlier C# bridge carried (`tooling/bridge/Native/hooks`); no release or commit recorded | MIT | Hooks on the game's compiled methods (`game::HookAddress`) |
