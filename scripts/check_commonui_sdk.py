"""Probe the SDK in a disposable process before replacing live Plasma packages."""

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path


SDK_MODULES = ("CommonUi", "CommonUi/ThemeBridge", "CommonUi/Helpers", "Watchers/Native")


def _validate_version(version: str) -> None:
    if not re.fullmatch(
        r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)", version
    ):
        raise ValueError("invalid CommonUI SDK requirement")


def _verify_module_paths(engine, root: Path, *, strict: bool) -> None:
    import_paths = engine.importPathList()
    shadowed: list[Path] = []
    missing: list[str] = []
    for module in SDK_MODULES:
        expected = root / module / "qmldir"
        if not expected.is_file():
            raise ValueError(f"missing SDK module {module} under {root}")
        if not strict:
            continue
        expected_found = False
        for directory in import_paths:
            if not directory.startswith("/"):
                continue
            candidate = Path(directory) / module / "qmldir"
            if candidate.is_file():
                if candidate.resolve() == expected.resolve():
                    expected_found = True
                    break
                shadowed.append(candidate)
        if not expected_found:
            missing.append(module)
    if shadowed or missing:
        details = []
        if shadowed:
            directories = sorted({str(path.parent) for path in shadowed})
            details.append(
                "earlier QML import paths shadow the installed SDK: "
                + ", ".join(directories)
            )
        if missing:
            details.append(
                "installed SDK modules are missing from the active QML import path: "
                + ", ".join(missing)
            )
        details.append(
            "move the conflicting module directories out of earlier QML import paths "
            "or put the SDK path first, then retry; this check changed no files"
        )
        raise ValueError("; ".join(details))


def probe(version: str, root: Path, *, strict_import_path: bool = True) -> None:
    _validate_version(version)
    root = Path(root)
    os.environ["QT_QPA_PLATFORM"] = "offscreen"
    from PySide6.QtCore import QUrl
    from PySide6.QtGui import QGuiApplication
    from PySide6.QtQml import QQmlComponent, QQmlEngine

    app = QGuiApplication.instance() or QGuiApplication([])
    engine = QQmlEngine()
    _verify_module_paths(engine, root, strict=strict_import_path)
    if not strict_import_path:
        engine.setImportPathList([str(root), *engine.importPathList()])

    component = QQmlComponent(engine)
    component.setData(b"""import QtQuick
import CommonUi 1.0 as UI
import CommonUi.Helpers 1.0 as Helpers
import CommonUi.ThemeBridge 1.0 as Bridge
import Watchers.Native 1.0 as Native
Item {
    visible: false
    property url icon: UI.Theme.iconUrl("memory.svg")
    property color accent: UI.Theme.accent
    property string helperResult: Helpers.Utilities.formatBytes(1024)
    property string textResult: Native.NativeTextUtils.caseFold("SDK")
    Native.NativeJsonStore { id: store }
    Native.NativeMediaHub { id: mediaHub }
    Native.NativeMediaPreview { id: mediaPreview; width: 16; height: 9; hub: mediaHub }
    property int mediaHubCount: mediaHub.count
    property bool mediaPreviewReady: typeof mediaPreview.hasImage === "boolean"
}""", QUrl())
    obj = component.create() if component.isReady() else None
    if obj is None:
        raise ValueError(
            "SDK import failed. Reinstall commonui-sdk or check the host Qt and "
            "PySide versions. " + component.errorString()
        )
    if not Path(obj.property("icon").toLocalFile()).is_file():
        raise ValueError("CommonUi theme icon is missing")
    if obj.property("helperResult") != "1.0 KB" or obj.property("textResult") != "sdk":
        raise ValueError("CommonUi helper or Watchers.Native service probe failed")
    if obj.property("mediaHubCount") < 0:
        raise ValueError("Watchers.Native media hub probe failed")
    if not obj.property("mediaPreviewReady"):
        raise ValueError("Watchers.Native media preview probe failed")
    del obj, component, engine, app


def check(version: str) -> None:
    _validate_version(version)
    if subprocess.run(["pacman", "-T", f"commonui-sdk>={version}"],
                      stdout=subprocess.DEVNULL).returncode:
        raise ValueError(f"install commonui-sdk >= {version} before updating Plasma widgets")

    probe(version, Path("/usr/lib/qt6/qml"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("version")
    parser.add_argument("--qml-root", type=Path)
    parser.add_argument("--skip-package-check", action="store_true")
    arguments = parser.parse_args()
    try:
        if arguments.skip_package_check:
            if arguments.qml_root is None:
                parser.error("--skip-package-check requires --qml-root")
            probe(arguments.version, arguments.qml_root, strict_import_path=False)
        elif arguments.qml_root is None:
            check(arguments.version)
        else:
            _validate_version(arguments.version)
            if subprocess.run(["pacman", "-T", f"commonui-sdk>={arguments.version}"],
                               stdout=subprocess.DEVNULL).returncode:
                raise ValueError(f"install commonui-sdk >= {arguments.version} before updating Plasma widgets")
            probe(arguments.version, arguments.qml_root)
    except (ValueError, ImportError, OSError, RuntimeError) as exc:
        sys.exit(str(exc))
