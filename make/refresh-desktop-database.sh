#!/usr/bin/env bash
# Refresh the XDG desktop database after a launcher install.
#
# update-desktop-database prints a parse error for every dangling symlink under
# the applications directory (and still exits 0). scripts/setup_symlinks.py
# links launchers into this checkout, so an app that moved or was renamed leaves
# dangling links behind and makes every `make install` look broken. Remove the
# links that point into the checkout but no longer resolve, then refresh the
# database. Links owned by the user (pointing elsewhere) are left untouched.
set -euo pipefail

apps_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo_root="$apps_root"
# A legacy nested layout has this script under apps/make/, so launcher
# symlinks point into the repository parent. In the standalone checkout,
# apps_root is the repository root itself.
if [[ ! -e "$apps_root/.git" && ( -e "$apps_root/../.git" ) ]]; then
	repo_root="$(cd "$apps_root/.." && pwd)"
fi
apps_dir="${1:-${XDG_DATA_HOME:-$HOME/.local/share}/applications}"

if [[ -d "$apps_dir" ]]; then
	while IFS= read -r -d '' link; do
		resolved="$(readlink -m "$link")"
		case "$resolved" in
		"$repo_root"/*)
			rm -f "$link"
			parent="$(dirname "$link")"
			[[ "$parent" == "$apps_dir" ]] || rmdir "$parent" 2>/dev/null || true
			;;
		esac
	done < <(find "$apps_dir" -mindepth 1 -maxdepth 2 -type l ! -exec test -e {} \; -print0 2>/dev/null)
fi

if command -v update-desktop-database >/dev/null 2>&1; then
	# Parse diagnostics for unrelated, user-owned files are not this install's
	# failure, and a missing database tool must not fail the build either.
	update-desktop-database "$apps_dir" >/dev/null 2>&1 || true
fi

# App-specific MIME types (for example .mue) need the shared MIME database
# rebuilt after their XML is linked into the user's packages directory.
mime_dir="${XDG_DATA_HOME:-$HOME/.local/share}/mime"
if command -v update-mime-database >/dev/null 2>&1 && [[ -d "$mime_dir/packages" ]]; then
	update-mime-database "$mime_dir" >/dev/null 2>&1 || true
fi
