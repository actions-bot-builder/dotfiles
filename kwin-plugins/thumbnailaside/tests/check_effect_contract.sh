#!/usr/bin/env bash
# Contract checks for the pinned-thumbnail effect and its window picker.
#
# These guard wiring that unit tests cannot reach without a running
# compositor: the shortcut actions the effect registers itself, the picker QML
# install path, the picker dismissal contract, and the version the effect
# reports at load time. The picker shortcut has already regressed once by
# existing only in the configuration module, and a stale installed plugin once
# hid a new action behind an old binary.
#
# Usage: check_effect_contract.sh [APP_DIR]
#   THUMBNAILASIDE_SKIP_INSTALL_CHECK=1 skips the installed-plugin version check.
#   KWIN_EFFECT_PLUGIN_DIR, when set, is the only directory searched for the
#   plugin. Otherwise the check follows Qt: QT_PLUGIN_PATH, then the user
#   plugin dir, then /usr. A Plasma session with QT_PLUGIN_PATH pointing at
#   ~/.local/lib/qt6/plugins loads that copy ahead of a stale system plugin.
set -uo pipefail

APP_DIR="${1:-$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)}"
EFFECT_SOURCE="$APP_DIR/thumbnailaside.cpp"
EFFECT_HEADER="$APP_DIR/thumbnailaside.h"
METADATA="$APP_DIR/metadata.json"
CMAKE_FILE="$APP_DIR/CMakeLists.txt"
PICKER_QML="$APP_DIR/qml/PickerOverlay.qml"

checks=0
failed=0

pass() {
	checks=$((checks + 1))
	printf '  ok   %s\n' "$1"
}

fail() {
	checks=$((checks + 1))
	failed=$((failed + 1))
	printf '  FAIL %s\n' "$1" >&2
}

# require <description> <file> <fixed string>
require() {
	if grep -Fq -- "$3" "$2"; then
		pass "$1"
	else
		fail "$1 (missing \"$3\" in ${2#"$APP_DIR"/})"
	fi
}

# forbid <description> <file> <fixed string>
forbid() {
	if grep -Fq -- "$3" "$2"; then
		fail "$1 (unexpected \"$3\" in ${2#"$APP_DIR"/})"
	else
		pass "$1"
	fi
}

# body <function name> prints the definition of ThumbnailAsideForkEffect::<name>.
body() {
	awk -v name="ThumbnailAsideForkEffect::$1" '
		!inside && index($0, "void " name "(") == 1 { inside = 1 }
		inside { print }
		inside && $0 == "}" { exit }
	' "$EFFECT_SOURCE"
}

for required_file in "$EFFECT_SOURCE" "$EFFECT_HEADER" "$METADATA" "$CMAKE_FILE" "$PICKER_QML"; do
	if [[ ! -f "$required_file" ]]; then
		printf '  FAIL required file %s is missing\n' "$required_file" >&2
		exit 1
	fi
done

echo "effect contract: $APP_DIR"

# --- Version reported by the effect must match the plugin metadata ------------
header_version="$(sed -n 's/^#define THUMBNAILASIDEFORK_VERSION "\([^"]*\)"$/\1/p' "$EFFECT_HEADER")"
metadata_version="$(sed -n 's/^[[:space:]]*"Version": "\([^"]*\)".*/\1/p' "$METADATA" | head -n 1)"

if [[ -z "$header_version" || -z "$metadata_version" ]]; then
	fail "effect and metadata both declare a version"
elif [[ "$header_version" == "$metadata_version" ]]; then
	pass "effect version matches metadata ($header_version)"
else
	fail "effect version $header_version does not match metadata $metadata_version"
fi

# --- The effect, not only the config module, registers the shortcut actions ---
require "effect registers the picker action" "$EFFECT_SOURCE" \
	'setObjectName(QStringLiteral("ShowPinPicker"))'
require "picker action opens the picker" "$EFFECT_SOURCE" \
	'&ThumbnailAsideForkEffect::showPicker'
require "effect registers the focused-window toggle" "$EFFECT_SOURCE" \
	'setObjectName(QStringLiteral("ToggleCurrentThumbnail"))'
require "effect registers the clear action" "$EFFECT_SOURCE" \
	'setObjectName(QStringLiteral("RemoveAllThumbnails"))'
require "picker action defaults to Meta+Ctrl+W" "$EFFECT_SOURCE" \
	'Qt::META | Qt::CTRL | Qt::Key_W'

# --- Picker dismissal contract ----------------------------------------------
show_picker_body="$(body showPicker)"
if [[ -z "$show_picker_body" ]]; then
	fail "showPicker() is defined"
else
	pass "showPicker() is defined"
	if [[ "$show_picker_body" == *"setRunning(false)"* ]]; then
		fail "showPicker() does not close an open picker (releasing the shortcut keys must not dismiss it)"
	else
		pass "showPicker() does not close an open picker"
	fi
	if [[ "$show_picker_body" == *"rebuildPickerModel()"* ]]; then
		pass "showPicker() refreshes the window list"
	else
		fail "showPicker() refreshes the window list"
	fi
fi

toggle_pin_body="$(body togglePin)"
if [[ -z "$toggle_pin_body" ]]; then
	fail "togglePin() is defined"
else
	pass "togglePin() is defined"
	if [[ "$toggle_pin_body" == *"closePicker()"* ]]; then
		fail "togglePin() keeps the picker open for repeated toggles"
	else
		pass "togglePin() keeps the picker open for repeated toggles"
	fi
	if [[ "$toggle_pin_body" == *"m_pickerModel->setPinned(id, isPinned(id))"* ]]; then
		pass "togglePin() updates the picker row in place"
	else
		fail "togglePin() updates the picker row in place"
	fi
fi

# --- Fullscreen suppression must follow the current foreground window -------
require "fullscreen suppression evaluates the foreground window" "$EFFECT_SOURCE" \
	'PinnedThumbnail::hasForegroundFullscreen(stack)'
require "fullscreen suppression ignores special windows" "$EFFECT_SOURCE" \
	'!window->isSpecialWindow()'
require "fullscreen suppression ignores skip-switcher overlays" "$EFFECT_SOURCE" \
	'!window->isSkipSwitcher()'
require "fullscreen suppression moves with stacking changes" "$EFFECT_SOURCE" \
	'&EffectsHandler::stackingOrderChanged'
require "fullscreen suppression moves with activation changes" "$EFFECT_SOURCE" \
	'&EffectsHandler::windowActivated'

# --- Focused window thumbnail suppression -----------------------------------
require "paintScreen suppresses the focused window thumbnail" "$EFFECT_SOURCE" \
	'shouldPaintThumbnail(it->window == activeWindow)'
require "activation changes trigger repaint for pinned windows" "$EFFECT_SOURCE" \
	'!m_windows.isEmpty()'

# --- The picker QML is located, installed, and wired to the controller -------
require "effect locates the installed picker QML" "$EFFECT_SOURCE" \
	'kwin/effects/thumbnailasidefork/qml/PickerOverlay.qml'
require "CMake installs the picker next to the effect data" "$CMAKE_FILE" \
	'kwin/effects/thumbnailasidefork/qml'
require "CMake installs the picker QML file" "$CMAKE_FILE" \
	'install(FILES qml/PickerOverlay.qml'
require "picker pins the clicked row" "$PICKER_QML" \
	'root.controller.togglePin(model.windowId)'
require "picker closes on Escape" "$PICKER_QML" \
	'Keys.onEscapePressed: root.controller.closePicker()'
require "picker shows pinned windows in their own list" "$PICKER_QML" \
	'objectName: "pinnedWindowList"'
require "picker binds the pinned model" "$PICKER_QML" \
	'root.controller.windowModel.pinnedModel'
require "picker binds the unpinned model" "$PICKER_QML" \
	'root.controller.windowModel.unpinnedModel'
require "picker swallows panel background clicks" "$PICKER_QML" \
	'objectName: "panelClickCatcher"'

# --- Installed plugin must carry the current version -------------------------
# KWin caches loaded effect plugins, so a rebuilt plugin only takes effect after
# the compositor restarts; a plugin left behind on disk keeps old actions (and
# old shortcuts) alive. Skip on machines where the effect is not installed.
if [[ "${THUMBNAILASIDE_SKIP_INSTALL_CHECK:-0}" == "1" ]]; then
	pass "installed plugin version check skipped"
else
	installed_plugin=""
	candidates=()
	if [[ -n "${KWIN_EFFECT_PLUGIN_DIR:-}" ]]; then
		candidates+=("${KWIN_EFFECT_PLUGIN_DIR}/thumbnailasidefork.so")
	else
		# Qt searches QT_PLUGIN_PATH before the compiled-in plugin prefix.
		# Plasma sets that variable to ~/.local/lib/qt6/plugins, so the user
		# copy is the binary KWin loads when /usr still has an older one.
		plugin_roots=()
		if [[ -n "${QT_PLUGIN_PATH:-}" ]]; then
			IFS=':' read -r -a qt_plugin_dirs <<< "$QT_PLUGIN_PATH"
			plugin_roots+=("${qt_plugin_dirs[@]}")
		fi
		plugin_roots+=(
			"$HOME/.local/lib/qt6/plugins"
			"/usr/lib/qt6/plugins"
		)
		seen=""
		for dir in "${plugin_roots[@]}"; do
			[[ -n "$dir" ]] || continue
			case ":$seen:" in
				*":$dir:"*) continue ;;
			esac
			seen="${seen:+$seen:}$dir"
			candidates+=("$dir/kwin/effects/plugins/thumbnailasidefork.so")
		done
	fi
	for candidate in "${candidates[@]}"; do
		if [[ -f "$candidate" ]]; then
			installed_plugin="$candidate"
			break
		fi
	done

	if [[ -z "$installed_plugin" ]]; then
		pass "installed plugin version check (not installed here)"
	else
		installed_version="$(grep -ao 'Pinned Thumbnails v[0-9][0-9.]*' "$installed_plugin" 2>/dev/null \
			| head -n 1 | sed 's/.* v//')"
		if [[ -z "$installed_version" ]]; then
			fail "installed plugin reports its version ($installed_plugin)"
		elif [[ "$installed_version" == "$header_version" ]]; then
			pass "installed plugin matches the source version ($installed_version)"
		else
			fail "installed plugin at $installed_plugin is v$installed_version but the source is v$header_version; run 'make install' and restart KWin for the new plugin to load"
		fi
	fi
fi

if ((failed > 0)); then
	printf 'effect contract: %d of %d checks failed\n' "$failed" "$checks" >&2
	exit 1
fi

printf 'effect contract: %d checks passed\n' "$checks"
