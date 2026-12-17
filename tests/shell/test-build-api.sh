#!/usr/bin/env bash
# The same build API help must work from the private nested apps/ tree and from
# a flattened standalone checkout.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APPS_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
source "$SCRIPT_DIR/test-helpers.sh"

test_help_uses_commands_relative_to_the_apps_root() {
	local output
	output="$(make --no-print-directory -s -C "$APPS_ROOT" help)"
	assert_contains "$output" "make list" || return 1
	assert_contains "$output" "make build APP=<component>" || return 1
	assert_contains "$output" "make run APP=<executable-app>" || return 1
	assert_not_contains "$output" "make -C apps" \
		"commands printed inside apps are relative to the apps root"
}

run_all_tests_and_summarize_failures
