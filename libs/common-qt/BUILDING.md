# Building CommonUI

Run the commands in this file from `libs/common-qt/` unless a section says
otherwise.

## Requirements

| Dependency | Needed for | Notes |
| --- | --- | --- |
| CMake >= 3.20, a C++23 compiler, Ninja or Make | always | GCC and Clang are both exercised |
| Qt 6.5+ (Core, Gui, Widgets, Network, DBus) | always | developed against Qt 6.12; the archives are built against one Qt and must be rebuilt when it moves |
| Qt6 Test | `COMMON_QT_BUILD_TESTS` | builds the QtTest suites |
| pkg-config, LuaJIT, libmpv | `COMMON_QT_BUILD_MEDIA` (default ON) | audio/media helpers; configure with `-DCOMMON_QT_BUILD_MEDIA=OFF` to omit |
| TagLib | optional | exposes `CommonQt::MediaTags` for shared audio metadata |
| KF6 WindowSystem | optional | auto-detected; client-side titlebar behaviour |
| KF6 SyntaxHighlighting | optional | auto-detected; code-view highlighting |
| Wayland client, wayland-protocols, wayland-scanner | optional | the titlebar right-click window menu; Qt >= 6.5 |
| PySide6 + Shiboken6 generator | `COMMON_QT_BUILD_PYTHON_BINDINGS` | wheel and Python consumers |
| `poppler`, `ffmpeg`, `ffmpegthumbnailer`, `ghostscript` | runtime only | document/video previews and thumbnails; looked up on `PATH` |

On Arch the whole list is one command:

```sh
sudo pacman -S --needed cmake ninja clang pkgconf qt6-base qt6-tools qt6-wayland \
  syntax-highlighting kwindowsystem wayland wayland-protocols \
  luajit mpv taglib \
  pyside6 shiboken6-generator poppler ghostscript ffmpeg ffmpegthumbnailer \
  ttf-dejavu ttf-liberation breeze-icons qt6-svg
```

KF6, Wayland, and TagLib are probes, not requirements: a configure without them
still succeeds and simply drops the features that need them. LuaJIT and libmpv
are required unless `COMMON_QT_BUILD_MEDIA=OFF`.

## Flags

| Flag | Default | What it does |
| --- | --- | --- |
| `COMMON_QT_BUILD_MEDIA` | ON | LuaJIT/libmpv-backed media helpers |
| `BUILD_TESTING` | ON | CTest registration |
| `COMMON_QT_BUILD_TESTS` | OFF | compiles the QtTest suites |
| `COMMON_QT_BUILD_SNAPSHOT_TESTS` | ON | the pixel suites (see "Snapshots" in `CONTRIBUTING.md`) |
| `COMMON_QT_BUILD_STYLE_PLUGIN` | ON | the `qcommonuistyle` Qt plugin |
| `COMMON_QT_BUILD_GALLERY` | OFF | the plugin-only visual gallery (`commonui-gallery`) |
| `COMMON_QT_BUILD_PYTHON_BINDINGS` | OFF | the `commonui_widgets` PySide6 extension |
| `COMMON_QT_BUILD_API_DOCS` | OFF | regenerates `API.md` during the build |
| `COMMON_QT_INSTALL_DEVELOPMENT` | ON | installs headers, archives and the CMake package |
| `COMMON_QT_STYLE_PLUGIN_INSTALL_DIR` | empty | override for the native style plugin. The default uses Qt’s plugin location when it lies under the prefix, otherwise `${CMAKE_INSTALL_LIBDIR}/qt6/plugins/styles` |

## In a checkout

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr
cmake --build build --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
ctest --test-dir build --output-on-failure --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
sudo cmake --install build
```

Without `sudo`, install into a prefix you own and point consumers at it:

```sh
cmake -S . -B build -DCMAKE_INSTALL_PREFIX="$HOME/.local"
cmake --build build --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}" && cmake --install build
export CMAKE_PREFIX_PATH="$HOME/.local:$CMAKE_PREFIX_PATH"
```

## As a dependency

```cmake
find_package(CommonQt CONFIG REQUIRED)
target_link_libraries(my-app PRIVATE CommonQt::UI CommonQt::Core)
# or the umbrella: CommonQt::CommonQt
```

`find_package` deliberately does not take a version: the package is compatible
within a minor series, and a version pin in every consumer's CMakeLists breaks on
every bump for no benefit.

## Python

```sh
python -m pip install scikit-build-core
python -m pip wheel --no-build-isolation --no-deps -w dist .
```

The wheel is **not** generic manylinux: the extension links the host Qt and (for
the window menu) QtGui private headers that PySide6's bundled Qt does not ship.
Build it where the matching `pyside6`/`qt6-base` are installed, and prefer the
sdist where they are not. `make wheel-smoke` builds and installs the wheel into a
throwaway venv and asserts the plugin loads and paints.

## Examples

The two style debuggers live at the repository root. The `gallery` job in
`.github/workflows/common-qt-ci.yml` builds the C++ debugger against an
installed Common Qt package and tests the PySide6 debugger against the
installed wheel.

## Headless

`make test` registers headless tests and runs them through CTest. The
standalone Makefile excludes snapshots by default. To run them with the
reference font and rasterizer stack, use `make test-snapshots` in the CI image.

## Troubleshooting

- **Snapshot suites fail after a Qt, font or distro update.** Expected: the
  baselines are tied to one rasteriser. Disable them locally
  (`-DCOMMON_QT_BUILD_SNAPSHOT_TESTS=OFF`) until they are regenerated in CI.
- **The titlebar right-click does nothing.** The Wayland window menu needs
  `Qt6Gui` private headers plus `wayland-client`/`wayland-protocols`; configure
  says which probe failed. Rebuild the package when Qt moves.
- **`find_package(CommonQt)` finds the source tree instead of the install.**
  `CMAKE_PREFIX_PATH` order decides; an in-tree `add_subdirectory` also exports
  the same target names.
