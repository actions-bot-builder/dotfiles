#!/usr/bin/env bash
#
# Build the PySide6 extension, its generated stubs and the style plugin in one
# tree, then run the binding suite.
#
# Usage: scripts/python_bindings_test.sh [build dir]
#
# The build directory defaults to build-python in this checkout. This
# repository's build passes its RAM tree instead, which is the only difference between the two
# callers -- keeping the commands here (rather than in each caller) is what stops
# CI and `make test-python-bindings` from drifting apart.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"

build_dir="${1:-$root/build-python}"
cmake_bin="${CMAKE:-cmake}"
cxx="${CXX:-c++}"
python="${PYTHON:-python3}"

"$cmake_bin" -S . -B "$build_dir" \
	-DCMAKE_CXX_COMPILER="$cxx" \
	-DPython_EXECUTABLE="$python" \
	-DBUILD_TESTING=ON \
	-DCOMMON_QT_BUILD_TESTS=ON \
	-DCOMMON_QT_BUILD_STYLE_PLUGIN=ON \
	-DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON

# The stub target is a dependency of the extension: Shiboken generates the .pyi
# from the same typesystem, and the binding test imports it.
"$cmake_bin" --build "$build_dir" \
	--target commonui_widgets_stub common-qt-python-widgets-test-test-build commonui-style-plugin

ctest --test-dir "$build_dir" --output-on-failure --no-tests=error \
	-R '^common-qt-python-widgets-test$'
