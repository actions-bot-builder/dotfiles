#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
INSTALL_DIR="${INSTALL_DIR:-$HOME/.local/bin}"
BIN_NAME="mytoolbox"

make -C "$SCRIPT_DIR" build-release

BUILT="$SCRIPT_DIR/$BIN_NAME"
DESTINATION="$INSTALL_DIR/$BIN_NAME"
changed=0
if [ -x "$DESTINATION" ] && cmp -s "$BUILT" "$DESTINATION"; then
	printf '%s at %s is unchanged, not reinstalled\n' "$BIN_NAME" "$DESTINATION"
else
	if command -v systemctl >/dev/null 2>&1 && systemctl --user cat mytoolbox.service >/dev/null 2>&1; then
		echo "Waiting for MyToolbox to shut down gracefully (including any active rclone bisyncs)..."
		systemctl --user stop mytoolbox.service 2>/dev/null || true
	fi

	mkdir -p "$INSTALL_DIR"
	temporary="$(mktemp "$INSTALL_DIR/.$BIN_NAME.XXXXXX")"
	trap 'rm -f "$temporary"' EXIT
	install -m755 "$BUILT" "$temporary"
	mv -fT "$temporary" "$DESTINATION"
	printf 'Installed %s to %s\n' "$BIN_NAME" "$DESTINATION"
	changed=1
fi

python3 "$SCRIPT_DIR/../../scripts/write_build_info.py" \
	--app-id mytoolbox --install-dir "$INSTALL_DIR"

if [ "$changed" -eq 1 ] && command -v systemctl >/dev/null 2>&1 && systemctl --user cat mytoolbox.service >/dev/null 2>&1; then
	systemctl --user daemon-reload
	systemctl --user start mytoolbox.service
fi
