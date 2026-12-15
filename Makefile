# Every target runs in Docker; the host needs only docker, make and git (docs/restructure.md).
ARGUS_CACHE ?= $(HOME)/Library/Caches/argus
ARGUS_DATA  ?= $(HOME)/Library/Application Support/argus
CAPTURES    ?= $(HOME)/hades-captures

.PHONY: help
help:
	@echo "Skeleton only: targets arrive phase by phase (docs/restructure.md)."
