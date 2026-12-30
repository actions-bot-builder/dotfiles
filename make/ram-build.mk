# RAM-backed build configuration for dotfiles native apps.
#
# Builds land in memory instead of hammering the SSD with intermediate compiler
# artifacts. The tree lives in tmpfs at /tmp/ram-build/$(USER)-dotfiles.
#
# These paths have dedicated tmpfs mounts provisioned by
# scripts/setup-ram-build-mounts.sh. They use noswap so build and
# compiler-cache pages cannot spill to the SSD-backed swap file; those pages
# also bypass zswap. The reaper removes inactive trees and caches under memory
# pressure. zswap stays enabled system-wide for memory outside these two mounts.
#
# Override knobs:
#   RAM_BUILD=0            forces an on-disk ./build or ./target directory
#   RAM_BUILD_ROOT=<dir>   picks a specific path instead of the default above
#   RAM_BUILD_JOBS=<N>     overrides the parallel compiler job limit
#
# The job count and the memory ceiling are documented at BUILD_JOBS below.
# Every `cmake --build` runs through scripts/run-build-in-slice.sh in the
# memory-capped slice when its user unit is installed; it falls back directly
# when systemd or the slice unit is unavailable.
#   RAM_GO_CACHE_DIR=<dir> Go build cache (default /tmp/ram-cache/<user>-dotfiles/go-build)
#   RAM_CCACHE_DIR=<dir>   where the ccache lives (default /tmp/ram-cache/<user>-dotfiles/ccache)
#   RAM_SCCACHE_DIR=<dir>  where sccache lives (default /tmp/ram-cache/<user>-dotfiles/sccache)
#
# tests/shell/test-ram-build-dirs.sh pins the build trees and fails if an app
# starts resolving them back onto the SSD; tests/shell/test-ram-build-budget.sh
# pins the job count, the fast linker and the ownership marker written by
# cmake_configure (make clean-ram deletes a tree only when that marker is there).
# scripts/ram-build-reaper.sh + its timer prune idle trees, so keep its default
# root in step with RAM_BUILD_ROOT below.

ifeq ($(origin REPO_ROOT),undefined)
  REPO_ROOT := $(shell git rev-parse --show-toplevel 2>/dev/null || pwd)
endif
APP_ROOT ?= $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)

# Opt-in development builds. Every indicator is off by default so CI, release
# binaries, commonui-sdk, and snapshot baselines stay untouched. Pass DEV=1 to
# compile the marker in and record installed paths so `make clean-dev` can
# remove them again without touching release installs.
DEV ?= 0
DEV_ENABLED := $(filter 1 true yes on,$(DEV))
DEV_MANIFEST ?= $(or $(XDG_STATE_HOME),$(HOME)/.local/state)/dotfiles-dev/manifest
DEV_MANIFEST_TOOL := $(APP_ROOT)/scripts/dev_manifest.py
# $(call dev_record,<path>) records one installed file or symlink.
define dev_record
	$(if $(DEV_ENABLED),python3 "$(DEV_MANIFEST_TOOL)" --manifest "$(DEV_MANIFEST)" record $(1))
endef

# Replace an installed file only when the built one differs, and stop what owns
# it only when the file is really replaced. `install` rewrites the whole file on
# every run -- 3-9 MB per app on the SSD -- while an edit in an LLM-driven loop
# usually changes one object; an install that changed nothing must therefore cost
# nothing, processes included.
#
#   $(call install_binary,<built file>,<destination>[,<process names>[,<after-replace command>[,<record>]]])
#
# A fifth argument of `0` skips recording the destination in the dev manifest
# (for shared helpers like dotfiles-sync-gate). Otherwise DEV=1 installs are
# recorded so `make clean-dev` removes them again.
#
# The order below is a contract every install target depends on. Do not move a
# step without reading where it belongs:
#
#   1. An identical destination is left alone. Nothing is written and the
#      processes in the third argument are NOT stopped, so `make install` on an
#      unchanged build does not interrupt a running app, the audio router or an
#      editor session. (Before the stop moved in here, every install killed every
#      app and then printed "unchanged, not reinstalled".)
#   2. A differing file is staged next to the destination and validated (exists,
#      executable, same bytes) before the old one is touched, so a failed copy
#      leaves the working binary in place.
#   3. The named processes are stopped only now, immediately before the atomic
#      rename. A running copy keeps the old inode mapped and answers through its
#      single-instance socket, so a relaunch right after an install would hand
#      over to the old binary and look like the install changed nothing.
#   4. The optional fourth argument runs after a successful rename: a systemd
#      unit that owns the file restarts its service here, in a branch that only
#      executes when something actually changed.
#
# The -x test keeps the executable bit authoritative: identical bytes with the
# wrong mode still go through install.
#
# The stop pattern is anchored to the start of the command line because pkill -x
# is not enough: the kernel truncates process names to 15 characters, so
# everything-search and midi-soundboard-router would never match their own names.
define install_binary
	@set -eu; \
	source="$(1)"; destination="$(2)"; \
	if [ -d "$$destination" ]; then \
		echo "install_binary: destination is a directory: $$destination" >&2; \
		exit 1; \
	fi; \
	case "$$destination" in \
		" "*) echo "install_binary: destination starts with a space, so a backslash-newline probably split the $(call) arguments: $$destination" >&2; \
			exit 1;; \
	esac; \
	if [ -x "$$destination" ] && cmp -s "$$source" "$$destination"; then \
		echo "  $(notdir $(2)): unchanged, not reinstalled"; \
		exit 0; \
	fi; \
	mkdir -p "$$(dirname "$$destination")"; \
	temporary="$$(mktemp "$$(dirname "$$destination")/.$$(basename "$$destination").XXXXXX")"; \
	trap 'rm -f "$$temporary"' EXIT; \
	trap 'exit 1' HUP INT TERM; \
	install -m755 "$$source" "$$temporary"; \
	if [ ! -f "$$temporary" ] || [ ! -x "$$temporary" ] || ! cmp -s "$$source" "$$temporary"; then \
		echo "install_binary: staged copy failed validation: $$source" >&2; \
		exit 1; \
	fi; \
	$(foreach name,$(3),pkill -f "^([^ ]*/)?$(name)( .*)?$$" >/dev/null 2>&1 || true; ) \
	mv -fT "$$temporary" "$$destination"; \
	echo "  $(notdir $(2)): installed"; \
	$(if $(filter 0,$(strip $(5))),,$(if $(DEV_ENABLED),python3 "$(DEV_MANIFEST_TOOL)" --manifest "$(DEV_MANIFEST)" record "$$destination";)) \
	$(if $(strip $(4)),$(4);)
endef

# install_sync_gate
# Install the shared startup readiness gate helper used by app wrappers, units,
# and development launchers into the per-user bin directory.
define install_sync_gate
	$(call install_binary,$(APP_ROOT)/scripts/dotfiles_sync_gate.py,$(HOME)/.local/bin/dotfiles-sync-gate,,,0)
endef

# install_symlink <checkout-file> <runtime-path>
#
# Symlink a tracked file (desktop entry, icon, unit, app data) into a runtime
# path, so checkout edits are live without re-running `make install-symlinks` or the
# app install. Binaries are deliberately not linked this way: they live in RAM
# build trees that `clean-ram` deletes; install_binary copies those.
#
# A link that already points at the checkout file is left alone: `ln -sfn`
# unlinks and recreates it, which touches the directory's metadata on every
# install for no reason. Because the target is the checkout file itself, an
# edited unit or desktop entry needs no re-link -- the link still resolves to it.
define install_symlink
	@test -f "$(1)" || { echo "install_symlink: missing source $(1)" >&2; exit 1; }
	@set -eu; target="$(abspath $(1))"; link="$(2)"; \
	if [ -L "$$link" ] && [ "$$(readlink "$$link")" = "$$target" ]; then \
		echo "  $(notdir $(2)): unchanged"; \
	else \
		mkdir -p "$$(dirname "$$link")"; \
		ln -sfn "$$target" "$$link"; \
		echo "  $(notdir $(2)): linked"; \
	fi; \
	$(if $(DEV_ENABLED),python3 "$(DEV_MANIFEST_TOOL)" --manifest "$(DEV_MANIFEST)" record "$$link";)
endef

# Reconcile a systemd user unit with what the checkout now contains, doing only
# what is missing. Installs of a service or a timer end with this instead of an
# unconditional `daemon-reload; enable; restart`, which killed a healthy daemon
# every time an install command ran.
#
#   $(call reconcile_user_unit,<unit>[,<units whose file change also needs a reload>])
#
#   * enable when the unit is not enabled
#   * `daemon-reload` when systemd reports a watched unit file changed on disk
#     (NeedDaemonReload). The unit files are symlinks into this checkout, so
#     comparing link targets can never see an edited unit; systemd compares what
#     it loaded against the file behind the link, and that is the honest answer.
#   * start a stopped unit, or restart an active unit when its binary or
#     definition changed.
#
# The second argument adds watched units. A timer may also watch the service
# it triggers.
#
# There is deliberately no failure suppression: a unit that cannot be enabled or
# started fails the install instead of leaving a silently dead service behind.
# Keep a pending restart across failed installs. NeedDaemonReload is cleared
# by daemon-reload, even when the subsequent restart fails.
user_unit_pending = $(or $(XDG_STATE_HOME),$(HOME)/.local/state)/dotfiles/unit-restarts/$(1)
mark_user_unit_changed = mkdir -p "$(dir $(call user_unit_pending,$(1)))" && touch "$(call user_unit_pending,$(1))"

define reconcile_user_unit
	@set -eu; unit="$(1)"; changed=""; \
	pending="$(call user_unit_pending,$(1))"; reload=no; \
	for watched in $(1) $(2); do \
		if [ "$$(systemctl --user show -p NeedDaemonReload --value "$$watched" 2>/dev/null)" = yes ]; then \
			$(call mark_user_unit_changed,$(1)); \
			reload=yes; \
			break; \
		fi; \
	done; \
	if ! systemctl --user is-enabled --quiet "$$unit" 2>/dev/null; then \
		systemctl --user enable "$$unit"; \
		changed="$$changed enabled"; \
	elif [ "$$reload" = yes ]; then \
		systemctl --user daemon-reload; \
		changed="$$changed reloaded"; \
	fi; \
	if ! systemctl --user is-active --quiet "$$unit" 2>/dev/null; then \
		systemctl --user start "$$unit"; \
		changed="$$changed started"; \
	elif [ -e "$$pending" ]; then \
		systemctl --user restart "$$unit"; \
		changed="$$changed restarted"; \
	fi; \
	if [ -e "$$pending" ]; then rm -f "$$pending"; fi; \
	echo "  systemd $$unit:$${changed:- unchanged}"
endef

# Restart an active user unit after an install that systemd cannot observe as a
# unit-file change (for example, installing Plasma widgets).
#
#   $(call restart_active_user_unit,<unit>)
#
define restart_active_user_unit
	@if command -v systemctl >/dev/null 2>&1 && systemctl --user is-active --quiet $(1) 2>/dev/null; then \
		systemctl --user restart $(1); \
	fi
endef

# A batch install with SUPERBUILD_PREBUILT=1 (see make/superbuild.mk) installs
# every launcher and then refreshes the database once: repeated
# update-desktop-database runs over the same directory added nothing. A
# standalone `make -C <app> install` is not part of that batch, so it still
# refreshes its own entries.
#
#   $(call refresh_desktop_database[,<applications dir>])
define refresh_desktop_database
	$(if $(SUPERBUILD_PREBUILT),@:,bash $(APP_ROOT)/make/refresh-desktop-database.sh $(if $(1),"$(1)"))
endef

RAM_BUILD ?= 1
RAM_BUILD_PROJECT ?= dotfiles

# Native builds share one memory-capped slice by default. The wrapper falls back
# to direct execution when systemd or the unit is unavailable (CI/containers).
APPS_BUILD_SLICE ?= 1
APPS_BUILD_SLICE_NAME ?= dotfiles-build.slice
export APPS_BUILD_SLICE APPS_BUILD_SLICE_NAME
ifeq ($(origin RAM_BUILD_USER),undefined)
  RAM_BUILD_USER := $(shell id -un)
endif

# Go's build cache defaults to the shared /tmp/ram-cache path on developer
# hosts, including machines whose C++ and Rust build trees remain on disk. It
# is RAM-backed when the optional cache mount is set up. Make exports this path
# to repository Go commands; standalone IDE builds need to set GOCACHE
# separately if they should share it. CI keeps its existing cache behavior.
ifeq ($(filter-out 0 false no,$(CI)),)
  RAM_GO_CACHE_DIR ?= /tmp/ram-cache/$(RAM_BUILD_USER)-$(RAM_BUILD_PROJECT)/go-build
  GOCACHE ?= $(RAM_GO_CACHE_DIR)
  export GOCACHE
endif

# CI never builds in RAM. The tree there is not a developer's tmpfs: it is the
# runner's memory, shared with the job, thrown away with the container, and
# finite enough that a 15-job Qt build can OOM it. The workflows set
# RAM_BUILD=0 themselves; this is what stops an inherited or copied export from
# silently overriding them.
ifneq ($(filter-out 0 false no,$(CI)),)
  ifneq ($(RAM_BUILD),0)
    $(warning CI=$(CI): RAM build trees are disabled in CI, building on disk)
    RAM_BUILD := 0
  endif
endif

# One root, always tmpfs. scripts/ram-build-reaper.sh resolves the same path
# so the reaper never watches a directory nothing writes to.
RAM_BUILD_DEFAULT_ROOT := /tmp/ram-build/$(RAM_BUILD_USER)-dotfiles
RAM_BUILD_ROOT ?= $(RAM_BUILD_DEFAULT_ROOT)

ifeq ($(RAM_BUILD),0)
  ram_build_dir = $(1)/$(2)
  ram_cargo_target_dir =
else
  ram_build_dir = $(RAM_BUILD_ROOT)/$(1)/$(2)
  ram_cargo_target_dir = $(RAM_BUILD_ROOT)/$(1)/target
endif

# Parallel compile jobs, bounded by a memory budget rather than by the core
# count alone. One job per core is what exhausted RAM on a 16-32 thread machine:
# the kernel log showed repeated cc1plus allocation failures, and systemd-oomd
# then killed the whole tmux scope that held the build -- the terminal, not the
# compiler. The budget below sizes the build to the CPU without letting it own
# the machine.
#
# The budget is the memory every concurrent build may use TOGETHER: half of
# physical RAM or 14 GiB, whichever is lower, and never more than the kernel
# reports available right now. Three things enforce it:
#
#   * BUILD_JOBS -- the job count that fits in the budget, passed to every
#     `cmake --build --parallel` and every ctest run;
#   * DOTFILES_CXX_MAX_COMPILE_JOBS -- the same count as a machine-wide flock
#     semaphore in scripts/cxx-compile-guard.sh, so a second build in
#     another tmux window waits for a slot instead of multiplying the peak;
#   * the optional build slice caps the summed
#     memory of all builds at the same number and marks them as the first
#     thing the kernel and systemd-oomd kill, so a runaway build dies alone.
#
# The arithmetic lives in scripts/build-memory-budget.sh, which the
# compiler launcher also calls, so the two can never disagree.
#
#   BUILD_RAM_BUDGET_MB       pinned budget; skips the calculation
#   BUILD_RAM_BUDGET_PERCENT  share of physical RAM the budget may take (50)
#   BUILD_RAM_BUDGET_MAX_MB   hard ceiling on the budget (default 14336 = 14 GiB)
#   MEM_TOTAL_MB              what the kernel reports as RAM; assign it only in
#                             tests, it is read from /proc/meminfo
#   MEM_AVAILABLE_MB          same for MemAvailable, which the budget never
#                             exceeds (a busy desktop claims less of it)
#   BUILD_JOB_MEM_MB          memory reserved per compile job (default 1024 MiB,
#                             measured peak 995 MiB)
#   BUILD_RESERVE_MB          headroom for the linker, make and build output
#   BUILD_JOB_MAX             hard ceiling on parallel jobs (default: core count)
#   BUILD_JOBS                job count; assign it to skip the calculation entirely
#   RAM_BUILD_JOBS            same, for callers that only want to touch RAM knobs
#   PARALLEL                  alias for BUILD_JOBS, still used by CI
#
# The reservation is based on a sampled from-scratch build of this tree (408
# translation units, 146 one-second samples of /proc/<pid>/smaps_rollup): the
# heaviest cc1plus peaked at 995 MiB of PSS (p95 653 MiB, median 397 MiB), and
# four concurrent compilers peaked at 3552 MiB in aggregate. A 1024 MiB
# reservation leaves the sampled worst case as headroom per job, and the
# budget's own reserve covers the linker, make and the tmpfs objects.
#
# Reproducibility comes from the override, not from the default: CI and scripts
# that need a fixed count pass BUILD_JOBS (PARALLEL), and a workstation can pin
# BUILD_RAM_BUDGET_MB. Only the unpinned case adapts, and it adapts in the safe
# direction (a busier machine gets fewer jobs).

BUILD_MEMORY_BUDGET_SCRIPT := $(APP_ROOT)/scripts/build-memory-budget.sh
# The knobs travel to the script as the environment it already reads, so make
# and the compiler launcher share one implementation of the arithmetic.
build_budget_env = BUILD_RAM_BUDGET_PERCENT=$(BUILD_RAM_BUDGET_PERCENT) \
	BUILD_RAM_BUDGET_MAX_MB=$(BUILD_RAM_BUDGET_MAX_MB) \
	BUILD_JOB_MEM_MB=$(BUILD_JOB_MEM_MB) BUILD_RESERVE_MB=$(BUILD_RESERVE_MB) \
	BUILD_JOB_MAX=$(BUILD_JOB_MAX) \
	MEM_TOTAL_MB=$(MEM_TOTAL_MB) MEM_AVAILABLE_MB=$(MEM_AVAILABLE_MB)

BUILD_RAM_BUDGET_PERCENT ?= 50
BUILD_RAM_BUDGET_MAX_MB ?= 14336
BUILD_JOB_MEM_MB ?= 1024
BUILD_RESERVE_MB ?= 2048

# Resolve expensive defaults once per invocation. Recursive defaults would
# rerun the budget helper and nproc on every reference, including exported
# environment expansion and Make database queries used by shell completion.
# Test origin rather than emptiness to preserve explicit caller overrides.
ifeq ($(origin BUILD_JOB_MAX),undefined)
  BUILD_JOB_MAX := $(shell nproc 2>/dev/null || echo 4)
endif
ifeq ($(origin BUILD_RAM_BUDGET_MB),undefined)
  BUILD_RAM_BUDGET_MB := $(shell $(build_budget_env) bash $(BUILD_MEMORY_BUDGET_SCRIPT) --budget-mb)
endif
ifeq ($(origin BUILD_JOBS),undefined)
  BUILD_JOBS := $(or $(RAM_BUILD_JOBS),$(PARALLEL),$(shell \
	$(build_budget_env) BUILD_RAM_BUDGET_MB=$(BUILD_RAM_BUDGET_MB) \
		bash $(BUILD_MEMORY_BUDGET_SCRIPT) --jobs))
endif

# A broken helper must not turn into a bare `--parallel`, which means one job
# per core: fall back to a count that cannot exhaust a 16 GiB machine.
ifeq ($(strip $(BUILD_JOBS)),)
  $(warning $(BUILD_MEMORY_BUDGET_SCRIPT) did not report a job count; using 2)
  BUILD_JOBS := 2
endif

# Deliberately not exported: an inherited BUILD_JOBS would override the budget
# variables of whoever calls a sub-make, which recomputes the same value anyway.
# CMAKE_BUILD_PARALLEL_LEVEL is exported because cmake reads it when no job count
# is passed; an explicit `--parallel N` still wins.
export CMAKE_BUILD_PARALLEL_LEVEL := $(BUILD_JOBS)

# The compiler launcher uses the same dynamic budget across separate CMake
# trees and shares their dynamic job budget without multiplying it.
ifeq ($(origin DOTFILES_CXX_MAX_COMPILE_JOBS),undefined)
  DOTFILES_CXX_MAX_COMPILE_JOBS := $(BUILD_JOBS)
endif
export DOTFILES_CXX_MAX_COMPILE_JOBS

# The build slice (scripts/run-build-in-slice.sh) tightens its MemoryMax to
# the same budget; exporting it keeps the slice and the job count in step even
# when a caller pinned one of them.
export DOTFILES_BUILD_MEMORY_MAX_MB := $(BUILD_RAM_BUDGET_MB)

# mold and lld link in parallel and need far less RAM than single-threaded
# ld.bfd, which holds the whole symbol table while it works. Neither is
# required: with both missing the flags stay empty and the toolchain default
# applies, so CI images and stock machines configure as before.
#
#   FAST_LD   linker to use (mold, lld or empty); assign it to skip the search
ifeq ($(origin FAST_LD),undefined)
  FAST_LD := $(shell for candidate in mold lld; do \
	if command -v $$candidate >/dev/null 2>&1; then printf '%s' $$candidate; break; fi; \
done)
endif

CMAKE_BUILD_TYPE ?= Release

# Linker flags live in the CMake cache, so re-running cmake is what switches an
# existing tree to the fast linker.
CMAKE_LINKER_FLAGS := $(if $(FAST_LD),\
	-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=$(FAST_LD) \
	-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=$(FAST_LD) \
	-DCMAKE_MODULE_LINKER_FLAGS=-fuse-ld=$(FAST_LD))

DOTFILES_TSAN ?= 0
ifeq ($(DOTFILES_TSAN),1)
  CMAKE_TSAN_FLAGS := \
    -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ \
    "-DCMAKE_C_FLAGS=-fsanitize=thread -fno-omit-frame-pointer" \
    "-DCMAKE_CXX_FLAGS=-fsanitize=thread -fno-omit-frame-pointer" \
    "-DCMAKE_EXE_LINKER_FLAGS=$(if $(FAST_LD),-fuse-ld=$(FAST_LD) )-fsanitize=thread" \
    "-DCMAKE_SHARED_LINKER_FLAGS=$(if $(FAST_LD),-fuse-ld=$(FAST_LD) )-fsanitize=thread" \
    "-DCMAKE_MODULE_LINKER_FLAGS=$(if $(FAST_LD),-fuse-ld=$(FAST_LD) )-fsanitize=thread"
else
  CMAKE_TSAN_FLAGS :=
endif

# Compiler caches. When RAM_BUILD != 0, both caches live in tmpfs outside
# RAM_BUILD_ROOT so `make clean-ram` and the tree reaper do not wipe them while
# avoiding SSD wear on btrfs.
#
#   RAM_CCACHE_DIR   cache directory (default /tmp/ram-cache/<user>-dotfiles/ccache)
#   CCACHE_MAXSIZE   cache cap (default 200M in RAM)
#
# CI sets CCACHE_DIR in its own environment and restores it with actions/cache;
# an inherited CCACHE_DIR always wins over the ?= default here.
#
# RAM_BUILD=0 leaves both caches on disk: an on-disk tree is a persistent build,
# and the cache is already persistent.
ifneq ($(RAM_BUILD),0)
  ifneq ($(RAM_BUILD_CACHES_ON_DISK),1)
    RAM_CCACHE_DIR ?= /tmp/ram-cache/$(RAM_BUILD_USER)-$(RAM_BUILD_PROJECT)/ccache
    CCACHE_MAXSIZE ?= 200M
  else
    RAM_CCACHE_DIR ?= $(or $(XDG_CACHE_HOME),$(HOME)/.cache)/ccache
    CCACHE_MAXSIZE ?= 2G
  endif
  CCACHE_DIR ?= $(RAM_CCACHE_DIR)
  # Compression roughly doubles how many objects fit inside the 200M tmpfs cap.
  # A caller that asked for uncompressed entries (CCACHE_NOCOMPRESS) keeps them.
  ifndef CCACHE_NOCOMPRESS
    CCACHE_COMPRESS ?= 1
    export CCACHE_COMPRESS
  endif
  export CCACHE_DIR CCACHE_MAXSIZE
endif

# Rust compile cache. sccache gives Rust the same deal as ccache by wrapping
# rustc. It hashes the crate sources, the dependency metadata, the rustc version
# and RUSTFLAGS, so a hit is provably the same object file -- unlike a
# hand-rolled "did the sources change?" hash it cannot serve a stale artifact.
#
#   RAM_SCCACHE_DIR     cache directory (default /tmp/ram-cache/<user>-dotfiles/sccache)
#   SCCACHE_CACHE_SIZE  cap (default 200M in RAM, 2G on disk)
#
# Without sccache installed the wrapper stays unset and cargo compiles exactly
# as before, so CI images and stock machines need no change.
ifeq ($(origin RUST_CACHE),undefined)
  RUST_CACHE := $(shell command -v sccache 2>/dev/null)
endif
ifneq ($(RUST_CACHE),)
  export RUSTC_WRAPPER ?= $(RUST_CACHE)
  ifneq ($(RAM_BUILD),0)
    ifneq ($(RAM_BUILD_CACHES_ON_DISK),1)
      RAM_SCCACHE_DIR ?= /tmp/ram-cache/$(RAM_BUILD_USER)-$(RAM_BUILD_PROJECT)/sccache
      SCCACHE_DIR ?= $(RAM_SCCACHE_DIR)
      SCCACHE_CACHE_SIZE ?= 200M
    endif
  endif
  SCCACHE_DIR ?= $(or $(XDG_CACHE_HOME),$(HOME)/.cache)/sccache
  SCCACHE_CACHE_SIZE ?= 2G
  export SCCACHE_DIR SCCACHE_CACHE_SIZE
endif

# Ninja when installed: shorter recipe parsing and a job pool per output.
# CMake fixes the generator at tree creation and rejects -G on an existing
# tree, so the flag is passed only when there is no cache yet -- older trees
# keep working and need a wipe to pick Ninja up.
ifeq ($(origin DOTFILES_CMAKE_GENERATOR),undefined)
  DOTFILES_CMAKE_GENERATOR := $(shell command -v ninja >/dev/null 2>&1 && printf Ninja)
endif
cmake_generator_flag = $(if $(DOTFILES_CMAKE_GENERATOR),$$([ -f $(1)/CMakeCache.txt ] || printf '%s' '-G $(DOTFILES_CMAKE_GENERATOR)'))

# `make clean-ram` deletes a tree recursively, so it must first prove the tree
# is this repository's build root. Every RAM-backed configure writes this
# marker; scripts/clean-ram.sh removes the root only when the marker names the
# current repository, and refuses otherwise.
RAM_BUILD_MARKER := .dotfiles-build-root

ifeq ($(RAM_BUILD),0)
  ram_build_marker =
else
  define ram_build_marker
	@mkdir -p "$(RAM_BUILD_ROOT)"; \
		printf 'Repository: %s\nBuild root: %s\nPurpose: project-owned CMake build tree\n' \
			"$(REPO_ROOT)" "$(RAM_BUILD_ROOT)" >"$(RAM_BUILD_ROOT)/$(RAM_BUILD_MARKER)"
  endef
endif

# Standard cmake configuration helper:
#   $(call cmake_configure,<build dir>[,<source dir>][,<extra flags>])
# The source dir defaults to the current directory.
define cmake_configure
	$(call ram_build_marker)
	$(4) cmake -B $(1) -S $(if $(2),$(2),.) \
		-DCMAKE_BUILD_TYPE=$(CMAKE_BUILD_TYPE) \
		-DCMAKE_EXPORT_COMPILE_COMMANDS=ON \
		$(call cmake_generator_flag,$(1)) $(CMAKE_LINKER_FLAGS) $(CMAKE_TSAN_FLAGS) $(3)
endef
