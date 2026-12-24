# CommonUI

CommonUI is a Qt 6 widget, media and shared-style library for Linux desktop
applications. It ships as a CMake package for C++ consumers and as a PySide6
extension plus style plugin for Python consumers.

CommonUI is licensed under GPL-3.0-or-later. See `LICENSE` and
`THIRD_PARTY_NOTICES.md` for its third-party assets and notices.

## Requirements

- Qt 6: Core, Gui, Widgets, Network, DBus (tested with Qt 6.12)
- pkg-config, LuaJIT, and libmpv for the default `CommonQt::Media` target (set
  `COMMON_QT_BUILD_MEDIA=OFF` to omit).
- Optional: KF6 WindowSystem and SyntaxHighlighting (enabled automatically when
  their development packages are present).
- Optional TagLib development package for the `CommonQt::MediaTags` target,
  which provides shared audio metadata and embedded-picture I/O. The base
  `CommonQt::Media` target remains TagLib-free.
- Python 3.9+ and PySide6 for the bindings
- Shiboken6 generator and the Qt/KF6 development packages to build the bindings

Optional runtime tools, used only by the feature that needs them and looked up
through `PATH`:

- `wl-clipboard` (`wl-copy`): rich clipboard copies on Wayland sessions. X11
  and sessions without it fall back to Qt's own clipboard.
- `ffmpeg` / `ffprobe`, `ffmpegthumbnailer`, `pdftoppm` / `pdfinfo` (Poppler)
  and `gs` (Ghostscript): video, PDF and PostScript previews and thumbnails.
- `git`: repository status and history helpers.

Trash operations use `QFile::moveToTrash()` and need no `gio`/`gvfs` helper.

Linux is the supported platform, on any desktop that provides the
freedesktop.org conventions: `QDesktopServices` for opening files, the
`org.freedesktop.FileManager1` service for "reveal in file manager",
`org.freedesktop.Notifications` for toasts (with `notify-send` as a fallback)
and XDG application directories for the "Open with" menu. KDE, GNOME, Xfce,
Cinnamon, Mate, Sway and Hyprland all satisfy those; nothing in the library
links KIO or KDE Notifications, so it installs without the KDE runtime.
CommonUI does not replace the host desktop's Qt platform integration or theme.

The CMake package requires only Qt Core, Gui, Widgets, Network and DBus, even
if an application links the Core target alone.

## C++ consumers

```sh
cmake -S . -B build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/your/prefix \
  -DBUILD_TESTING=OFF
cmake --build build --target common-qt-all
cmake --install build
```

Then use the installed package:

```cmake
find_package(CommonQt CONFIG REQUIRED)
target_link_libraries(my-app PRIVATE CommonQt::CommonQt)
```

The group targets are `CommonQt::Core`, `CommonQt::UI`, `CommonQt::Code`, and
`CommonQt::Media`. When TagLib is found at configure time, the package also
exports `CommonQt::MediaTags`, which links `CommonQt::Media` and TagLib. The
aggregate `CommonQt::CommonQt` links the four base groups and does not add
TagLib. Public headers install under `include/common-qt`.

The base targets and optional `CommonQt::MediaTags` target are exported by the
package. `find_package()` checks the dependencies required by the configured
targets; TagLib is requested only when this build exported `MediaTags`, and the
optional KF6 modules are requested only when this build was configured with
them.

The optional `qcommonuistyle` Qt style plugin installs under
`lib/qt6/plugins/styles` by default. Override
`COMMON_QT_STYLE_PLUGIN_INSTALL_DIR` when your Qt installation uses another
plugin directory. Qt searches a plugin root for its `styles/` subdirectory, so
for a custom prefix set `QT_PLUGIN_PATH` to the parent `lib/qt6/plugins`
directory (or install the plugin in the Qt installation's plugin tree).

For KDE Plasma user sessions, install the plugin in a Qt plugin directory
visible to the session or set `QT_PLUGIN_PATH` in the session environment (for
example, with a file under `~/.config/environment.d`). A changed session
environment takes effect after logging in again. Application-specific plugin
paths can instead be set before launching the application; installing CommonUI
does not change the user's session environment.

The `package-smoke/` directory contains a minimal CMake consumer. It is useful
as an installed-package check:

```sh
cmake -S package-smoke -B build-consumer \
  -DCMAKE_PREFIX_PATH=/your/prefix \
  -DCOMMON_QT_PACKAGE_PREFIX=/your/prefix
cmake --build build-consumer
ctest --test-dir build-consumer --output-on-failure
```

To build and install the C++ visual gallery with the plugin:

```sh
cmake -S . -B build-gallery \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/your/prefix \
  -DCOMMON_QT_BUILD_GALLERY=ON
cmake --build build-gallery --target commonui-gallery
cmake --install build-gallery
QT_PLUGIN_PATH=/your/prefix/lib/qt6/plugins /your/prefix/bin/commonui-gallery
```

The gallery loads `qcommonuistyle` through Qt's plugin loader and links no
CommonQt archive. It checks the same style plugin that a Python application
uses. Any C++ consumer can use the installed package through
`find_package(CommonQt)` as shown above. The package smoke target below builds
that consumer without depending on an application project.

## PySide6 consumers

CommonUI's Python wheel is built for a matched Linux distribution stack, not as
a generic PyPI wheel. It links against the system Qt/KF6 libraries and uses the
distribution's PySide6, Shiboken6, and Shiboken generator. They must share Qt's
major.minor version (the current tested stack is Qt 6.12); pass
`-DCOMMON_QT_STRICT_BINDING_VERSION=ON` to require the exact patch instead. The
wheel metadata
does not install PySide6 from PyPI, because that package bundles a separate Qt
runtime that can conflict with the system KDE Frameworks libraries.

```sh
python -m pip install scikit-build-core
python -m pip install --no-build-isolation --no-deps .
python -c "import commonui; print(commonui.__version__)"
```

Build isolation is disabled so CMake can use the system PySide6 and Shiboken
packages that match Qt/KF6. Install the wheel with `--no-deps` on other
machines; the Qt, KDE Frameworks, PySide6, and Shiboken runtime libraries are
provided by that distribution, not by the wheel metadata.

The wheel contains the `commonui` Python helper, the `commonui_widgets`
extension, and the `qcommonuistyle` plugin under `qt6/plugins`. The helper adds
that package-local plugin root to `QT_PLUGIN_PATH` before the `QApplication` is
constructed:

```python
import commonui

commonui.prepare_plugin_path()
app = commonui.create_app([], "my-app")
window = MyMainWindow()
commonui.enable_window_chrome(window)
window.show()
```

`create_app()` opts the application into themed chrome for future top-level
windows and dialogs. Call `enable_window_chrome()` on the app's custom main
widget before its first `show()`; standard CommonQt C++ bootstraps do this for
their returned main window.

The Python Style Debugger is an example consumer. From this directory,
`make wheel-smoke` builds a wheel with the host's matching system
Qt/PySide6/KF6 packages, installs it in a
temporary environment, and checks that the installed module and style plugin
load without importing from this source tree. It requires the distribution's
PySide6, Shiboken6, and Shiboken generator packages; it does not install a
separate Qt runtime from PyPI.

A CMake install of the C++ package can also install the Python module:

```sh
cmake -S . -B build \
  -DCOMMON_QT_BUILD_PYTHON_BINDINGS=ON \
  -DCOMMON_QT_PYTHON_INSTALL_DIR=/your/python/site-packages
cmake --build build --target commonui_widgets
cmake --install build
```

`COMMON_QT_PYTHON_INSTALL_DIR` defaults to
`lib/pythonX.Y/site-packages` under the install prefix. `pip` builds set it to
the wheel root.

The theme file is shared by every CommonUI app at
`$XDG_CONFIG_HOME/commonui/theme.json` (normally
`~/.config/commonui/theme.json`). `commonui.theme_path()`,
`commonui.theme_config()`, and `commonui.refresh_theme()` are the Python
counterparts of the C++ theme API.

## Tests and gallery

The library test suite and style gallery are development-only and are off by
default:

```sh
cmake -S . -B build-tests -DCOMMON_QT_BUILD_TESTS=ON -DCOMMON_QT_BUILD_GALLERY=ON
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

The snapshot suite renders with the bundled Atkinson Hyperlegible Next font and
writes failure artifacts when a baseline changes. Review image diffs before
updating a baseline. Its baselines encode one machine's FreeType/HarfBuzz and
KF6 rendering, so a distro package can pass `-DCOMMON_QT_BUILD_SNAPSHOT_TESTS=OFF`
(or exclude the `snapshot` CTest label) instead of chasing rendering-only diffs.
The `commonui-gallery` executable is the manual visual pass for the style
plugin.

The source package also provides standalone Make targets. Run these commands
from `libs/common-qt/`; `make test` runs the C++ CTest suite, `make test-all`
adds the Python binding suite (which needs the matching distribution
PySide6/Shiboken stack), and `make wheel-smoke` builds and installs the Python
wheel in a temporary environment. The Python suite uses `build-python` in a
standalone checkout. Set `PYTHON_BUILD_DIR` to use another tree. The standalone
Makefile defaults to snapshots off. Use `make test-snapshots` in the pinned CI
toolchain to check the reference images.

```sh
make test
make test-python-bindings
make test-all
make wheel-smoke
make package-smoke
make docs
```

`make typecheck-python` runs Astral's `ty` over the Python helpers; `ty` is not
packaged by most distributions yet, so install it with `uv tool install ty`.

`package-smoke` installs into a temporary prefix and compiles/runs a consumer
using only the exported CMake package. The library's Python tests live in
`tests/python/`; app gallery tests remain with their consuming applications.

## Releases

`VERSION` supplies the CMake package version, and `make check-version` verifies
the matching Python metadata. Run `make version APP=common-qt` from the repository
root to update all three and bump the dependent app release versions.
Common Qt ships as part of those app releases.

To run the extended Common Qt checks manually, first run the Common Qt
toolchain image workflow. Set the repository variable `COMMONUI_CI_IMAGE` to
the digest-pinned image it prints. For a private package, configure the
package-read `GHCR_TOKEN` secret and, if needed, `GHCR_USERNAME`.

## Contributing

`CONTRIBUTING.md` has the build/test commands, the generated-file workflow and
the style contract; `BUILDING.md` lists dependencies and CMake flags; report
security issues through `SECURITY.md`.
