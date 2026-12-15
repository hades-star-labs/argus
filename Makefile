# Every target runs in Docker; the host needs only docker, make and git (docs/restructure.md).
CACHE       ?= $(CURDIR)/.cache
DATA        ?= $(CURDIR)/data
CAPTURES    ?= $(HOME)/hades-captures

.PHONY: help
help:
	@echo "Skeleton only: targets arrive phase by phase (docs/restructure.md)."
