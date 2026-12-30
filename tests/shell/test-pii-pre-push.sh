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
export PATH="$MOCK_BIN:$PATH"

HOOK_OUTPUT=""
HOOK_STATUS=0
TEST_REPO=""
TEST_CACHE_HOME=""
TEST_SEEN_TAGS_FILE=""

new_repo() {
	local name="$1"
	TEST_REPO="$TEST_ROOT/$name"
	TEST_CACHE_HOME="$TEST_ROOT/cache-$name"
	TEST_SEEN_TAGS_FILE="$TEST_CACHE_HOME/dotfiles-pii-pre-push/seen-tags"
	mkdir -p "$TEST_REPO" "$TEST_CACHE_HOME"
	git -C "$TEST_REPO" init -q
	git -C "$TEST_REPO" config user.email test@example.com
	git -C "$TEST_REPO" config user.name test
	printf '.pii-check.json\nignored.txt\n' >"$TEST_REPO/.gitignore"
	printf '{"queries": ["TestPerson", "second-person"]}\n' >"$TEST_REPO/.pii-check.json"
	printf 'hello\n' >"$TEST_REPO/readme.txt"
	: >"$NOTIFY_LOG"
}

commit_all() {
	local message="$1"
	git -C "$TEST_REPO" add -A
	git -C "$TEST_REPO" commit -q -m "$message"
}

run_hook() {
	set +e
	HOOK_OUTPUT="$(
		cd "$TEST_REPO"
		PATH="$MOCK_BIN:$PATH" XDG_CACHE_HOME="$TEST_CACHE_HOME" "$HOOK" origin https://example.invalid/repo.git </dev/null 2>&1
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

test_checks_pii_in_other_branch_history() {
	new_repo branch-history
	commit_all "clean baseline"
	local base_branch
	base_branch="$(git -C "$TEST_REPO" symbolic-ref --short HEAD)"
	git -C "$TEST_REPO" checkout -q -b leaky
	printf 'TestPerson leaked in branch history\n' >"$TEST_REPO/branch-leak.txt"
	commit_all "add branch leak"
	git -C "$TEST_REPO" rm -q branch-leak.txt
	commit_all "remove branch leak"
	git -C "$TEST_REPO" checkout -q "$base_branch"

	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected branch history leak to block push"; return 1; }
	assert_contains "$HOOK_OUTPUT" "leaky" "stderr output names offending branch" || return 1
	assert_contains "$HOOK_OUTPUT" "branch-leak.txt" "stderr output includes branch match file" || return 1
	assert_contains "$(cat "$NOTIFY_LOG")" "-u critical" "critical notification urgency" || return 1
}

test_checks_pii_in_tag_history() {
	new_repo tag-history
	commit_all "clean baseline"
	local base_branch
	base_branch="$(git -C "$TEST_REPO" symbolic-ref --short HEAD)"
	git -C "$TEST_REPO" checkout -q -b leaky-source
	printf 'TestPerson leaked under tag\n' >"$TEST_REPO/tag-leak.txt"
	commit_all "add tag leak"
	git -C "$TEST_REPO" tag leaky-tag
	git -C "$TEST_REPO" checkout -q "$base_branch"
	git -C "$TEST_REPO" branch -q -D leaky-source

	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected tagged history leak to block push"; return 1; }
	assert_contains "$HOOK_OUTPUT" "leaky-tag" "stderr output names offending tag" || return 1
	assert_contains "$HOOK_OUTPUT" "tag-leak.txt" "stderr output includes tag match file" || return 1
	assert_contains "$(cat "$NOTIFY_LOG")" "-u critical" "critical notification urgency" || return 1
}

test_caches_seen_clean_tags_in_xdg_cache() {
	new_repo tag-cache
	commit_all "clean baseline"
	git -C "$TEST_REPO" tag seen-tag

	run_hook
	assert_equals 0 "$HOOK_STATUS" "clean tagged repository passes" || return 1
	assert_file_exists "$TEST_SEEN_TAGS_FILE"
	assert_contains "$(cat "$TEST_SEEN_TAGS_FILE")" "refs/tags/seen-tag" "cache records tag ref" || return 1
	assert_contains "$(cat "$TEST_SEEN_TAGS_FILE")" "$(git -C "$TEST_REPO" rev-parse seen-tag)" "cache records tag target" || return 1
}

test_ignores_unkeyed_legacy_tag_cache() {
	new_repo tag-legacy-cache
	commit_all "clean baseline"
	local base_branch leak_oid
	base_branch="$(git -C "$TEST_REPO" symbolic-ref --short HEAD)"
	git -C "$TEST_REPO" checkout -q -b leaky-source
	printf 'TestPerson leaked in cached tag\n' >"$TEST_REPO/cached-leak.txt"
	commit_all "add cached tag leak"
	leak_oid="$(git -C "$TEST_REPO" rev-parse HEAD)"
	git -C "$TEST_REPO" tag cached-tag
	git -C "$TEST_REPO" checkout -q "$base_branch"
	git -C "$TEST_REPO" branch -q -D leaky-source

	mkdir -p "$(dirname "$TEST_SEEN_TAGS_FILE")"
	printf 'refs/tags/cached-tag\t%s\n' "$leak_oid" >"$TEST_SEEN_TAGS_FILE"
	: >"$NOTIFY_LOG"
	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected legacy unkeyed cache entry to be ignored"; return 1; }
	assert_contains "$HOOK_OUTPUT" "cached-tag" "stderr output names tag" || return 1
}

test_cached_tag_is_rescanned_when_queries_change() {
	new_repo tag-query-change
	printf '{"queries": ["second-person"]}\n' >"$TEST_REPO/.pii-check.json"
	commit_all "clean baseline"
	local base_branch
	base_branch="$(git -C "$TEST_REPO" symbolic-ref --short HEAD)"
	git -C "$TEST_REPO" checkout -q -b leaky-source
	printf 'TestPerson leaked under tag\n' >"$TEST_REPO/cached-leak.txt"
	commit_all "add tag-only leak"
	git -C "$TEST_REPO" tag cached-tag
	git -C "$TEST_REPO" checkout -q "$base_branch"
	git -C "$TEST_REPO" branch -q -D leaky-source

	run_hook
	assert_equals 0 "$HOOK_STATUS" "tag clean under old queries is cached" || return 1
	assert_file_exists "$TEST_SEEN_TAGS_FILE"

	printf '{"queries": ["TestPerson", "second-person"]}\n' >"$TEST_REPO/.pii-check.json"
	: >"$NOTIFY_LOG"
	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected cached tag to be rescanned after config change"; return 1; }
	assert_contains "$HOOK_OUTPUT" "cached-tag" "stderr output names rescanned tag" || return 1
	assert_contains "$(cat "$NOTIFY_LOG")" "-u critical" "critical notification urgency" || return 1
}

test_rechecks_cached_tag_when_it_moves() {
	new_repo tag-move
	commit_all "clean baseline"
	git -C "$TEST_REPO" tag moving-tag
	run_hook
	assert_equals 0 "$HOOK_STATUS" "clean tag is cached" || return 1

	local base_branch leak_oid
	base_branch="$(git -C "$TEST_REPO" symbolic-ref --short HEAD)"
	git -C "$TEST_REPO" checkout -q -b leaky-source
	printf 'TestPerson moved under tag\n' >"$TEST_REPO/moved-leak.txt"
	commit_all "add moved tag leak"
	leak_oid="$(git -C "$TEST_REPO" rev-parse HEAD)"
	git -C "$TEST_REPO" tag -f moving-tag
	git -C "$TEST_REPO" checkout -q "$base_branch"
	git -C "$TEST_REPO" branch -q -D leaky-source

	run_hook
	[[ "$HOOK_STATUS" != 0 ]] || { echo "expected moved tag with PII to block push"; return 1; }
	assert_contains "$HOOK_OUTPUT" "moving-tag" "stderr output names moved tag" || return 1
	assert_contains "$HOOK_OUTPUT" "moved-leak.txt" "stderr output includes moved tag match file" || return 1
	if grep -Fq "$leak_oid" "$TEST_SEEN_TAGS_FILE"; then
		echo "bad tag target was written to cache" >&2
		return 1
	fi
}

test_force_push_of_unreferenced_commit_is_blocked() {
	new_repo force-push-unreferenced
	local remote="$TEST_ROOT/remote-force.git"
	git init --bare -q "$remote"
	git -C "$TEST_REPO" remote add origin "$remote"
	git -C "$TEST_REPO" config core.hooksPath "$APP_ROOT/.githooks"
	git -C "$TEST_REPO" add .gitignore readme.txt
	git -C "$TEST_REPO" commit -q -m clean
	PATH="$MOCK_BIN:$PATH" XDG_CACHE_HOME="$TEST_CACHE_HOME" git -C "$TEST_REPO" push -q origin HEAD:main

	local base_branch leaky_oid
	base_branch="$(git -C "$TEST_REPO" symbolic-ref --short HEAD)"
	git -C "$TEST_REPO" checkout -q -b leaky-source
	printf 'TestPerson leaked in an unreferenced commit\n' >"$TEST_REPO/leaky.txt"
	commit_all "add unreferenced leak"
	leaky_oid="$(git -C "$TEST_REPO" rev-parse HEAD)"
	git -C "$TEST_REPO" checkout -q "$base_branch"
	git -C "$TEST_REPO" branch -q -D leaky-source
	: >"$NOTIFY_LOG"

	set +e
	local push_output
	push_output="$(cd "$TEST_REPO" && GIT_TERMINAL_PROMPT=0 PATH="$MOCK_BIN:$PATH" XDG_CACHE_HOME="$TEST_CACHE_HOME" git push --force origin "$leaky_oid:refs/heads/main" 2>&1)"
	local push_status=$?
	set -e
	[[ "$push_status" != 0 ]] || { echo "expected unreferenced leaky commit push to be blocked"; return 1; }
	assert_contains "$push_output" "PII check failed" "force push surfaces hook failure" || return 1
	assert_contains "$push_output" "leaky.txt" "force push output includes match file" || return 1
	local remote_main
	remote_main="$(git -C "$remote" rev-parse refs/heads/main)"
	[[ "$remote_main" != "$leaky_oid" ]] || { echo "remote ref accepted unreferenced leak"; return 1; }
}

test_deleting_remote_pii_tag_is_allowed() {
	new_repo delete-tag
	local remote="$TEST_ROOT/remote-delete-tag.git"
	git init --bare -q "$remote"
	git -C "$TEST_REPO" remote add origin "$remote"
	git -C "$TEST_REPO" config core.hooksPath "$APP_ROOT/.githooks"
	git -C "$TEST_REPO" add .gitignore readme.txt
	git -C "$TEST_REPO" commit -q -m clean
	PATH="$MOCK_BIN:$PATH" XDG_CACHE_HOME="$TEST_CACHE_HOME" git -C "$TEST_REPO" push -q origin HEAD:main

	local base_branch
	base_branch="$(git -C "$TEST_REPO" symbolic-ref --short HEAD)"
	git -C "$TEST_REPO" checkout -q -b leaky-source
	printf 'TestPerson leaked under tag\n' >"$TEST_REPO/leaky-tag.txt"
	commit_all "add tagged leak"
	git -C "$TEST_REPO" tag leaky-tag
	git -C "$TEST_REPO" checkout -q "$base_branch"
	git -C "$TEST_REPO" branch -q -D leaky-source
	git -C "$TEST_REPO" push -q --no-verify origin refs/tags/leaky-tag
	git -C "$remote" rev-parse --verify --quiet refs/tags/leaky-tag >/dev/null || {
		echo "failed to seed remote tag" >&2
		return 1
	}
	: >"$NOTIFY_LOG"

	set +e
	local push_output
	push_output="$(cd "$TEST_REPO" && GIT_TERMINAL_PROMPT=0 PATH="$MOCK_BIN:$PATH" XDG_CACHE_HOME="$TEST_CACHE_HOME" git push origin --delete leaky-tag 2>&1)"
	local push_status=$?
	set -e
	assert_equals 0 "$push_status" "deleting a remote PII tag should not be blocked" || {
		printf '%s\n' "$push_output" >&2
		return 1
	}
	if git -C "$remote" rev-parse --verify --quiet refs/tags/leaky-tag >/dev/null; then
		echo "remote tag still exists after deletion" >&2
		return 1
	fi
}

test_git_push_runs_hook_and_blocks_leak() {
	new_repo push
	local remote="$TEST_ROOT/remote.git"
	git init --bare -q "$remote"
	git -C "$TEST_REPO" remote add origin "$remote"
	git -C "$TEST_REPO" config core.hooksPath "$APP_ROOT/.githooks"
	git -C "$TEST_REPO" add .gitignore readme.txt
	git -C "$TEST_REPO" commit -q -m clean
	PATH="$MOCK_BIN:$PATH" XDG_CACHE_HOME="$TEST_CACHE_HOME" git -C "$TEST_REPO" push -q origin HEAD:main

	printf 'TestPerson appears here\n' >"$TEST_REPO/leaked.txt"
	git -C "$TEST_REPO" add leaked.txt
	git -C "$TEST_REPO" commit -q -m leak
	: >"$NOTIFY_LOG"
	set +e
	local push_output
	push_output="$(cd "$TEST_REPO" && GIT_TERMINAL_PROMPT=0 PATH="$MOCK_BIN:$PATH" XDG_CACHE_HOME="$TEST_CACHE_HOME" git push origin HEAD:main 2>&1)"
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
