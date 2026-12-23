#!/usr/bin/env bash
# Build the SDK from the candidate checkout and exercise its installed modules.
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
export QT_QPA_PLATFORM=offscreen
export XDG_CONFIG_HOME="$scratch/config" XDG_CACHE_HOME="$scratch/cache"
export XDG_DATA_HOME="$scratch/data" XDG_STATE_HOME="$scratch/state"
cmake -S "$root/libs/common-qt" -B "$scratch/build" -G Ninja \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_LIBDIR=lib \
    -DPython_EXECUTABLE="${PYTHON:-/usr/bin/python3}" -DCOMMON_QT_PYTHON_INSTALL_DIR=lib/python \
    -DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON -DCOMMON_QT_BUILD_STYLE_PLUGIN=ON \
    -DCOMMON_QT_BUILD_QML_PLUGINS=ON -DCOMMON_QT_USE_PRIVATE_WAYLAND_API=OFF -DCOMMON_QT_BUILD_TESTS=OFF \
    -DBUILD_TESTING=OFF -DCOMMON_QT_BUILD_GALLERY=OFF \
    -DCOMMON_QT_BUILD_API_DOCS=OFF -DCOMMON_QT_INSTALL_DEVELOPMENT=OFF
cmake --build "$scratch/build" --parallel "${BUILD_JOBS:-2}"
module="$root/libs/common-qt-qml"
bash "$module/tests/native_install_smoke.sh" "$module" "$scratch/build" qmltestrunner --require-installed-module
cmake --install "$scratch/build" --prefix "$scratch/prefix"
test -s "$scratch/prefix/lib/python/commonui_widgets.pyi"
PYTHONPATH="$scratch/prefix/lib/python" "${PYTHON:-/usr/bin/python3}" - <<'PY'
import commonui
from commonui_widgets import SearchLineEdit

app = commonui.create_app([], "SDK smoke test")
widget = SearchLineEdit("SDK smoke test")
widget.resize(180, 32)
assert app.style().objectName() == "commonui"
assert widget.placeholderText() == "SDK smoke test"
assert not widget.grab().isNull()
PY
