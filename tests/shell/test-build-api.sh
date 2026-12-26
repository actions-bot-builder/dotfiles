#!/usr/bin/env bash
# The build API help must work from both a legacy nested apps/ layout and a
# standalone checkout.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APPS_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
source "$SCRIPT_DIR/test-helpers.sh"

test_help_uses_commands_relative_to_the_repository_root() {
	local output
	output="$(make --no-print-directory -s -C "$APPS_ROOT" help)"
	assert_contains "$output" "make list" || return 1
	assert_contains "$output" "make build APP=<component>" || return 1
	assert_contains "$output" "make run APP=<executable-app>" || return 1
	assert_not_contains "$output" "make -C apps" \
		"commands printed inside apps are relative to the repository root"
}

test_release_build_accepts_app_lists() {
	local output
	output="$(make --no-print-directory -s -n -C "$APPS_ROOT" release-build APP='musicplayer,mymedia' CPU=native)"
	assert_contains "$output" '--keep-going' || return 1
	assert_contains "$output" '--app "musicplayer" --app "mymedia"' || return 1
	output="$(make --no-print-directory -s -n -C "$APPS_ROOT" release-build APP='musicplayer mymedia' CPU=native)"
	assert_contains "$output" '--keep-going' || return 1
	assert_contains "$output" '--app "musicplayer" --app "mymedia"' || return 1
}

test_version_without_app_lists_available_components() {
	local output status
	set +e
	output="$(make --no-print-directory -s -C "$APPS_ROOT" version 2>&1)"
	status=$?
	set -e
	[[ "$status" == 2 ]] || { echo "expected exit 2, got $status"; return 1; }
	assert_contains "$output" "Available components:" || return 1
	assert_contains "$output" "dolphin-omnitray-rclone-plugin" || return 1
	assert_contains "$output" "commonui-sdk" || return 1
}

run_all_tests_and_summarize_failures
