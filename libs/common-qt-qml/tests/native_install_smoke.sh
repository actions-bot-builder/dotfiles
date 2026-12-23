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
theme_bridge_qmldir="$(find "$install_prefix" -type f \
    -path '*/CommonUi/ThemeBridge/qmldir' -print -quit)"
if [[ -z "$theme_bridge_qmldir" ]]; then
    echo "error: installed CommonUi.ThemeBridge module was not found under $install_prefix" >&2
    exit 1
fi
for typeinfo in CommonUi/ThemeBridge/commonui_theme_bridge.qmltypes \
                CommonUi/Helpers/commonui_helpers.qmltypes; do
    if [[ ! -s "$import_root/$typeinfo" ]]; then
        echo "error: missing installed QML tooling metadata $typeinfo" >&2
        exit 1
    fi
done
if [[ "${4:-}" == "--require-installed-module" ]]; then
    test -s "$import_root/CommonUi/qmldir"
else
    cp -a "$module_dir/CommonUi/." "$import_root/CommonUi/"
fi

test_home="$install_prefix/home"
mkdir -p "$test_home"
sdk_version="$(tr -d '\r\n' < "$module_dir/../../commonui-sdk/VERSION")"
env -u QML2_IMPORT_PATH -u QML_IMPORT_PATH \
    HOME="$test_home" XDG_CONFIG_HOME="$test_home/config" \
    XDG_DATA_HOME="$test_home/data" XDG_CACHE_HOME="$test_home/cache" \
    QT_QPA_PLATFORM=offscreen python3 \
    "$module_dir/../../scripts/check_commonui_sdk.py" "$sdk_version" \
    --qml-root "$import_root" --skip-package-check

for suite in native_install_smoke.qml tst_theme_runtime.qml; do
    env -u QML2_IMPORT_PATH -u QML_IMPORT_PATH \
        HOME="$test_home" XDG_CONFIG_HOME="$test_home/config" \
        XDG_DATA_HOME="$test_home/data" XDG_CACHE_HOME="$test_home/cache" \
        QT_QPA_PLATFORM=offscreen "$qmltestrunner_bin" \
        -import "$import_root" -input "$module_dir/tests/$suite" -o -,txt
done
