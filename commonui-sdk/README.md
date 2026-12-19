# CommonUI SDK for Arch Linux

This package builds the shared Python and QML UI stack against the Qt, PySide6,
and Shiboken versions installed on the target machine. It installs:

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
After upgrading Qt, PySide6, or Shiboken, rebuild and reinstall the package so
the extension and Qt plugins match the host stack:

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
versions; it does not add another binary to app releases.
