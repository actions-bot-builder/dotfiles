#!/usr/bin/env bash
# Run one build command inside the shared, memory-capped build slice.
#
# `cmake --build` is the only thing that spawns compilers and linkers, and every
# app Makefile reaches it through make/superbuild.mk's superbuild_build.
# Routing it here can group concurrent builds in one user-managed cgroup
# whose MemoryMax is min(half of RAM, 14 GiB). Two consequences the compiler
# guards cannot give on their own:
#
#   * the sum of every build is capped, not just the number of concurrent
#     cc1plus processes, so linkers and generated code count too;
#   * a build that exceeds the cap is killed inside its own cgroup. The desktop,
#     the terminal and everything else stay outside it, so the kernel OOM killer
#     (and systemd-oomd, which this slice also marks as the preferred victim)
#     takes the build down instead of the user's session.
#
# Make builds enable it through make/ram-build.mk; the script itself stays
# opt-in for direct callers. When enabled, it falls back to direct execution if
# systemd or the configured slice is unavailable.
#
# Usage: run-build-in-slice.sh <command> [args...]
#
# Knobs (environment, all optional):
#   APPS_BUILD_SLICE=1            use the local systemd slice
#   APPS_BUILD_SLICE_NAME         slice unit (default dotfiles-build.slice)
#   DOTFILES_BUILD_MEMORY_MAX_MB  budget for the slice (default: the computed
#                                 budget from build-memory-budget.sh)
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

if (($# == 0)); then
	printf 'usage: %s <command> [args...]\n' "${0##*/}" >&2
	exit 2
fi

case "${APPS_BUILD_SLICE:-0}" in
0 | false | no)
	exec "$@"
	;;
esac

slice="${APPS_BUILD_SLICE_NAME:-dotfiles-build.slice}"

if ! command -v systemd-run >/dev/null 2>&1 || ! command -v systemctl >/dev/null 2>&1; then
	exec "$@"
fi

# The slice is a tracked user unit linked by scripts/setup_symlinks.py (or the
# private host setup). Without it there is nothing to cap, and creating a
# transient one per build would give every build its own limit instead of one
# shared one.
if ! systemctl --user cat "$slice" >/dev/null 2>&1; then
	exec "$@"
fi

budget_mb="${DOTFILES_BUILD_MEMORY_MAX_MB:-}"
if ! [[ "$budget_mb" =~ ^[0-9]+$ ]] || ((10#$budget_mb < 1)); then
	budget_mb="$(bash "$script_dir/build-memory-budget.sh" --budget-mb 2>/dev/null || true)"
fi

# Tighten the unit's static 14 GiB to this machine's budget (half of RAM on a
# smaller host, less when the desktop is already holding memory). set-property
# updates the live cgroup, so a build started while the previous one still runs
# sees the same cap. Failures are not fatal: an uncapped build beats no build.
if [[ "$budget_mb" =~ ^[0-9]+$ ]] && ((10#$budget_mb > 0)); then
	budget_bytes=$((10#$budget_mb * 1024 * 1024))
	current_bytes="$(systemctl --user show -p MemoryMax --value "$slice" 2>/dev/null || true)"
	if [[ "$current_bytes" != "$budget_bytes" ]]; then
		systemctl --user set-property "$slice" \
			MemoryHigh="$budget_bytes" MemoryMax="$budget_bytes" >/dev/null 2>&1 || true
	fi
fi

exec systemd-run --user --scope --quiet --slice="$slice" -- "$@"
