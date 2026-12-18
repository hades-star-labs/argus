# site

The Hades' Star: DARK NEBULA wiki: a generator that turns the game's exported data tables and art into static pages,
with the loadout model and the star simulators. The built site is never edited or committed; change the generator or
the front end and build again.

| Command | Does |
|---|---|
| `make wiki-build` | builds the wiki into `build/wiki` (several minutes; most of it is the loadout search) |
| `make wiki-build REPLAY=<folder>` | the same, with that exported replay under its own name, linked from no page |
| `make wiki-parity` | checks the browser's fight model against the generator's |
| `make wiki-scan` | searches the built site, archives included, for the game's startup key |
| `make wiki-up`, `make wiki-down` | serves `build/wiki` at `https://wiki.<domain>`, behind the proxy |

## Layout

| Path | What |
|---|---|
| `scripts/build_site.py` | the generator: one data file per page, the loadout model, the research tables and downloads |
| `scripts/site_labels.py` | hand-written labels for module columns |
| `scripts/sim_parity.py`, `scripts/sim_parity.js` | the parity check: the generator's fights and searches, replayed through the browser's engine |
| `scripts/export_*.py`, `scripts/web_sprites.py` | extraction of tables, sprites, fonts, models and the map's look from the Unity data |
| `site-src/` | the page script, stylesheet, simulators and fleet page, copied into every build |
| `docker/` | images for the extraction: UnityPy with a type tree generator, and ILSpy |

## Inputs: `data/site/`

Derived from the game and never committed.

| Path | From |
|---|---|
| `textassets/` | `export_textassets.py <Unity data> <out>`, with the tables the server has changed since copied over it |
| `sprites/`, `sprites-web/` | `export_all_sprites.py <Unity data> <out>`, then `web_sprites.py <sprites> <out> 480` |
| `fonts/`, `dark_nebula_splash.jpg` | `export_fonts.py <Unity data> <out>`; the sprite of that name as a JPEG |
| `models/` | `export_models.py <Unity data> <out>` and `export_render.py <Unity data> <libil2cpp.so> <global-metadata.dat> <textassets> <out>` |
| `decoded/` | apktool's output for the base APK and the native-library split |
| `il2cpp/` | Il2CppDumper's output: names and signatures only |
| `maps/` | the harness's `export` mode: one map a line per Red and Dark Red Star level |

`make wiki-extract UNITY=<Unity data folder> [EXTRACT=<out>]` runs the exports in the UnityPy image into
`.cache/site-extract`, never over `data/site`: tables, sprites and their web copies, fonts, the splash image and the
models. Run on the decoded 6.600.1 data it gives `data/site`'s files byte for byte, except `modules.txt` (the wiki's
comes from the macOS build, below) and the models' `textures/` and `render.json` (`export_render.py`, which needs the
IL2CPP metadata). Copy into `data/site` by hand what a new build should change.

The wiki describes the game at 6.600.1, the last build with .NET assemblies: the tables are that build's and the art is
from the Android 6.600.0 build. A build that is NativeAOT has neither IL2CPP metadata nor Mono assemblies, so
`export_render.py` and Il2CppDumper do not work on it.

## The fight model

`fight()`, `fight_fleet()`, `red_run()` and the loadout search exist twice: in `build_site.py` for the loadout pages and
in `site-src/sim-engine.js` for the simulators. A change to one is made to the other, then `make wiki-parity` must pass.
It fights 8 sampled loadouts per Battleship level per star and runs 24 loadout searches.

The picks come from the model, not from play. `FIGHT_ASSUMPTIONS` and `SIM_ASSUMPTIONS` list what it assumes, and every
loadout page shows them. `SIM_STARS` lists the stars with a published simulator; the engine and the parity check cover
every star.

## Things to know

- The client's Firebase and Unity Services values are never published. The generator replaces them with `[redacted]` in
  every download.
- The research page shows only with `?extra=1`. That hides it and does not protect it: its data ships with the site.
- `site-tooling.zip` on the research page holds `scripts/`, `site-src/`, `docker/` and this file, so nothing private
  goes in any of them.
- A visitor's fleet stays in their browser's storage and is sent nowhere.
- `artifacts.txt` is a legacy table; the game loads it as deprecated.
- Star type ids in `AllowedStarTypes`: 0 Yellow, 1 Red, 2 White, 3 Blue, 4 Quantum.
