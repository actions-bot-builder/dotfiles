#!/usr/bin/env bash
#
# Tests for the build tuning wired up by make/ram-build.mk.
#
# The contract these tests pin:
#   * the budget every concurrent build shares is half of physical RAM or
#     14 GiB, whichever is lower, and never more than MemAvailable
#   * the parallel job count comes from that budget, not from the core count:
#     one job per core on a 16-32 core machine is what exhausts RAM, and a
#     two-job cap is what left those cores idle
#   * a pinned BUILD_RAM_BUDGET_MB still wins, and a budget smaller than the
#     reserve still yields one job instead of zero
#   * the compiler launcher shares a budget-sized slot count across build
#     trees (never the old hard two), each compiler has a 4 GiB address-space
#     limit, and every compiler is marked oom_score_adj 1000 so the kernel
#     kills the build instead of the desktop
#   * every `cmake --build` can use the optional local resource wrapper, with
#     a direct-exec fallback
#   * the Ninja compile pool follows the exported job count and is no longer
#     pinned at two
#   * BUILD_JOBS can override the calculation, PARALLEL (used by CI) still wins
#   * every RAM-backed cmake app builds with the computed count, and never with
#     a bare `--parallel` (which means "one job per core")
#   * ccache and sccache keep their caches on disk (persistent across reboots)
#     even though the build tree is in tmpfs, each compressed and bounded by a
#     size cap, so a cache hit writes nothing back to the SSD; an explicit
#     CCACHE_DIR/SCCACHE_DIR wins. Without sccache the wrapper stays unset
#   * a fast linker (mold, else lld) is used when one is installed, and the
#     flags stay empty when none is, so CI and stock machines still configure
#   * the install-* targets do not pass -B: that would throw away the object
#     files and force a full rebuild on every install
#
# Everything runs through `make -n`, so no cmake/Qt toolchain is needed, except
# the app cases which are skipped (with a notice) when a Makefile needs a
# toolchain at parse time that is not installed.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

source "$SCRIPT_DIR/test-helpers.sh"

# cmake apps driven by ram-build.mk: app directory -> build target to dry-run.
declare -A CMAKE_APPS=(
	[cliphist-gui]="all"
	[mymedia]="all"
	[zettelkasten-app]="all"
	[kanata-viewer]="all"
	[osd-overlay]="build"
	[libs/common-qt-qml]="build-native"
)

WORK_DIR="$(mktemp -d)"

cleanup_test_env() {
	rm -rf "$WORK_DIR"
}

# A throwaway makefile that prints how ram-build.mk resolves the build tuning.
cat >"$WORK_DIR/probe.mk" <<EOF
include $APP_ROOT/make/ram-build.mk

.PHONY: probe
probe:
	@printf 'jobs=%s\\n' '\$(BUILD_JOBS)'
	@printf 'budget=%s\\n' '\$(BUILD_RAM_BUDGET_MB)'
	@printf 'job_mem=%s\\n' '\$(BUILD_JOB_MEM_MB)'
	@printf 'reserve=%s\\n' '\$(BUILD_RESERVE_MB)'
	@printf 'global_compile_jobs=%s\\n' '\$(DOTFILES_CXX_MAX_COMPILE_JOBS)'
	@printf 'build_memory_max=%s\\n' '\$(DOTFILES_BUILD_MEMORY_MAX_MB)'
	@printf 'ram_build=%s\\n' '\$(RAM_BUILD)'
	@printf 'gocache=%s\\n' '\$(GOCACHE)'
	@printf 'gocache_env=%s\\n' "\$\$GOCACHE"
	@printf 'fast_ld=%s\\n' '\$(FAST_LD)'
	@printf 'linker_flags=%s\\n' '\$(CMAKE_LINKER_FLAGS)'
	@printf 'ccache_dir=%s\\n' '\$(CCACHE_DIR)'
	@printf 'ccache_max=%s\\n' '\$(CCACHE_MAXSIZE)'
	@printf 'ccache_compress=%s\\n' '\$(CCACHE_COMPRESS)'
	@printf 'ccache_nocompress=%s\\n' '\$(CCACHE_NOCOMPRESS)'
	@printf 'rust_wrapper=%s\\n' '\$(RUSTC_WRAPPER)'
	@printf 'sccache_dir=%s\\n' '\$(SCCACHE_DIR)'
	@printf 'sccache_size=%s\\n' '\$(SCCACHE_CACHE_SIZE)'
EOF

# The cases below assert through check_* helpers and `|| return 1` rather than
# the shared assert_* helpers: the runner captures a case's output in a command
# substitution, so anything the shared helpers record in their counters is lost
# with that subshell and a failure would go unnoticed.

check_equals() {
	local expected="$1" actual="$2" what="$3"
	if [[ "$expected" != "$actual" ]]; then
		printf '  ✗ %s: expected <%s>, got <%s>\n' "$what" "$expected" "$actual" >&2
		return 1
	fi
}

check_contains() {
	local haystack="$1" needle="$2" what="$3"
	if [[ "$haystack" != *"$needle"* ]]; then
		printf '  ✗ %s: expected to find <%s> in:\n%s\n' "$what" "$needle" "$haystack" >&2
		return 1
	fi
}

check_not_contains() {
	local haystack="$1" needle="$2" what="$3"
	if [[ "$haystack" == *"$needle"* ]]; then
		printf '  ✗ %s: expected no <%s> in:\n%s\n' "$what" "$needle" "$haystack" >&2
		return 1
	fi
}

# Fails when any single line matches the regex: used for assertions about the
# shape of a whole dry-run, e.g. no line ending in a bare `--parallel`.
check_no_line_matches() {
	local haystack="$1" regex="$2" what="$3"
	if printf '%s\n' "$haystack" | grep -qE -- "$regex"; then
		printf '  ✗ %s: expected no line matching <%s> in:\n%s\n' "$what" "$regex" "$haystack" >&2
		return 1
	fi
}

# Resolve one probe value under a given environment.
probe_value() {
	local key="$1"
	shift
	# `-u CI` keeps the cases independent of where the suite runs: GitHub sets
	# CI=true, and the CI guard would force RAM_BUILD=0 for every probe. Cases
	# that mean to exercise CI pass CI=... in "$@", which wins over the -u.
	#
	# The rust-cache variables are cleared for the same reason: the usual caller
	# is a root Make target such as `make test-ram-build-budget`, and the root
	# Makefile includes ram-build.mk, which exports them to every recipe. A probe
	# that means "without sccache" has to start without the wrapper this host's
	# outer make already found.
	#
	# The exported build-tuning values (the job count and the budget the build
	# slice gets) are cleared as well, so an outer root make invocation cannot
	# pin the numbers a case is trying to compute.
	env -u CI -u RAM_BUILD -u RAM_BUILD_CACHES_ON_DISK -u RAM_BUILD_PROJECT \
		-u BUILD_JOBS -u RAM_BUILD_JOBS -u PARALLEL -u BUILD_JOB_MAX \
		-u BUILD_RAM_BUDGET_MB -u BUILD_RAM_BUDGET_PERCENT -u BUILD_RAM_BUDGET_MAX_MB \
		-u BUILD_JOB_MEM_MB -u BUILD_RESERVE_MB -u MEM_TOTAL_MB -u MEM_AVAILABLE_MB \
		-u CCACHE_DIR -u CCACHE_MAXSIZE -u CCACHE_COMPRESS -u CCACHE_NOCOMPRESS \
		-u RUSTC_WRAPPER -u SCCACHE_DIR -u SCCACHE_CACHE_SIZE \
		-u DOTFILES_CXX_MAX_COMPILE_JOBS -u DOTFILES_BUILD_MEMORY_MAX_MB \
		-u DOTFILES_CXX_OOM_SCORE_ADJ \
		"$@" make -f "$WORK_DIR/probe.mk" probe 2>/dev/null | sed -n "s/^${key}=//p"
}

# The knobs an app Makefile resolves its job count from. Pinned so the expected
# count does not depend on how many cores or how much RAM the test machine has:
# a 10 GiB budget with 2048 MiB per job and 2048 MiB of reserve allows 4.
BUDGET_ENV=(
	-u DOTFILES_CXX_MAX_COMPILE_JOBS -u DOTFILES_BUILD_MEMORY_MAX_MB
	-u RAM_BUILD_CACHES_ON_DISK
	BUILD_JOB_MAX=28 BUILD_RAM_BUDGET_MB=10240 BUILD_JOB_MEM_MB=2048 BUILD_RESERVE_MB=2048
)
EXPECTED_JOBS=4

app_dry_run() {
	local app="$1"
	shift
	env "${BUDGET_ENV[@]}" RAM_BUILD=1 RAM_BUILD_ROOT="$WORK_DIR/ram-root" make -n -C "$APP_ROOT/$app" "$@" 2>&1 || true
}

is_missing_toolchain() {
	[[ "$1" == *"was not found"* || "$1" == *"No such file or directory"* ]]
}

skip_notice() {
	printf '  - skipping %s (toolchain not installed)\n' "$1"
}

test_budget_is_half_of_ram_capped_at_fourteen_gib() {
	# The ceiling the user asked for: half of RAM, or 14 GiB, whichever is
	# lower. MemAvailable is raised out of the way so this isolates the cap.
	check_equals "14336" \
		"$(probe_value budget MEM_TOTAL_MB=32768 MEM_AVAILABLE_MB=65536)" \
		"32 GiB machine: half is 16 GiB, capped at 14 GiB" || return 1
	check_equals "14336" \
		"$(probe_value budget MEM_TOTAL_MB=65536 MEM_AVAILABLE_MB=65536)" \
		"64 GiB machine stays at 14 GiB" || return 1
	check_equals "8192" \
		"$(probe_value budget MEM_TOTAL_MB=16384 MEM_AVAILABLE_MB=65536)" \
		"16 GiB machine gets half" || return 1
	check_equals "4096" \
		"$(probe_value budget MEM_TOTAL_MB=8192 MEM_AVAILABLE_MB=65536)" \
		"8 GiB machine gets half" || return 1

	# The share is a knob, and a pinned budget skips the calculation entirely.
	check_equals "4096" \
		"$(probe_value budget MEM_TOTAL_MB=16384 MEM_AVAILABLE_MB=65536 BUILD_RAM_BUDGET_PERCENT=25)" \
		"25 % share of 16 GiB" || return 1
	check_equals "16384" \
		"$(probe_value budget MEM_TOTAL_MB=32768 MEM_AVAILABLE_MB=1024 BUILD_RAM_BUDGET_MB=16384)" \
		"pinned budget wins over both the cap and MemAvailable" || return 1

	# Memory already in use shrinks the budget: builds never claim what the
	# kernel does not have, whatever the ceiling allows.
	check_equals "4096" \
		"$(probe_value budget MEM_TOTAL_MB=32768 MEM_AVAILABLE_MB=4096)" \
		"busy desktop claims only what is available" || return 1

	# Unreadable /proc/meminfo falls back to the ceiling instead of nothing.
	check_equals "14336" \
		"$(probe_value budget MEM_TOTAL_MB=0 MEM_AVAILABLE_MB=0)" \
		"unreadable meminfo" || return 1
}

test_job_count_comes_from_the_memory_budget() {
	# Isolate the budget: a pinned budget leaves the PSS reservation and the
	# reserve as the only limits. (16384 - 1024) / 1024 = 15.
	check_equals "15" \
		"$(probe_value jobs BUILD_JOB_MAX=28 BUILD_RAM_BUDGET_MB=16384 BUILD_JOB_MEM_MB=1024 \
			BUILD_RESERVE_MB=1024)" \
		"28 cores within a 16 GiB budget" || return 1

	# A machine with more cores must not get more jobs: the budget binds.
	check_equals "15" \
		"$(probe_value jobs BUILD_JOB_MAX=64 BUILD_RAM_BUDGET_MB=16384 BUILD_JOB_MEM_MB=1024 \
			BUILD_RESERVE_MB=1024)" \
		"64 cores within the same budget" || return 1

	# Fewer cores than the budget allows: the cores bind instead.
	check_equals "4" \
		"$(probe_value jobs BUILD_JOB_MAX=4 BUILD_RAM_BUDGET_MB=16384 BUILD_JOB_MEM_MB=1024 \
			BUILD_RESERVE_MB=1024)" \
		"4 cores within the same budget" || return 1

	# Heavier translation units: the budget buys fewer parallel jobs.
	check_equals "7" \
		"$(probe_value jobs BUILD_JOB_MAX=28 BUILD_RAM_BUDGET_MB=16384 BUILD_JOB_MEM_MB=2048 \
			BUILD_RESERVE_MB=1024)" \
		"2 GiB per job within the same budget" || return 1
}

test_job_count_follows_available_memory() {
	# Unpinned on a 32 GiB machine with 16 GiB available: the 14 GiB ceiling
	# binds, and (14336 - 2048) / 1024 = 12 jobs -- the whole build, not the two
	# slots the old fixed ceiling allowed.
	check_equals "12" \
		"$(probe_value jobs MEM_TOTAL_MB=32768 MEM_AVAILABLE_MB=16384 BUILD_JOB_MAX=28)" \
		"32 GiB machine, 16 GiB available" || return 1

	# A session already holding most of RAM leaves room for four:
	# 6144 - 2048 = 4096, / 1024 = 4.
	check_equals "4" \
		"$(probe_value jobs MEM_TOTAL_MB=32768 MEM_AVAILABLE_MB=6144 BUILD_JOB_MAX=28)" \
		"32 GiB machine, 6 GiB available" || return 1

	# A pinned budget wins over the live reading, which is how CI stays
	# reproducible on a loaded runner.
	check_equals "14" \
		"$(probe_value jobs MEM_TOTAL_MB=32768 MEM_AVAILABLE_MB=1024 BUILD_RAM_BUDGET_MB=16384 BUILD_JOB_MAX=28)" \
		"pinned budget on a busy machine" || return 1

	# Without /proc/meminfo the 14 GiB ceiling applies and permits twelve.
	check_equals "12" \
		"$(probe_value jobs MEM_TOTAL_MB=0 MEM_AVAILABLE_MB=0 BUILD_JOB_MAX=28)" \
		"unreadable MemAvailable" || return 1
}

test_job_count_never_reaches_zero() {
	# A budget smaller than the reserve would otherwise compute a negative or
	# zero job count, which cmake reads as "use the toolchain default".
	local tiny
	tiny="$(probe_value jobs BUILD_JOB_MAX=28 BUILD_RAM_BUDGET_MB=512 BUILD_RESERVE_MB=1024)"
	check_equals "1" "$tiny" "budget below the reserve"

	# The 2 GiB budget of a small machine still yields one job.
	local gib
	gib="$(probe_value jobs BUILD_JOB_MAX=28 BUILD_RAM_BUDGET_MB=2048 BUILD_JOB_MEM_MB=2048 BUILD_RESERVE_MB=1024)"
	check_equals "1" "$gib" "single-job budget"
}

test_budget_script_rejects_invalid_knobs() {
	local script="$APP_ROOT/scripts/build-memory-budget.sh"
	local status=0
	BUILD_RAM_BUDGET_PERCENT=0 bash "$script" --budget-mb >/dev/null 2>&1 || status=$?
	check_equals "2" "$status" "zero percent rejected" || return 1

	status=0
	BUILD_JOB_MEM_MB=abc bash "$script" --jobs >/dev/null 2>&1 || status=$?
	check_equals "2" "$status" "non-numeric job memory rejected" || return 1

	status=0
	BUILD_RAM_BUDGET_PERCENT=101 bash "$script" --budget-mb >/dev/null 2>&1 || status=$?
	check_equals "2" "$status" "percent above 100 rejected" || return 1

	status=0
	bash "$script" --nonsense >/dev/null 2>&1 || status=$?
	check_equals "2" "$status" "unknown argument rejected" || return 1

	check_contains "$(bash "$script" --help)" "--budget-mb" "usage mentions the modes" || return 1
}

test_ci_never_builds_in_ram() {
	# The workflows set RAM_BUILD=0 themselves; this is the guard that catches an
	# inherited or copied export, so a CI job cannot compile into the runner's
	# memory (and cannot OOM on a tmpfs tree it never sees again).
	check_equals "0" "$(probe_value ram_build CI=true RAM_BUILD=1)" \
		"CI with RAM_BUILD=1 exported"
	check_equals "0" "$(probe_value ram_build CI=true)" "CI with the default"

	# What the guard is for: in CI the caches stay where the workflow put them
	# (on disk, restored by actions/cache), not in the runner's tmpfs.
	check_equals "" "$(probe_value ccache_dir -u CCACHE_DIR CI=true RAM_BUILD=1)" \
		"CI leaves ccache on disk"
}

test_go_build_cache_uses_ram_on_every_developer_host() {
	local user expected
	user="$(id -un)"
	expected="/tmp/ram-cache/${user}-dotfiles/go-build"

	check_equals "$expected" \
		"$(probe_value gocache -u CI -u GOCACHE RAM_BUILD=1)" \
		"Go cache default under RAM builds"
	check_equals "$expected" \
		"$(probe_value gocache -u CI -u GOCACHE RAM_BUILD=0)" \
		"Go cache stays available with on-disk native builds"
	check_equals "$expected" \
		"$(probe_value gocache_env -u CI -u GOCACHE RAM_BUILD=0)" \
		"Go cache is exported to recipe processes"

	check_equals "/tmp/custom-go-cache" \
		"$(probe_value gocache -u CI RAM_GO_CACHE_DIR=/tmp/custom-go-cache)" \
		"RAM_GO_CACHE_DIR override"
	check_equals "/mnt/persistent-go-cache" \
		"$(probe_value gocache -u CI GOCACHE=/mnt/persistent-go-cache)" \
		"explicit GOCACHE override"
	check_equals "" \
		"$(probe_value gocache -u GOCACHE CI=true)" \
		"CI keeps the Go cache disk-backed"
}

test_cpp_compile_guard_shares_the_budget_across_builds() {
	python3 - "$APP_ROOT/scripts/cxx-compile-guard.sh" "$WORK_DIR" <<'PY'
import fcntl
import os
import pathlib
import subprocess
import sys
import time

guard = pathlib.Path(sys.argv[1])
work_dir = pathlib.Path(sys.argv[2])
command = (
    "import pathlib,sys,time; "
    "p=pathlib.Path(sys.argv[1]); f=p.open('a'); "
    "f.write('start\\n'); f.flush(); time.sleep(0.2); "
    "f.write('end\\n'); f.close()"
)


def run_case(label, expected, override=None, extra_env=None):
    log = work_dir / f"compile-guard-{label}-events.log"
    env = os.environ.copy()
    env["DOTFILES_CXX_COMPILE_LOCK_FILE"] = str(work_dir / f"compile-guard-{label}.lock")
    env.pop("DOTFILES_CXX_MAX_COMPILE_JOBS", None)
    if override is not None:
        env["DOTFILES_CXX_MAX_COMPILE_JOBS"] = str(override)
    if extra_env:
        env.update(extra_env)
    processes = [
        subprocess.Popen([str(guard), sys.executable, "-c", command, str(log)], env=env)
        for _ in range(8)
    ]
    exit_codes = [process.wait() for process in processes]
    events = log.read_text().splitlines()
    active = maximum = 0
    for event in events:
        active += 1 if event == "start" else -1
        maximum = max(maximum, active)
    if exit_codes != [0] * len(processes) or active != 0 or maximum != expected:
        raise SystemExit(
            f"C++ compile slots failed ({label}): exits={exit_codes}, events={events}, "
            f"max_active={maximum}, expected={expected}"
        )


# A 16 GiB machine: the budget is 8192 MiB and (8192 - 2048) / 1024 = 6 slots.
# The guard must compute them from the budget when nothing exported a count.
run_case(
    "budget",
    6,
    None,
    {"MEM_TOTAL_MB": "16384", "MEM_AVAILABLE_MB": "65536", "BUILD_JOB_MAX": "8"},
)
run_case("override-three", 3, 3)

# More slots than CPUs add address space, never throughput.
cores = len(os.sched_getaffinity(0))
run_case("override-high", min(8, cores), 64)

# The old launcher held the unsuffixed lock exclusively. The shared lock in
# the new launcher must wait for that build before taking one of its slots.
legacy_prefix = work_dir / "compile-guard-legacy.lock"
legacy_log = work_dir / "compile-guard-legacy-events.log"
legacy_env = os.environ.copy()
legacy_env["DOTFILES_CXX_COMPILE_LOCK_FILE"] = str(legacy_prefix)
legacy_env.pop("DOTFILES_CXX_MAX_COMPILE_JOBS", None)
with legacy_prefix.open("a") as legacy_lock:
    fcntl.flock(legacy_lock, fcntl.LOCK_EX)
    process = subprocess.Popen(
        [str(guard), sys.executable, "-c", command, str(legacy_log)], env=legacy_env
    )
    time.sleep(0.2)
    if process.poll() is not None or legacy_log.exists():
        raise SystemExit("new compiler launcher overlapped an old exclusive lock")
    fcntl.flock(legacy_lock, fcntl.LOCK_UN)
    exit_code = process.wait(timeout=5)
if exit_code != 0 or legacy_log.read_text().splitlines() != ["start", "end"]:
    raise SystemExit(
        f"new compiler launcher failed after old lock release: exit={exit_code}"
    )
PY
	check_equals "4194304" \
		"$(DOTFILES_CXX_COMPILE_LOCK_FILE="$WORK_DIR/compile-guard-limit.lock" \
			"$APP_ROOT/scripts/cxx-compile-guard.sh" bash -c 'ulimit -v')" \
		"default 4 GiB virtual-memory ceiling"
	check_equals "1048576" \
		"$(DOTFILES_CXX_COMPILE_LOCK_FILE="$WORK_DIR/compile-guard-override.lock" \
			DOTFILES_CXX_MAX_VIRTUAL_MEMORY_MB=1024 \
			"$APP_ROOT/scripts/cxx-compile-guard.sh" bash -c 'ulimit -v')" \
		"configurable virtual-memory ceiling"
	if DOTFILES_CXX_COMPILE_LOCK_FILE="$WORK_DIR/compile-guard-too-high.lock" \
		DOTFILES_CXX_MAX_VIRTUAL_MEMORY_MB=4097 \
		"$APP_ROOT/scripts/cxx-compile-guard.sh" bash -c true >/dev/null 2>&1; then
		printf '  ✗ compiler virtual-memory limit accepted a value above 4 GiB\n' >&2
		return 1
	fi
	if DOTFILES_CXX_COMPILE_LOCK_FILE="$WORK_DIR/compile-guard-slots-invalid.lock" \
		DOTFILES_CXX_MAX_COMPILE_JOBS=0 \
		"$APP_ROOT/scripts/cxx-compile-guard.sh" bash -c true >/dev/null 2>&1; then
		printf '  ✗ compiler guard accepted zero compile slots\n' >&2
		return 1
	fi
	check_contains "$(<"$APP_ROOT/cmake/ProjectDefaults.cmake")" \
		"include(CppCompileGuard)" "apps CMake tree uses the global compile lock" || return 1
	check_contains "$(<"$APP_ROOT/libs/common-qt/CMakeLists.txt")" \
		"CppCompileGuard.cmake" "standalone CommonQt tree uses the global compile lock" || return 1
	check_contains "$(<"$APP_ROOT/libs/common-qt-qml/native/CMakeLists.txt")" \
		"CppCompileGuard.cmake" "standalone QML-native tree uses the global compile lock" || return 1
}

# The bug that started this: the kernel's OOM killer took the terminal because
# nothing told it the compiler was expendable.
test_compilers_are_the_preferred_oom_victim() {
	local guard="$APP_ROOT/scripts/cxx-compile-guard.sh"
	local observed
	observed="$(DOTFILES_CXX_COMPILE_LOCK_FILE="$WORK_DIR/oom-default.lock" \
		"$guard" bash -c 'cat /proc/self/oom_score_adj')"
	check_equals "1000" "$observed" "compiler runs at oom_score_adj 1000" || return 1

	# The child inherits it, so cc1plus -- the process that actually allocates --
	# is the first candidate the kernel considers.
	observed="$(DOTFILES_CXX_COMPILE_LOCK_FILE="$WORK_DIR/oom-child.lock" \
		"$guard" bash -c 'exec cat /proc/self/oom_score_adj')"
	check_equals "1000" "$observed" "compiler children inherit the demotion" || return 1

	local status=0
	DOTFILES_CXX_COMPILE_LOCK_FILE="$WORK_DIR/oom-invalid.lock" \
		DOTFILES_CXX_OOM_SCORE_ADJ=2000 "$guard" bash -c true >/dev/null 2>&1 || status=$?
	check_equals "2" "$status" "out-of-range OOM score rejected" || return 1
}

test_builds_use_the_optional_slice_wrapper() {
	local out wrapper status=0
	out="$(env "${BUDGET_ENV[@]}" RAM_BUILD=1 make -n -B -C "$APP_ROOT/mymedia" all 2>&1 || true)"
	if is_missing_toolchain "$out"; then
		skip_notice "mymedia"
		return 0
	fi
	check_contains "$out" "scripts/run-build-in-slice.sh" \
		"CMake builds use the optional slice wrapper" || return 1
	check_contains "$out" "cmake --build" "the wrapper still runs cmake" || return 1

	wrapper="$(<"$APP_ROOT/scripts/run-build-in-slice.sh")"
	check_contains "$wrapper" 'exec "$@"' "wrapper supports direct execution" || return 1
	check_contains "$wrapper" "APPS_BUILD_SLICE" "wrapper has an opt-in" || return 1
	check_equals "fallback" \
		"$(APPS_BUILD_SLICE=0 bash "$APP_ROOT/scripts/run-build-in-slice.sh" /bin/echo fallback)" \
		"disabled slice runs the command directly" || return 1
	APPS_BUILD_SLICE=0 bash "$APP_ROOT/scripts/run-build-in-slice.sh" /bin/false || status=$?
	check_equals "1" "$status" "direct execution propagates the exit status" || return 1
}

# A direct `cmake --build` never reads the Makefile budget, so its Ninja pool
# has to follow the exported count instead of a fixed two.
test_cmake_compile_pool_follows_the_budget() {
	local tree file marker
	# Three entry points compile C++: the apps superbuild and standalone apps
	# through ProjectDefaults, plus the two trees with their own top-level
	# CMakeLists. All of them must take the shared pool instead of a local copy,
	# which is how a subproject used to reset the parent's budget back to two.
	for tree in \
		"$APP_ROOT/cmake/ProjectDefaults.cmake|include(CompileJobPool)" \
		"$APP_ROOT/libs/common-qt/CMakeLists.txt|cmake/CompileJobPool.cmake" \
		"$APP_ROOT/libs/common-qt-qml/native/CMakeLists.txt|cmake/CompileJobPool.cmake"; do
		file="${tree%%|*}"
		marker="${tree#*|}"
		check_contains "$(<"$file")" "$marker" "$file uses the shared compile pool" || return 1
	done

	local pool="$APP_ROOT/cmake/CompileJobPool.cmake"
	check_contains "$(<"$pool")" 'ENV{DOTFILES_CXX_MAX_COMPILE_JOBS}' \
		"compile pool follows the exported job count" || return 1
	check_contains "$(<"$pool")" "ProcessorCount" \
		"compile pool falls back to the core count" || return 1
	check_contains "$(<"$pool")" "include_guard(GLOBAL)" \
		"a nested tree cannot overwrite the pool" || return 1
	check_not_contains "$(<"$pool")" "COMPILE_JOBS at 2" \
		"compile pool is no longer pinned at two" || return 1

	# No entry point may keep its own two-slot cap.
	for file in "$pool" \
		"$APP_ROOT/cmake/ProjectDefaults.cmake" \
		"$APP_ROOT/libs/common-qt/CMakeLists.txt" \
		"$APP_ROOT/libs/common-qt-qml/native/CMakeLists.txt"; do
		check_not_contains "$(<"$file")" "Capping DOTFILES_CXX_COMPILE_JOBS at 2" \
			"$file has no two-slot cap" || return 1
		check_not_contains "$(<"$file")" "DOTFILES_CXX_COMPILE_JOBS 2 CACHE" \
			"$file does not default the pool to two" || return 1
	done

	# The pool is in the CMake cache, so a tree configured while the budget was
	# smaller must force one reconfigure instead of quietly throttling forever.
	check_contains "$(<"$APP_ROOT/make/superbuild.mk")" \
		"DOTFILES_CXX_COMPILE_JOBS:STRING" "a stale cached pool forces a reconfigure" || return 1
}

test_explicit_overrides_win() {
	check_equals "3" "$(probe_value jobs BUILD_JOBS=3 BUILD_JOB_MAX=28)" "explicit BUILD_JOBS"
	check_equals "3" "$(probe_value global_compile_jobs BUILD_JOBS=3 BUILD_JOB_MAX=28)" \
		"launcher receives explicit BUILD_JOBS"
	# CI passes PARALLEL, which must keep working as before.
	check_equals "2" "$(probe_value jobs PARALLEL=2 BUILD_JOB_MAX=28)" "CI PARALLEL"
	check_equals "2" "$(probe_value global_compile_jobs PARALLEL=2 BUILD_JOB_MAX=28)" \
		"global compile slots follow PARALLEL"
	# The slice is told the same budget, so capping and job sizing stay in step.
	check_equals "10240" "$(probe_value build_memory_max BUILD_RAM_BUDGET_MB=10240)" \
		"slice budget is exported"
}

test_cmake_apps_use_the_budgeted_job_count() {
	local app out
	for app in "${!CMAKE_APPS[@]}"; do
		out="$(app_dry_run "$app" "${CMAKE_APPS[$app]}")"
		if is_missing_toolchain "$out"; then
			skip_notice "$app"
			continue
		fi
		check_contains "$out" "--parallel $EXPECTED_JOBS" "$app build job count" || return 1
		# A bare `--parallel` means "one job per core", which is what the budget
		# exists to prevent.
		check_no_line_matches "$out" '--parallel[[:space:]]*$' "$app bare --parallel" || return 1
	done
}

test_app_tests_use_the_budgeted_job_count() {
	local out
	out="$(app_dry_run mymedia test)"
	if is_missing_toolchain "$out"; then
		skip_notice "mymedia test"
		return 0
	fi
	check_contains "$out" "--parallel $EXPECTED_JOBS" "test build job count" || return 1
}

test_fast_linker_is_used_when_installed() {
	local out
	out="$(env FAST_LD=lld RAM_BUILD=1 RAM_BUILD_ROOT="$WORK_DIR/ram-root" make -n -C "$APP_ROOT/mymedia" all 2>&1 || true)"
	check_contains "$out" "-DCMAKE_EXE_LINKER_FLAGS=-fuse-ld=lld" "exe linker flag" || return 1
	check_contains "$out" "-DCMAKE_SHARED_LINKER_FLAGS=-fuse-ld=lld" "shared linker flag" || return 1

	out="$(env FAST_LD=mold RAM_BUILD=1 RAM_BUILD_ROOT="$WORK_DIR/ram-root" make -n -C "$APP_ROOT/mymedia" all 2>&1 || true)"
	check_contains "$out" "-fuse-ld=mold" "mold selected explicitly" || return 1
	check_not_contains "$out" "-fuse-ld=lld" "mold replaces lld" || return 1
}

# A stand-in for sccache: the probe only cares that ram-build.mk found and
# exported a wrapper, never that it actually compiled something.
install_fake_sccache() {
	local dir="$WORK_DIR/fake-bin"
	mkdir -p "$dir"
	printf '#!/bin/sh\nexit 0\n' >"$dir/sccache"
	chmod +x "$dir/sccache"
	printf '%s' "$dir"
}

test_ccache_persists_on_disk() {
	local user
	user="$(id -un)"
	check_equals "/tmp/ram-cache/${user}-dotfiles/ccache" \
		"$(probe_value ccache_dir RAM_BUILD=1)" "ccache directory under RAM builds"
	check_equals "200M" \
		"$(probe_value ccache_max RAM_BUILD=1)" "ccache size cap under RAM builds"
	check_equals "1" \
		"$(probe_value ccache_compress RAM_BUILD=1)" "ccache compresses entries"
	check_equals "" \
		"$(probe_value ccache_compress RAM_BUILD=1 CCACHE_NOCOMPRESS=1)" \
		"CCACHE_NOCOMPRESS is honoured"
	check_equals "/mnt/somewhere" \
		"$(probe_value ccache_dir RAM_BUILD=1 CCACHE_DIR=/mnt/somewhere)" \
		"explicit CCACHE_DIR"
	check_equals "" "$(probe_value ccache_dir RAM_BUILD=0)" \
		"no ccache override for an on-disk build"
	check_equals "" "$(probe_value ccache_max RAM_BUILD=0)" \
		"no ccache cap for an on-disk build"
}

test_rust_compiles_are_wrapped_by_sccache() {
	local fake user path
	fake="$(install_fake_sccache)"
	path="$fake:$PATH"
	user="$(id -un)"

	check_equals "$fake/sccache" \
		"$(probe_value rust_wrapper PATH="$path")" \
		"rustc wrapper points at sccache"
	check_equals "/tmp/ram-cache/${user}-dotfiles/sccache" \
		"$(probe_value sccache_dir RAM_BUILD=1 PATH="$path")" \
		"cache directory default under RAM builds"
	check_equals "200M" \
		"$(probe_value sccache_size RAM_BUILD=1 PATH="$path")" \
		"cache size cap under RAM builds"
	check_equals "$HOME/.cache/sccache" \
		"$(probe_value sccache_dir -u XDG_CACHE_HOME RAM_BUILD=0 PATH="$path")" \
		"cache directory for on-disk builds"
	check_equals "/tmp/somewhere" \
		"$(probe_value sccache_dir PATH="$path" SCCACHE_DIR=/tmp/somewhere)" \
		"explicit SCCACHE_DIR"
	check_equals "other-wrapper" \
		"$(probe_value rust_wrapper PATH="$path" RUSTC_WRAPPER=other-wrapper)" \
		"inherited RUSTC_WRAPPER"
}

test_rust_compiles_stay_unwrapped_without_sccache() {
	# Without sccache (absent from PATH, or disabled explicitly) cargo must
	# compile exactly as it did before, and no cache variables should be
	# exported for a cache that does not exist. RUST_CACHE= is what the
	# `command -v` lookup resolves to on a machine without sccache.
	check_equals "" "$(probe_value rust_wrapper RUST_CACHE=)" "no wrapper"
	check_equals "" "$(probe_value sccache_dir RUST_CACHE=)" "no cache dir"
	check_equals "" "$(probe_value sccache_size RUST_CACHE=)" "no cache cap"
}

test_no_linker_flags_without_a_fast_linker() {
	# CI images and stock machines have neither mold nor lld; the flags must
	# stay empty so the toolchain default is used.
	local out
	out="$(env FAST_LD= RAM_BUILD=1 RAM_BUILD_ROOT="$WORK_DIR/ram-root" make -n -C "$APP_ROOT/mymedia" all 2>&1 || true)"
	check_not_contains "$out" "-fuse-ld" "no linker flag without a fast linker" || return 1
}

run_cases_and_summarize() {
	local name failed=0 passed=0
	for name in $(declare -F | awk '{print $3}' | grep '^test_'); do
		local start_time="${EPOCHREALTIME:-$(date +%s)}"
		if output=$("$name" 2>&1); then
			local end_time="${EPOCHREALTIME:-$(date +%s)}"
			local duration
			duration=$(format_duration "$start_time" "$end_time")
			passed=$((passed + 1))
			printf " ${GREEN}✓ PASS${NC}: %s ${GRAY}%s${NC}\n" "$name" "$duration"
		else
			local end_time="${EPOCHREALTIME:-$(date +%s)}"
			local duration
			duration=$(format_duration "$start_time" "$end_time")
			failed=$((failed + 1))
			printf "\n${YELLOW}--- Failed: %s (${duration}) ---${NC}\n%s\n" "$name" "$output"
		fi
	done

	if [[ "$failed" -gt 0 ]]; then
		printf "\n${RED}✗ %s/%s tests failed.${NC}\n" "$failed" "$((failed + passed))" >&2
		return 1
	fi

	printf "\n${GREEN}✓ All %s tests passed!${NC}\n" "$passed"
}

main() {
	trap cleanup_test_env EXIT
	run_cases_and_summarize
}

if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
	main "$@"
fi
