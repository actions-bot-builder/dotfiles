#!/usr/bin/env bash
#
# Install the library into a throwaway prefix and compile a consumer that only
# sees find_package(CommonQt): the guard against leaking build-tree includes and
# against an export set that misses a target.
#
# It is a script rather than a Makefile recipe so the release gate, CI and a
# workstation all run the same commands; the `libs/common-qt` Makefile's
# `package-smoke` target delegates here. No repository helpers, no build directory in the source tree:
# everything happens under a temporary directory that is removed on exit.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

cmake_bin="${CMAKE:-cmake}"
cxx="${CXX:-c++}"
tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir"' EXIT

if [ "$#" -gt 0 ]; then
    prefix="$(realpath "$1")"
else
    prefix="$tmpdir/prefix"
    "$cmake_bin" -S . -B "$tmpdir/build" \
        -DCMAKE_CXX_COMPILER="$cxx" \
        -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_INSTALL_LIBDIR=lib \
        -DCOMMON_QT_STYLE_PLUGIN_INSTALL_DIR=lib/qt6/plugins/styles \
        -DBUILD_TESTING=OFF \
        -DCOMMON_QT_BUILD_TESTS=OFF \
        -DCOMMON_QT_BUILD_API_DOCS=OFF \
        -DCOMMON_QT_BUILD_GALLERY=ON \
        -DCOMMON_QT_BUILD_PYTHON_BINDINGS=OFF \
        -DCOMMON_QT_BUILD_STYLE_PLUGIN=ON
    "$cmake_bin" --build "$tmpdir/build" --target common-qt-all commonui-gallery
    "$cmake_bin" --install "$tmpdir/build"
fi

# The consumer's CMakeLists starts from find_package(CommonQt) and nothing else,
# so a header or library that is only visible from the source tree cannot pass.
"$cmake_bin" -S package-smoke -B "$tmpdir/consumer" \
	-DCMAKE_PREFIX_PATH="$prefix" \
	-DCOMMON_QT_PACKAGE_PREFIX="$prefix"
"$cmake_bin" --build "$tmpdir/consumer" --target commonqt-package-smoke-run

# A Core-only consumer must not make CMake discover Gui, Widgets, mpv, or
# LuaJIT just because those optional targets were built into the same package.
"$cmake_bin" -S package-smoke/core-only -B "$tmpdir/core-consumer" \
	-DCMAKE_PREFIX_PATH="$prefix" \
	-DCMAKE_DISABLE_FIND_PACKAGE_PkgConfig=TRUE
"$cmake_bin" --build "$tmpdir/core-consumer"
ctest --test-dir "$tmpdir/core-consumer" --output-on-failure --no-tests=error

echo "ok: installed CommonQt builds media and Core-only consumers"
