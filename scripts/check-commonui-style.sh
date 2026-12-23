#!/usr/bin/env bash
# Verifies the shared Qt style plugin from the outside: that qcommonuistyle.so
# is where the caller says it is, that it depends on nothing but Qt and system
# libraries, and that a PySide6 process can create the style through
# QStyleFactory the same way a C++ app does through CommonUi::installProxyStyle.
#
# Usage: check-commonui-style.sh [plugin-directory]
#   The argument is the *styles* directory holding qcommonuistyle.so. Without
#   one, the build tree's plugin directory is checked.
#
# Exit codes: 0 all checks passed, 1 a check failed, 2 bad invocation.
set -euo pipefail

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
apps_dir=$(dirname -- "$script_dir")
repo_root=$apps_dir
if [[ -f "$apps_dir/AGENTS.md" && -f "$apps_dir/release-components.json" && -f "$(dirname -- "$apps_dir")/.agents/common/GUIDELINES.md" ]]; then
    repo_root=$(dirname -- "$apps_dir")
fi

fail() {
    printf 'check-commonui-style: %s\n' "$*" >&2
    exit 1
}

styles_dir=${1:-}
source_kind="build tree"
if [[ -z $styles_dir ]]; then
    styles_dir="$repo_root/dotfiles-apps/apps-build/plugins/styles"
    if [[ ! -d $styles_dir ]]; then
        # RAM builds live outside the repository; ask the Makefile variables
        # rather than guessing the tmpfs layout.
        styles_dir=$(cd -- "$repo_root" && make --no-print-directory -s print-commonui-style-dir 2>/dev/null || true)
    fi
else
    source_kind="install"
fi

[[ -n $styles_dir ]] || fail "could not locate the plugin directory; pass it as the first argument"
plugin="$styles_dir/qcommonuistyle.so"
[[ -f $plugin ]] || fail "missing $plugin (run 'make -C libs/common-qt plugin' or 'make -C libs/common-qt install-python-bindings', or pass the plugin styles directory)"

echo "checking $plugin ($source_kind)"
printf '  size: %s bytes\n' "$(stat -c %s "$plugin")"

# What matters is that no *project* library is in the dependency list: a
# process would then need it on its own library path, which is exactly the
# second install the plugin exists to avoid. System libraries (curl, Xau and
# the rest of Qt's transitives) are Qt's business, not this check's.
ldd_output=$(ldd "$plugin")
if grep -q 'not found' <<<"$ldd_output"; then
    fail "plugin has unresolved dependencies: $(grep 'not found' <<<"$ldd_output" | tr '\n' ' ')"
fi
# /usr/lib64/ld-linux-x86-64.so.2 is the interpreter, not a linked library.
runtime_paths=$(awk '$2 == "=>" {print $3} $1 ~ /^\// && $1 !~ /ld-linux/ {print $1}' <<<"$ldd_output")
project_deps=$(grep -E "(^${repo_root}/|/dotfiles-apps/|libcommon-qt|libcommonui|libmymedia|libmusicplayer|libgitgui|libkanata)" <<<"$runtime_paths" || true)
if [[ -n $project_deps ]]; then
    fail "plugin links project libraries: $(echo "$project_deps" | tr '\n' ' ')"
fi
echo "  dependencies: $(wc -l <<<"$runtime_paths") system libraries, no project library"

python_check=$(cat <<'PY'
import os
import sys

try:
    import PySide6
    import shiboken6
except ImportError as exc:  # pragma: no cover - host package
    sys.stderr.write(
        f"PySide6 is not importable ({exc}); install it with: sudo pacman -S pyside6\n"
    )
    raise SystemExit(1)

from PySide6.QtCore import QCoreApplication, qVersion
from PySide6.QtGui import QPalette
from PySide6.QtWidgets import QApplication, QLineEdit, QPushButton, QStyleFactory

problems = []
if PySide6.__version__ != shiboken6.__version__:
    problems.append(
        f"PySide6 {PySide6.__version__} and shiboken6 {shiboken6.__version__} differ"
    )
if PySide6.__version__.split(".")[:2] != qVersion().split(".")[:2]:
    problems.append(f"PySide6 {PySide6.__version__} does not match Qt {qVersion()}")

app = QApplication([])
if "commonui" not in QStyleFactory.keys():
    problems.append(
        "QStyleFactory does not list 'commonui'; QT_PLUGIN_PATH is "
        f"{os.environ.get('QT_PLUGIN_PATH', '<unset>')}"
    )
    print("\n".join(problems), file=sys.stderr)
    raise SystemExit(1)

style = QStyleFactory.create("commonui")
if style is None or style.objectName() != "commonui":
    problems.append("QStyleFactory.create('commonui') did not return the style")
    print("\n".join(problems), file=sys.stderr)
    raise SystemExit(1)

app.setStyle(style)
palette = app.palette()
print(f"  python: PySide6 {PySide6.__version__}, shiboken6 {shiboken6.__version__}, Qt {qVersion()}")
print(f"  style: {style.objectName()} ({style.metaObject().className()})")
print(f"  palette: window {palette.color(QPalette.ColorRole.Window).name()}"
      f" base {palette.color(QPalette.ColorRole.Base).name()}"
      f" highlight {palette.color(QPalette.ColorRole.Highlight).name()}")

edit = QLineEdit("probe")
image = edit.grab().toImage()
top = image.pixelColor(image.width() // 2, 0)
bottom = image.pixelColor(image.width() // 2, image.height() - 1)
if top == bottom:
    problems.append("the line edit painted no bottom underline column")
print(f"  line edit: fill {top.name()} underline {bottom.name()}")

button = QPushButton("probe")
button.setProperty("variant", "danger")
image = button.grab().toImage()
fill = image.pixelColor(6, image.height() // 2)
if fill == palette.color(QPalette.ColorRole.Window):
    problems.append("a danger button painted the window background")
print(f"  danger button: {fill.name()}")

if problems:
    print("\n".join(f"check-commonui-style: {problem}" for problem in problems), file=sys.stderr)
    raise SystemExit(1)
PY
)

QT_QPA_PLATFORM=offscreen \
    QT_PLUGIN_PATH="$(dirname -- "$styles_dir")${QT_PLUGIN_PATH:+:$QT_PLUGIN_PATH}" \
    python3 -c "$python_check" || fail "the PySide6 probe failed"

echo "check-commonui-style: ok"
