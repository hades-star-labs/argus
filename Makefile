# Every target runs in Docker; the host needs only docker, make and git (docs/restructure.md).
CACHE       ?= $(CURDIR)/.cache
DATA        ?= $(CURDIR)/data

# Go: the pinned toolchain image. Module and build caches live in .cache/go, so runs are fast and the host stays clean.
GO_IMAGE    := golang:1.27.5@sha256:69a66737734b5ce5a8fd0d5f4a6f2cfa052d4c5771d9617947b0603680551deb
GO_DOCKER   := docker run --rm -u $(shell id -u):$(shell id -g) -e HOME=/tmp \
               -e GOMODCACHE=/cache/mod -e GOCACHE=/cache/build -e GOLANGCI_LINT_CACHE=/cache/lint \
               -v $(CURDIR):/src -v $(CACHE)/go:/cache -w /src
GO_RUN      := $(GO_DOCKER) $(GO_IMAGE)
# Dev tools are pinned in their own module (tools/go/go.mod), so the app's go.mod never depends on them.
GO_TOOL     := $(GO_RUN) go tool -modfile=tools/go/go.mod

.PHONY: help go-build go-test lint vuln check tools-update userland-image pilot-build pilot-test pilot-layers \
        pilot-fastforward pilot-names pilot-keycheck keyscan scan viewer-art wiki-build wiki-parity wiki-scan wiki-up wiki-down lint-cpp format-cpp \
        service-image service-up service-down service-update service-logs service catch-up metrics-up metrics-down dashboards-test \
        dashboards proxy-up proxy-trust status trial-up trial-down phone-pair game-pull game-import game-extract game-index game-files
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
	@echo "lint-cpp           clang-format check and clang-tidy over the engine"
	@echo "format-cpp         lay the engine's code out (clang-format)"
	@echo "pilot-fastforward  fast-forward a recording (SESSION=<folder in the recordings>)"
	@echo "pilot-names        list the game names the pilot uses that the build lacks"
	@echo "pilot-keycheck     fingerprint the game's startup encryption (never prints the key)"
	@echo "keyscan            check the repository for the game's startup key"
	@echo "scan               keyscan, and other players' names, keys and tokens"
	@echo "service-image      build the service's image from the built pilot"
	@echo "service-up         start the service (it logs in on its schedule)"
	@echo "service-down       leave the game and stop the service"
	@echo "service-update     rebuild the image and restart the service at a safe moment"
	@echo "service-logs       the service's log (LINES=<n>)"
	@echo "service            a command to the service (DO='status', DO='pause 2h'; DO=help lists them)"
	@echo "catch-up           fill the metrics in for the time nothing ran (SINCE=<yyyy-mm-dd>)"
	@echo "metrics-up         start or update VictoriaMetrics and Grafana"
	@echo "metrics-down       stop them; stored data stays"
	@echo "dashboards-test    run the dashboard generators' tests"
	@echo "dashboards         generate the Grafana dashboards"
	@echo "proxy-up           start the proxy: https://grafana.argus.localhost, https://viewer.argus.localhost"
	@echo "proxy-trust        fetch the proxy's local certificate and show how to trust it"
	@echo "status             the stack's containers"
	@echo "trial-up           the whole stack beside the live one, on other ports, never logging in"
	@echo "trial-down         remove the trial"
	@echo "viewer-art         export the game art the viewer draws with, for service-image"
	@echo "wiki-build         build the wiki into build/wiki (REPLAY=<folder>: with that replay, unlinked)"
	@echo "wiki-parity        check the browser's fight model against the generator's"
	@echo "wiki-scan          search the built wiki for the game's startup key"
	@echo "wiki-up            serve the wiki at wiki.<domain>, behind the proxy"
	@echo "wiki-down          stop serving it"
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

CPP_TOOLS := docker run --rm --platform linux/arm64 --network none -w /src

lint-cpp:
	$(CPP_TOOLS) -v $(CURDIR)/engine:/src:ro $(USERLAND) make -s OUT=/tmp/none -k format-check tidy

format-cpp:
	$(CPP_TOOLS) -v $(CURDIR)/engine:/src $(USERLAND) make -s OUT=/tmp/none format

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

# The wiki: built from data/site (site/README.md) into build/wiki. REPLAY names a folder of $(RECORDINGS)/site to publish
# with it, unlinked.
SITE_DATA   := $(CURDIR)/data/site
WIKI        := $(CURDIR)/build/wiki
PYTHON      := python:3.12-slim
SITE_RUN    := docker run --rm --network none -u $(shell id -u):$(shell id -g) -v $(CURDIR)/site:/site:ro -v $(SITE_DATA):/in:ro
SITE_INPUTS := /in/textassets /in/sprites-web /in/fonts/RobotoCondensed-Regular.ttf /in/dark_nebula_splash.jpg
SITE_GAME   := /in/decoded/com.ParallelSpace.Cerberus2 /in/il2cpp

wiki-build:
	mkdir -p $(WIKI)
	$(SITE_RUN) -v $(WIKI):/out $(if $(REPLAY),-v $(RECORDINGS)/site/$(REPLAY):/replay/$(REPLAY):ro) $(PYTHON) \
	  python3 -I /site/scripts/build_site.py $(SITE_INPUTS) /out $(SITE_GAME) $(if $(REPLAY),/replay/$(REPLAY))

# The browser's fight model against the generator's: every sampled fight and search must agree.
wiki-parity:
	rm -rf $(CACHE)/parity && mkdir -p $(CACHE)/parity/site
	$(SITE_RUN) -v $(CACHE)/parity:/work $(PYTHON) \
	  python3 -I /site/scripts/sim_parity.py $(SITE_INPUTS) /work/site $(SITE_GAME) /work
	$(SITE_RUN) -v $(CACHE)/parity:/work:ro node:24-slim node /site/scripts/sim_parity.js /work

# The built wiki, archives included, holds neither the startup key nor the IV.
wiki-scan:
	$(PILOT_RUN) -v $(WIKI):/scan:ro $(USERLAND) /out/argus-pilot keyscan $(PILOT_ARGS) --path /scan

wiki-up:
	@test -f $(WIKI)/index.html || { echo "no wiki yet: make wiki-build"; exit 1; }
	docker compose up -d wiki

wiki-down:
	docker compose rm -sf wiki

# Everything to check before a push. The names come from the recordings and are never printed.
scan: keyscan | $(CACHE)/go
	$(GO_DOCKER) -v $(RECORDINGS):/recordings:ro $(GO_IMAGE) go run ./cmd/argus scan . /recordings/qs /recordings/live /recordings/candidates

# The game's files: fetched into .cache/downloads/<build>, derived into .cache/game/<build>. Never in git.
ADB_IMAGE   := argus/adb:local
INDEX_IMAGE := argus/name-index:local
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
	docker build -q -t $(INDEX_IMAGE) docker/name-index
	docker run --rm --network none -u $(shell id -u):$(shell id -g) -e TMPDIR=/game \
	  -v $(CURDIR)/pipeline/name-index:/name-index:ro -v $(GAME):/game $(INDEX_IMAGE) \
	  python3 /name-index/index.py /game/libHs.App.Android.so /game/names.tsv
	rm -f $(GAME)/*.names.pickle

game-files: game-extract game-index

# The stack (compose.yaml). The account's state, the recordings and the stored metrics are outside the repository.
CAPTURES    ?= $(HOME)/hades-captures
STATE       ?= $(CAPTURES)/watcher-state
METRICS     ?= $(CAPTURES)/metrics
export ARGUS_STATE      ?= $(STATE)
export ARGUS_RECORDINGS ?= $(RECORDINGS)
export ARGUS_PLAN       ?= $(CAPTURES)/argus-plan
export ARGUS_METRICS    ?= $(METRICS)
export ARGUS_ART        ?= $(METRICS)/art
export ARGUS_USER       ?= $(shell id -u):$(shell id -g)
METRICS_SERVICES := victoriametrics grafana
DASHBOARD_PYTHON := docker run --rm --network none -u $(ARGUS_USER) -e PYTHONDONTWRITEBYTECODE=1 -v $(CURDIR):/src:ro
# Containers of the old project's tree that hold the account's login, the ports or the metrics store.
OLD_SERVICE := hades-watcher-service
OLD_METRICS := hades-metrics-vm

# Fails when container $(1) is running.
refuse_beside = @if [ -n "$$(docker ps -q --filter name=^$(1)$$)" ]; then echo "$(1) is running: stop it first"; exit 1; fi

# The game's art for the viewer, from data/site (site/README.md) into .cache/viewer-art.
viewer-art: | $(CACHE)/go
	rm -rf $(CACHE)/viewer-art
	$(GO_RUN) go run ./cmd/argus viewer-art data/site .cache/viewer-art

service-image: | $(CACHE)/go
	rm -rf $(CACHE)/image && mkdir -p $(CACHE)/image/game $(CACHE)/image/viewer
	cp $(GAME)/libHs.App.Android.so $(GAME)/names.tsv $(CACHE)/image/game/
	cp $(PILOT_OUT)/argus-pilot $(CACHE)/image/
	$(GO_DOCKER) -e CGO_ENABLED=0 -e GOOS=linux -e GOARCH=arm64 $(GO_IMAGE) go build -trimpath -buildvcs=false -o .cache/bin/android/ ./cmd/argus-service
	cp $(CACHE)/bin/android/argus-service $(CACHE)/image/
	cp -R $(CACHE)/viewer-art/. viewer/ $(CACHE)/image/viewer/
	docker build --platform linux/arm64 -t argus/service:local -f docker/pilot/Dockerfile $(CACHE)/image

# One login per account at a time, so it never starts beside another service on the same state.
service-up:
	$(call refuse_beside,$(OLD_SERVICE))
	@test -f $(STATE)/login.info || { echo "no account linked in $(STATE)"; exit 1; }
	mkdir -p $(STATE)/csv && for t in $(GAME)/tables/csv/*.csv; do [ -f $(STATE)/csv/$${t##*/} ] || cp $$t $(STATE)/csv/; done
	docker compose up -d service

service-down:
	docker compose stop service && docker compose rm -f service

service-update: service-image
	$(MAKE) service DO=wait-ready
	$(MAKE) service-up

LINES ?= 40
service-logs:
	@docker compose logs --no-log-prefix service | grep -v A64_HOOK | tail -$(LINES)

# The API is on the host's own address; from a container that is host.docker.internal.
API ?= http://host.docker.internal:7300
DO  ?= status
service: | $(CACHE)/go
	@$(GO_RUN) go run ./cmd/argus service -api $(API) $(DO)

metrics-up:
	$(call refuse_beside,$(OLD_METRICS))
	mkdir -p $(METRICS)/vm $(METRICS)/grafana $(ARGUS_ART) && chmod 700 $(METRICS)
	@test -f $(METRICS)/grafana-admin-password || (umask 077; openssl rand -hex 16 | tr -d '\n' > $(METRICS)/grafana-admin-password)
	docker compose up -d $(METRICS_SERVICES)

metrics-down:
	docker compose stop $(METRICS_SERVICES) && docker compose rm -f $(METRICS_SERVICES)

# Has the game tick the star through each time away that has no record yet, then sends the recorded history to
# VictoriaMetrics. Offline: it reads the recordings, never logs in, and can run beside the service or without it.
catch-up:
	docker compose run --rm --no-deps -T --entrypoint /app/argus-service service catch-up $(if $(SINCE),-since $(SINCE)) \
	  -- /app/argus-pilot fastforward --library /game/libHs.App.Android.so --index /game/names.tsv

dashboards-test:
	$(DASHBOARD_PYTHON) python:3.12-slim sh -c 'cp -r /src/grafana /tmp/ && python3 -I /tmp/grafana/test_dashboards.py'

dashboards:
	$(DASHBOARD_PYTHON) -v $(CURDIR)/grafana/dashboards:/src/grafana/dashboards python:3.12-slim \
	  sh -c 'python3 -I /src/grafana/dashboard.py && python3 -I /src/grafana/qs_dashboard.py'

proxy-up:
	docker compose up -d proxy

proxy-trust:
	docker compose cp proxy:/data/caddy/pki/authorities/local/root.crt $(CACHE)/proxy-root.crt
	@echo "trust it for this account with:"
	@echo "  security add-trusted-cert -r trustRoot -k ~/Library/Keychains/login.keychain-db $(CACHE)/proxy-root.crt"

status:
	@docker compose ps -a

# The trial: its own state and store, no account, --idle, the real recordings read-only for the metrics alone.
TRIAL := $(CACHE)/trial
TRIAL_COMPOSE := ARGUS_STATE=$(TRIAL)/state ARGUS_METRICS=$(TRIAL)/metrics ARGUS_IDLE=yes \
                 ARGUS_HTTP_PORT=10080 ARGUS_HTTPS_PORT=10443 ARGUS_API_PORT=17300 ARGUS_VM_PORT=18430 \
                 TRIAL_OUT=$(TRIAL)/captures \
                 docker compose -p argus-trial -f compose.yaml -f compose.trial.yaml
trial-up:
	mkdir -p $(TRIAL)/state/csv $(TRIAL)/captures $(TRIAL)/metrics/vm $(TRIAL)/metrics/grafana
	cp $(GAME)/tables/csv/*.csv $(TRIAL)/state/csv/
	printf trial > $(TRIAL)/metrics/grafana-admin-password
	$(TRIAL_COMPOSE) up -d

trial-down:
	$(TRIAL_COMPOSE) down
	rm -rf $(TRIAL)
