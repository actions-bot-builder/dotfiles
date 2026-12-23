# CommonUI SDK for Arch Linux

This package contains the shared Python and QML UI stack built in the Arch
Linux CI container (`ghcr.io/archlinux/archlinux:base-devel` after
`pacman -Syu`). GitHub Actions publishes and smoke-tests the x86_64 Arch package
with each SDK source release. The installer downloads that package and checks
its release digest, so routine installer updates do not compile the CommonUI
SDK on the user's machine. The package builds against public Qt APIs only
(disabling optional private Wayland titlebar menu/tiling hooks via
`-DCOMMON_QT_USE_PRIVATE_WAYLAND_API=OFF`) so newer Qt 6 releases remain
compatible under its CI minimum constraints. Its package metadata also caps
Python, PySide6, and Shiboken6 to the same minor version ABI, so pacman rejects
an incompatible runtime before installing the plugins. It installs:

- the `commonui` Python module, Shiboken widgets, and `qcommonuistyle` plugin;
- the `CommonUi` QML module, its lightweight `CommonUi.ThemeBridge` plugin,
  and the `Watchers.Native` Qt plugin;
- the Python Style Debugger as `style-debugger-py`, with a desktop entry.

The C++ app releases continue to link CommonQt statically in each app build.
This package does not replace or update the CommonQt code inside those apps.
Keep that static linkage: a controlled four-app comparison showed only a
3,363 KiB aggregate PSS saving with shared CommonQt, alongside 264 KiB more
private dirty memory and 134 ms slower median readiness for the last window.
Single-app PSS was higher with shared linkage. The small saving does not
justify a CommonQt runtime ABI and package dependency. The measurements and
reproduction steps are in
[`libs/common-qt/benchmarks/README.md`](../libs/common-qt/benchmarks/README.md).
This is separate from the shared design-token source and CommonUi QML module,
which remain in place for theme parity between Widgets and Plasma.

## Install

On Arch Linux or an Arch based distribution, clone the repository and build the
package:

```sh
git clone https://github.com/actions-bot-builder/dotfiles.git
cd dotfiles/commonui-sdk
makepkg -si
```

The PKGBUILD checks out the immutable `commonui-sdk-v<version>` source tag
when it is published. Before the release workflow creates that tag, it can use
`main` if the checkout's SDK version matches the package version. Update tools
pin the exact source commit with `COMMONUI_SDK_REVISION`. The root
`make install-commonui-sdk` target uses the current committed revision. It
configures CommonQt and its QML plugins in one CMake tree so the QML helpers
reuse the already-built CommonQt libraries instead of recompiling them. It
builds with two parallel jobs by default to limit peak memory use. Set
`COMMONUI_SDK_BUILD_JOBS` to a different positive integer to change that limit.
The package is built against the current Arch package stack in CI. If its
runtime requirements do not match your distro, build the package locally so
its extension and Qt plugins match that host:

```sh
git pull
makepkg -fsi
```

Run the included Python gallery with `style-debugger-py`. Python projects can
import `commonui` and `commonui_widgets` from the system Python. The
`commonui.create_app()` helper loads the installed shared style before
constructing the first window. The package installs the Python and gallery
usage notes in `/usr/share/doc/commonui-sdk/`.

Plasmoids can import the installed QML module directly:

```qml
import CommonUi 1.0

Panel {
    Label { text: "Shared CommonUI component" }
}
```

`CommonUi` and its theme bridge are installed in Qt's system QML import tree.
The service bridge is installed as `Watchers.Native` in the same tree.
`qt6-webengine` is an optional dependency for `CommonUi.FilePreviewPane`'s
`QtQuick.Pdf` support.

If the installer reports that an earlier QML import path shadows the SDK, a
previous user-local SDK install is taking precedence over `/usr/lib/qt6/qml`.
The probe lists every conflicting module directory and leaves those files
untouched. Back up or move the listed SDK module directories out of the active
QML import paths, then rerun the probe and Plasma widget setup. Do not copy the
old plugin binaries over the package-managed SDK; they may have been built
against another Qt version.

The C++ theme roles and QML palette are generated from the same design-token
contracts. Widgets in downloaded app bundles record their required SDK version
in `commonui-sdk.required`; the installer checks that SDK before updating the
widget package. Existing bundles with a private CommonUi copy continue to work
while they are upgraded.

## Runtime compatibility

Each published SDK package stays built against the Arch packages that were
current in CI when its release tag was built:

- **Qt 6 (`qt6-base`, `qt6-declarative`, `qt6-svg`, `qt6-wayland`) and KF6
  (`kirigami`, `kwindowsystem`, `syntax-highlighting`):** Newer patch and minor
  releases within Qt 6 and KF6 remain compatible. `depends` records only `>=`
  minimums from CI, and `-DCOMMON_QT_USE_PRIVATE_WAYLAND_API=OFF` keeps the SDK
  plugins on public Qt APIs.
- **`glibc`:** Newer host versions than CI are backward-compatible. An older
  host than CI can hit symbol-version errors if the CI build targets a newer
  `glibc` release.
- **`python`, `pyside6`, and `shiboken6`:** Patch updates remain compatible,
  but minor bumps change the Python ABI and the versioned
  `libpyside6`/`libshiboken6` SONAMEs. `depends` caps all three to
  `<major.(minor + 1)>`, so `pacman` blocks an incompatible system upgrade or
  SDK install rather than failing silently at runtime. When Arch bumps one of
  these minor versions, either bump `commonui-sdk` (`make version
  APP=commonui-sdk`) so CI publishes a rebuilt package, or rebuild locally with
  `make install-commonui-sdk` (or `makepkg -fsi`).
- **`mpv`, `taglib`, and `luajit`:** Routine patch and minor updates remain
  compatible, but `depends` lists these packages without SONAME constraints. A
  future major SONAME bump will not be blocked by `pacman` and will require
  rebuilding or reinstalling `commonui-sdk`.
- **Host behind CI:** If your system has older Qt, KF6, PySide6, or Shiboken6
  packages than the CI build, `pacman` rejects the prebuilt package because of
  the `>=` minimums. Run a full system update, or build locally against your
  installed stack with `make install-commonui-sdk` or `makepkg -fsi`.

## Updating the package source version

`commonui-sdk/VERSION` and `release-components.json` own the SDK version.
Changes to CommonQt, the QML module, or the Python gallery should use the
existing version command, which also bumps this package's version:

```sh
make version APP=common-qt
```

For SDK-only packaging or documentation changes, use
`make version APP=commonui-sdk`. The release workflow checks that the literal
`pkgver` in `PKGBUILD` matches the version file and creates the immutable
source tag on the next validated push. Do not create the tag manually.

The SDK version is tracked separately from CPU-specific application release
versions; its Arch package is published on the corresponding SDK source
release, not as another CPU-specific app binary.
