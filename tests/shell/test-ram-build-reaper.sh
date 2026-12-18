#!/usr/bin/env bash
#
# Tests for scripts/ram-build-reaper.sh
#
# The contract these tests pin:
#   * idle reaping is OFF by default -- a stale tree survives a run that has
#     plenty of memory and no IDLE_MINUTES set
#   * IDLE_MINUTES is an opt-in legacy knob: set it (any positive value) and
#     idle trees are reaped again; set it to 0 and reaping stays off
#   * the low-memory trigger fires only when memory is short AND the tree is
#     not in use
#   * "in use" means either a write in the last ACTIVE_GRACE_SECONDS (fast
#     mtime check), a process with its cwd at/under the tree (cheap /proc
#     scan), or an open file inside the tree (lsof +D, /proc fallback)
#   * --dry-run logs without deleting; unsafe RAM_BUILD_ROOT (including an
#     explicit empty value) is refused; a missing root is a no-op;
#     non-directory entries inside the root are ignored
#   * cache roots are monitored independently, active compiler clients protect
#     their cache, and reclamation stops when MemAvailable reaches recovery
#
# Cases run through a subshell (the shared runner captures output via a
# command substitution), so they assert with `check_*` and `|| return 1`
# instead of the shared assert_* helpers, whose counters would be lost with
# that subshell.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

source "$SCRIPT_DIR/test-helpers.sh"

REAPER="$APP_ROOT/scripts/ram-build-reaper.sh"
TEST_ROOT="${TMPDIR:-/tmp}/dotfiles-test-ram-reaper-$$"
BUILD_ROOT="$TEST_ROOT/build"
CACHE_ROOT="$TEST_ROOT/cache"
TEST_PROC_ROOT="$TEST_ROOT/proc"
TEST_MEMINFO="$TEST_ROOT/meminfo"
TEST_REAPER="$TEST_ROOT/ram-build-reaper.sh"
TMPFS_TMP_PATH="$TEST_ROOT/tmpfs"
TMPFS_SHM_PATH="$TEST_ROOT/shm"
TEST_TMP_TYPE_FILE="$TEST_ROOT/tmp-type"
TEST_TMP_MODE_FILE="$TEST_ROOT/tmp-mode"
TEST_TMP_DEVICE_FILE="$TEST_ROOT/tmp-device"
TEST_TREE_DEVICE_FILE="$TEST_ROOT/tree-device"
TEST_SHM_TYPE_FILE="$TEST_ROOT/shm-type"
TEST_SHM_MODE_FILE="$TEST_ROOT/shm-mode"
TEST_TMP_AVAILABLE_FILE="$TEST_ROOT/tmp-available"
TEST_SHM_AVAILABLE_FILE="$TEST_ROOT/shm-available"
TEST_NOTIFY_LOG="$TEST_ROOT/notify.log"
TEST_REAL_RM="$(command -v rm)"

prepare_test_reaper() {
	mkdir -p "$TEST_PROC_ROOT"
	# Keep process-table checks hermetic and small. The test copy differs only
	# in the two /proc globs; the active-cwd case adds a matching fake entry.
	sed \
		-e "s|/proc/[[]0-9[]]*\\*/cwd|$TEST_PROC_ROOT/[0-9]*/cwd|" \
		-e "s|/proc/[[]0-9[]]*\\*/fd/\\*|$TEST_PROC_ROOT/[0-9]*/fd/*|" \
		-e "s|/proc/meminfo|$TEST_MEMINFO|g" \
		"$REAPER" >"$TEST_REAPER"
	chmod +x "$TEST_REAPER"
}

setup_test_env() {
	rm -rf "$TEST_ROOT"
	mkdir -p "$BUILD_ROOT/old" "$BUILD_ROOT/fresh" "$CACHE_ROOT" "$TEST_ROOT/bin"
	prepare_test_mocks
	cat >"$TEST_ROOT/bin/lsof" <<'MOCK'
#!/usr/bin/env bash
printf '%s\n' "$*" >>"$TEST_LSOF_LOG"
[[ "${TEST_LSOF_HAS_MATCH:-0}" == 1 ]]
MOCK
	chmod +x "$TEST_ROOT/bin/lsof"
	cat >"$TEST_ROOT/bin/pgrep" <<'MOCK'
#!/usr/bin/env bash
printf '%s\n' "$*" >>"$TEST_PGREP_LOG"
[[ "${TEST_PGREP_HAS_MATCH:-0}" == 1 ]]
MOCK
	cat >"$TEST_ROOT/bin/rm" <<'MOCK'
#!/usr/bin/env bash
"$TEST_REAL_RM" "$@"
status=$?
if [[ "$status" == 0 && ( -n "${TEST_RECOVER_ON_RM_MATCH:-}" || -n "${TEST_RECOVER_TMP_ON_RM_MATCH:-}" ) ]]; then
	for path in "$@"; do
		if [[ -n "${TEST_RECOVER_ON_RM_MATCH:-}" && "$path" == "$TEST_RECOVER_ON_RM_MATCH/"* ]]; then
			printf 'MemAvailable: %s kB\n' "$((TEST_RECOVERY_MIB * 1024))" >"$TEST_MEMINFO"
		fi
		if [[ -n "${TEST_RECOVER_TMP_ON_RM_MATCH:-}" && "$path" == "$TEST_RECOVER_TMP_ON_RM_MATCH/"* ]]; then
			printf '%s\n' "$TEST_RECOVERY_TMP_MIB" >"$TEST_TMP_AVAILABLE_FILE"
		fi
	done
fi
exit "$status"
MOCK
	chmod +x "$TEST_ROOT/bin/pgrep" "$TEST_ROOT/bin/rm"
	export TEST_LSOF_LOG="$TEST_ROOT/lsof.log"
	export TEST_PGREP_LOG="$TEST_ROOT/pgrep.log"
	export TEST_MEMINFO TEST_REAL_RM
	prepare_test_reaper
	write_available_mib 1024
	echo "object" >"$BUILD_ROOT/old/main.o"
	echo "object" >"$BUILD_ROOT/fresh/main.o"
	touch -d '10 minutes ago' "$BUILD_ROOT/old" "$BUILD_ROOT/old/main.o"
}

prepare_test_mocks() {
	mkdir -p "$TEST_ROOT/bin" "$TEST_PROC_ROOT" "$TMPFS_TMP_PATH" "$TMPFS_SHM_PATH" \
		"$TEST_ROOT/runtime"
	[[ -f "$TEST_TMP_TYPE_FILE" ]] || printf 'tmpfs\n' >"$TEST_TMP_TYPE_FILE"
	[[ -f "$TEST_TMP_MODE_FILE" ]] || printf '1777\n' >"$TEST_TMP_MODE_FILE"
	[[ -f "$TEST_TMP_DEVICE_FILE" ]] || printf '42\n' >"$TEST_TMP_DEVICE_FILE"
	[[ -f "$TEST_TREE_DEVICE_FILE" ]] || printf '42\n' >"$TEST_TREE_DEVICE_FILE"
	[[ -f "$TEST_SHM_TYPE_FILE" ]] || printf 'tmpfs\n' >"$TEST_SHM_TYPE_FILE"
	[[ -f "$TEST_SHM_MODE_FILE" ]] || printf '1777\n' >"$TEST_SHM_MODE_FILE"
	[[ -f "$TEST_TMP_AVAILABLE_FILE" ]] || printf '8192\n' >"$TEST_TMP_AVAILABLE_FILE"
	[[ -f "$TEST_SHM_AVAILABLE_FILE" ]] || printf '8192\n' >"$TEST_SHM_AVAILABLE_FILE"
	: >>"$TEST_NOTIFY_LOG"
	cat >"$TEST_ROOT/bin/stat" <<'MOCK'
#!/usr/bin/env bash
path="${@: -1}"
if [[ "$1" == -f ]]; then
	if [[ "$path" == "$TMPFS_TMP_PATH" ]]; then
		cat "$TEST_TMP_TYPE_FILE"
	else
		cat "$TEST_SHM_TYPE_FILE"
	fi
elif [[ "$1" == -c && "$2" == %a ]]; then
	if [[ "$path" == "$TMPFS_TMP_PATH" ]]; then
		cat "$TEST_TMP_MODE_FILE"
	else
		cat "$TEST_SHM_MODE_FILE"
	fi
elif [[ "$1" == -c && "$2" == %d ]]; then
	if [[ "$path" == "$TMPFS_TMP_PATH" ]]; then
		cat "$TEST_TMP_DEVICE_FILE"
	else
		cat "$TEST_TREE_DEVICE_FILE"
	fi
else
	exit 1
fi
MOCK
	cat >"$TEST_ROOT/bin/df" <<'MOCK'
#!/usr/bin/env bash
path="${@: -1}"
printf 'Filesystem 1M-blocks Used Available Capacity Mounted on\n'
if [[ "$path" == "$TMPFS_TMP_PATH" ]]; then
	available="$(cat "$TEST_TMP_AVAILABLE_FILE")"
else
	available="$(cat "$TEST_SHM_AVAILABLE_FILE")"
fi
printf 'tmpfs 16384 8192 %s 50%% %s\n' "$available" "$path"
MOCK
	cat >"$TEST_ROOT/bin/notify-send" <<'MOCK'
#!/usr/bin/env bash
printf '%s\n' "$*" >>"$TEST_NOTIFY_LOG"
MOCK
	chmod +x "$TEST_ROOT/bin/stat" "$TEST_ROOT/bin/df" "$TEST_ROOT/bin/notify-send"
	export TMPFS_TMP_PATH TMPFS_SHM_PATH TEST_TMP_TYPE_FILE TEST_TMP_MODE_FILE \
		TEST_TMP_DEVICE_FILE TEST_TREE_DEVICE_FILE \
		TEST_SHM_TYPE_FILE TEST_SHM_MODE_FILE TEST_TMP_AVAILABLE_FILE \
		TEST_SHM_AVAILABLE_FILE TEST_NOTIFY_LOG
}

cleanup_test_env() {
	rm -rf "$TEST_ROOT"
}

# Every invocation scrubs the tuning knobs from the ambient environment so a
# user's shell config cannot change what the case is actually testing.
run_reaper() {
	prepare_test_mocks
	[[ -x "$TEST_REAPER" ]] || prepare_test_reaper
	env -u IDLE_MINUTES -u ACTIVE_GRACE_SECONDS -u MIN_AVAILABLE_MIB \
		-u RECOVERY_AVAILABLE_MIB -u MIN_TMP_FREE_MIB -u RECOVERY_TMP_FREE_MIB \
		-u MIN_SHM_FREE_MIB -u ALERT_COOLDOWN_SECONDS \
		-u RAM_BUILD_ROOT -u RAM_CACHE_ROOT \
		-u TEST_LSOF_HAS_MATCH \
		-u TEST_PGREP_HAS_MATCH -u TEST_RECOVER_ON_RM_MATCH -u TEST_RECOVERY_MIB \
		-u TEST_RECOVER_TMP_ON_RM_MATCH -u TEST_RECOVERY_TMP_MIB \
		DRY_RUN=0 RAM_BUILD_ROOT="$BUILD_ROOT" RAM_CACHE_ROOT="$CACHE_ROOT" \
		TMPFS_TMP_PATH="$TMPFS_TMP_PATH" TMPFS_SHM_PATH="$TMPFS_SHM_PATH" \
		XDG_RUNTIME_DIR="$TEST_ROOT/runtime" \
		PATH="$TEST_ROOT/bin:$PATH" "$@" bash "$TEST_REAPER"
}

write_available_mib() {
	printf 'MemAvailable: %s kB\n' "$(($1 * 1024))" >"$TEST_MEMINFO"
}

test_stale_tree_survives_without_idle_reaping() {
	setup_test_env
	mkdir -p "$BUILD_ROOT/ancient"
	echo "object" >"$BUILD_ROOT/ancient/main.o"
	touch -d '8 hours ago' "$BUILD_ROOT/ancient" "$BUILD_ROOT/ancient/main.o"

	# No IDLE_MINUTES, plenty of memory: the tree must survive. This is the
	# whole point of the default-off policy -- a build tree persists for the
	# session so return-to-work stays incremental.
	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" MIN_AVAILABLE_MIB=0

	check_exists "$BUILD_ROOT/ancient/main.o" "idle tree with plenty of memory" || return 1

	cleanup_test_env
}

test_opt_in_idle_minutes_still_reaps() {
	setup_test_env

	# IDLE_MINUTES=5 re-enables proactive reaping: `old` is 10 minutes stale
	# (past the window), `fresh` was written now (inside the window).
	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" IDLE_MINUTES=5 MIN_AVAILABLE_MIB=0

	check_not_exists "$BUILD_ROOT/old" "stale tree with IDLE_MINUTES=5" || return 1
	check_exists "$BUILD_ROOT/fresh" "fresh tree with IDLE_MINUTES=5" || return 1

	cleanup_test_env
}

test_zero_idle_minutes_keeps_idle_reaping_off() {
	setup_test_env
	mkdir -p "$BUILD_ROOT/stale-zero"
	echo "object" >"$BUILD_ROOT/stale-zero/main.o"
	touch -d '30 minutes ago' "$BUILD_ROOT/stale-zero" "$BUILD_ROOT/stale-zero/main.o"

	# IDLE_MINUTES=0 must behave the same as unset: no proactive reaping.
	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" IDLE_MINUTES=0 MIN_AVAILABLE_MIB=0

	check_exists "$BUILD_ROOT/stale-zero/main.o" "IDLE_MINUTES=0 disables idle reaping" || return 1

	cleanup_test_env
}

test_low_memory_reaps_a_genuinely_idle_tree() {
	setup_test_env
	mkdir -p "$BUILD_ROOT/idle"
	echo "object" >"$BUILD_ROOT/idle/main.o"
	touch -d '30 minutes ago' "$BUILD_ROOT/idle" "$BUILD_ROOT/idle/main.o"

	# The fixture reports 1 GiB available, below the configured threshold. The
	# tree is past the mtime grace and nothing has it open, so it is reaped.
	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" MIN_AVAILABLE_MIB=4096 RECOVERY_AVAILABLE_MIB=6144

	check_not_exists "$BUILD_ROOT/idle" "idle tree under memory pressure" || return 1

	cleanup_test_env
}

test_low_memory_does_not_reap_an_in_use_tree() {
	setup_test_env
	mkdir -p "$BUILD_ROOT/inflight"
	echo "object" >"$BUILD_ROOT/inflight/main.o"
	# mtime is past the grace window, so only the process check can save it.
	touch -d '5 minutes ago' "$BUILD_ROOT/inflight" "$BUILD_ROOT/inflight/main.o"

	# A process with this cwd must classify the tree as in use. The temporary
	# proc tree makes the check deterministic and avoids scanning host processes.
	mkdir -p "$TEST_PROC_ROOT/4242"
	ln -s "$BUILD_ROOT/inflight" "$TEST_PROC_ROOT/4242/cwd"

	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" MIN_AVAILABLE_MIB=4096 RECOVERY_AVAILABLE_MIB=6144

	check_exists "$BUILD_ROOT/inflight/main.o" "in-use tree under memory pressure" || return 1

	cleanup_test_env
}

test_low_memory_does_not_reap_a_tree_with_an_open_file() {
	setup_test_env
	mkdir -p "$BUILD_ROOT/open-file"
	echo "object" >"$BUILD_ROOT/open-file/main.o"
	touch -d '5 minutes ago' "$BUILD_ROOT/open-file" "$BUILD_ROOT/open-file/main.o"

	# A matching lsof result is mocked so the open-file protection path is
	# covered without a recursive scan of the host's process table.
	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" MIN_AVAILABLE_MIB=4096 RECOVERY_AVAILABLE_MIB=6144 TEST_LSOF_HAS_MATCH=1

	check_exists "$BUILD_ROOT/open-file/main.o" "open file under memory pressure" || return 1
	check_contains "$(cat "$TEST_LSOF_LOG")" "+D $BUILD_ROOT/open-file" "lsof scan path" || return 1

	cleanup_test_env
}

test_low_memory_does_not_reap_on_recent_write() {
	setup_test_env
	# The tree was just written to. Even with memory pressure, the mtime
	# fast-path must catch this before the process scan runs.
	mkdir -p "$BUILD_ROOT/just-written"
	echo "object" >"$BUILD_ROOT/just-written/main.o"
	touch "$BUILD_ROOT/just-written" "$BUILD_ROOT/just-written/main.o"

	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" MIN_AVAILABLE_MIB=4096 RECOVERY_AVAILABLE_MIB=6144

	check_exists "$BUILD_ROOT/just-written/main.o" "recently written tree under memory pressure" || return 1

	cleanup_test_env
}

test_recursive_mtime_keeps_active_build_alive() {
	setup_test_env
	mkdir -p "$BUILD_ROOT/old/CMakeFiles/deep"
	echo "object" >"$BUILD_ROOT/old/CMakeFiles/deep/nested.o"
	# Directory looks stale, the nested object file was just written.
	touch -d '30 minutes ago' "$BUILD_ROOT/old"

	# The recursive find must see nested.o even though the parent looks old;
	# this holds for both the idle trigger (IDLE_MINUTES=5) and the low-memory
	# trigger's ACTIVE_GRACE_SECONDS check (same find invocation).
	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" IDLE_MINUTES=5 MIN_AVAILABLE_MIB=0

	check_exists "$BUILD_ROOT/old/CMakeFiles/deep/nested.o" "recursive mtime check" || return 1

	cleanup_test_env
}

test_low_memory_recursive_write_keeps_active_build_alive() {
	setup_test_env
	mkdir -p "$BUILD_ROOT/old/CMakeFiles/deep"
	echo "object" >"$BUILD_ROOT/old/CMakeFiles/deep/nested.o"
	touch -d '30 minutes ago' "$BUILD_ROOT/old"

	# Same as above, but through the low-memory path (no IDLE_MINUTES).
	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" MIN_AVAILABLE_MIB=4096 RECOVERY_AVAILABLE_MIB=6144

	check_exists "$BUILD_ROOT/old/CMakeFiles/deep/nested.o" "recursive mtime on low-memory path" || return 1

	cleanup_test_env
}

test_dry_run_deletes_nothing() {
	setup_test_env

	local out
	out="$(run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" IDLE_MINUTES=5 MIN_AVAILABLE_MIB=0 DRY_RUN=1)"

	check_contains "$out" "would delete old" "dry-run log line" || return 1
	check_exists "$BUILD_ROOT/old/main.o" "dry-run left the tree in place" || return 1

	cleanup_test_env
}

test_go_cache_is_reaped_without_a_ram_build_root() {
	setup_test_env
	rm -rf "$BUILD_ROOT"
	mkdir -p "$CACHE_ROOT/go-build"
	echo "go object" >"$CACHE_ROOT/go-build/action-1"
	touch -d '5 minutes ago' "$CACHE_ROOT/go-build" "$CACHE_ROOT/go-build/action-1"
	write_available_mib 1024

	local out
	out="$(run_reaper RAM_BUILD_ROOT="$TEST_ROOT/no-build-root" MIN_AVAILABLE_MIB=4096 RECOVERY_AVAILABLE_MIB=6144)"
	check_contains "$out" "deleted go-build contents" "Go cache reaped without a build root" || return 1
	check_exists "$CACHE_ROOT/go-build" "Go cache root preserved" || return 1
	check_not_exists "$CACHE_ROOT/go-build/action-1" "Go cache contents reaped" || return 1

	cleanup_test_env
}

test_cache_with_a_running_build_client_is_preserved() {
	setup_test_env
	rm -rf "$BUILD_ROOT"
	mkdir -p "$CACHE_ROOT/go-build"
	echo "go object" >"$CACHE_ROOT/go-build/action-1"
	touch -d '5 minutes ago' "$CACHE_ROOT/go-build" "$CACHE_ROOT/go-build/action-1"
	write_available_mib 1024

	run_reaper RAM_BUILD_ROOT="$TEST_ROOT/no-build-root" MIN_AVAILABLE_MIB=4096 \
		RECOVERY_AVAILABLE_MIB=6144 TEST_PGREP_HAS_MATCH=1
	check_exists "$CACHE_ROOT/go-build/action-1" "active Go cache client" || return 1
	check_contains "$(cat "$TEST_PGREP_LOG")" '^(go|compile|link)$' "Go client process check" || return 1

	cleanup_test_env
}

test_cache_reaping_stops_at_the_recovery_threshold() {
	setup_test_env
	mkdir -p "$CACHE_ROOT/go-build" "$CACHE_ROOT/ccache" "$BUILD_ROOT/stale"
	echo "go object" >"$CACHE_ROOT/go-build/action-1"
	echo "ccache object" >"$CACHE_ROOT/ccache/object-1"
	echo "build object" >"$BUILD_ROOT/stale/main.o"
	touch -d '5 minutes ago' "$CACHE_ROOT/go-build" "$CACHE_ROOT/go-build/action-1" \
		"$CACHE_ROOT/ccache" "$CACHE_ROOT/ccache/object-1" \
		"$BUILD_ROOT/stale" "$BUILD_ROOT/stale/main.o"
	write_available_mib 1024

	local out
	out="$(run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" MIN_AVAILABLE_MIB=4096 \
		RECOVERY_AVAILABLE_MIB=6144 TEST_RECOVER_ON_RM_MATCH="$CACHE_ROOT/go-build" \
		TEST_RECOVERY_MIB=6144)"
	check_contains "$out" "deleted go-build contents" "first cache reclaimed" || return 1
	check_exists "$CACHE_ROOT/go-build" "cache directory preserved" || return 1
	check_exists "$CACHE_ROOT/ccache/object-1" "later cache kept after recovery" || return 1
	check_exists "$BUILD_ROOT/stale/main.o" "build tree kept after recovery" || return 1
	check_equals "6144" "$(awk '/^MemAvailable:/ { print int($2 / 1024) }' "$TEST_MEMINFO")" \
		"test memory reached recovery threshold" || return 1

	cleanup_test_env
}

test_low_tmpfs_space_reaps_known_inactive_compiler_caches() {
	setup_test_env
	rm -rf "$BUILD_ROOT/old" "$BUILD_ROOT/fresh"
	mkdir -p "$CACHE_ROOT/go-build"
	echo 'go object' >"$CACHE_ROOT/go-build/action-1"
	touch -d '5 minutes ago' "$CACHE_ROOT/go-build" "$CACHE_ROOT/go-build/action-1"
	printf '1024\n' >"$TEST_TMP_AVAILABLE_FILE"
	write_available_mib 8192

	local out
	out="$(run_reaper MIN_AVAILABLE_MIB=0 RECOVERY_AVAILABLE_MIB=0 \
		MIN_TMP_FREE_MIB=4096 RECOVERY_TMP_FREE_MIB=6144 \
		TEST_RECOVER_TMP_ON_RM_MATCH="$CACHE_ROOT/go-build" \
		TEST_RECOVERY_TMP_MIB=6144)"
	check_contains "$out" 'deleted go-build contents (tmpfs pressure, not in use)' \
		'cache reclaimed for tmpfs capacity pressure' || return 1
	check_not_exists "$CACHE_ROOT/go-build/action-1" 'compiler cache contents reaped' || return 1
	check_equals 6144 "$(cat "$TEST_TMP_AVAILABLE_FILE")" 'tmpfs reached recovery threshold' || return 1
	check_equals "" "$(cat "$TEST_NOTIFY_LOG")" \
		'no notification after automatic cleanup restores tmpfs space' || return 1

	cleanup_test_env
}

test_tmpfs_pressure_does_not_reap_disk_backed_overrides() {
	setup_test_env
	mkdir -p "$CACHE_ROOT/go-build"
	echo 'go object' >"$CACHE_ROOT/go-build/action-1"
	touch -d '5 minutes ago' "$CACHE_ROOT/go-build" "$CACHE_ROOT/go-build/action-1"
	printf '43\n' >"$TEST_TREE_DEVICE_FILE"
	printf '1024\n' >"$TEST_TMP_AVAILABLE_FILE"
	write_available_mib 8192

	run_reaper MIN_AVAILABLE_MIB=0 RECOVERY_AVAILABLE_MIB=0 \
		MIN_TMP_FREE_MIB=4096 RECOVERY_TMP_FREE_MIB=6144

	check_exists "$CACHE_ROOT/go-build/action-1" 'disk-backed cache preserved under tmpfs pressure' || return 1
	check_contains "$(cat "$TEST_NOTIFY_LOG")" '-u critical' 'critical low-/tmp notification' || return 1

	cleanup_test_env
}

test_bad_tmpfs_modes_and_types_send_throttled_critical_alerts() {
	setup_test_env
	printf 'ext4\n' >"$TEST_TMP_TYPE_FILE"
	printf '755\n' >"$TEST_SHM_MODE_FILE"
	write_available_mib 8192

	run_reaper MIN_AVAILABLE_MIB=0 MIN_TMP_FREE_MIB=0 MIN_SHM_FREE_MIB=0
	run_reaper MIN_AVAILABLE_MIB=0 MIN_TMP_FREE_MIB=0 MIN_SHM_FREE_MIB=0

	check_equals 2 "$(wc -l <"$TEST_NOTIFY_LOG" | tr -d ' ')" \
		'one alert for each invalid mount setup despite repeated checks' || return 1
	check_contains "$(cat "$TEST_NOTIFY_LOG")" 'Temporary directory setup needs attention' \
		'/tmp mount type alert' || return 1
	check_contains "$(cat "$TEST_NOTIFY_LOG")" 'Shared memory setup needs attention' \
		'/dev/shm permissions alert' || return 1
	check_contains "$(cat "$TEST_NOTIFY_LOG")" '-u critical' 'critical urgency for invalid mounts' || return 1

	cleanup_test_env
}

test_low_dev_shm_space_sends_a_critical_alert_without_reaping() {
	setup_test_env
	printf '128\n' >"$TEST_SHM_AVAILABLE_FILE"
	write_available_mib 8192

	run_reaper MIN_AVAILABLE_MIB=0 MIN_TMP_FREE_MIB=0 MIN_SHM_FREE_MIB=1024

	check_contains "$(cat "$TEST_NOTIFY_LOG")" 'Shared memory is nearly full' \
		'/dev/shm free-space alert' || return 1
	check_contains "$(cat "$TEST_NOTIFY_LOG")" '-u critical' 'critical urgency for full /dev/shm' || return 1
	check_exists "$BUILD_ROOT/old/main.o" 'no unrelated build tree removed for /dev/shm pressure' || return 1

	cleanup_test_env
}

test_unsafe_root_is_refused() {
	local status

	status=0
	run_reaper RAM_BUILD_ROOT=/ >/dev/null 2>&1 || status=$?
	check_equals "1" "$status" "RAM_BUILD_ROOT=/" || return 1

	status=0
	run_reaper RAM_BUILD_ROOT=relative/path >/dev/null 2>&1 || status=$?
	check_equals "1" "$status" "relative RAM_BUILD_ROOT" || return 1

	status=0
	run_reaper RAM_BUILD_ROOT="" >/dev/null 2>&1 || status=$?
	check_equals "1" "$status" "empty RAM_BUILD_ROOT" || return 1
}

test_missing_root_is_a_noop() {
	local status=0
	run_reaper RAM_BUILD_ROOT="$TEST_ROOT/never-built" >/dev/null 2>&1 || status=$?
	check_equals "0" "$status" "missing RAM_BUILD_ROOT exits cleanly"
}

test_non_directories_in_root_are_ignored() {
	setup_test_env
	echo "keep me" >"$BUILD_ROOT/README"
	touch -d '30 minutes ago' "$BUILD_ROOT/README"

	run_reaper RAM_BUILD_ROOT="$BUILD_ROOT" IDLE_MINUTES=5 MIN_AVAILABLE_MIB=0

	check_exists "$BUILD_ROOT/README" "non-directory entry" || return 1
	check_not_exists "$BUILD_ROOT/old" "sibling directory still reaped" || return 1

	cleanup_test_env
}

#
# The shared runner wraps each case in a command substitution, so a counter
# bumped inside the subshell would be lost. These mirror test-helpers.sh's
# assert_file_exists / assert_file_not_exists but return an exit status the
# case can act on with `|| return 1`.

check_exists() {
	local path="$1" what="$2"
	if [[ ! -e "$path" ]]; then
		printf '  ✗ %s: expected to exist: %s\n' "$what" "$path" >&2
		return 1
	fi
}

check_not_exists() {
	local path="$1" what="$2"
	if [[ -e "$path" ]]; then
		printf '  ✗ %s: expected to be gone: %s\n' "$what" "$path" >&2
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

check_equals() {
	local expected="$1" actual="$2" what="$3"
	if [[ "$expected" != "$actual" ]]; then
		printf '  ✗ %s: expected <%s>, got <%s>\n' "$what" "$expected" "$actual" >&2
		return 1
	fi
}

main() {
	trap cleanup_test_env EXIT
	run_all_tests_and_summarize_failures
}

if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
	main "$@"
fi
