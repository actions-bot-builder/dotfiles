#!/usr/bin/env bash
# Lint the QML that consumes the shared CommonUi module: the module itself and
# the in-tree plasmoids that import it. Vendored plasmoids (eventcalendar) keep
# their own upstream lint state and are intentionally out of scope.
set -euo pipefail

apps_root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
repo_root="$(python3 "$apps_root/scripts/app_layout.py" "$apps_root")"
cd "$repo_root"

qmllint_bin="${QMLLINT:-$(command -v qmllint || command -v qmllint6 || echo /usr/lib/qt6/bin/qmllint)}"
if [ ! -x "$qmllint_bin" ]; then
    echo "error: qmllint not found (install qt6-declarative or set QMLLINT)" >&2
    exit 1
fi

# The common-ui symlinks point at the module; a checkout that lost one (or
# resolved it to a copy) still has to lint against the real sources.
common_ui_dir="$apps_root/libs/common-qt-qml/CommonUi"
if [ -d "$repo_root/plasmoids" ] && [ -d "$common_ui_dir" ] && [ ! -e "$repo_root/plasmoids/common-ui" ]; then
    if [ "$repo_root" = "$apps_root" ]; then
        common_ui_link="../libs/common-qt-qml/CommonUi"
    else
        common_ui_link="../apps/libs/common-qt-qml/CommonUi"
    fi
    ln -sfn "$common_ui_link" "$repo_root/plasmoids/common-ui"
fi
if [ -d "$common_ui_dir" ] && [ ! -e "$apps_root/rclone-go/plasmoids/common-ui" ]; then
    ln -sfn "../../libs/common-qt-qml/CommonUi" "$apps_root/rclone-go/plasmoids/common-ui"
fi

# In-tree application widgets and the maintained standalone Event Calendar
# fork are linted with CommonUI's package-local token theme. common-ui is the
# module symlink, already covered by common_ui_dir.
lint_roots=("$common_ui_dir")
for plasmoid_root in "$apps_root/musicplayer/plasmoids" "$apps_root/rclone-go/plasmoids"; do
    for plasmoid_dir in "$plasmoid_root"/*; do
        [ -d "$plasmoid_dir" ] || continue
        [ "$(basename "$plasmoid_dir")" = common-ui ] && continue
        lint_roots+=("$plasmoid_dir")
    done
done
if [ -d "$repo_root/plasmoids" ]; then
    for plasmoid_dir in "$repo_root/plasmoids"/*; do
        [ -d "$plasmoid_dir" ] || continue
        [ "$(basename "$plasmoid_dir")" = common-ui ] && continue
        lint_roots+=("$plasmoid_dir")
    done
fi

mapfile -d '' qml_files < <(
    find "${lint_roots[@]}" -path '*/build*' -prune -o -name '*.qml' -print0 | sort -z
)

if [ "${#qml_files[@]}" -eq 0 ]; then
    echo "no QML files found"
    exit 0
fi

# A clickable element must offer the pointing cursor; the shared components
# carry it, and this catches a page that hand-rolls its handlers instead.
cursor_args=()
if [ "$apps_root" != "$repo_root" ] && [ -d "$repo_root/plasmoids" ]; then
    cursor_args+=(--include-root-plasmoids)
fi
python3 "$apps_root/scripts/check-qml-click-cursors.py" "${cursor_args[@]}"

import_args=(-I "$apps_root/libs/common-qt-qml")
if [ -d "$repo_root/plasmoids" ]; then
    import_args+=(-I "$repo_root/plasmoids")
fi

qml_import_paths=()
for variable in QML_IMPORT_PATH QML2_IMPORT_PATH; do
    value=${!variable:-}
    if [ -n "$value" ]; then
        IFS=: read -r -a configured_paths <<<"$value"
        qml_import_paths+=("${configured_paths[@]}")
    fi
done
for qt_qml_dir in "${HOME:-}/.local/lib/qt6/qml" /usr/lib/qt6/qml /usr/lib64/qt6/qml; do
    qml_import_paths+=("$qt_qml_dir")
done

for qml_import_path in "${qml_import_paths[@]}"; do
    [ -d "$qml_import_path" ] || continue
    import_args+=(-I "$qml_import_path")
done

lint_settings=()
probe_file=$(mktemp "$repo_root/.qmllint-native-import.XXXXXX.qml")
trap 'rm -f "$probe_file"' EXIT
cat >"$probe_file" <<'QML'
import QtQml
import Watchers.Native 1.0 as Native

QtObject {
    property var clipboard: Native.NativeClipboard
}
QML
if ! "$qmllint_bin" "${import_args[@]}" "$probe_file" >/dev/null 2>&1; then
    echo "notice: Watchers.Native type metadata is unavailable; unresolved type/property checks are warnings" >&2
    lint_settings+=(--import info --missing-property warning --missing-type warning --unresolved-type warning)
fi

"$qmllint_bin" "${lint_settings[@]}" "${import_args[@]}" "${qml_files[@]}"
