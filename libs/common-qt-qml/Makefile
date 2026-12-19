# The suite boots this directory the same way a Plasma widget imports it,
# builds the native file and D-Bus bridge, and runs its Qt tests. A broken
# qmldir entry or native/QML handoff fails here instead of in plasmashell.
QMLTESTRUNNER ?= qmltestrunner
MODULE_DIR := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
PYTHON ?= python3
CMAKE_BIN ?= cmake
NATIVE_DIR := $(MODULE_DIR)/native
NATIVE_BUILD_DIR ?= /tmp/commonui-watchers-native-$(shell id -u)
NATIVE_BUILD_TESTING ?= ON
QML_NATIVE_IMPORT_DIR := $(NATIVE_BUILD_DIR)
QML_NATIVE_INSTALL_PREFIX ?= $(HOME)/.local
QML_TEST_CONFIG_HOME := $(NATIVE_BUILD_DIR)/test-config
QML_TEST_CACHE_HOME := $(NATIVE_BUILD_DIR)/test-cache

# Reuse the repository's memory-aware job calculation. Direct invocations
# inherit its safe default too, and never let CMake fall back to every core.
include ../../make/ram-build.mk

.PHONY: all test test-theme snapshot snapshot-items snapshot-update test-native-install build-native install-native \
	generate-parity-matrix check-parity-matrix

all: build-native

build-native:
	@if [ -f "$(NATIVE_BUILD_DIR)/CMakeCache.txt" ] && \
		! grep -Fqx 'CMAKE_HOME_DIRECTORY:INTERNAL=$(NATIVE_DIR)' "$(NATIVE_BUILD_DIR)/CMakeCache.txt"; then \
		echo "Removing stale CMake cache in $(NATIVE_BUILD_DIR) for another checkout"; \
		rm -rf "$(NATIVE_BUILD_DIR)"; \
	fi
	$(CMAKE_BIN) -S "$(NATIVE_DIR)" -B "$(NATIVE_BUILD_DIR)" \
		-DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=$(NATIVE_BUILD_TESTING)
	$(CMAKE_BIN) --build "$(NATIVE_BUILD_DIR)" --parallel $(BUILD_JOBS)

install-native: build-native
	$(CMAKE_BIN) --install "$(NATIVE_BUILD_DIR)" --prefix "$(QML_NATIVE_INSTALL_PREFIX)"

test: build-native snapshot snapshot-items test-native-install test-theme
	@echo "=== Testing the CommonUi QML module ==="
	@XDG_CONFIG_HOME="$(QML_TEST_CONFIG_HOME)" XDG_CACHE_HOME="$(QML_TEST_CACHE_HOME)" QT_QPA_PLATFORM=offscreen $(QMLTESTRUNNER) -import "$(MODULE_DIR)" \
		-import "$(QML_NATIVE_IMPORT_DIR)" -input "$(MODULE_DIR)/tests" -o -,txt
	@XDG_CONFIG_HOME="$(QML_TEST_CONFIG_HOME)" XDG_CACHE_HOME="$(QML_TEST_CACHE_HOME)" ctest --test-dir "$(NATIVE_BUILD_DIR)" --output-on-failure

test-theme: build-native
	@set -eu; \
	for scale in 1.0 1.25 1.5; do \
		config_home="$(NATIVE_BUILD_DIR)/theme-test-config-$$scale"; \
		cache_home="$(NATIVE_BUILD_DIR)/theme-test-cache-$$scale"; \
		mkdir -p "$$config_home" "$$cache_home"; \
		echo "=== CommonUi theme runtime at scale $$scale ==="; \
		XDG_CONFIG_HOME="$$config_home" XDG_CACHE_HOME="$$cache_home" \
		QT_SCALE_FACTOR="$$scale" QT_QPA_PLATFORM=offscreen $(QMLTESTRUNNER) \
			-import "$(MODULE_DIR)" -import "$(QML_NATIVE_IMPORT_DIR)" \
			-input "$(MODULE_DIR)/tests/tst_theme_runtime.qml" -o -,txt; \
	done

# The CommonQt-header-to-CommonUi matrix the API audit is checked against
# (docs/common-qt-qml-parity-matrix.md under the app root).
generate-parity-matrix:
	$(PYTHON) "$(MODULE_DIR)/scripts/gen_parity_matrix.py"

check-parity-matrix:
	$(PYTHON) "$(MODULE_DIR)/scripts/gen_parity_matrix.py" --check

test-native-install: build-native
	@XDG_CONFIG_HOME="$(QML_TEST_CONFIG_HOME)" bash "$(MODULE_DIR)/tests/native_install_smoke.sh" "$(MODULE_DIR)" "$(NATIVE_BUILD_DIR)" "$(QMLTESTRUNNER)"

# The QML render against its committed baseline, plus the palette probe that
# ties it to the C++ QProxyStyle reference images.
snapshot: build-native
	@echo "=== QML snapshot parity ==="
	@XDG_CONFIG_HOME="$(QML_TEST_CONFIG_HOME)" COMMON_UI_NATIVE_IMPORT_PATH="$(QML_NATIVE_IMPORT_DIR)" $(PYTHON) "$(MODULE_DIR)/tests/snapshot_test.py"

# One control per canvas against the C++ style's own render of that control, so
# each painter is measured on its own instead of inside a whole tab.
snapshot-items: build-native
	@echo "=== QML per-item parity ==="
	@XDG_CONFIG_HOME="$(QML_TEST_CONFIG_HOME)" COMMON_UI_NATIVE_IMPORT_PATH="$(QML_NATIVE_IMPORT_DIR)" $(PYTHON) "$(MODULE_DIR)/tests/item_snapshot_test.py"

# Only after reviewing the render: this rewrites the baseline image.
snapshot-update: build-native
	@XDG_CONFIG_HOME="$(QML_TEST_CONFIG_HOME)" COMMON_UI_NATIVE_IMPORT_PATH="$(QML_NATIVE_IMPORT_DIR)" $(PYTHON) \
		"$(MODULE_DIR)/tests/snapshot_test.py" --update $(FIXTURE)
