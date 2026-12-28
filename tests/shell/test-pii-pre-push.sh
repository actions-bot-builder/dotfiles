#!/usr/bin/env bash
# Tests .githooks/pre-push, the repository-level PII guard before pushing.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
source "$SCRIPT_DIR/test-helpers.sh"

HOOK="$APP_ROOT/.githooks/pre-push"
TEST_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-pii-pre-push.XXXXXX")"
trap 'rm -rf "$TEST_ROOT"' EXIT
MOCK_BIN="$TEST_ROOT/bin"
NOTIFY_LOG="$TEST_ROOT/notify.log"
mkdir -p "$MOCK_BIN"
cat >"$MOCK_BIN/notify-send" <<'MOCK'
#!/usr/bin/env bash
printf '%s\n' "$*" >>"$NOTIFY_LOG"
MOCK
chmod +x "$MOCK_BIN/notify-send"
export NOTIFY_LOG

HOOK_OUTPUT=""
HOOK_STATUS=0
TEST_REPO=""

new_repo() {
	local name="$1"
	TEST_REPO="$TEST_ROOT/$name"
	mkdir -p "$TEST_REPO"
	git -C "$TEST_REPO" init -q
	printf '.pii-check.json\nignored.txt\n' >"$TEST_REPO/.gitignore"
	printf '{"queries": ["TestPerson", "second-person"]}\n' >"$TEST_REPO/.pii-check.json"
	printf 'hello\n' >"$TEST_REPO/readme.txt"
	: >"$NOTIFY_LOG"
}

run_hook() {
	set +e
	HOOK_OUTPUT="$(
		cd "$TEST_REPO"
		PATH="$MOCK_BIN:$PATH" "$HOOK" origin https://example.invalid/repo.git 2>&1
	)"
	HOOK_STATUS=$?
	set -e
}

test_passes_when_clean_and_ignores_gitignored_files() {
	new_repo clean
	printf 'TestPerson is ignored\n' >"$TEST_REPO/ignored.txt"
	printf 'TestPerson is not repository content\n' >"$TEST_REPO/.git/not-repository-content"

	run_hook
	assert_equals 0 "$HOOK_STATUS" "clean tree exit status" || return 1
	[[ ! -s "$NOTIFY_LOG" ]] || { echo "unexpected notification:"; cat "$NOTIFY_LOG" >&2; return 1; }
}

test_blocks_hidden_case_insensitive_matches_and_notifies() {
	new_repo match
	printf 'prefix testperson suffix\n' >"$TEST_REPO/.hidden.txt"

	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected matching hidden file to block push"; return 1; }
	assert_contains "$HOOK_OUTPUT" ".hidden.txt" "stderr output includes match" || return 1
	local log
	log="$(cat "$NOTIFY_LOG")"
	assert_contains "$log" "-u critical" "critical notification urgency" || return 1
	assert_contains "$log" ".hidden.txt" "notification includes match info" || return 1
}

test_blocks_when_config_is_missing_and_notifies() {
	new_repo missing
	rm "$TEST_REPO/.pii-check.json"

	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected missing config to block push"; return 1; }
	assert_contains "$HOOK_OUTPUT" ".pii-check.json" "stderr output names missing config" || return 1
	local log
	log="$(cat "$NOTIFY_LOG")"
	assert_contains "$log" "-u critical" "critical notification urgency" || return 1
	assert_contains "$log" ".pii-check.json" "notification includes missing config info" || return 1
}

test_blocks_invalid_config_and_notifies() {
	new_repo invalid
	printf '{"queries": []}\n' >"$TEST_REPO/.pii-check.json"

	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected empty queries to block push"; return 1; }
	assert_contains "$HOOK_OUTPUT" "non-empty 'queries' list" "stderr output explains invalid config" || return 1
	assert_contains "$(cat "$NOTIFY_LOG")" "-u critical" "critical notification urgency" || return 1
}

test_git_push_runs_hook_and_blocks_leak() {
	new_repo push
	local remote="$TEST_ROOT/remote.git"
	git init --bare -q "$remote"
	git -C "$TEST_REPO" config user.email test@example.com
	git -C "$TEST_REPO" config user.name test
	git -C "$TEST_REPO" remote add origin "$remote"
	git -C "$TEST_REPO" config core.hooksPath "$APP_ROOT/.githooks"
	git -C "$TEST_REPO" add .gitignore readme.txt
	git -C "$TEST_REPO" commit -q -m clean
	git -C "$TEST_REPO" push -q origin HEAD:main

	printf 'TestPerson appears here\n' >"$TEST_REPO/leaked.txt"
	git -C "$TEST_REPO" add leaked.txt
	git -C "$TEST_REPO" commit -q -m leak
	: >"$NOTIFY_LOG"
	set +e
	local push_output
	push_output="$(cd "$TEST_REPO" && GIT_TERMINAL_PROMPT=0 PATH="$MOCK_BIN:$PATH" git push origin HEAD:main 2>&1)"
	local push_status=$?
	set -e
	[[ "$push_status" != 0 ]] || { echo "expected git push to be blocked"; return 1; }
	assert_contains "$push_output" "PII check failed" "git push surfaces hook failure" || return 1
	assert_contains "$(cat "$NOTIFY_LOG")" "-u critical" "git push triggers critical notification" || return 1
	if git -C "$remote" rev-parse --verify --quiet refs/heads/main >/dev/null; then
		local remote_commit
		remote_commit="$(git -C "$remote" rev-parse refs/heads/main)"
		[[ "$remote_commit" == "$(git -C "$TEST_REPO" rev-parse HEAD~1)" ]] ||
			{ echo "remote branch moved despite blocked push"; return 1; }
	fi
}

run_all_tests_and_summarize_failures
