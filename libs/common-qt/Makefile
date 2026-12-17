CMAKE ?= cmake
PYTHON ?= /usr/bin/python3
TY ?= ty

ifneq ($(wildcard ../../make/superbuild.mk),)
ifeq ($(filter test-fuzz,$(MAKECMDGOALS)),test-fuzz)
  SUPERBUILD_TREE_NAME ?= apps-build-fuzz
endif
include ../../make/common-qt.mk
else
BUILD_DIR ?= build
PYTHON_BUILD_DIR ?= build-python
SUPERBUILD_DIR := $(BUILD_DIR)
BUILD_JOBS ?= $(or $(CMAKE_BUILD_PARALLEL_LEVEL),$(shell nproc))
SNAPSHOTS ?= OFF
SUPERBUILD_TESTS_FLAG := -DBUILD_TESTING=ON -DCOMMON_QT_BUILD_TESTS=ON
SUPERBUILD_NO_TESTS_FLAG := -DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_TESTS=OFF
superbuild_configure = $(CMAKE) -S . -B "$(BUILD_DIR)" -DCMAKE_CXX_COMPILER="$(CXX)" \
  -DCOMMON_QT_BUILD_SNAPSHOT_TESTS=$(SNAPSHOTS) $(1) $(CMAKE_ARGS)
superbuild_build = $(CMAKE) --build "$(BUILD_DIR)" --parallel "$(BUILD_JOBS)" --target $(1)
superbuild_clean = @if test -f "$(BUILD_DIR)/CMakeCache.txt"; then $(CMAKE) --build "$(BUILD_DIR)" --target clean; fi
ctest_case_names = ctest --test-dir "$(1)" -N --show-only=json-v1 $(2) | \
  $(PYTHON) -c 'import json, sys; print(" ".join(t["name"] for t in json.load(sys.stdin)["tests"]))'
endif

ifeq ($(wildcard ../../make/superbuild.mk),)
.PHONY: test-fuzz
FUZZ_BUILD_DIR ?= $(BUILD_DIR)-fuzz
test-fuzz:
	$(CMAKE) -S . -B "$(FUZZ_BUILD_DIR)" -DCMAKE_CXX_COMPILER=clang++ \
		-DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_TESTS=OFF \
		-DCOMMON_QT_BUILD_FUZZERS=ON -DCOMMON_QT_BUILD_SNAPSHOT_TESTS=OFF \
		-DCOMMON_QT_BUILD_STYLE_PLUGIN=OFF -DCOMMON_QT_INSTALL_DEVELOPMENT=OFF
	$(CMAKE) --build "$(FUZZ_BUILD_DIR)" --parallel "$(BUILD_JOBS)" --target common-qt-fuzzers
	FUZZ_SECONDS="$${FUZZ_SECONDS:-1}" bash scripts/run_fuzz_smoke.sh "$(FUZZ_BUILD_DIR)/fuzz"
endif

# Tests and the plugin, bindings off. Callers that configure the shared tree
# themselves (install-native, test-cpp) pass SUPERBUILD_PRECONFIGURED=1, which
# turns the configure step into a no-op.
COMMON_QT_CONFIGURE_FLAGS := $(SUPERBUILD_TESTS_FLAG) -DCOMMON_QT_BUILD_STYLE_PLUGIN=ON
COMMON_QT_BUILD_FLAGS := $(SUPERBUILD_NO_TESTS_FLAG) -DCOMMON_QT_BUILD_STYLE_PLUGIN=ON

# The included modules define targets of their own, so the default goal is the
# library build, not whichever helper rule happened to be included first.
.DEFAULT_GOAL := all

.PHONY: all configure clean test test-cpp test-failed test-matching docs check-docs \
	generate-sources check-sources check-version bump-version plugin package-smoke \
	test-snapshots update-snapshots python-bindings test-python-bindings \
	typecheck-python test-all test-fuzz wheel-smoke examples examples-python test-examples

all:
	$(call superbuild_configure,$(COMMON_QT_BUILD_FLAGS))
	$(call superbuild_build,common-qt-all)

configure:
	$(call superbuild_configure,$(COMMON_QT_CONFIGURE_FLAGS))

plugin:
	$(call superbuild_configure,$(COMMON_QT_BUILD_FLAGS))
	$(call superbuild_build,commonui-style-plugin)

# Install into a temporary prefix and compile a consumer using only the
# exported CommonQt package. The commands live in a script so CI and the release
# run the same ones; this target is the workstation shortcut.
package-smoke:
	@CMAKE="$(CMAKE)" CXX="$(CXX)" bash scripts/package_smoke.sh

python-bindings:
	$(CMAKE) -S . -B "$(PYTHON_BUILD_DIR)" -DCMAKE_CXX_COMPILER="$(CXX)" \
		-DPython_EXECUTABLE="$(PYTHON)" \
		-DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON
	$(CMAKE) --build "$(PYTHON_BUILD_DIR)" --target commonui_widgets_stub

typecheck-python: python-bindings
	@command -v $(TY) >/dev/null 2>&1 || { echo "Error: ty not found. Install with 'uv tool install ty'." >&2; exit 1; }
	@test -s "$(PYTHON_BUILD_DIR)/bindings/commonui_widgets.pyi" || { echo "Error: Shiboken did not generate commonui_widgets.pyi." >&2; exit 1; }
	$(TY) check --python "$(PYTHON)" --extra-search-path "$(PYTHON_BUILD_DIR)/bindings" \
		bindings/python_commonui.py bindings/commonui_plugin.py

test-python-bindings:
	@PYTHON="$(PYTHON)" CMAKE="$(CMAKE)" CXX="$(CXX)" \
		bash scripts/python_bindings_test.sh "$(PYTHON_BUILD_DIR)"

# The suites run from the shared tree's root, where ctest sees the library's
# cases beside every app's; `-LE python` leaves the Shiboken case to
# `test-python-bindings`, which supplies the bindings environment.
test:
	$(call superbuild_configure,$(COMMON_QT_CONFIGURE_FLAGS))
	$(call superbuild_build,common-qt-tests)
	ctest --test-dir "$(SUPERBUILD_DIR)" --parallel "$(BUILD_JOBS)" \
		--output-on-failure --no-tests=error -R '^common-qt-' -LE python

test-cpp: test

# C++ tests are always available. Python coverage is explicit because it
# requires the distribution's matching PySide6/Shiboken stack.
test-all: test test-python-bindings

test-matching:
	@test -n "$(R)" || { echo 'Usage: make test-matching R=<regex>' >&2; exit 2; }
	$(call superbuild_configure,$(COMMON_QT_CONFIGURE_FLAGS))
	@set -eu; \
	registered=$$($(call ctest_case_names,$(SUPERBUILD_DIR),-R "$(R)" -LE python)); \
	names=$$(printf '%s\n' $$registered | sed -n '/^common-qt-/p'); \
	[ -n "$$names" ] || { echo "No common-qt test matches '$(R)'" >&2; exit 1; }; \
	$(CMAKE) --build "$(SUPERBUILD_DIR)" --parallel "$(BUILD_JOBS)" --target $$(printf '%s\n' $$names | sed 's/$$/-test-build/'); \
	regex=$$(printf '%s\n' $$names | paste -sd '|'); \
	ctest --test-dir "$(SUPERBUILD_DIR)" --output-on-failure --no-tests=error -R "^($$regex)$$"

test-failed:
	@names=$$(sed -n 's/^[0-9]*:\(common-qt-.*-test\)$$/\1/p' \
	  "$(SUPERBUILD_DIR)/Testing/Temporary/LastTestsFailed.log" 2>/dev/null | \
	  sed '/^common-qt-python-/d'); \
	[ -n "$$names" ] || { echo "No failed CommonQt C++ tests recorded in $(SUPERBUILD_DIR)" >&2; exit 1; }; \
	regex=$$(printf '%s\n' $$names | paste -sd '|'); \
	$(MAKE) test-matching R="^($$regex)$$"

test-%:
	$(call superbuild_configure,$(COMMON_QT_CONFIGURE_FLAGS))
	@test -n "$$($(call ctest_case_names,$(SUPERBUILD_DIR),-R '^$*$$'))" || \
		{ echo "No test named '$*' in $(SUPERBUILD_DIR)" >&2; exit 1; }
	$(call superbuild_build,$*-test-build)
	ctest --test-dir "$(SUPERBUILD_DIR)" --output-on-failure --no-tests=error -R '^$*$$'

docs:
	$(PYTHON) scripts/gen_api_docs.py --include-dir include/common-qt --output API.md --shard-dir api

check-docs:
	$(PYTHON) scripts/gen_api_docs.py --include-dir include/common-qt --output API.md --shard-dir api --check

generate-sources:
	$(PYTHON) scripts/gen_sources.py

check-sources:
	$(PYTHON) scripts/gen_sources.py --check

# VERSION is the single source; pyproject.toml carries a copy that only a
# release is allowed to move. --set is for testing the release path locally.
check-version:
	$(PYTHON) scripts/check_version.py

bump-version:
	@test -n "$(VERSION)" || { echo "usage: make bump-version VERSION=0.0.42" >&2; exit 1; }
	$(PYTHON) scripts/check_version.py --set "$(VERSION)"

test-snapshots: SNAPSHOTS = ON
test-snapshots:
	$(call superbuild_configure,$(COMMON_QT_CONFIGURE_FLAGS))
	$(call superbuild_build,common-qt-style-snapshot-test-test-build)
	ctest --test-dir "$(SUPERBUILD_DIR)" --output-on-failure --no-tests=error -R '^common-qt-style-snapshot-test$$'

update-snapshots:
	COMMONUI_UPDATE_SNAPSHOTS=$${COMMONUI_UPDATE_SNAPSHOTS:-1} $(MAKE) test-snapshots

# Build a distro-matched wheel, install it into a disposable venv that can see
# the host's PySide6/Shiboken packages, and exercise the installed style plugin.
# The commands are a script so the release workflow runs exactly this gate.
wheel-smoke:
	@PYTHON="$(PYTHON)" bash scripts/wheel_smoke.sh

# The exported examples consume this repository, so they build against an
# installed package in a scratch prefix, exactly like the gallery job in ci.yml.
EXAMPLES_PREFIX ?= $(abspath $(BUILD_DIR))/examples-prefix
examples:
	$(CMAKE) -S . -B "$(BUILD_DIR)/examples-lib" -G Ninja \
		-DCMAKE_BUILD_TYPE=Release \
		-DCMAKE_INSTALL_PREFIX="$(EXAMPLES_PREFIX)" \
		-DCMAKE_INSTALL_LIBDIR=lib \
		-DCOMMON_QT_STYLE_PLUGIN_INSTALL_DIR=lib/qt6/plugins/styles \
		-DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_TESTS=OFF \
		-DCOMMON_QT_BUILD_PYTHON_BINDINGS=OFF
	$(CMAKE) --build "$(BUILD_DIR)/examples-lib" --parallel "$(BUILD_JOBS)"
	$(CMAKE) --install "$(BUILD_DIR)/examples-lib"
	QT_PLUGIN_PATH="$(EXAMPLES_PREFIX)/lib/qt6/plugins" \
	$(CMAKE) -S examples/style-debugger -B "$(BUILD_DIR)/examples/style-debugger" -G Ninja \
		-DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON \
		-DSTYLE_DEBUGGER_USE_INSTALLED_COMMONQT=ON \
		-DSTYLE_DEBUGGER_SNAPSHOTS=ON \
		-DCMAKE_PREFIX_PATH="$(EXAMPLES_PREFIX)"
	$(CMAKE) --build "$(BUILD_DIR)/examples/style-debugger" --parallel "$(BUILD_JOBS)"
	ctest --test-dir "$(BUILD_DIR)/examples/style-debugger" --output-on-failure --no-tests=error

# The Python example imports the installed wheel, so it gets a disposable venv
# that can still see the host's PySide6/Shiboken packages.
examples-python:
	@set -eu; \
	venv="$(BUILD_DIR)/examples-python-venv"; \
	wheels="$(BUILD_DIR)/examples-wheels"; \
	$(PYTHON) -m venv --system-site-packages "$$venv"; \
	"$$venv/bin/python" -m pip wheel --no-build-isolation --no-deps -w "$$wheels" .; \
	"$$venv/bin/python" -m pip install --no-deps "$$wheels"/*.whl; \
	bash scripts/test_python_gallery.sh "$$venv/bin/python"

test-examples: examples examples-python

clean:
	$(superbuild_clean)
	@if test -f "$(PYTHON_BUILD_DIR)/CMakeCache.txt"; then $(CMAKE) --build "$(PYTHON_BUILD_DIR)" --target clean; fi
