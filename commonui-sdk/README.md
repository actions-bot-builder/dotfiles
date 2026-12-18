# CommonUI SDK for Arch Linux

This package builds the shared Python and QML UI stack against the Qt, PySide6,
and Shiboken versions installed on the target machine. It installs:

- the `commonui` Python module, Shiboken widgets, and `qcommonuistyle` plugin;
- the `CommonUi` QML module, its lightweight `CommonUi.ThemeBridge` plugin,
  and the `Watchers.Native` Qt plugin;
- the Python Style Debugger as `style-debugger-py`, with a desktop entry.

The C++ app releases continue to link CommonQt statically in each app build.
This package does not replace or update the CommonQt code inside those apps.

## Install

On Arch Linux or an Arch based distribution, clone the repository and build the
package:

```sh
git clone https://github.com/actions-bot-builder/dotfiles.git
cd dotfiles/commonui-sdk
makepkg -si
```

The PKGBUILD fetches the immutable `commonui-sdk-v<version>` source tag. It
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
