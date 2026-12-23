#!/usr/bin/env bash
#
# Digest of the data contract shared by watchlistd and mymedia: openapi.yaml plus
# every non-Markdown file under watchlistd/contracts/. Both build systems stamp
# it. watchlistd refuses to start on a mismatch and rejects mismatched writes
# with HTTP 426; mymedia blocks startup or shared-file writes when its local or
# published-release check finds a mismatch.
#
# The digest covers content as a commit records it, not the commit itself: files
# are staged into a throwaway index, so untracked-but-committed files count,
# ignored files do not, line endings are git's, and amend/rebase/force-push never
# enter into it. Markdown is skipped: a prose edit must not invalidate binaries.
#
#   contract-revision.sh               print the digest
#   contract-revision.sh --write       update watchlistd/contract.revision
#                                      and print the digest
#   contract-revision.sh --check       fail when the checked-in copy is stale
#   contract-revision.sh --dirty       exit 0 when the contract sources have
#                                      uncommitted changes
#
# contract.revision sits outside contracts/ so it is not part of its own digest.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
APP_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
WATCHLIST_DIR="$APP_ROOT/watchlistd"
REVISION_FILE="$WATCHLIST_DIR/contract.revision"

MODE="print"
case "${1:-}" in
"")
	;;
--write)
	MODE="write"
	;;
--check)
	MODE="check"
	;;
--dirty)
	MODE="dirty"
	;;
*)
	printf 'usage: %s [--write|--check|--dirty]\n' "$(basename "$0")" >&2
	exit 2
	;;
esac

if [[ ! -f "$WATCHLIST_DIR/openapi.yaml" || ! -d "$WATCHLIST_DIR/contracts" ]]; then
	printf 'contract-revision: %s is not a watchlist checkout\n' "$WATCHLIST_DIR" >&2
	exit 1
fi

fail() {
	printf 'contract-revision: %s\n' "$1" >&2
	exit 1
}

# The algorithm is part of the output: a machine with neither sha256sum nor
# shasum falls back to a different prefix rather than a lookalike digest.
hash_stdin() {
	if command -v sha256sum >/dev/null 2>&1; then
		printf 'sha256:%s\n' "$(sha256sum | awk '{print $1}')"
	elif command -v shasum >/dev/null 2>&1; then
		printf 'sha256:%s\n' "$(shasum -a 256 | awk '{print $1}')"
	else
		printf 'cksum:%s\n' "$(cksum | awk '{print $1 ":" $2}')"
	fi
}

# Without git there is no "what a commit would record"; callers treat a failure
# as unstamped rather than compare two different algorithms.
repo_root="$(git -C "$WATCHLIST_DIR" rev-parse --show-toplevel 2>/dev/null)" ||
	fail "$WATCHLIST_DIR is not inside a git checkout"
prefix="$(git -C "$WATCHLIST_DIR" rev-parse --show-prefix)"

temp_dir="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-contract-revision.XXXXXX")"
trap 'rm -rf "$temp_dir"' EXIT

specs=("${prefix}openapi.yaml" "${prefix}contracts" ":(exclude)*.md")

if [[ "$MODE" == dirty ]]; then
	if ! git -C "$repo_root" diff --quiet HEAD -- "${specs[@]}" 2>/dev/null ||
		[[ -n "$(git -C "$repo_root" ls-files --others --exclude-standard -z -- "${specs[@]}")" ]]; then
		exit 0
	fi
	exit 1
fi

GIT_INDEX_FILE="$temp_dir/index" git -C "$repo_root" add -A -- "${specs[@]}" 2>/dev/null ||
	fail "could not stage ${prefix}openapi.yaml and ${prefix}contracts"

declare -A blobs=()
while IFS= read -r -d '' entry; do
	[[ -n "$entry" ]] || continue
	meta="${entry%%$'\t'*}"
	file="${entry#*$'\t'}"
	[[ -n "$file" ]] || continue
	sha="${meta#* }"
	sha="${sha%% *}"
	# Hash app-relative names so the revision is the same when this tree is
	# kept under a legacy nested apps/ layout or in the standalone app repository.
	relative_file="${file#"$prefix"}"
	blobs["$relative_file"]="$sha"
done < <(GIT_INDEX_FILE="$temp_dir/index" git -C "$repo_root" ls-files -s -z -- "${specs[@]}")

# Sorted so index order cannot change the digest.
revision="$({
	printf 'contract-revision-v2\0'
	if ((${#blobs[@]} > 0)); then
		while IFS= read -r -d '' file; do
			printf '%s\0%s\0' "$file" "${blobs[$file]}"
		done < <(printf '%s\0' "${!blobs[@]}" | LC_ALL=C sort -z)
	fi
} | hash_stdin)"

case "$MODE" in
print)
	printf '%s\n' "$revision"
	;;
write)
	if [[ ! -f "$REVISION_FILE" || "$(tr -d '[:space:]' <"$REVISION_FILE")" != "$revision" ]]; then
		# Renamed into place: two concurrent builds must never leave half a digest.
		printf '%s\n' "$revision" >"$REVISION_FILE.tmp.$$"
		mv "$REVISION_FILE.tmp.$$" "$REVISION_FILE"
	fi
	printf '%s\n' "$revision"
	;;
check)
	if [[ ! -f "$REVISION_FILE" ]]; then
		printf 'contract-revision: %s is missing; run %s --write\n' \
			"$REVISION_FILE" "$(basename "$0")" >&2
		exit 1
	fi
	stored="$(tr -d '[:space:]' <"$REVISION_FILE")"
	if [[ "$stored" != "$revision" ]]; then
		printf 'contract-revision: %s is stale; run %s --write and commit the result\n' \
			"$REVISION_FILE" "$(basename "$0")" >&2
		printf '  stored: %s\n  digest: %s\n' "$stored" "$revision" >&2
		exit 1
	fi
	printf 'contract-revision: %s is current\n' "$REVISION_FILE"
	;;
esac
