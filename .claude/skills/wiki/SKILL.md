---
name: wiki
description: Build, check and serve the Hades' Star wiki in site/. Use when asked to change a wiki page, the loadout or fight model, the star simulators or the fleet page, to rebuild or preview the wiki, or to prepare it for publishing.
---

# Wiki

The generator and front end are in `site/`; `site/README.md` describes both. `build/wiki` is output: never edit it.

## Change it

1. Edit `site/scripts/build_site.py` (pages, model), `site/scripts/site_labels.py` (column labels) or `site/site-src/` (front end).
2. A change to `fight()`, `fight_fleet()`, `red_run()` or the loadout search in `build_site.py` is mirrored in
   `site/site-src/sim-engine.js`.
3. Build and check:

```
make wiki-build    # several minutes; run it in the background
make wiki-parity   # needed when the fight model or a data table changed; slower still
make wiki-scan     # expect 0 files
```

4. Look at the page: `make wiki-up proxy-up`, then `https://wiki.argus.localhost`. The research page needs `?extra=1`.

To show that a refactor changes nothing, keep a copy of `build/wiki` from before and compare with `diff -rq`. Only the
build date in `data/*.js`, the sizes on the research page and the archives in `research-files/` may differ.

## Before it is published

- `wiki-parity` and `wiki-scan` pass.
- No `.dll`, decompiled code or recording is in `build/wiki`. The one exception is an exported replay the user names
  (`REPLAY=`), in which other players are numbered, not named.
- Rendered text has no em or en dashes.
- Publishing is the user's step. Ask first, and never upload it yourself.

## Rules

- `site/scripts`, `site/site-src`, `site/docker` and `site/README.md` ship inside the site as a download. Put local
  tools elsewhere.
- `data/site/` comes from the game: never commit it. `make wiki-build` fails without it; `site/README.md` says what
  writes each folder.
