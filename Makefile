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

.PHONY: help go-build go-test lint vuln check tools-update userland-image pilot-build pilot-test pilot-layers \
        pilot-fastforward pilot-names pilot-keycheck keyscan \
        phone-pair game-pull game-import game-extract game-index game-files
help:
	@echo "go-build  build every Go program"
	@echo "go-test   run the Go tests"
	@echo "lint      golangci-lint (.golangci.yml)"
	@echo "vuln      govulncheck: known vulnerabilities in the code's call paths and its dependencies"
	@echo "check     lint, vuln and go-test"
	@echo "tools-update  move the pinned dev tools to their latest versions"
	@echo "userland-image     build the Android userland image the pilot builds and runs in"
	@echo "pilot-build        build argus-pilot and pilot-tests"
	@echo "pilot-test         run pilot-tests (ARGS: doctest options, e.g. ARGS=--test-case='*mining*')"
	@echo "pilot-layers       list includes that break the engine's module layers"
	@echo "pilot-fastforward  fast-forward a recording (SESSION=<folder in the recordings>)"
	@echo "pilot-names        list the game names the pilot uses that the build lacks"
	@echo "pilot-keycheck     fingerprint the game's startup encryption (never prints the key)"
	@echo "keyscan            check the repository for the game's startup key"
	@echo "phone-pair         pair with the phone (PAIR=<ip>:<pairing port>; asks for the code)"
	@echo "game-pull          fetch the installed game from the phone (PHONE=<ip>:<port>)"
	@echo "game-import        take the game from a file (FILE=<.xapk, .apks or folder of APKs> [BUILD=<n>])"
	@echo "game-files         extract a build's library and tables and index its names (BUILD=<n>)"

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

# The pilot: built and run in the Android userland image, with the game's files mounted read-only and no network.
USERLAND    := argus/android-userland:local
BUILD       ?= 66253
GAME        ?= $(CACHE)/game/$(BUILD)
RECORDINGS  ?= $(HOME)/hades-captures/watcher
GOLDEN      ?= $(HOME)/hades-captures/watcher-golden
PILOT_OUT   := $(CACHE)/pilot
PILOT_RUN   := docker run --rm --platform linux/arm64 --network none --tmpfs /tmp -v $(GAME):/aot:ro \
               -v $(GAME):/game:ro -v $(PILOT_OUT):/out:ro
PILOT_ARGS  := --library /aot/libHs.App.Android.so --index /aot/names.tsv

userland-image:
	docker build --platform linux/arm64 -t $(USERLAND) docker/android-userland

pilot-build:
	mkdir -p $(PILOT_OUT)/log
	docker run --rm --platform linux/arm64 --network none -v $(CURDIR)/engine:/src:ro -v $(PILOT_OUT):/out \
	  -w /src $(USERLAND) sh -c 'make -j"$$(nproc)" OUT=/out all'

pilot-layers:
	sh engine/check-layers.sh

pilot-test:
	$(PILOT_RUN) -v $(RECORDINGS):/w:ro -v $(GOLDEN):/golden:ro -e HADES_GOLDEN=/golden \
	  -v $(CURDIR)/engine/tests/run.sh:/run.sh:ro -v $(PILOT_OUT)/log:/log $(USERLAND) \
	  /run.sh /out/pilot-tests /log/pilot-tests.log $(ARGS)
	@echo "full output: $(PILOT_OUT)/log/pilot-tests.log"

# Writes its result into the session folder, so the recordings are mounted writable here.
pilot-fastforward:
	$(PILOT_RUN) -v $(RECORDINGS):/w $(USERLAND) /out/argus-pilot fastforward $(PILOT_ARGS) --in /w/$(SESSION)

pilot-names:
	$(PILOT_RUN) $(USERLAND) /out/argus-pilot names $(PILOT_ARGS)

pilot-keycheck:
	$(PILOT_RUN) $(USERLAND) /out/argus-pilot keycheck $(PILOT_ARGS)

# Searches the repository for the game's startup key and IV (raw, hex, base64); lists files only, exits 1 on a hit.
keyscan:
	$(PILOT_RUN) -v $(CURDIR):/scan:ro --tmpfs /scan/.cache --tmpfs /scan/.git $(USERLAND) \
	  /out/argus-pilot keyscan $(PILOT_ARGS) --path /scan

# The game's files: fetched into .cache/downloads/<build>, derived into .cache/game/<build>. Never in git.
ADB_IMAGE   := argus/adb:local
INDEX_IMAGE := argus/index:local
ADB_RUN     := docker run --rm -v $(CACHE)/adb:/root/.android

$(CACHE)/adb:
	mkdir -p -m 700 $@

phone-pair: | $(CACHE)/adb
	docker build -q -t $(ADB_IMAGE) docker/adb
	$(ADB_RUN) -it $(ADB_IMAGE) adb pair $(PAIR)

game-pull: | $(CACHE)/adb
	docker build -q -t $(ADB_IMAGE) docker/adb
	rm -rf $(CACHE)/pull && mkdir -p $(CACHE)/pull
	$(ADB_RUN) -v $(CACHE)/pull:/out -v $(CURDIR)/pipeline/pull.sh:/pull.sh:ro $(ADB_IMAGE) /pull.sh $(PHONE)
	$(MAKE) game-import FILE=$(CACHE)/pull BUILD=$$(cat $(CACHE)/pull/build)
	rm -rf $(CACHE)/pull

# Copied into the cache first: Docker may not be allowed to read the folder the file is in (macOS's Downloads). Without
# BUILD on the command line, the number comes from the file's own manifest.
game-import: | $(CACHE)/go
	rm -rf $(CACHE)/import && mkdir -p $(CACHE)/import
	cp -R "$(FILE)" $(CACHE)/import/source
	$(GO_RUN) go run ./cmd/argus game import $(if $(findstring command,$(origin BUILD)),-build $(BUILD)) .cache/import/source
	rm -rf $(CACHE)/import

game-extract: | $(CACHE)/go
	$(GO_RUN) go run ./cmd/argus game extract -build $(BUILD)

game-index:
	docker build -q -t $(INDEX_IMAGE) docker/index
	docker run --rm --network none -u $(shell id -u):$(shell id -g) -e TMPDIR=/game \
	  -v $(CURDIR)/pipeline/index:/index:ro -v $(GAME):/game $(INDEX_IMAGE) \
	  python3 /index/index.py /game/libHs.App.Android.so /game/names.tsv
	rm -f $(GAME)/*.names.pickle

game-files: game-extract game-index
