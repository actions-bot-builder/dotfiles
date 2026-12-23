# One CMake tree for every CMake-based native app in this repository.
#
# Each app Makefile used to run its own `cmake -B <app>/build -S .`. Because
# every app calls dotfiles_add_common_qt(), that meant libs/common-qt was
# compiled once per app tree: changing one library header rebuilt the library
# twelve times, and nothing was shared between apps.
#
# Every app now configures and builds the root CMakeLists.txt tree instead, the
# superbuild that already carries libs/common-qt plus every add_subdirectory()
# entry. One tree means:
#   * common-qt is compiled once, no matter how many apps are built
#   * a library change rebuilds it once and then relinks the apps
#   * an app-only change builds just that app's directory (ninja's <dir>/all
#     alias below), so iteration stays as fast as a per-app tree was
#
# The tree location still follows make/ram-build.mk: tmpfs by default,
# RAM_BUILD=0 for an on-disk ./dotfiles-apps/apps-build, RAM_BUILD_ROOT to move it.
#
# Include order: ram-build.mk first (it defines REPO_ROOT, RAM_BUILD_ROOT,
# BUILD_JOBS, cmake_configure and the linker flags), then this file.

SUPERBUILD_SOURCE_DIR := $(APP_ROOT)
SUPERBUILD_TREE_NAME ?= apps-build

ifeq ($(RAM_BUILD),0)
  # ram_build_dir() returns a path relative to the calling Makefile's cwd,
  # which is the app directory here, so anchor the on-disk tree to the repo.
  SUPERBUILD_DIR := $(REPO_ROOT)/dotfiles-apps/$(SUPERBUILD_TREE_NAME)
else
  SUPERBUILD_DIR := $(call ram_build_dir,dotfiles-apps,$(SUPERBUILD_TREE_NAME))
endif

# The app's subdirectory inside the shared tree. A Makefile in libs/common-qt
# resolves to "libs/common-qt", an app to its own directory name. The root
# Makefile (included from the repository root) resolves to empty.
SUPERBUILD_PROJECT_DIR ?= $(if $(filter $(APP_ROOT) $(REPO_ROOT),$(CURDIR)),,$(patsubst $(APP_ROOT)/%,%,$(CURDIR)))
SUPERBUILD_APP_DIR := $(SUPERBUILD_DIR)/$(SUPERBUILD_PROJECT_DIR)

# CMake target that builds the app binary. The directory name is not always the
# target name (zettelkasten-app builds `zettelkasten`, everything-search-gui
# builds `everything-search`), so every app Makefile sets it. Its `install:`
# target depends on this, not on the directory alias below, so installing never
# compiles test executables.
SUPERBUILD_APP_TARGET ?=

# Ninja generates one phony target per CMake directory (`gitgui/all`), which
# builds everything in that directory -- the app and, in a tree configured with
# tests on, its test executables -- without touching the other apps. The
# Makefiles generator has no such alias, so it falls back to the application
# target alone; `make test` still builds the tests through ctest.
ifeq ($(DOTFILES_CMAKE_GENERATOR),Ninja)
  SUPERBUILD_ALL_TARGET ?= $(SUPERBUILD_PROJECT_DIR)/all
else
  SUPERBUILD_ALL_TARGET ?= $(SUPERBUILD_APP_TARGET)
endif

# The superbuild is also where common-qt's own test suites live, so
# `make -C libs/common-qt test` reuses this tree instead of configuring a
# second one.
#
# This variable is only for extra flags a caller adds (sanitizer runs, the
# fuzzers). The two switches every target toggles come from the caller instead:
# install passes SUPERBUILD_NO_TESTS_FLAG, test passes SUPERBUILD_TESTS_FLAG, and
# a bare `superbuild_configure` gets the test pair from
# superbuild_effective_configure_flags. One switch therefore appears on a
# command line once, with the value that applies.
SUPERBUILD_CONFIGURE_FLAGS ?=
# Always pass the dev flag explicitly so a cached CMake tree cannot keep a
# sticky ON or OFF value when DEV changes between invocations.
DOTFILES_DEV_BUILD_FLAG := -DDOTFILES_DEV_BUILD=$(if $(filter 1 true yes on,$(DEV)),ON,OFF)
PYTHON ?= /usr/bin/python3
# Identifies the interpreter plus the PySide6/Shiboken build the bindings must be
# compiled against. Computing it starts Python and imports PySide6, and several
# variables below need the result (the venv path, the venv interpreter, the
# configure flags and the configure stamp). The first read stores it and later
# reads reuse it, so one Make invocation computes it at most once.
#
# `:=` would compute it while parsing, in every Makefile that includes this
# module -- including app installs that never touch the bindings -- so the cache
# is filled on first use instead.
# One line on purpose: a backslash-newline inside the $(if) would be folded into
# a space and end up in the key, and the key names a directory.
superbuild_compute_bindings_stack_key = $(shell PYTHONNOUSERSITE=1 $(PYTHON) -c 'import hashlib, os, sys, sysconfig, PySide6, shiboken6; from PySide6.QtCore import qVersion; identity = hashlib.sha256(os.path.realpath(sys.executable).encode()).hexdigest()[:12]; print(qVersion() + "-" + sysconfig.get_config_var("SOABI") + "-" + identity)' 2>/dev/null)
SUPERBUILD_BINDINGS_STACK_KEY = $(if $(SUPERBUILD_BINDINGS_STACK_KEY_CACHED),$(SUPERBUILD_BINDINGS_STACK_KEY_CACHED),$(eval SUPERBUILD_BINDINGS_STACK_KEY_CACHED := $(call superbuild_compute_bindings_stack_key))$(SUPERBUILD_BINDINGS_STACK_KEY_CACHED))
SUPERBUILD_BINDINGS_ENV_DIR = $(SUPERBUILD_DIR)/.commonqt-python-bindings/$(SUPERBUILD_BINDINGS_STACK_KEY)
SUPERBUILD_BINDINGS_PYTHON = $(SUPERBUILD_BINDINGS_ENV_DIR)/venv/bin/python
SUPERBUILD_PYTHON_BINDINGS_FLAGS = -DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON \
	-U'Shiboken6Tools_*' -U'Shiboken6_*' -U'PySide6_*' -UPYSIDE_TYPESYSTEMS \
	-U'Python_*' -U'Python3_*' -DPython_EXECUTABLE=$(SUPERBUILD_BINDINGS_PYTHON)

COMMONQT_PYTHON_ENV_SCRIPT := $(APP_ROOT)/scripts/prepare-commonqt-bindings-python.sh

# The batch install prepared this environment before it configured the tree
# (SUPERBUILD_PREBUILT=1), so a step it started has nothing to do here.
.PHONY: prepare-commonqt-python-build-env
prepare-commonqt-python-build-env:
	$(if $(SUPERBUILD_PREBUILT),@:,$(COMMONQT_PYTHON_ENV_SCRIPT) "$(PYTHON)" "$(SUPERBUILD_BINDINGS_ENV_DIR)/venv")

# Test targets are opt-in per configure because this one tree serves builds,
# installs and test runs:
#   * SUPERBUILD_NO_TESTS_FLAG  build/install: no test binary exists in the
#     tree, so `cmake --build` can never link one. CMakeLists.txt guard their
#     test targets with BUILD_TESTING; common-qt has its own switch too.
#   * SUPERBUILD_TESTS_FLAG     `make test`: both switches on, so the app's
#     directory alias compiles its suites and ctest can see them.
# Both are appended after SUPERBUILD_CONFIGURE_FLAGS, so the last -D wins over
# whatever a caller or the environment set.
SUPERBUILD_NO_TESTS_FLAG := -DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_TESTS=OFF
SUPERBUILD_TESTS_FLAG := -DBUILD_TESTING=ON -DCOMMON_QT_BUILD_TESTS=ON

# Extra arguments forwarded to every ctest invocation:
#   make -C cliphist-gui test ARGS="-R pin" (from the repository root)
#   make -C mymedia test ARGS="--repeat until-fail:20"
# TEST_ARGS is an alias for callers that want to name it explicitly; both are
# appended, so either spelling works. ctest owns the selection semantics
# (-R/-L/-E, --rerun-failed, --repeat, --stop-on-failure, -j).
TEST_ARGS ?=

# The Rust core of everything-search-gui is compiled by its own Makefile into
# the RAM tree; everything-search-gui/CMakeLists.txt reads this when it is
# configured. Exporting it from the shared helper keeps every app's configure of
# the one tree using the same Cargo location, whichever app was built first.
SUPERBUILD_CARGO_TARGET_DIR := $(call ram_cargo_target_dir,everything-search)
ifneq ($(SUPERBUILD_CARGO_TARGET_DIR),)
  export CARGO_TARGET_DIR := $(SUPERBUILD_CARGO_TARGET_DIR)
endif

# A bare `cmake -B` re-generates the whole build system (~3 s) even when the
# cache already carries the flags this app asks for. The generated build system
# already re-runs cmake when a CMakeLists changes, so the explicit configure is
# only needed to apply changed -D flags (or to create the cache). Remember the
# flag set and skip it when it is identical.
SUPERBUILD_CONFIGURE_STAMP := $(SUPERBUILD_DIR)/.dotfiles-configure-flags
# Everything cmake_configure passes that can change between invocations.
#
# The test pair is supplied only when the caller named neither switch, so a
# bare `superbuild_configure` still configures the tree `make test` expects
# without repeating what an install or a test target already asked for. The
# Python bindings stay off unless the caller turns them on: they need a matching
# PySide6/Shiboken stack, which the install prepares and nothing else requires.
superbuild_effective_configure_flags = $(strip $(SUPERBUILD_CONFIGURE_FLAGS) \
	$(if $(filter -DBUILD_TESTING=% -DCOMMON_QT_BUILD_TESTS=%,$(1)),,$(SUPERBUILD_TESTS_FLAG)) \
	$(1) \
	$(if $(findstring -DDOTFILES_DEV_BUILD=,$(SUPERBUILD_CONFIGURE_FLAGS) $(1)),,$(DOTFILES_DEV_BUILD_FLAG)) \
	$(if $(findstring -DCOMMON_QT_EXPERIMENTAL_SHARED=,$(SUPERBUILD_CONFIGURE_FLAGS) $(1)),,-DCOMMON_QT_EXPERIMENTAL_SHARED=OFF) \
	$(if $(findstring -DCOMMON_QT_BUILD_PYTHON_BINDINGS=,$(SUPERBUILD_CONFIGURE_FLAGS) $(1)),,-DCOMMON_QT_BUILD_PYTHON_BINDINGS=OFF))

superbuild_configure_key = $(strip \
	$(CMAKE_BUILD_TYPE)|$(DOTFILES_CMAKE_GENERATOR)|$(CMAKE_LINKER_FLAGS)|\
	$(CMAKE_TSAN_FLAGS)|$(CFLAGS)|$(CXXFLAGS)|$(RUSTFLAGS)|\
	$(call superbuild_effective_configure_flags,$(1)))

superbuild_expected_cache_value = $(patsubst -D$(1)=%,%,$(lastword $(filter -D$(1)=%,$(call superbuild_effective_configure_flags,$(2)))))

# The Ninja compile pool is part of the cache, so a tree configured while the
# memory budget was smaller keeps throttling the build even though every
# --parallel says otherwise. The pool is not a -D flag here (CMake derives it
# from the exported job count), so the cache is checked directly: a stale pool
# forces one reconfigure, which rewrites it, after which this is quiet again.
superbuild_configured_current = $(and $(wildcard $(SUPERBUILD_DIR)/CMakeCache.txt),\
	$(shell test "$$(cat $(SUPERBUILD_CONFIGURE_STAMP) 2>/dev/null)" = '$(call superbuild_configure_key,$(1))' && \
	  grep -qx 'COMMON_QT_BUILD_PYTHON_BINDINGS:BOOL=$(call superbuild_expected_cache_value,COMMON_QT_BUILD_PYTHON_BINDINGS,$(1))' $(SUPERBUILD_DIR)/CMakeCache.txt && \
	  grep -qx 'BUILD_TESTING:BOOL=$(call superbuild_expected_cache_value,BUILD_TESTING,$(1))' $(SUPERBUILD_DIR)/CMakeCache.txt && \
	  grep -qx 'COMMON_QT_BUILD_TESTS:BOOL=$(call superbuild_expected_cache_value,COMMON_QT_BUILD_TESTS,$(1))' $(SUPERBUILD_DIR)/CMakeCache.txt && \
	  grep -qx 'DOTFILES_CXX_COMPILE_JOBS:STRING=$(DOTFILES_CXX_MAX_COMPILE_JOBS)' $(SUPERBUILD_DIR)/CMakeCache.txt && \
	  $(if $(findstring -DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON,$(1)),test "$$(sed -n 's/^Python_EXECUTABLE:[^=]*=//p' $(SUPERBUILD_DIR)/CMakeCache.txt)" = '$(call superbuild_expected_cache_value,Python_EXECUTABLE,$(1))' &&,) \
	  echo yes))

define superbuild_configure_run
	$(call cmake_configure,$(SUPERBUILD_DIR),$(SUPERBUILD_SOURCE_DIR),$(call superbuild_effective_configure_flags,$(1)),$(if $(findstring -DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON,$(1)),PYTHONNOUSERSITE=1))
	@printf '%s\n' '$(call superbuild_configure_key,$(1))' > $(SUPERBUILD_CONFIGURE_STAMP)
endef

# $(call superbuild_configure[,<extra cmake flags>])
define superbuild_configure
	@mkdir -p $(SUPERBUILD_DIR)
	$(if $(call superbuild_configured_current,$(1)),@echo "  configure: unchanged",$(call superbuild_configure_run,$(1)))
endef

# Targets that only exist in a tree configured with the Python bindings. One
# tree serves every app, so `make -C <app> install` in another shell reconfigures
# it with the bindings off (an app install passes only SUPERBUILD_NO_TESTS_FLAG).
# A caller that passes SUPERBUILD_PRECONFIGURED=1 would then ask ninja for
# targets CMake never generated, so those steps check the cache instead of
# trusting the configure that ran earlier.
superbuild_python_bindings_configured = $(shell grep -qx 'COMMON_QT_BUILD_PYTHON_BINDINGS:BOOL=ON' \
	$(SUPERBUILD_DIR)/CMakeCache.txt 2>/dev/null && echo yes)

# $(call superbuild_configure_python_bindings) -- same flags the Python-binding
# install steps use.
define superbuild_configure_python_bindings
	$(if $(call superbuild_python_bindings_configured),,\
		$(call superbuild_configure_run,$(SUPERBUILD_NO_TESTS_FLAG) $(SUPERBUILD_PYTHON_BINDINGS_FLAGS) -DCOMMON_QT_BUILD_STYLE_PLUGIN=ON))
endef

# Batch entry points configure this one tree and then call each app's Makefile.
# A bare `cmake -B` re-generates the build system on every call (~2.8 s), so
# calling every app Makefile directly re-generated a tree the batch had just
# configured. Callers that configure the tree first pass
# SUPERBUILD_PRECONFIGURED=1 and the per-app configure becomes a no-op. The
# build step stays in place, so an app whose binary is missing still builds
# itself instead of failing at install.
#
# A caller that sets SUPERBUILD_PRECONFIGURED must therefore configure with the
# right test flags for the steps it will run: test builds need
# SUPERBUILD_TESTS_FLAG, while installs use tests off and Python bindings
# enabled.
#
# Standalone `make -C <app>` keeps the full configure: that is what applies a
# changed FAST_LD or CMAKE_BUILD_TYPE to the existing cache.
ifneq ($(SUPERBUILD_PRECONFIGURED),)
  superbuild_configure = @:
  # The batch target configured this tree with the Python bindings on, and every
  # recursive make it starts inherits the flag (command-line variables travel in
  # MAKEFLAGS), so no step can have turned them off. Re-configuring here would
  # only re-generate a correct tree -- and a dry run has no cache for the grep to
  # inspect, so the check would always miss and spend a configure per call site.
  superbuild_configure_python_bindings = @:
endif

# $(call superbuild_build,<cmake target>)
#
# The build runs inside the shared, memory-capped slice
# (systemd/user/dotfiles-build.slice) so every concurrent build -- another tmux
# window, another checkout, an agent -- shares one kernel-enforced ceiling and a
# build that blows past it is killed instead of the terminal that started it.
# run-build-in-slice.sh falls back to running the command directly when systemd,
# a user manager or the installed unit is missing, so CI and containers build
# exactly as before.
BUILD_SCOPE_SCRIPT := $(APP_ROOT)/scripts/run-build-in-slice.sh

define superbuild_build
	bash $(BUILD_SCOPE_SCRIPT) $(CMAKE) --build $(SUPERBUILD_DIR) --parallel $(BUILD_JOBS) --target $(1)
endef

# A batch install driver builds everything it installs in one `cmake --build`
# before its per-app loop, then passes SUPERBUILD_PREBUILT=1, and the loop only
# installs. Without it each app ran a `cmake --build` that Ninja reported as no
# work repeatedly. A standalone `make -C <app> install` never sets the flag, so
# it still builds whatever it is about to install.
#
# A missing artifact is not hidden by this: install_binary fails on it, and the
# batch build that was supposed to produce it fails first.
ifneq ($(SUPERBUILD_PREBUILT),)
  superbuild_build = @:
endif

# $(call ctest_run[,<extra ctest args>]) -- run ctest over the including app's
# build directory (BUILD_DIR is set by each app Makefile). The global ARGS /
# TEST_ARGS go last-position-independent: ctest parses them as its own options.
define ctest_run
	ctest --test-dir $(BUILD_DIR) --parallel $(BUILD_JOBS) --output-on-failure $(TEST_ARGS) $(ARGS) $(1)
endef

# $(call ctest_case_names,<test dir>[,<ctest selection args>]) -- one registered
# case name per line. ctest's *text* listing silently drops a case whose
# executable has not been built yet, which is exactly the state a selective run
# starts from; the JSON listing keeps every registered case.
define ctest_case_names
ctest --test-dir $(1) -N --show-only=json-v1 $(2) | python3 -c 'import json,sys; print("\n".join(t["name"] for t in json.load(sys.stdin).get("tests", [])))'
endef

# The shared tree is not owned by one app, so a per-app `clean` cannot delete
# it. Point at the supported whole-tree cleanup instead.
define superbuild_clean
	@echo "Build outputs live in the shared superbuild tree: $(SUPERBUILD_DIR)"
	@echo "Run 'make clean-ram' from the repository root to drop it."
endef
