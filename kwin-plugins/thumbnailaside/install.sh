#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="${THUMBNAILASIDE_BUILD_DIR:-$SCRIPT_DIR/build}"
EFFECT_ID="thumbnailasidefork"

if [[ "${THUMBNAILASIDE_USE_EXISTING_BUILD:-0}" == "1" ]]; then
	configured_source="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$BUILD_DIR/CMakeCache.txt" 2>/dev/null || true)"
	if [[ ! -f "$BUILD_DIR/CMakeCache.txt" || -z "$configured_source" ]] || \
		[[ "$(realpath -m "$configured_source")" != "$(realpath -m "$SCRIPT_DIR")" ]]; then
		echo "ERROR: expected a configured build for $SCRIPT_DIR at $BUILD_DIR" >&2
		exit 1
	fi
fi

echo "==> Unloading effect if currently loaded..."
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.unloadEffect "$EFFECT_ID" 2>/dev/null || true

echo "==> Cleaning stale installations..."
sudo rm -rf "/usr/share/kwin/effects/$EFFECT_ID/"
rm -rf "$HOME/.local/share/kwin/effects/$EFFECT_ID/"
sudo rm -f "/usr/lib/qt6/plugins/kwin/effects/$EFFECT_ID.so"
sudo rm -f "/usr/lib/qt6/plugins/kwin/effects/plugins/$EFFECT_ID.so"
sudo rm -f "/usr/lib/qt6/plugins/kwin/effects/configs/kwin_thumbnailasidefork_config.so"
rm -f "$HOME/.local/lib/qt6/plugins/kwin/effects/plugins/$EFFECT_ID.so"
rm -f "$HOME/.local/lib/qt6/plugins/kwin/effects/configs/kwin_thumbnailaside_config.so"
rm -f "$HOME/.local/lib/qt6/plugins/kwin/effects/configs/kwin_thumbnailasidefork_config.so"

echo "==> Removing stale shortcut entries from kglobalshortcutsrc..."
# Remove ALL entries related to this plugin (stale and current) so we start clean.
# The effect will re-register them on load via KGlobalAccel.
sed -i '/^ToggleCurrentThumbnail=/d' ~/.config/kglobalshortcutsrc 2>/dev/null || true
sed -i '/^RemoveAllThumbnails=/d' ~/.config/kglobalshortcutsrc 2>/dev/null || true
sed -i '/^ToggleAllThumbnails=/d' ~/.config/kglobalshortcutsrc 2>/dev/null || true
# Tell KGlobalAccel to drop orphaned entries from its in-memory state
qdbus6 org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.cleanUp 2>/dev/null || true

if [[ "${THUMBNAILASIDE_USE_EXISTING_BUILD:-0}" == "1" ]]; then
	:
else
	echo "==> Configuring..."
	rm -rf "$BUILD_DIR"
	mkdir -p "$BUILD_DIR"
	cmake -S "$SCRIPT_DIR" -B "$BUILD_DIR" -G Ninja \
		-DCMAKE_INSTALL_PREFIX=/usr -DKDE_INSTALL_LIBDIR=lib -DBUILD_TESTING=OFF

	echo "==> Building..."
	cmake --build "$BUILD_DIR" --parallel "${BUILD_JOBS:-$(nproc)}"
fi

echo "==> Installing..."
sudo cmake --install "$BUILD_DIR" --prefix /usr

echo "==> Enabling effect persistently..."
kwriteconfig6 --file kwinrc --group Plugins --key "${EFFECT_ID}Enabled" true

echo "==> Loading effect into KWin (registers shortcuts via KGlobalAccel)..."
kbuildsycoca6 --noincremental
qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.loadEffect "$EFFECT_ID" || true
qdbus6 org.kde.KWin /KWin reconfigure

echo "==> Overriding shortcuts to desired key bindings via D-Bus..."
# Use setForeignShortcut to update the running KGlobalAccel daemon directly.
# This updates both the daemon's memory AND kglobalshortcutsrc atomically,
# avoiding the race where effect reload re-flushes old cached defaults.
# Key codes: Qt::META=0x10000000 Qt::CTRL=0x04000000 Qt::SHIFT=0x02000000 Qt::Key_R=0x52
# Meta+Ctrl+R       = 0x14000052 = 335544402
# Meta+Ctrl+Shift+R = 0x16000052 = 369098834
# gdbus GVariant syntax: array of strings = ['s1','s2',...], array of int32 = @ai [N]
gdbus call --session \
	--dest org.kde.kglobalaccel \
	--object-path /kglobalaccel \
	--method org.kde.KGlobalAccel.setForeignShortcut \
	"['kwin', 'ToggleCurrentThumbnail', 'KWin', 'Toggle Thumbnail for Current Window']" \
	"@ai [335544402]"
echo "  Set ToggleCurrentThumbnail -> 0x14000052 (Meta+Ctrl+R)"

gdbus call --session \
	--dest org.kde.kglobalaccel \
	--object-path /kglobalaccel \
	--method org.kde.KGlobalAccel.setForeignShortcut \
	"['kwin', 'RemoveAllThumbnails', 'KWin', 'Remove All Thumbnails']" \
	"@ai [369098834]"
echo "  Set RemoveAllThumbnails -> 0x16000052 (Meta+Ctrl+Shift+R)"
echo "OK: Shortcuts set in KGlobalAccel daemon"

echo "==> Verifying..."
if qdbus6 org.kde.KWin /Effects org.kde.kwin.Effects.listOfEffects | grep -q "^${EFFECT_ID}$"; then
	echo "OK: $EFFECT_ID is registered in KWin"
else
	echo "ERROR: $EFFECT_ID not found in KWin effect list"
	exit 1
fi

# Verify shortcuts are registered in KGlobalAccel
echo "==> Checking KGlobalAccel shortcut registration..."
NAMES=$(qdbus6 org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.shortcutNames 2>/dev/null)
for action in ToggleCurrentThumbnail RemoveAllThumbnails; do
	if echo "$NAMES" | grep -q "^${action}$"; then
		echo "OK: $action is registered in KGlobalAccel"
	else
		echo "ERROR: $action NOT found in KGlobalAccel"
		exit 1
	fi
done

# Verify kglobalshortcutsrc has correct key bindings (daemon writes async, wait briefly)
echo "==> Checking kglobalshortcutsrc (waiting for daemon flush)..."
sleep 2
# Fix: Plasma 6 uses "Action=Key,Default,Description".
# We grep for the Start of line + Action + Equals + Key, followed by a comma or end of line.
for action in "ToggleCurrentThumbnail" "RemoveAllThumbnails"; do
	case "$action" in
	"ToggleCurrentThumbnail") key="Meta+Ctrl+R" ;;
	"RemoveAllThumbnails") key="Meta+Ctrl+Shift+R" ;;
	esac

	# Search for the action and the key specifically before the first comma
	if grep -qE "^${action}=${key}(,|$)" ~/.config/kglobalshortcutsrc 2>/dev/null; then
		echo "OK: ${action}=${key}"
	else
		actual=$(grep "^${action}=" ~/.config/kglobalshortcutsrc 2>/dev/null || echo "(not found)")
		# If the daemon is being slow and hasn't flushed to disk yet, do a final live D-Bus check.
		# We must pass the exact 4-element actionId used during setForeignShortcut to retrieve the key.
		case "$action" in
		"ToggleCurrentThumbnail")
			action_id="['kwin', 'ToggleCurrentThumbnail', 'KWin', 'Toggle Thumbnail for Current Window']"
			key_int=335544402
			;;
		"RemoveAllThumbnails")
			action_id="['kwin', 'RemoveAllThumbnails', 'KWin', 'Remove All Thumbnails']"
			key_int=369098834
			;;
		esac
		live_keys=$(gdbus call --session --dest org.kde.kglobalaccel --object-path /kglobalaccel --method org.kde.KGlobalAccel.shortcut "$action_id" 2>/dev/null || echo "")
		if [[ "$live_keys" == *"$key_int"* ]]; then
			echo "OK: $action is active in RAM (file sync pending)"
		else
			echo "ERROR: Expected '$action' to have key '$key' but got: $actual"
			exit 1
		fi
	fi
done

echo ""
# KWin keeps loaded effect plugins in memory, so unloading and reloading the
# effect after replacing the .so keeps serving the old binary. Compare the
# version the compositor reported at load time with the version on disk and say
# so instead of claiming success.
source_version="$(sed -n 's/^#define THUMBNAILASIDEFORK_VERSION "\(.*\)"$/\1/p' \
	"$SCRIPT_DIR/thumbnailaside.h" | head -n 1)"
loaded_version="$(journalctl --user -b --no-pager 2>/dev/null \
	| grep -o 'Pinned Thumbnails v[0-9][0-9.]*' | tail -n 1 | sed 's/.* v//')"
echo "==> Running compositor plugin version: ${loaded_version:-(unknown)}"
if [[ -n "$loaded_version" && -n "$source_version" && "$loaded_version" != "$source_version" ]]; then
	echo ""
	echo "WARNING: KWin is still running the v${loaded_version} effect, not v${source_version}."
	echo "         A replaced .so is not picked up by unloading/reloading the effect;"
	echo "         log out and back in (or reboot) to load v${source_version}."
fi

echo ""
echo "==> Done. Version: $(grep THUMBNAILASIDEFORK_VERSION "$SCRIPT_DIR/thumbnailaside.h" | head -1)"
echo "  Toggle current window PIP: Meta+Ctrl+R"
echo "  Remove all PIPs:           Meta+Ctrl+Shift+R"
echo "  (Change shortcuts in System Settings > Shortcuts > KWin)"
echo ""
echo "  Test with:"
echo "    qdbus6 org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.invokeShortcut ToggleCurrentThumbnail"
echo "    qdbus6 org.kde.kglobalaccel /component/kwin org.kde.kglobalaccel.Component.invokeShortcut RemoveAllThumbnails"
