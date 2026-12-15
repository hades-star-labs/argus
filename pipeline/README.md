# pipeline

Fetches the game's Android build and derives the files the pilot runs on. Nothing here or in `.cache/` that comes
from the game is ever committed.

| Command | Does |
|---|---|
| `make phone-pair PAIR=<ip>:<pairing port>` | pairs with the phone once; the key is kept in `.cache/adb` |
| `make game-pull PHONE=<ip>:<port>` | pulls the installed game's APKs (`pull.sh`) and imports them under the version code |
| `make game-import FILE=<file or folder> [BUILD=<n>]` | imports an `.xapk`, an `.apks` or a folder of APKs; `BUILD` is needed when the source has no `manifest.json` naming it |
| `make game-files BUILD=<n>` | `game-extract` then `game-index` |

The phone needs Wireless debugging on; both addresses are on its Wireless debugging screen. Nothing is changed on it.

## Output

- `.cache/downloads/<build>/apks/`: the packages and their `SHA256SUMS`. A build already there is checked, not
  replaced, and extraction refuses a package that has changed.
- `.cache/game/<build>/`: `libHs.App.Android.so` (from the arm64 split), `tables/csv/` (from `base.apk`) and
  `names.tsv`.

Import and extraction are Go (`internal/gamefiles`, `cmd/argus`). The index is Python (`name-index/index.py`): it reads
the library's NativeAOT metadata and writes each type, method, field and runtime helper with its address. Some helper
addresses are fixed for build 66253 and checked against the library's code, so a new build may need them found again.
