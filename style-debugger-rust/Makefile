CARGO ?= cargo

include ../make/ram-build.mk

CARGO_TARGET_DIR := $(call ram_cargo_target_dir,style-debugger-rust)
ifneq ($(CARGO_TARGET_DIR),)
export CARGO_TARGET_DIR
endif
TARGET_DIR := $(if $(CARGO_TARGET_DIR),$(CARGO_TARGET_DIR),target)$(if $(CARGO_BUILD_TARGET),/$(CARGO_BUILD_TARGET))
BIN := $(TARGET_DIR)/debug/style-debugger-rust
RUNTIME_ARCHIVE := $(TARGET_DIR)/release/style-debugger-rust-runtime.zip

QMLTESTRUNNER ?= qmltestrunner
PYTHON ?= python3
APP_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
COMMON_UI := $(abspath $(APP_DIR)/../libs/common-qt-qml)
COMMON_UI_NATIVE_BUILD := /tmp/commonui-rust-native-$(shell id -u)

.PHONY: all app run build-native build-release bundle-runtime lint fmt test snapshot snapshot-update install install-native clean

all: app

app: build-native
	$(CARGO) build

build-native:
	$(MAKE) -C "$(COMMON_UI)" build-native NATIVE_BUILD_DIR="$(COMMON_UI_NATIVE_BUILD)"

run: app
	COMMON_UI_NATIVE_IMPORT_PATH="$(COMMON_UI_NATIVE_BUILD)" $(BIN)

build-release:
	$(MAKE) -C "$(COMMON_UI)" build-native NATIVE_BUILD_DIR="$(COMMON_UI_NATIVE_BUILD)"
	$(CARGO) build --release
	$(MAKE) bundle-runtime

bundle-runtime:
	python3 scripts/bundle_runtime.py --output "$(RUNTIME_ARCHIVE)" \
		--app-qml "$(APP_DIR)/src/qml" \
		--common-ui-qml "$(COMMON_UI)/CommonUi" \
		--watchers-module "$(COMMON_UI_NATIVE_BUILD)/Watchers"

lint:
	$(CARGO) clippy --all-targets -- -D warnings

fmt:
	$(CARGO) fmt

fmt-check:
	$(CARGO) fmt -- --check

# Cargo tests, then the QML pages themselves: every tab has to construct and
# lay out, and the snapshot test photographs each standard tab against its
# committed baseline and the C++ original. The matrix also gets dedicated
# search-section and full-catalog QML captures beyond the C++ viewport.
test: app
	$(CARGO) test
	@echo "=== Tab pages ==="
	@# qmltestrunner resolves the pages' relative URLs against its working
	@# directory, so run it from tests/.
	@cd "$(APP_DIR)/tests" && QT_QPA_PLATFORM=offscreen $(QMLTESTRUNNER) \
		-import "$(COMMON_UI)" -import "$(COMMON_UI_NATIVE_BUILD)" -import ./snapshots/stub -input . -o -,txt
	@$(MAKE) snapshot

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
		QML_NATIVE_INSTALL_PREFIX="$(HOME)/.local"

clean:
	$(CARGO) clean
