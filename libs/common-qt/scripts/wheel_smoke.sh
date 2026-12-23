#!/usr/bin/env bash
#
# Build the wheel the way a release does, install it into a throwaway venv that
# can see the host's PySide6/Shiboken packages, and prove that the installed
# style plugin loads *and paints*.
#
# This is the release gate for the Python half: a wheel that imports but renders
# with the fallback style is the failure it exists to catch. It is a script
# rather than a Makefile recipe so CI and a workstation run the same commands;
# the `libs/common-qt` Makefile's `wheel-smoke` target delegates here.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

python="${PYTHON:-python3}"
tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

"$python" -m venv --system-site-packages "$tmpdir/venv"
if [ "$#" -gt 0 ]; then
    wheel="$(realpath "$1")"
else
    "$tmpdir/venv/bin/python" -m pip install --quiet scikit-build-core
    "$tmpdir/venv/bin/python" -m pip wheel --no-build-isolation --no-deps \
        --config-settings=build-dir="$tmpdir/build" --wheel-dir "$tmpdir/wheel" .
    wheel="$(find "$tmpdir/wheel" -maxdepth 1 -name 'commonui-*.whl' -print -quit)"
fi
test -f "$wheel" || { echo "no wheel was produced" >&2; exit 1; }
"$tmpdir/venv/bin/python" -m pip install --no-deps "$wheel"

# An empty QT_PLUGIN_PATH/PYTHONPATH: the point is that the installed package
# finds its own plugin, not that this checkout is still on the path.
QT_QPA_PLATFORM=offscreen QT_PLUGIN_PATH='' PYTHONPATH='' \
	"$tmpdir/venv/bin/python" - <<'PY'
import pathlib
import sys

import commonui
from PySide6.QtWidgets import QApplication, QLineEdit, QStyleFactory

# An import that resolves to the source tree would pass while the wheel is broken.
assert pathlib.Path(commonui.__file__).resolve().is_relative_to(
    pathlib.Path(sys.prefix).resolve()
), commonui.__file__

commonui.prepare_plugin_path()
app = QApplication([])
assert "commonui" in QStyleFactory.keys(), QStyleFactory.keys()
app.setStyle("commonui")
widget = QLineEdit()
widget.show()
app.processEvents()
assert widget.style().objectName().lower() == "commonui"
print("installed CommonUI wheel and style plugin passed")
PY
