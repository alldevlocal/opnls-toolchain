# Builds the prebuilt files for the main repo (used as a submodule).
# Every directory under src/ is a tool and gets a matching directory under
# bin/ with the installed result.
#
# If /etc/issue differs from bin/.issue, every tool is rebuilt and bin/.issue
# is updated after the rebuild succeeds. If /etc/issue matches, only the tools
# whose source checksum differs from bin/<tool>/.checksum are rebuilt, and
# their checksum file is updated after the rebuild succeeds.

ROOT := $(abspath .)
BIN := $(ROOT)/bin
ISSUE_FILE := $(BIN)/.issue
TOOLS := $(notdir $(patsubst %/,%,$(wildcard src/*/)))

# Checksum of the source files of one tool directory. Build output under
# output/ and Python bytecode are ignored, because they are not sources.
CHECKSUM = cd $(1) && find . -type f \
	! -path './output/*' ! -path '*/__pycache__/*' ! -name '*.pyc' \
	-print0 | LC_ALL=C sort -z | xargs -0 cksum | cksum | cut -d' ' -f1

.PHONY: all clean build-tool utils-links
.DEFAULT_GOAL := all

all:
	@mkdir -p $(BIN)
	@set -e; \
	if ! cmp -s /etc/issue $(ISSUE_FILE) 2>/dev/null; then \
		echo "System changed: rebuilding all tools"; \
		for t in $(TOOLS); do \
			$(MAKE) --no-print-directory build-tool TOOL=$$t; \
		done; \
		cp /etc/issue $(ISSUE_FILE); \
	else \
		for t in $(TOOLS); do \
			cur=$$($(call CHECKSUM,src/$$t)); \
			old=$$(cat $(BIN)/$$t/.checksum 2>/dev/null || true); \
			if [ "$$cur" != "$$old" ]; then \
				echo "$$t changed: rebuilding"; \
				$(MAKE) --no-print-directory build-tool TOOL=$$t; \
			else \
				echo "$$t is up to date"; \
			fi; \
		done; \
	fi
	@$(MAKE) --no-print-directory utils-links

# Build and install one tool, then record its source checksum. A failed build
# stops before the checksum is written.
build-tool:
	@if [ -z "$(TOOL)" ] || [ ! -d src/$(TOOL) ]; then \
		echo "ERROR: unknown tool '$(TOOL)'" >&2; exit 1; \
	fi
	@mkdir -p $(BIN)/$(TOOL)
	@$(MAKE) --no-print-directory install-$(TOOL)
	@echo "$$($(call CHECKSUM,src/$(TOOL)))" > $(BIN)/$(TOOL)/.checksum

# The utils are plain C programs built by src/utils/Makefile.
install-utils: utils-links
	$(MAKE) -B -C src/utils BUILDDIR=$(BIN)/utils

# The Python scripts are not compiled, so bin/utils gets a symlink to each
# source file. This runs on every build so a missing link is restored.
utils-links:
	@mkdir -p $(BIN)/utils
	@for f in src/utils/*.py; do \
		[ -e "$$f" ] || continue; \
		ln -sfn ../../$$f $(BIN)/utils/$$(basename $$f); \
	done

# SDCC is downloaded, patched and built by src/sdcc/build.sh into the prefix.
install-sdcc:
	rm -rf $(BIN)/sdcc
	sh src/sdcc/build.sh $(BIN)/sdcc

clean:
	rm -rf $(BIN)
