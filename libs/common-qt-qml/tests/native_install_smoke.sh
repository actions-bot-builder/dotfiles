#!/usr/bin/env bash
# Installs the native QML module into a temporary prefix and imports it as a host would.
set -euo pipefail

module_dir="${1:?usage: native_install_smoke.sh <module-dir> <native-build-dir> <qmltestrunner>}"
native_build_dir="${2:?usage: native_install_smoke.sh <module-dir> <native-build-dir> <qmltestrunner>}"
qmltestrunner_bin="${3:?usage: native_install_smoke.sh <module-dir> <native-build-dir> <qmltestrunner>}"

install_prefix="$(mktemp -d "${TMPDIR:-/tmp}/commonui-native-install.XXXXXX")"
trap 'rm -rf "$install_prefix"' EXIT

cmake --install "$native_build_dir" --prefix "$install_prefix"
plugin_dir="$(find "$install_prefix" -type f \
    -path '*/Watchers/Native/watchersnativeplugin.qmltypes' -printf '%h\n' -quit)"
if [[ -z "$plugin_dir" ]]; then
    echo "error: installed Watchers.Native module was not found under $install_prefix" >&2
    exit 1
fi
import_root="${plugin_dir%/Watchers/Native}"

QT_QPA_PLATFORM=offscreen "$qmltestrunner_bin" \
    -import "$module_dir" \
    -import "$import_root" \
    -input "$module_dir/tests/native_install_smoke.qml" \
    -o -,txt
