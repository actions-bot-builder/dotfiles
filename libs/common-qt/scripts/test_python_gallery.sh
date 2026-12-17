#!/usr/bin/env bash
# Run the debugger with the CommonUI wheel already installed in this interpreter.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
python="${1:-python3}"
app_root="$(cd "$root/../.." && pwd)"
gallery="$app_root/style-debugger-py"
tests="$app_root/tests/python"
artifacts="$PWD/gallery-artifacts"
sandbox="$(mktemp -d)"
cleanup() {
    status=$?
    if [ "$status" -ne 0 ]; then
        for capture in "$sandbox"/style-gallery-snapshot-*; do
            [ -d "$capture" ] || continue
            mkdir -p "$artifacts"
            cp -R "$capture" "$artifacts/"
        done
    fi
    rm -rf "$sandbox"
}
trap cleanup EXIT
cd "$sandbox"
mkdir -m 700 home config cache data state runtime tmp
export HOME="$sandbox/home" XDG_CONFIG_HOME="$sandbox/config" XDG_CACHE_HOME="$sandbox/cache"
export XDG_DATA_HOME="$sandbox/data" XDG_STATE_HOME="$sandbox/state"
export XDG_DATA_DIRS=/usr/local/share:/usr/share
export XDG_RUNTIME_DIR="$sandbox/runtime" TMPDIR="$sandbox/tmp"
export QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH='' QT_QPA_PLATFORMTHEME=''
export QT_SCALE_FACTOR=1 QT_SCREEN_SCALE_FACTORS='' QT_FONT_DPI=96 QT_STYLE_OVERRIDE=''
export DOTFILES_TEST_STYLE_DEBUGGER_PY=1 PYTEST_DISABLE_PLUGIN_AUTOLOAD=1
export STYLE_DEBUGGER_SNAPSHOT_DIR="$app_root/tests/snapshots/style-debugger"
export PYTHONPATH="$gallery" PYTHONDONTWRITEBYTECODE=1

"$python" "$gallery/selftest.py"
"$python" -m pytest -q "$tests/test_style_debugger.py"
"$python" -m pytest -q "$tests/test_style_debugger_snapshots.py"
