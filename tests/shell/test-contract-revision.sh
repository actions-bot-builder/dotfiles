#!/usr/bin/env bash
# Tests scripts/contract-revision.sh, the digest watchlistd and mymedia both
# stamp. It must move with the shared data files and stay put for docs and for
# git status -- an untracked file that is committed later, an amend, or a
# force-push must not leave a freshly built pair disagreeing.
set -euo pipefail

APP_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
TEST_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-contract-revision.XXXXXX")"
trap 'rm -rf "$TEST_ROOT"' EXIT

APPS="$TEST_ROOT/apps"
WATCHLIST="$APPS/watchlistd"
SCRIPT="$APPS/scripts/contract-revision.sh"
mkdir -p "$APPS/scripts" "$WATCHLIST/contracts/notes"
cp "$APP_ROOT/scripts/contract-revision.sh" "$APPS/scripts/"

printf 'openapi: 3.0.0\n' >"$WATCHLIST/openapi.yaml"
printf '{"type":"object"}\n' >"$WATCHLIST/contracts/marked_folders.schema.json"
printf '# Contract notes\n' >"$WATCHLIST/contracts/README.md"
printf '# Design notes\n' >"$WATCHLIST/contracts/notes/design.md"

fail() {
	printf 'FAIL: %s\n' "$1" >&2
	exit 1
}

digest() {
	bash "$SCRIPT"
}

same_digest() {
	[[ "$(digest)" == "$1" ]] || fail "$2"
}

changed_digest() {
	[[ "$(digest)" != "$1" ]] || fail "$2"
}

commit_all() {
	git -C "$TEST_ROOT" add -A
	git -C "$TEST_ROOT" -c user.email=test@example.com -c user.name=test \
		commit -q -m "$1"
}

# The digest describes what git stores, so the checkout has to be a repository.
if bash "$SCRIPT" >/dev/null 2>"$TEST_ROOT/error"; then
	fail "a checkout without git produced a digest"
fi
grep -q "not inside a git checkout" "$TEST_ROOT/error" ||
	fail "no diagnostic for a checkout without git"

git -C "$TEST_ROOT" init -q
commit_all "seed"

base="$(digest)"
[[ "$base" =~ ^sha256:[0-9a-f]{64}$ ]] || fail "malformed digest '$base'"
same_digest "$base" "digest is not deterministic"
[[ "$(cd / && digest)" == "$base" ]] || fail "digest depends on the caller's working directory"

# Documentation is not part of the contract.
printf '# Contract notes\n\nMore prose.\n' >"$WATCHLIST/contracts/README.md"
printf '# Design notes\n\nMore prose.\n' >"$WATCHLIST/contracts/notes/design.md"
same_digest "$base" "a Markdown edit moved the digest"

printf '{"type":"array"}\n' >"$WATCHLIST/contracts/marked_folders.schema.json"
changed_digest "$base" "a contract data file did not move the digest"

base="$(digest)"
printf 'openapi: 3.1.0\n' >"$WATCHLIST/openapi.yaml"
changed_digest "$base" "an openapi.yaml edit did not move the digest"
commit_all "contract edit"

# A new file counts before it is committed, so a build made now keeps its
# digest after the file lands in a commit.
base="$(digest)"
printf '{"new":true}\n' >"$WATCHLIST/contracts/marked_folders.json"
changed_digest "$base" "a new contract file did not move the digest"
pending="$(digest)"
commit_all "new contract file"
same_digest "$pending" "committing an already-built file moved the digest"

# Amendments and rebuilds of the same commit must not move it either.
git -C "$TEST_ROOT" -c user.email=test@example.com -c user.name=test \
	commit -q --amend -m "new contract file (amended)"
same_digest "$pending" "amending the commit moved the digest"

# Ignored files are not contract content.
base="$(digest)"
printf 'scratch\n' >"$WATCHLIST/contracts/.gitignore"
printf '*.swp\n' >>"$WATCHLIST/contracts/.gitignore"
printf 'swap\n' >"$WATCHLIST/contracts/marked_folders.json.swp"
changed_digest "$base" "adding .gitignore did not move the digest"
base="$(digest)"
printf 'more scratch\n' >"$WATCHLIST/contracts/marked_folders.json.swp"
same_digest "$base" "an ignored file moved the digest"
rm "$WATCHLIST/contracts/.gitignore" "$WATCHLIST/contracts/marked_folders.json.swp"
base="$(digest)"

# Removing a contract file must move it too, or a deleted rule would go unnoticed.
rm "$WATCHLIST/contracts/marked_folders.json"
changed_digest "$base" "a removed contract file did not move the digest"

# The checked-in file must be writable and verifiable from the same script.
revision_file="$WATCHLIST/contract.revision"
if bash "$SCRIPT" --check >/dev/null 2>&1; then
	fail "--check passed without a contract.revision file"
fi
bash "$SCRIPT" --write >/dev/null 2>&1 || fail "--write failed"
[[ -f "$revision_file" ]] || fail "--write did not create contract.revision"
[[ "$(cat "$revision_file")" == "$(digest)" ]] || fail "--write stored the wrong digest"
bash "$SCRIPT" --check >/dev/null 2>&1 || fail "--check rejected the fresh file"
stamp="$(stat -c %Y "$revision_file")"
sleep 1
bash "$SCRIPT" --write >/dev/null 2>&1 || fail "--write failed on an unchanged digest"
[[ "$(stat -c %Y "$revision_file")" == "$stamp" ]] ||
	fail "--write rewrote contract.revision without a change"

printf '{"changed":true}\n' >"$WATCHLIST/contracts/marked_folders.schema.json"
if bash "$SCRIPT" --check >/dev/null 2>&1; then
	fail "--check accepted a stale contract.revision"
fi
bash "$SCRIPT" --write >/dev/null 2>&1 || fail "--write failed after a contract edit"
bash "$SCRIPT" --check >/dev/null 2>&1 || fail "--check rejected the refreshed file"

if bash "$SCRIPT" --bogus >/dev/null 2>&1; then
	fail "an unknown option exited 0"
fi

# The app-relative digest remains identical after apps/ is flattened to the
# public repository root.
STANDALONE="$TEST_ROOT/standalone"
mkdir -p "$STANDALONE/scripts" "$STANDALONE/watchlistd"
cp "$SCRIPT" "$STANDALONE/scripts/"
cp "$WATCHLIST/openapi.yaml" "$STANDALONE/watchlistd/"
cp -a "$WATCHLIST/contracts" "$STANDALONE/watchlistd/"
git -C "$STANDALONE" init -q
git -C "$STANDALONE" add -A
git -C "$STANDALONE" -c user.email=test@example.com -c user.name=test \
	commit -q -m "standalone contract fixture"
nested_digest="$(digest)"
standalone_digest="$(bash "$STANDALONE/scripts/contract-revision.sh")"
[[ "$standalone_digest" == "$nested_digest" ]] ||
	fail "flattening apps/ changed the contract digest"
bash "$STANDALONE/scripts/contract-revision.sh" --write >/dev/null
[[ "$(cat "$STANDALONE/watchlistd/contract.revision")" == "$nested_digest" ]] ||
	fail "standalone --write stored the wrong digest"

# A checkout without the watchlist sources says so instead of printing a digest.
mkdir -p "$TEST_ROOT/empty/scripts"
cp "$APP_ROOT/scripts/contract-revision.sh" "$TEST_ROOT/empty/scripts/"
if bash "$TEST_ROOT/empty/scripts/contract-revision.sh" >/dev/null 2>"$TEST_ROOT/error"; then
	fail "a checkout without watchlist sources exited 0"
fi
grep -q "not a watchlist checkout" "$TEST_ROOT/error" ||
	fail "no diagnostic for a checkout without watchlist sources"

printf 'PASS: contract-revision.sh\n'
