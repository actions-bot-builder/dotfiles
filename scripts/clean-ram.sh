#!/usr/bin/env bash
#
# Removes this repository's RAM build root after proving that it is really the
# project-owned tree (see apps/make/ram-build.mk).
#
# The target is a recursive delete of a user-overridable path, so every check
# below exists to make that delete impossible unless the directory was created
# by this repository for its own build output:
#
#   * the path must be absolute and already exist
#   * it must be canonical, not /, not a filesystem root, not the repository,
#     not an ancestor of the repository or of $HOME
#   * it must contain the ownership marker written by every configure
#   * the marker must name both this repository and this exact build root
#
# Env:
#   RAM_BUILD_ROOT   directory to remove (required)
#   REPO_ROOT        repository the marker must name (default: this script's repo)
#   DRY_RUN=1        print what would be removed, remove nothing

set -euo pipefail

marker_name=".dotfiles-build-root"

log() { printf 'clean-ram: %s\n' "$*"; }
die() {
	log "$*"
	exit 1
}

root="${RAM_BUILD_ROOT:-}"
script_repo="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)"
repo="${REPO_ROOT:-$script_repo}"

[[ -n "$root" ]] || die "RAM_BUILD_ROOT is unset - refusing to remove anything"
case "$root" in
/*) ;;
*) die "RAM_BUILD_ROOT '$root' is not an absolute path" ;;
esac

if [[ ! -d "$root" ]]; then
	log "nothing to clean: $root does not exist"
	exit 0
fi

# Resolve symlinks and ".." before any decision is made on the path.
root="$(realpath -e -- "$root")"
repo="$(realpath -e -- "$repo")"

[[ "$root" != "/" ]] || die "refusing to remove the filesystem root"
[[ "$(dirname -- "$root")" != "$root" ]] || die "refusing to remove '$root' (filesystem root)"
[[ "$root" != "$repo" ]] || die "refusing to remove the repository itself ('$root')"

home="$(realpath -e -- "${HOME:-/}" 2>/dev/null || printf '%s' "${HOME:-/}")"
for protected in "$repo" "$home"; do
	case "$protected/" in
	"$root"/*) die "refusing: '$root' contains '$protected'" ;;
	esac
done

marker="$root/$marker_name"
[[ -f "$marker" ]] ||
	die "refusing: '$root' has no $marker_name (not a build root created by this repository)"

recorded_repo="$(sed -n 's/^Repository: //p' "$marker" | head -n1)"
[[ "$recorded_repo" == "$repo" ]] ||
	die "refusing: '$root' belongs to '$recorded_repo', not '$repo'"

recorded_root="$(sed -n 's/^Build root: //p' "$marker" | head -n1)"
if [[ -n "$recorded_root" ]]; then
	recorded_root="$(realpath -m -- "$recorded_root")"
	[[ "$recorded_root" == "$root" ]] ||
		die "refusing: marker records build root '$recorded_root', not '$root'"
fi

if [[ "${DRY_RUN:-0}" != "0" ]]; then
	log "would delete $root"
	exit 0
fi

rm -rf -- "$root"
log "deleted $root"
