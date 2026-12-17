#!/usr/bin/env bash
# Tests apps/scripts/git-tree-id.sh, the content revision every app stamps at
# build time and its update chip compares against origin's tree.
#
# The id must describe what the next commit would record. A file .gitignore
# covers but the repository still tracks (a build artifact committed by
# accident, like an in-source Testing/Temporary/CTestCostData.txt) is part of
# that commit and must be part of the id; leaving it out made every build look
# outdated against origin no matter how many times it was updated.
set -euo pipefail

APP_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TEST_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-git-tree-id.XXXXXX")"
NOT_A_REPO="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-not-a-repo.XXXXXX")"
trap 'rm -rf "$TEST_ROOT" "$NOT_A_REPO"' EXIT

SCRIPT="$TEST_ROOT/scripts/git-tree-id.sh"
mkdir -p "$TEST_ROOT/scripts"
cp "$APP_ROOT/scripts/git-tree-id.sh" "$SCRIPT"

fail() {
	printf 'FAIL: %s\n' "$1" >&2
	exit 1
}

git_c() {
	git -C "$TEST_ROOT" -c user.email=test@example.com -c user.name=test "$@"
}

# The script reads the repository from its working directory, as the build step
# that calls it does.
id_of() {
	(cd "$TEST_ROOT" && bash "$SCRIPT" "$1")
}

head_id_of() {
	git -C "$TEST_ROOT" rev-parse "HEAD:$1"
}

git -C "$TEST_ROOT" init -q
mkdir -p "$TEST_ROOT/app/src"
printf 'Testing/\n*.log\n' >"$TEST_ROOT/.gitignore"
printf 'one\n' >"$TEST_ROOT/app/src/main.cpp"
printf 'read me\n' >"$TEST_ROOT/app/README"

# 1. A clean checkout stamps exactly the tree it committed: this is the case the
#    update check relies on to stay silent.
git_c add -A
git_c commit -q -m seed
[[ "$(id_of app)" == "$(head_id_of app)" ]] || fail "a clean checkout must stamp HEAD's tree"

# 2. Tracked-ignored file: committed while an ignore rule matched it, and the
#    worktree then matches HEAD. The stamp must equal HEAD, or a build of
#    origin's own commit is reported as outdated forever.
mkdir -p "$TEST_ROOT/app/Testing/Temporary"
printf '\n' >"$TEST_ROOT/app/Testing/Temporary/CTestCostData.txt"
git_c add -f "$TEST_ROOT/app/Testing/Temporary/CTestCostData.txt"
git_c commit -q -m "commit a build artifact"
[[ -z "$(git -C "$TEST_ROOT" status --porcelain)" ]] || fail "the fixture worktree must be clean"
[[ "$(id_of app)" == "$(head_id_of app)" ]] ||
	fail "a tracked file that .gitignore matches must stay in the stamped tree"

# ... and editing it must move the stamp, because a commit would record the edit.
printf 'changed\n' >"$TEST_ROOT/app/Testing/Temporary/CTestCostData.txt"
[[ "$(id_of app)" != "$(head_id_of app)" ]] ||
	fail "a modified tracked file must change the stamped tree"
git_c checkout -q -- .

# 3. Untracked files: one that .gitignore matches counts for nothing, one it
#    does not match counts (as `git add -A` would add it).
before="$(id_of app)"
printf 'run\n' >"$TEST_ROOT/app/src/lastrun.log"
[[ "$(id_of app)" == "$before" ]] ||
	fail "an ignored untracked file must not change the stamped tree"
printf 'new\n' >"$TEST_ROOT/app/src/extra.cpp"
[[ "$(id_of app)" != "$before" ]] ||
	fail "an untracked file .gitignore does not match must change the stamped tree"

# 4. A deletion counts too: committing it would drop the file from the tree.
git_c add -A
git_c commit -q -m "add extra"
rm "$TEST_ROOT/app/src/extra.cpp"
[[ "$(id_of app)" != "$(head_id_of app)" ]] || fail "a deleted file must change the stamped tree"

# 5. Outside a work tree the script must fail rather than print a misleading id.
if (cd "$NOT_A_REPO" && bash "$SCRIPT" app >/dev/null 2>&1); then
	fail "the script must fail outside a work tree"
fi

printf 'ok: git-tree-id\n'
