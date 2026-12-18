CARGO ?= cargo
PYTHON ?= python3

include ../make/ram-build.mk

CARGO_TARGET_DIR := $(call ram_cargo_target_dir,style-debugger-rust-slint)
ifneq ($(CARGO_TARGET_DIR),)
export CARGO_TARGET_DIR
endif
TARGET_DIR := $(if $(CARGO_TARGET_DIR),$(CARGO_TARGET_DIR),target)$(if $(CARGO_BUILD_TARGET),/$(CARGO_BUILD_TARGET))
BIN := $(TARGET_DIR)/debug/style-debugger-slint
RELEASE_BIN := $(TARGET_DIR)/release/style-debugger-slint
APP_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))

.PHONY: all tokens app run build-release lint fmt fmt-check test snapshot snapshot-items snapshot-update install clean

all: app

# The Slint global is compiled into the UI, so it has to exist before cargo
# parses `ui/main.slint`. The generator owns the file; this only asks the
# repository target for a fresh copy.
tokens:
	@$(MAKE) -C $(APP_ROOT) generate-tokens

app: tokens
	$(CARGO) build

run: app
	$(BIN)

build-release: tokens
	$(CARGO) build --release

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
