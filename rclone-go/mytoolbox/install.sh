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

GATE_SOURCE="$SCRIPT_DIR/../../scripts/dotfiles_sync_gate.py"
GATE_DESTINATION="$INSTALL_DIR/dotfiles-sync-gate"
if [ ! -f "$GATE_SOURCE" ]; then
	printf 'dotfiles-sync gate helper is missing: %s\n' "$GATE_SOURCE" >&2
	exit 1
fi
mkdir -p "$INSTALL_DIR"
if [ ! -x "$GATE_DESTINATION" ] || ! cmp -s "$GATE_SOURCE" "$GATE_DESTINATION"; then
	gate_temporary="$(mktemp "$INSTALL_DIR/.dotfiles-sync-gate.XXXXXX")"
	trap 'rm -f "$temporary" "$gate_temporary"' EXIT
	install -m755 "$GATE_SOURCE" "$gate_temporary"
	mv -fT "$gate_temporary" "$GATE_DESTINATION"
	printf 'Installed dotfiles-sync-gate to %s\n' "$GATE_DESTINATION"
fi

python3 "$SCRIPT_DIR/../../scripts/write_build_info.py" \
	--app-id mytoolbox --install-dir "$INSTALL_DIR"

case "${DEV:-0}" in
	1|true|yes|on)
		python3 "$SCRIPT_DIR/../../scripts/dev_manifest.py" \
			record "$DESTINATION"
		;;
esac

if [ "$changed" -eq 1 ] && command -v systemctl >/dev/null 2>&1 && systemctl --user cat mytoolbox.service >/dev/null 2>&1; then
	systemctl --user daemon-reload
	systemctl --user start mytoolbox.service
fi
