# Go dev tools

Pinned in their own module so the app's `go.mod` never depends on them. Run through the Makefile, in Docker:
`make lint` (golangci-lint, config in `/.golangci.yml`), `make vuln` (govulncheck), `make check` (both plus tests).
`make tools-update` moves them to their latest versions; commit the changed `go.mod` and `go.sum` here.
