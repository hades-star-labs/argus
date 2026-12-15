# Every target runs in Docker; the host needs only docker, make and git (docs/restructure.md).
CACHE       ?= $(CURDIR)/.cache
DATA        ?= $(CURDIR)/data

# Go: the pinned toolchain image. Module and build caches live in .cache/go, so runs are fast and the host stays clean.
GO_IMAGE    := golang:1.27.5@sha256:69a66737734b5ce5a8fd0d5f4a6f2cfa052d4c5771d9617947b0603680551deb
GO_RUN      := docker run --rm -u $(shell id -u):$(shell id -g) -e HOME=/tmp \
               -e GOMODCACHE=/cache/mod -e GOCACHE=/cache/build -e GOLANGCI_LINT_CACHE=/cache/lint \
               -v $(CURDIR):/src -v $(CACHE)/go:/cache -w /src $(GO_IMAGE)
# Dev tools are pinned in their own module (tools/go/go.mod), so the app's go.mod never depends on them.
GO_TOOL     := $(GO_RUN) go tool -modfile=tools/go/go.mod

.PHONY: help go-build go-test lint vuln check tools-update
help:
	@echo "go-build  build every Go program"
	@echo "go-test   run the Go tests"
	@echo "lint      golangci-lint (.golangci.yml)"
	@echo "vuln      govulncheck: known vulnerabilities in the code's call paths and its dependencies"
	@echo "check     lint, vuln and go-test"
	@echo "tools-update  move the pinned dev tools to their latest versions"

$(CACHE)/go:
	mkdir -p $@

go-build: | $(CACHE)/go
	$(GO_RUN) go build -o .cache/bin/ ./cmd/...

go-test: | $(CACHE)/go
	$(GO_RUN) go test ./...

lint: | $(CACHE)/go
	$(GO_TOOL) golangci-lint run ./...

vuln: | $(CACHE)/go
	$(GO_TOOL) govulncheck ./...

check: lint vuln go-test

tools-update: | $(CACHE)/go
	$(GO_RUN) sh -c 'cd tools/go && go get -tool github.com/golangci/golangci-lint/v2/cmd/golangci-lint@latest \
	  && go get -tool golang.org/x/vuln/cmd/govulncheck@latest && go mod tidy'
