CARGO ?= cargo
PYTHON ?= python3

include ../make/ram-build.mk

CARGO_TARGET_DIR := $(call ram_cargo_target_dir,style-debugger-rust-slint)
ifneq ($(CARGO_TARGET_DIR),)
export CARGO_TARGET_DIR
endif

# The startup update check compares installed and published release versions
# rather than source commits, so unreleased main commits do not disable a
# release. Local builds default to the development channel and skip GitHub.
RUST_VERSION_SCOPES := . ../libs/rust-common
GIT_COMMIT_BASE := $(shell git -C "$(CURDIR)" log -1 --format=%H -- $(RUST_VERSION_SCOPES) 2>/dev/null || echo "unknown")
GIT_DIRTY := $(shell { git -C "$(CURDIR)" diff --quiet HEAD -- $(RUST_VERSION_SCOPES) 2>/dev/null && test -z "$$(git -C "$(CURDIR)" ls-files --others --exclude-standard -- $(RUST_VERSION_SCOPES))"; } || printf -- '-dirty')
GIT_COMMIT := $(GIT_COMMIT_BASE)$(GIT_DIRTY)
GIT_BRANCH := $(shell git -C "$(CURDIR)" rev-parse --abbrev-ref HEAD 2>/dev/null || echo "unknown")
ifeq ($(GIT_BRANCH),HEAD)
GIT_BRANCH := $(or $(GITHUB_REF_NAME),HEAD)
endif
RELEASE_MANIFEST := $(abspath ../release-components.json)
COMPONENT_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
APP_VERSION := $(shell python3 "$(COMPONENT_DIR)/../scripts/manifest-version.py" --manifest "$(RELEASE_MANIFEST)" --app style-debugger-rust-slint 2>/dev/null)
APP_BUILD_CHANNEL ?= development
export COMMONUI_BUILD_INFO_VERSION := $(APP_VERSION)
export COMMONUI_BUILD_INFO_COMMIT := $(GIT_COMMIT)
export COMMONUI_BUILD_INFO_BRANCH := $(GIT_BRANCH)
export COMMONUI_BUILD_INFO_CHANNEL := $(APP_BUILD_CHANNEL)
TARGET_DIR := $(if $(CARGO_TARGET_DIR),$(CARGO_TARGET_DIR),target)$(if $(CARGO_BUILD_TARGET),/$(CARGO_BUILD_TARGET))
BIN := $(TARGET_DIR)/debug/style-debugger-slint
RELEASE_BIN := $(TARGET_DIR)/release/style-debugger-slint
APP_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
RUST_FEATURES := $(if $(filter 1 true yes on,$(DEV)),--features dev-build,)

.PHONY: all tokens app run build-release lint fmt fmt-check test snapshot snapshot-items snapshot-update install clean

all: app

# The Slint global is compiled into the UI, so it has to exist before cargo
# parses `ui/main.slint`. The generator owns the file; this only asks the
# repository target for a fresh copy.
tokens:
	@$(MAKE) -C $(APP_ROOT) generate-tokens

app: tokens
	$(CARGO) build $(RUST_FEATURES)

run: app
	$(BIN)

build-release: tokens
	$(CARGO) build --release $(RUST_FEATURES)

lint: tokens
	$(CARGO) clippy --all-targets -- -D warnings

fmt:
	$(CARGO) fmt

fmt-check:
	$(CARGO) fmt -- --check

test:
	@echo "Skipping tests for experimental style-debugger-rust-slint."

# Render every tab headlessly and compare with the C++ gallery references and
# the committed Slint baselines.
snapshot: app
	$(PYTHON) "$(APP_DIR)/tests/snapshot_test.py"

# One control per canvas against the C++ style's own render of that control, so
# each painter (buttons and their relief, fields, checkbox and radio marks, the
# tab shape, the group frame) is held to its own budget instead of the tab's.
snapshot-items: app
	$(PYTHON) "$(APP_DIR)/tests/component_items_test.py"

# Only after reviewing the render: this rewrites tests/snapshots/baselines/.
snapshot-update: app
	$(PYTHON) "$(APP_DIR)/tests/snapshot_test.py" --update $(ARGS)

# A debug Slint binary carries all of i-slint-core's symbols and is hundreds of
# megabytes; the installed copy is the optimized one.
install: build-release
	$(call install_binary,$(RELEASE_BIN),$(HOME)/.local/bin/style-debugger-slint,style-debugger-slint)

clean:
	$(CARGO) clean
