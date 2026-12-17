#!/usr/bin/env bash
# Tests apps/make/refresh-desktop-database.sh: stale launcher links that point
# into the checkout are removed before the desktop database refresh, while
# user-owned links and live entries are left alone.
set -euo pipefail

APPS_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SCRIPT="$APPS_ROOT/make/refresh-desktop-database.sh"
TEST_ROOT="$(mktemp -d "${TMPDIR:-/tmp}/dotfiles-desktop-database.XXXXXX")"
trap 'rm -rf "$TEST_ROOT"' EXIT

apps_dir="$TEST_ROOT/applications"
fake_bin="$TEST_ROOT/bin"
log="$TEST_ROOT/update-desktop-database.log"
mkdir -p "$apps_dir/old" "$fake_bin"

cat >"$fake_bin/update-desktop-database" <<EOF
#!/bin/bash
printf '%s\n' "\$*" >>"$log"
EOF
chmod +x "$fake_bin/update-desktop-database"

# A live launcher link into the checkout must survive.
ln -s "$APPS_ROOT/musicplayer/musicplayer.desktop" "$apps_dir/current.desktop"
# Dead links into the checkout, at the top level and in a leftover subdirectory.
ln -s "$APPS_ROOT/removed-app/removed-app.desktop" "$apps_dir/stale.desktop"
ln -s "$APPS_ROOT/removed-app/old.desktop" "$apps_dir/old/old.desktop"
# A dead link the user owns (outside the checkout) must not be touched.
ln -s "$TEST_ROOT/elsewhere/missing.desktop" "$apps_dir/user-owned.desktop"
# A regular entry must survive.
printf '[Desktop Entry]\nType=Application\nName=Test\nExec=true\n' >"$apps_dir/regular.desktop"

PATH="$fake_bin:$PATH" HOME="$TEST_ROOT/home" bash "$SCRIPT" "$apps_dir"

status=0
if [[ -L "$apps_dir/stale.desktop" ]]; then
	printf 'FAIL: stale top-level checkout link was not removed\n' >&2
	status=1
fi
if [[ -d "$apps_dir/old" ]]; then
	printf 'FAIL: leftover launcher directory was not removed\n' >&2
	status=1
fi
if [[ ! -L "$apps_dir/user-owned.desktop" ]]; then
	printf 'FAIL: user-owned dead link was removed\n' >&2
	status=1
fi
if [[ ! -L "$apps_dir/current.desktop" ]]; then
	printf 'FAIL: live checkout link was removed\n' >&2
	status=1
fi
if [[ ! -f "$apps_dir/regular.desktop" ]]; then
	printf 'FAIL: regular desktop entry was removed\n' >&2
	status=1
fi
if ! grep -qF -- "$apps_dir" "$log"; then
	printf 'FAIL: desktop database was not refreshed\n' >&2
	status=1
fi

if [[ "$status" -ne 0 ]]; then
	exit 1
fi
printf 'All desktop database refresh checks passed.\n'
