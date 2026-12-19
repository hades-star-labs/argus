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

.PHONY: help api-gen wiki-extract candidates sim-harness sim-bundle go-build go-test lint vuln check tools-update userland-image pilot-build pilot-test pilot-layers \
        pilot-fastforward pilot-names pilot-keycheck keyscan scan harness-image game-data harness-build harness lab lab-tool capture-build capture capture-test capture-record replay simulator viewer-art wiki-build wiki-parity wiki-scan wiki-up wiki-down lint-cpp format-cpp \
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
	@echo "harness-build      build the harness that runs the game's own logic (MODE, ARGS: make harness)"
	@echo "lab                play a simulated star with it (STAR, LEVEL, SEED, FLEET)"
	@echo "lab-tool           compare strategies, try modules, report on stars (TOOL=..., ARGS=...; tools/README.md)"
	@echo "capture-build      build the capture tool; capture-test checks it"
	@echo "capture            run it on recordings (MODE=rebuild|decode|show ARGS=...)"
	@echo "capture-record     record a game client on this machine (INTO=<folder>)"
	@echo "replay             watch a replay (FILE=..., or SESSION=... REPLAY_STAR=...)"
	@echo "simulator          the simulator, on port 7100"
	@echo "api-gen            generate the API's Go server and client from api/openapi.yaml"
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
	  && go get -tool golang.org/x/vuln/cmd/govulncheck@latest && go get -tool github.com/ogen-go/ogen/cmd/ogen@latest \
	  && go mod tidy'

# The API's Go server and client, generated from api/openapi.yaml; the module then takes ogen's runtime at the
# generator's version.
api-gen: | $(CACHE)/go
	$(GO_TOOL) ogen --target internal/api/oas --package oas --clean api/openapi.yaml
	$(GO_RUN) sh -c 'go get github.com/ogen-go/ogen@$$(go list -modfile=tools/go/go.mod -m -f "{{.Version}}" github.com/ogen-go/ogen) && go mod tidy'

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

# The main pass over this many processes at once (engine/tests/run.sh); 1 runs it in one.
SHARDS ?= 8
pilot-test:
	$(PILOT_RUN) -e SHARDS=$(SHARDS) -v $(RECORDINGS):/w:ro -v $(GOLDEN):/golden:ro -e HADES_GOLDEN=/golden \
	  -v $(CURDIR)/protocol:/protocol:ro -e HADES_PROTOCOL=/protocol \
	  -v $(CURDIR)/engine/tests/run.sh:/run.sh:ro -v $(PILOT_OUT)/log:/log $(USERLAND) \
	  /run.sh /out/pilot-tests /log/pilot-tests.log $(ARGS)
	@echo "full output: $(PILOT_OUT)/log/pilot-tests.log"

# Writes its result into the session folder, so the recordings are mounted writable here.
pilot-fastforward:
	$(PILOT_RUN) -v $(RECORDINGS):/w $(USERLAND) /out/argus-pilot fastforward $(PILOT_ARGS) --in /w/$(SESSION)

# A recorded star's last visit rebuilt, then played on MINUTES (default 60) with no new orders: its losses by side.
pilot-lookahead:
	@test -n "$(SESSION)" -a -n "$(STAR)" || { echo "usage: make pilot-lookahead SESSION=<folder> STAR=<star id> [MINUTES=60]"; exit 1; }
	$(PILOT_RUN) -v $(RECORDINGS):/w:ro $(USERLAND) /out/argus-pilot fastforward $(PILOT_ARGS) --in /w/$(SESSION) --star $(STAR) --ahead $(or $(MINUTES),60)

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

# The wiki's art, fonts, tables and models exported from a build's Unity data (UNITY: the folder UnityPy loads, such as
# a decoded base APK's assets/bin/Data) into EXTRACT, never over data/site: the wiki's inputs change only by hand, as
# site/README.md says which build each comes from.
UNITYPY_IMAGE := argus/unitypy:local
EXTRACT       ?= $(CACHE)/site-extract
UNITYPY_RUN    = docker run --rm --network none -u $(ARGUS_USER) -e HOME=/tmp -v $(CURDIR)/site/scripts:/scripts:ro
wiki-extract:
	@test -n "$(UNITY)" || { echo "usage: make wiki-extract UNITY=<Unity data folder> [EXTRACT=<out>]"; exit 1; }
	docker build -q -t $(UNITYPY_IMAGE) -f site/docker/Dockerfile.unitypy site/docker >/dev/null
	mkdir -p $(EXTRACT)/textassets $(EXTRACT)/sprites $(EXTRACT)/sprites-web $(EXTRACT)/fonts $(EXTRACT)/models
	for step in textassets:export_textassets.py sprites:export_all_sprites.py fonts:export_fonts.py models:export_models.py; do \
	  $(UNITYPY_RUN) -v $(abspath $(UNITY)):/data:ro -v $(EXTRACT)/$${step%%:*}:/o $(UNITYPY_IMAGE) \
	    python -I /scripts/$${step#*:} /data /o || exit 1; done
	$(UNITYPY_RUN) -v $(EXTRACT):/x $(UNITYPY_IMAGE) python -I /scripts/web_sprites.py /x/sprites /x/sprites-web 480
	$(UNITYPY_RUN) -v $(EXTRACT):/x $(UNITYPY_IMAGE) python -I -c 'from PIL import Image; \
	  Image.open("/x/sprites/dark_nebula_splash.png").convert("RGB").save("/x/dark_nebula_splash.jpg", quality=82, optimize=True, progressive=True)'

wiki-up:
	@test -f $(WIKI)/index.html || { echo "no wiki yet: make wiki-build"; exit 1; }
	docker compose up -d wiki

wiki-down:
	docker compose rm -sf wiki

# The game's own logic, offline: the last build with .NET assemblies (data/managed) on its data tables (data/site).
DOTNET_SDK    := mcr.microsoft.com/dotnet/sdk:10.0.402-noble
HARNESS_IMAGE := argus/harness:local
DOTNET_OUT    := $(CACHE)/dotnet
GAME_DATA     := $(CACHE)/gamedata
LAB           ?= $(HOME)/hades-lab
CAPTURES      ?= $(HOME)/hades-captures
DOTNET_BUILD  = docker run --rm --network none -u $(ARGUS_USER) -e HOME=/home -e NUGET_PACKAGES=/home/nuget \
                -v $(CURDIR):/src:ro -v $(CURDIR)/data/managed:/managed:ro -v $(DOTNET_OUT):/build -v $(DOTNET_OUT)/home:/home \
                $(DOTNET_SDK) dotnet build /src/$(1) -c Release -p:GameManaged=/managed -p:BaseIntermediateOutputPath=/build/obj/$(2)/ -o /build/$(2)
DOTNET_RUN    = docker run --rm --network none -u $(ARGUS_USER) -e HOME=/tmp -v $(DOTNET_OUT):/build:ro -v $(GAME_DATA):/data:ro

harness-image:
	docker build -q -t $(HARNESS_IMAGE) docker/harness

# The folder the harness and the capture tool read: the tables as the game names them, strategies and spawn plans.
game-data:
	mkdir -p $(GAME_DATA)/csv $(GAME_DATA)/strategies $(GAME_DATA)/spawn-plans
	for table in $(SITE_DATA)/textassets/*.txt; do cp "$$table" "$(GAME_DATA)/csv/$$(basename "$$table" .txt).csv"; done
	for from in harness/strategies data/strategies; do [ ! -d $$from ] || cp -R $$from/. $(GAME_DATA)/strategies/; done
	[ ! -d data/spawn-plans ] || cp -R data/spawn-plans/. $(GAME_DATA)/spawn-plans/

harness-build: harness-image game-data
	mkdir -p $(DOTNET_OUT)/home
	$(call DOTNET_BUILD,harness/Harness.csproj,harness)

capture-build: harness-image game-data
	mkdir -p $(DOTNET_OUT)/home
	$(call DOTNET_BUILD,capture/Capture.csproj,capture)

# MODE and ARGS as harness/README.md lists them, such as MODE=duel ARGS='11 1 12345 --guards DarkHydra'.
harness:
	mkdir -p $(LAB)
	$(DOTNET_RUN) -v $(LAB):/lab $(HARNESS_IMAGE) /build/harness/Harness $(MODE) /data $(ARGS)

# One simulated star, played by strategies and written to $(LAB) for `make replay`.
STAR  ?= drs
LEVEL ?= 11
SEED  ?= 12345
FLEET ?= solitude-regen
comma := ,
LAB_RUN = $(STAR)$(LEVEL)-$(SEED)-$(subst /,-,$(subst $(comma),+,$(FLEET)))
LAB_STRATEGIES = $(subst $(comma),$(comma)/data/strategies/$(STAR)/,/data/strategies/$(STAR)/$(subst $(comma),.json$(comma),$(FLEET))).json
LAB_SPAWNS = $(if $(wildcard data/spawn-plans/$(STAR)$(LEVEL).json),--spawns /data/spawn-plans/$(STAR)$(LEVEL).json)
lab:
	@$(MAKE) -s harness MODE=run ARGS="$(LEVEL) $(if $(filter drs,$(STAR)),1,0) $(SEED) --ships 3 --strategies $(LAB_STRATEGIES) $(LAB_SPAWNS) --replay /lab/$(LAB_RUN).json $(ARGS)"
	@echo "watch it: make replay FILE=$(LAB)/$(LAB_RUN).json"

# The lab's analysis (tools/README.md), such as TOOL=lab_compare ARGS='--level 11 --seeds 12345,1 --fleet rush'.
lab-tool: game-data
	mkdir -p $(LAB) data/strategies/drs/generated data/strategies/rs/generated $(GAME_DATA)/strategies/drs/generated $(GAME_DATA)/strategies/rs/generated
	$(DOTNET_RUN) -e PYTHONDONTWRITEBYTECODE=1 -v $(CURDIR)/tools/lab:/tools:ro -v $(LAB):/lab -v $(CAPTURES):/captures:ro \
	  -v $(CURDIR)/data/strategies/drs/generated:/data/strategies/drs/generated -v $(CURDIR)/data/strategies/rs/generated:/data/strategies/rs/generated \
	  $(HARNESS_IMAGE) python3 -I /tools/$(TOOL).py $(ARGS)

# The capture tool on recordings (/captures): MODE=rebuild ARGS='--in /captures/<session> --star <id>', or decode, show.
capture:
	$(DOTNET_RUN) -v $(CAPTURES):/captures $(HARNESS_IMAGE) /build/capture/Capture $(MODE) --data /data $(ARGS)

capture-test:
	mkdir -p $(CACHE)/capture-test
	$(DOTNET_RUN) -v $(CACHE)/capture-test:/test $(HARNESS_IMAGE) /build/capture/Capture selftest --data /data --out /test

# Between a game client on this machine and the server, looked up past the hosts file (capture/README.md).
capture-record:
	mkdir -p $(CAPTURES)/$(INTO)
	docker run --rm --init --name argus-capture -u $(ARGUS_USER) -e HOME=/tmp -v $(DOTNET_OUT):/build:ro -v $(GAME_DATA):/data:ro \
	  -v $(CURDIR)/data/managed:/managed:ro -v $(CAPTURES):/captures -p 127.0.0.1:13990:13990 -p 127.0.0.1:25565:25565 $(HARNESS_IMAGE) \
	  /build/capture/Capture proxy --data /data --out /captures/$(INTO) --server "$$(dig +short prod.hadesstar.com A @1.1.1.1 | head -1)" --client-lib /managed/client_lib.dll

# The viewers, on this machine only. FILE: a replay from `make lab`. SESSION and REPLAY_STAR: a rebuilt recording.
REPLAY_PORT ?= 6943
SIM_PORT    ?= 7100
VIEWER_RUN   = docker run --rm --init -u $(ARGUS_USER) -e HOME=/tmp -e PYTHONDONTWRITEBYTECODE=1 -v $(CURDIR):/src:ro
replay:
	$(VIEWER_RUN) --name argus-replay -p 127.0.0.1:$(REPLAY_PORT):6943 -v $(if $(FILE),$(dir $(abspath $(FILE))),$(CAPTURES)):/replays:ro $(HARNESS_IMAGE) \
	  python3 -I /src/capture/replay/serve.py --host 0.0.0.0 $(if $(REPLAY_STAR),--star $(REPLAY_STAR)) /replays/$(if $(FILE),$(notdir $(FILE)),$(SESSION))

simulator:
	mkdir -p $(LAB)/sim
	$(VIEWER_RUN) --name argus-simulator -p 127.0.0.1:$(SIM_PORT):7100 -v $(DOTNET_OUT):/build:ro -v $(GAME_DATA):/data:ro -v $(LAB)/sim:/lab -v $(CAPTURES):/captures $(HARNESS_IMAGE) \
	  python3 -I /src/capture/replay/sim_serve.py --host 0.0.0.0 --lab /lab --captures /captures --harness /build/harness/Harness --data /data

# Pictures of a scan dry run's candidate finishes and a page to pick one (tools/candidates): SESSION names a folder of
# $(RECORDINGS)/candidates, or CANDIDATES a folder elsewhere. The pictures and page are written into that folder.
CANDIDATES_IMAGE := argus/candidates:local
candidates:
	@test -n "$(CANDIDATES)$(SESSION)" || { echo "usage: make candidates SESSION=<folder of $(RECORDINGS)/candidates> [ARGS=...]"; exit 1; }
	@test -f $(CACHE)/viewer-art/art.json || { echo "no viewer art: make viewer-art first"; exit 1; }
	docker build -q -t $(CANDIDATES_IMAGE) docker/candidates >/dev/null
	docker run --rm --init --network none --shm-size 512m --tmpfs /tmp -u $(ARGUS_USER) -e HOME=/tmp -e PYTHONDONTWRITEBYTECODE=1 \
	  -v $(CURDIR):/src:ro -v $(CACHE)/viewer-art:/art:ro -v $(or $(CANDIDATES),$(RECORDINGS)/candidates/$(SESSION)):/folder \
	  $(CANDIDATES_IMAGE) python3 -I /src/tools/candidates/candidates.py /folder $(ARGS)

# The wiki and the simulator in one zip for a private PHP host (tools/sim-bundle/README.md): build/hades-sim.zip. The
# harness is published self-contained for linux-x64, so this step fetches the .NET runtime pack and has the network.
sim-harness: harness-image game-data
	mkdir -p $(DOTNET_OUT)/home $(DOTNET_OUT)/harness-linux
	docker run --rm -u $(ARGUS_USER) -e HOME=/home -e NUGET_PACKAGES=/home/nuget \
	  -v $(CURDIR):/src:ro -v $(CURDIR)/data/managed:/managed:ro -v $(DOTNET_OUT):/build -v $(DOTNET_OUT)/home:/home \
	  $(DOTNET_SDK) dotnet publish /src/harness/Harness.csproj -c Release -r linux-x64 --self-contained true \
	  -p:InvariantGlobalization=true -p:PublishReadyToRun=true -p:GameManaged=/managed \
	  -p:BaseIntermediateOutputPath=/build/obj/harness-linux/ \
	  -p:BaseOutputPath=/build/bin/harness-linux/ -o /build/harness-linux
	@test ! -e $(DOTNET_OUT)/harness-linux/client_lib.dll || { echo "client_lib.dll is in the harness build"; exit 1; }

sim-bundle: sim-harness
	@test -f $(WIKI)/index.html || { echo "no wiki in $(WIKI): make wiki-build first"; exit 1; }
	mkdir -p build
	$(VIEWER_RUN) --network none -v $(WIKI):/wiki:ro -v $(DOTNET_OUT)/harness-linux:/harness:ro \
	  -v $(GAME_DATA):/data:ro -v $(CAPTURES):/captures -v $(CURDIR)/build:/out $(HARNESS_IMAGE) \
	  python3 -I /src/tools/sim-bundle/bundle.py --wiki /wiki --harness /harness --data /data --captures /captures \
	  --out /out/hades-sim.zip
	@# What goes into the zip, unpacked: the scan reads folders, and a compressed zip's bytes would prove nothing.
	for from in $(WIKI) $(DOTNET_OUT)/harness-linux $(GAME_DATA) $(CAPTURES)/flare-sim $(SITE_DATA)/sprites-web \
	  $(SITE_DATA)/models $(SITE_DATA)/fonts; do \
	  $(PILOT_RUN) -v $$from:/scan:ro $(USERLAND) /out/argus-pilot keyscan $(PILOT_ARGS) --path /scan || exit 1; done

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

# The service's image; the trial builds and runs its own (SERVICE_IMAGE=argus/service:trial), leaving the live one be.
SERVICE_IMAGE ?= argus/service:local
service-image: | $(CACHE)/go
	rm -rf $(CACHE)/image && mkdir -p $(CACHE)/image/game $(CACHE)/image/viewer
	cp $(GAME)/libHs.App.Android.so $(GAME)/names.tsv $(CACHE)/image/game/
	cp $(PILOT_OUT)/argus-pilot $(CACHE)/image/
	$(GO_DOCKER) -e CGO_ENABLED=0 -e GOOS=linux -e GOARCH=arm64 $(GO_IMAGE) go build -trimpath -buildvcs=false -o .cache/bin/android/ ./cmd/argus-service
	cp $(CACHE)/bin/android/argus-service $(CACHE)/image/
	cp -R $(CACHE)/viewer-art/. viewer/ $(CACHE)/image/viewer/
	docker build --platform linux/arm64 -t $(SERVICE_IMAGE) -f docker/pilot/Dockerfile $(CACHE)/image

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
	  sh -c 'python3 -I /src/grafana/dashboard.py && python3 -I /src/grafana/qs_dashboard.py && python3 -I /src/grafana/ws_dashboard.py'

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
TRIAL_COMPOSE := ARGUS_IMAGE=$(SERVICE_IMAGE) ARGUS_STATE=$(TRIAL)/state ARGUS_METRICS=$(TRIAL)/metrics ARGUS_IDLE=yes \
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
