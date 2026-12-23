#!/usr/bin/env bash
# Validate the RAM-build systemd user units, slice drop-in and tmpfs mounts.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

source "$SCRIPT_DIR/test-helpers.sh"

USER_UNITS=(
	"$APP_ROOT/systemd/user/dotfiles-build.slice"
	"$APP_ROOT/systemd/user/dotfiles-build.slice.d/20-oom-priority.conf"
	"$APP_ROOT/systemd/user/ram-build-reaper.service"
	"$APP_ROOT/systemd/user/ram-build-reaper.timer"
)
MOUNT_UNITS=(
	"$APP_ROOT/systemd/system/tmp-ram\\x2dbuild.mount"
	"$APP_ROOT/systemd/system/tmp-ram\\x2dcache.mount"
)

test_ram_build_unit_files_exist() {
	local unit
	for unit in "${USER_UNITS[@]}" "${MOUNT_UNITS[@]}"; do
		assert_file_exists "$unit"
	done
	assert_file_exists "$APP_ROOT/scripts/ram-build-reaper.sh"
	assert_file_exists "$APP_ROOT/scripts/setup-ram-build-mounts.sh"
	assert_contains "$(<"$APP_ROOT/systemd/user/ram-build-reaper.service")" \
		"ExecStart=%h/.local/bin/ram-build-reaper.sh"
	assert_contains "$(<"$APP_ROOT/Makefile")" "setup-ram-build-mounts"
	assert_contains "$(<"$APP_ROOT/Makefile")" "clean-ram"
}

test_ram_build_mounts_are_no_swap_tmpfs() {
	local unit expected_where
	for unit in "${MOUNT_UNITS[@]}"; do
		case "$(basename "$unit")" in
		'tmp-ram\x2dbuild.mount') expected_where=/tmp/ram-build ;;
		'tmp-ram\x2dcache.mount') expected_where=/tmp/ram-cache ;;
		*)
			printf 'FAIL: unexpected mount unit: %s\n' "$unit" >&2
			return 1
			;;
		esac
		assert_contains "$(<"$unit")" "Where=$expected_where"
		assert_contains "$(<"$unit")" "Type=tmpfs"
		if ! grep -q '^Options=.*noswap' "$unit"; then
			printf 'FAIL: %s must mount %s as a no-swap tmpfs\n' "$unit" "$expected_where" >&2
			return 1
		fi
	done
}

test_ram_build_units_pass_systemd_analyze() {
	if ! command -v systemd-analyze >/dev/null 2>&1; then
		printf '  - skipping systemd-analyze (not installed)\n'
		return 0
	fi
	local verify_home
	verify_home="$(mktemp -d)"
	trap 'rm -rf -- "$verify_home"' RETURN
	mkdir -p "$verify_home/.local/bin" "$verify_home/.config" "$verify_home/run"
	chmod 700 "$verify_home/run"
	printf '#!/bin/sh\nexit 0\n' >"$verify_home/.local/bin/ram-build-reaper.sh"
	chmod +x "$verify_home/.local/bin/ram-build-reaper.sh"
	if ! HOME="$verify_home" \
		XDG_CONFIG_HOME="$verify_home/.config" \
		XDG_RUNTIME_DIR="$verify_home/run" \
		systemd-analyze --user verify \
		"$APP_ROOT/systemd/user/dotfiles-build.slice" \
		"$APP_ROOT/systemd/user/ram-build-reaper.service" \
		"$APP_ROOT/systemd/user/ram-build-reaper.timer"; then
		printf 'FAIL: systemd-analyze rejected RAM-build user units\n' >&2
		return 1
	fi
	if ! systemd-analyze verify "${MOUNT_UNITS[@]}"; then
		printf 'FAIL: systemd-analyze rejected RAM-build mount units\n' >&2
		return 1
	fi
}

main() {
	run_all_tests_and_summarize_failures
}

if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
	main "$@"
fi
