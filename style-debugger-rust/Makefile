CARGO ?= cargo

include ../make/ram-build.mk

CARGO_TARGET_DIR := $(call ram_cargo_target_dir,style-debugger-rust)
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
APP_VERSION := $(shell python3 "$(COMPONENT_DIR)/../scripts/manifest-version.py" --manifest "$(RELEASE_MANIFEST)" --app style-debugger-rust 2>/dev/null)
APP_BUILD_CHANNEL ?= development
export COMMONUI_BUILD_INFO_VERSION := $(APP_VERSION)
export COMMONUI_BUILD_INFO_COMMIT := $(GIT_COMMIT)
export COMMONUI_BUILD_INFO_BRANCH := $(GIT_BRANCH)
export COMMONUI_BUILD_INFO_CHANNEL := $(APP_BUILD_CHANNEL)
TARGET_DIR := $(if $(CARGO_TARGET_DIR),$(CARGO_TARGET_DIR),target)$(if $(CARGO_BUILD_TARGET),/$(CARGO_BUILD_TARGET))
BIN := $(TARGET_DIR)/debug/style-debugger-rust
RUNTIME_ARCHIVE := $(TARGET_DIR)/release/style-debugger-rust-runtime.zip

QMLTESTRUNNER ?= qmltestrunner
PYTHON ?= python3
APP_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
COMMON_UI := $(abspath $(APP_DIR)/../libs/common-qt-qml)
COMMON_UI_NATIVE_BUILD := /tmp/commonui-rust-native-$(shell id -u)
COMMONUI_DEV_BUILD := $(if $(filter 1 true yes on,$(DEV)),ON,OFF)

.PHONY: all app run build-native build-release bundle-runtime lint fmt test snapshot snapshot-update install install-native clean

all: app

app: build-native
	$(CARGO) build

build-native:
	$(MAKE) -C "$(COMMON_UI)" build-native NATIVE_BUILD_DIR="$(COMMON_UI_NATIVE_BUILD)" \
		COMMONUI_DEV_BUILD="$(COMMONUI_DEV_BUILD)"

run: app
	COMMON_UI_NATIVE_IMPORT_PATH="$(COMMON_UI_NATIVE_BUILD)" $(BIN)

build-release:
	$(MAKE) -C "$(COMMON_UI)" build-native NATIVE_BUILD_DIR="$(COMMON_UI_NATIVE_BUILD)" \
		COMMONUI_DEV_BUILD="$(COMMONUI_DEV_BUILD)"
	$(CARGO) build --release
	$(MAKE) bundle-runtime

bundle-runtime:
	python3 scripts/bundle_runtime.py --output "$(RUNTIME_ARCHIVE)" \
		--app-qml "$(APP_DIR)/src/qml" \
		--common-ui-qml "$(COMMON_UI)/CommonUi" \
		--common-ui-native-module "$(COMMON_UI_NATIVE_BUILD)/CommonUi" \
		--watchers-module "$(COMMON_UI_NATIVE_BUILD)/Watchers"

lint:
	$(CARGO) clippy --all-targets -- -D warnings

fmt:
	$(CARGO) fmt

fmt-check:
	$(CARGO) fmt -- --check

test:
	@echo "Skipping tests for experimental style-debugger-rust."

snapshot: build-native
	@echo "=== Snapshot parity ==="
	@COMMON_UI_NATIVE_IMPORT_PATH="$(COMMON_UI_NATIVE_BUILD)" $(PYTHON) "$(APP_DIR)/tests/snapshot_test.py"

# Only after reviewing the render: this rewrites tests/snapshots/baselines/.
snapshot-update:
	@$(PYTHON) "$(APP_DIR)/tests/snapshot_test.py" --update $(ARGS)

install: app
	$(MAKE) install-native
	$(call install_symlink,style-debugger-rust.desktop,$(HOME)/.local/share/applications/style-debugger-rust.desktop)
	$(call install_binary,$(BIN),$(HOME)/.local/bin/style-debugger-rust,style-debugger-rust)
	$(call refresh_desktop_database)

install-native: build-native
	$(MAKE) -C "$(COMMON_UI)" install-native NATIVE_BUILD_DIR="$(COMMON_UI_NATIVE_BUILD)" \
		QML_NATIVE_INSTALL_PREFIX="$(HOME)/.local" COMMONUI_DEV_BUILD="$(COMMONUI_DEV_BUILD)"

clean:
	$(CARGO) clean
