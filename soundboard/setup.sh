#!/usr/bin/env bash
set -Eeuo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
APPLICATIONS_DIR="$HOME/.local/share/applications"
DESKTOP_FILE="$APPLICATIONS_DIR/midi-soundboard.desktop"

for command in cmake ninja g++ make pkg-config git desktop-file-validate update-desktop-database; do
	if ! command -v "$command" >/dev/null 2>&1; then
		echo "Error: required command not found: $command" >&2
		exit 1
	fi
done

if ! pkg-config --exists Qt6Widgets Qt6Multimedia Qt6Network Qt6Test alsa taglib luajit mpv rubberband libzip sqlite3; then
	echo "Error: Qt 6, ALSA, TagLib, LuaJIT, libmpv, Rubber Band, libzip, and SQLite development packages are required." >&2
	exit 1
fi

desktop-file-validate "$SCRIPT_DIR/midi-soundboard.desktop"
make -C "$SCRIPT_DIR" all test install

echo "Installed midi-soundboard, midi-soundboard-router, and $DESKTOP_FILE"