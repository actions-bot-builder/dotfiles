# Build and runtime dependencies

This matrix describes the Arch Linux package names used by the release build
and the extra packages needed by each component. CachyOS uses the same package
names. Other distributions need equivalent compiler, Qt/KDE, and system-library
development packages; use the component README for additional configuration.

The release workflow installs a shared package baseline for build and test
jobs; the test job adds Qt Quick PDF, Plasma workspace, and test-font packages.
It does not build every component: `release-components.json` selects the
changed component and its reverse dependents. Packages marked **runtime** are
also needed to launch the corresponding app or load its plugin. Shared-library
requirements should be checked on the actual release artifacts before a public
release. This matrix records the workflow packages and component requirements;
the release workflow and package recipes remain authoritative for their exact
install commands.

## Package groups

| Group | Arch/CachyOS packages | Used for |
|---|---|---|
| `base` | `base-devel git cmake ninja extra-cmake-modules clang clazy compiler-rt gtest vulkan-headers mold ccache sccache` | C/C++ builds, CMake, native tests, cached compilation |
| `go` | `go` | Go services, tools, and Go shared libraries |
| `rust` | `rust` | Rust apps and shared code |
| `qt` | `qt6-base qt6-tools` | Qt Core, Gui, Widgets, Network, DBus, Multimedia, and Qt Test |
| `qml` | `qt6-declarative qt6-multimedia kirigami` | Qt Quick and QML apps; `kirigami` also supplies KDE QML modules |
| `kde` | `syntax-highlighting kwindowsystem kio knotifications kwin kcmutils dolphin libplasma layer-shell-qt` | KF6/KWin/Dolphin plugins, LayerShellQt, and apps using KDE Frameworks |
| `media` | `mpv luajit taglib rubberband libzip alsa-lib libpulse sqlite` | Media playback/editing, optional tag support, audio devices, and SQLite search storage |
| `python` | `python python-pytest python-yaml pyside6 shiboken6 shiboken6-generator` | Python tests, generated bindings, and the Python style debugger |
| `wails` | `gtk4 webkitgtk-6.0 libxkbcommon` | Wails v3 desktop runtime and frontend bridge |
| `web` | `nodejs npm pnpm chromium` | Userscript builds/tests and Wails frontend assets/tests |
| `integration` | `xorg-server-xvfb desktop-file-utils systemd shellcheck ripgrep fd yq jre-openjdk-headless wl-clipboard dbus glib2` | Headless GUI tests, install/desktop checks, shell contracts, CLI helpers, clipboard, tray integration, and the `fd` runtime used by Everything Search |

The release build and test workflow installs the groups above plus
`ca-certificates`. Its test job adds `qt6-webengine`, `plasma-workspace`,
`plasma5support`, and the Noto/DejaVu/Liberation test fonts. The SDK package
recipe additionally declares `qt6-svg`, `qt6-wayland`, `wayland`,`shiboken6`,
`shiboken6-generator`, `pkgconf`, and `wayland-protocols`; these are included
in the release workflow package baseline as well, and package builds still
resolve any missing prerequisites with `makepkg --syncdeps`. The installer package itself declares its runtime and
build dependencies in `installer/PKGBUILD`.

`base-devel` is supplied by the workflow's `archlinux:base-devel` container.
For selected Rust releases the workflow installs cargo-about 0.9.3. Release
staging generates complete third-party notices from the selected Rust, Go, and
Node production dependency graphs and places them beside the binary assets.
The `kde` and `media` groups contain build packages; apps that link the
corresponding shared libraries need those packages at runtime too.

## Component matrix

Rows include transitive build requirements from the release manifest. “README”
means the component's own README documents optional features, configuration,
and installation details beyond this package matrix.

| Component | Groups | Runtime notes |
|---|---|---|
| `design-tokens` | `go`, `python` | Generator and contract tests |
| `common-qt` | `base`, `qt`, `media`, `python`, `integration` | Qt runtime libraries, LuaJIT, and libmpv; TagLib support is optional. Release apps link CommonQt statically |
| `commonui-sdk` | `base`, `qt`, `qml`, `kde`, `media`, `python`, `integration` | Host-built PySide and CommonUi QML modules. The CommonUI installer installs it for app-owned Plasma widgets; its PKGBUILD resolves extra package dependencies |
| `dotfiles-qt` | `base`, `qt`, `integration` | Qt shared library |
| `common-qt-qml` | `base`, `qt`, `qml`, `kde`, `media`, `integration` | Qt Quick, LuaJIT, TagLib, and KF6 Syntax Highlighting |
| `common-qt-wails` | `go`, `web`, `wails` | WebKitGTK and GTK runtime |
| `go-common` | `go`, `integration` | Go shared code |
| `watchers-protocol` | `web` | Shared JavaScript protocol source |
| `watchlist-api` | `web` | Shared userscript API source |
| `style-debugger-py` | `base`, `qt`, `python`, `integration` | PySide6/Qt runtime; README |
| `audio-editor` | `base`, `qt`, `qml`, `media`, `integration` | Rubber Band and libzip; README |
| `cliphist-gui` | `base`, `qt`, `kde`, `integration` | Qt and KF6 Syntax Highlighting; README |
| `everything-search` | `rust`, `integration` | `fd` is required at runtime; `rga`, Tesseract, and Poppler integrations are optional; README |
| `everything-search-gui` | `base`, `qt`, `kde`, `media`, `rust`, `integration` | Qt, KF6 Syntax Highlighting, SQLite, and the `everything-search` core; README |
| `gitgui` | `base`, `qt`, `kde`, `integration` | Qt and KF6 Syntax Highlighting; README |
| `kanata-viewer` | `base`, `qt`, `integration` | Qt runtime; README |
| `kwin-thumbnailaside` | `base`, `qt`, `kde`, `integration` | KWin plugin; requires a compatible Plasma/KWin session |
| `musicplayer` | `base`, `qt`, `qml`, `kde`, `media`, `python`, `integration` | Qt Quick, mpv, LuaJIT, TagLib (optional), and the CommonUi QML SDK for its Plasma widgets; README |
| `mymedia` | `base`, `qt`, `media`, `go`, `integration` | Qt and mpv; installs `watchlistd` as a binary dependency; OMDb key setup is documented in the Watchlistd README |
| `osd-overlay` | `base`, `qt`, `kde`, `integration` | Qt and LayerShellQt runtime; README |
| `pie_menu` | `base`, `qt`, `qml`, `integration` | Qt Multimedia; README |
| `prompter` | `base`, `qt`, `integration` | Qt runtime; `rg`, `git`, and `wl-clipboard` for optional commands; README |
| `soundboard` | `base`, `qt`, `qml`, `media`, `integration` | ALSA and PulseAudio-compatible libraries; README |
| `style-debugger` | `base`, `qt`, `kde`, `integration` | Qt and CommonQt; README |
| `style-debugger-rust` | `base`, `qt`, `qml`, `kde`, `media`, `rust`, `python`, `integration` | Qt Quick and CommonQt QML plugin; README |
| `style-debugger-rust-slint` | `base`, `rust`, `integration` | Rust/Slint desktop runtime; README |
| `style-debugger-wails` | `go`, `web`, `wails`, `integration` | GTK/WebKitGTK runtime; README |
| `watchlistd` | `go`, `python`, `integration` | Go service; `mymedia` consumes its API; README |
| `watchers` | `rust`, `web`, `integration` | Rust daemon and Plasma integrations; README |
| `mytoolbox` | `go`, `integration` | Go tray app; DBus/GLib integration; README |
| `dolphin-omnitray-rclone-plugin` | `base`, `qt`, `kde`, `integration` | Dolphin/KIO plugin; requires a compatible Dolphin session; README |
| `userscripts` | `go`, `web`, `integration` | Go regenerates the OpenAPI client library before Node bundles; install bundles with the app instructions |
| `yek-prompt` | `base`, `qt`, `kde`, `integration` | Qt and KF6 Syntax Highlighting; README |
| `zettelkasten-app` | `base`, `qt`, `kde`, `integration` | Qt and KF6 Syntax Highlighting; README |

For supported CPU variants and the `v0.0.N` release contract, see the
[app build API](../README.md). C++ and Rust release binaries target exactly the
CPU named by the asset. Go release binaries use the compatible `GOAMD64=v3`
level and are not tuned to a specific microarchitecture.
