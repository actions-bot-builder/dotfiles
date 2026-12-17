#!/usr/bin/env bash
#
# Tests for apps/scripts/clean-ram.sh (`make clean-ram`).
#
# The contract: a recursive delete of a user-overridable path happens only for
# a directory this repository created, marked as its own build root, and named
# by the marker itself. Everything else is refused.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"

source "$SCRIPT_DIR/test-helpers.sh"

CLEAN_RAM="$APP_ROOT/scripts/clean-ram.sh"
WORK_ROOT="/tmp/dotfiles-test-clean-ram-$$"

cleanup_test_env() {
	rm -rf "$WORK_ROOT"
}

write_marker() {
	local root="$1" repo="$2"
	printf 'Repository: %s\nBuild root: %s\nPurpose: project-owned CMake build tree\n' \
		"$repo" "$root" >"$root/.dotfiles-build-root"
}

new_root() {
	local name="$1"
	local root="$WORK_ROOT/$name"
	rm -rf "$root"
	mkdir -p "$root/probe-app/CMakeFiles"
	printf 'object' >"$root/probe-app/CMakeFiles/probe.o"
	printf '%s' "$root"
}

test_marked_root_is_removed() {
	local root repo
	root="$(new_root marked)"
	repo="$WORK_ROOT/repo"
	mkdir -p "$repo"
	write_marker "$root" "$repo"

	RAM_BUILD_ROOT="$root" REPO_ROOT="$repo" bash "$CLEAN_RAM"

	assert_file_not_exists "$root"
}

test_missing_marker_is_refused() {
	local root repo status=0
	root="$(new_root unmarked)"
	repo="$WORK_ROOT/repo"

	RAM_BUILD_ROOT="$root" REPO_ROOT="$repo" bash "$CLEAN_RAM" >/dev/null 2>&1 || status=$?

	assert_equals "1" "$status"
	assert_file_exists "$root/probe-app/CMakeFiles/probe.o"
}

test_marker_for_another_repository_is_refused() {
	local root repo status=0
	root="$(new_root foreign)"
	repo="$WORK_ROOT/repo"
	mkdir -p "$repo"
	write_marker "$root" "/somewhere/else"

	RAM_BUILD_ROOT="$root" REPO_ROOT="$repo" bash "$CLEAN_RAM" >/dev/null 2>&1 || status=$?

	assert_equals "1" "$status"
	assert_file_exists "$root/probe-app/CMakeFiles/probe.o"
}

test_marker_naming_another_root_is_refused() {
	local root repo status=0
	root="$(new_root mismatch)"
	repo="$WORK_ROOT/repo"
	mkdir -p "$repo"
	printf 'Repository: %s\nBuild root: /dev/shm/somebody-elses-tree\nPurpose: project-owned CMake build tree\n' \
		"$repo" >"$root/.dotfiles-build-root"

	RAM_BUILD_ROOT="$root" REPO_ROOT="$repo" bash "$CLEAN_RAM" >/dev/null 2>&1 || status=$?

	assert_equals "1" "$status"
	assert_file_exists "$root/probe-app/CMakeFiles/probe.o"
}

test_unsafe_paths_are_refused() {
	local repo status
	repo="$WORK_ROOT/repo"
	mkdir -p "$repo"

	for candidate in "/" "relative/path"; do
		status=0
		RAM_BUILD_ROOT="$candidate" REPO_ROOT="$repo" bash "$CLEAN_RAM" >/dev/null 2>&1 || status=$?
		assert_equals "1" "$status"
	done
}

test_unset_root_is_refused() {
	local status=0
	RAM_BUILD_ROOT="" REPO_ROOT="$WORK_ROOT/repo" bash "$CLEAN_RAM" >/dev/null 2>&1 || status=$?
	assert_equals "1" "$status"
}

test_root_containing_the_repository_is_refused() {
	local root repo status=0
	root="$WORK_ROOT/contains-repo"
	rm -rf "$root"
	repo="$root/repo"
	mkdir -p "$repo"
	write_marker "$root" "$repo"

	RAM_BUILD_ROOT="$root" REPO_ROOT="$repo" bash "$CLEAN_RAM" >/dev/null 2>&1 || status=$?

	assert_equals "1" "$status"
	assert_file_exists "$repo"
}

test_missing_root_is_a_noop() {
	local status=0
	RAM_BUILD_ROOT="$WORK_ROOT/never-built" REPO_ROOT="$WORK_ROOT/repo" \
		bash "$CLEAN_RAM" >/dev/null 2>&1 || status=$?
	assert_equals "0" "$status"
}

test_dry_run_deletes_nothing() {
	local root repo out
	root="$(new_root dry)"
	repo="$WORK_ROOT/repo"
	mkdir -p "$repo"
	write_marker "$root" "$repo"

	out="$(RAM_BUILD_ROOT="$root" REPO_ROOT="$repo" DRY_RUN=1 bash "$CLEAN_RAM")"

	assert_contains "$out" "would delete $root"
	assert_file_exists "$root/probe-app/CMakeFiles/probe.o"
}

main() {
	trap cleanup_test_env EXIT
	run_all_tests_and_summarize_failures
}

if [[ "${BASH_SOURCE[0]}" == "${0}" ]]; then
	main "$@"
fi
