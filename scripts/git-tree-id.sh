#!/usr/bin/env bash
#
# Print the tree object id of a directory as the next commit would record it.
# Content decides the id, never commit metadata: untracked but not ignored files
# count (as `git add -A` would add them), ignored files count only where the
# repository already tracks them, and amend, rebase or force-push cannot change
# it.
#
# The staging index starts from HEAD rather than empty. On an empty index every
# file looks untracked, so a file .gitignore covers while the repository still
# tracks it -- a build artifact committed by accident -- would be dropped and
# the id could never match origin's tree, which pins the update chip on forever.
# From HEAD, git's own trackedness decides, exactly as a real `git add -A` does.
#
#   git-tree-id.sh <path>     path relative to the repository root, run from
#                             anywhere inside the work tree
set -euo pipefail

if [[ $# -ne 1 || -z "$1" ]]; then
	printf 'usage: %s <path>\n' "$(basename "$0")" >&2
	exit 2
fi

path="${1#./}"
path="${path%/}"
if [[ -z "$path" ]]; then
	printf 'git-tree-id: empty path\n' >&2
	exit 2
fi

repo_root="$(git rev-parse --show-toplevel 2>/dev/null)" || {
	printf 'git-tree-id: %s is not inside a git work tree\n' "$PWD" >&2
	exit 1
}

temp_dir="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-tree-id.XXXXXX")"
trap 'rm -rf "$temp_dir"' EXIT
export GIT_INDEX_FILE="$temp_dir/index"

# A repository with no commit yet has nothing to seed from; the empty index is
# then the right starting point.
if git -C "$repo_root" rev-parse --verify --quiet HEAD >/dev/null 2>&1; then
	git -C "$repo_root" read-tree HEAD
fi

if ! git -C "$repo_root" add -A -- "$path" 2>/dev/null; then
	printf 'git-tree-id: nothing under %s can be committed\n' "$path" >&2
	exit 1
fi

git -C "$repo_root" write-tree --prefix="$path"
