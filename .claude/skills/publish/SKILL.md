---
name: publish
description: Check, commit and push changes to this repository. Use before every commit or push, or when asked to commit, push, or check the repository for keys, names or game code.
---

# Commit and push

```
make check    # lint, known vulnerabilities, Go tests
make scan     # the game's startup key, API keys and tokens, other players' names
```

Also `make lint-cpp pilot-test` after a change in `engine/`, and `make dashboards-test` after one in `grafana/`.

`make scan` gives names as player numbers only. Do not print a name to find out who it is: open the line. Allow a word
(`internal/scan/scan.go`) only when it is the project's or the game's own. The scan does not recognise game code:
read the diff for lines copied from decompiled sources.

1. `git status` and `git diff`: only what belongs to the change. Nothing from `.cache/` or `data/`.
2. Add a line to `CHANGELOG.md` for each notable change, as `CLAUDE.md` describes.
3. Commit with a subject and a body about the project, with no attribution lines and nothing about the session.
4. Push to `origin main`. Never rewrite pushed commits without being asked.

Never read, print or store the GitHub token; git takes it from the keychain. If a push asks for it, the user runs the
push.
