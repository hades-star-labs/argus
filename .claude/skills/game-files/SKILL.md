---
name: game-files
description: Get a Hades' Star Android build into the project and check the pilot on it. Use when asked to pull the game from the phone, import an .xapk or .apks, extract libHs.App.Android.so or the data tables, regenerate names.tsv, set up .cache/game on a fresh clone, or handle a game update.
---

# Game files

The pilot runs on files derived from the game's Android packages, in `.cache/game/<build>/`. `<build>` is the
package's version code. Details of the output: `pipeline/README.md`.

## 1. Get the packages

Check `.cache/downloads/` first: a build already there needs no fetching.

**From a file** (`.xapk`, `.apks` or a folder of APKs):

```
make game-import FILE=<path>            # the build number comes from the bundle's manifest.json
make game-import FILE=<path> BUILD=<n>  # a source with no manifest, such as a folder of APKs
```

**From the phone**, with Wireless debugging on. Its screen shows the address for `PHONE`; "Pair device with pairing
code" shows a different port, for `PAIR`.

```
make phone-pair PAIR=<ip>:<pairing port>   # once; the user runs it, since it prompts for the code on the phone
make game-pull PHONE=<ip>:<port>           # reads the installed game, changes nothing on the phone
```

Ask before connecting to the phone.

## 2. Derive the files

```
make game-files BUILD=<n>
```

It writes the library, `tables/csv/` and `names.tsv`. "not a NativeAOT arm64 build" means the packages are an older
IL2CPP build or lack the arm64 split; the pilot cannot run on those.

## 3. Check the pilot on it

```
make pilot-build
make pilot-names BUILD=<n>      # names the pilot uses that the build lacks: expect 0
make pilot-keycheck BUILD=<n>   # fingerprint of the startup encryption, to compare with the previous build's
make pilot-test BUILD=<n>
```

Compare the test results with the previous build's, not with zero failures: some tests fail by design on this
runtime, and one aborts on purpose. `BUILD` defaults to the build in the `Makefile`; change that default only once
the new build passes.

## A new game build

Some things are fixed to one build and have to be found again:

- **Runtime helper addresses** in `pipeline/name-index/index.py`. The indexer stops with "RhpPInvokeReturn is not at ..."
  when that one has moved. The other fixed addresses are not all checked, so when one has moved treat every one as
  moved: a wrong address corrupts memory rather than failing cleanly.
- **The send gate** in `engine/game/hooks/callbacks_aot.cpp`. The compiler inlines the game's send code into its
  callers, so the places to patch differ by build. The allow list depends on it.
- **Missing names** from `make pilot-names`: the game renamed or removed something the pilot uses.

Do not log in with a new build until its names, send gate and tests are checked, and the user has agreed to the login.

## Rules

- Never commit, publish or upload anything from `.cache/`: packages, the library, `names.tsv` or the tables.
- Never print the startup key. `pilot-keycheck` shows a fingerprint only.
- Keep the packages of earlier builds; do not delete a folder under `.cache/downloads/`.
