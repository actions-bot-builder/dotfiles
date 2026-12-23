#!/usr/bin/env bash
set -euo pipefail

repo_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
config_dir="${SPICETIFY_CONFIG:-${SPICETIFY_CONFIG_DIR:-${XDG_CONFIG_HOME:-${HOME:?HOME is not set}/.config}/spicetify}}"
extensions_dir="$config_dir/Extensions"
custom_apps_dir="$config_dir/CustomApps"

link_source() {
	local source="$1"
	local target="$2"
	if [[ -e "$target" && ! -L "$target" ]]; then
		printf 'Refusing to replace existing non-symlink: %s\n' "$target" >&2
		return 1
	fi
	if [[ -L "$target" && "$(readlink -f -- "$target" 2>/dev/null || true)" == "$(readlink -f -- "$source")" ]]; then
		printf '  %s: unchanged\n' "$target"
		return 0
	fi
	ln -sfnT -- "$source" "$target"
	printf '  %s -> %s\n' "$target" "$source"
}

mkdir -p -- "$extensions_dir" "$custom_apps_dir"
link_source "$repo_dir/Extensions/watchers-sync.js" "$extensions_dir/watchers-sync.js"
link_source "$repo_dir/CustomApps/watchers-discovery" "$custom_apps_dir/watchers-discovery"

cat <<EOF

Linked Watchers Music History and Watchers Discovery.
This only creates the links; enable both entries and apply with:
  make -C watchers install-spotify
EOF
