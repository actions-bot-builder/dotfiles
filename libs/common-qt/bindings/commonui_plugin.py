"""
The installed CommonQt style plugin: where to find it and how to load it.

Kept free of shiboken imports so the path diagnostics work before the bindings
are built. `commonui` re-exports these names for PySide6 apps.
"""

from __future__ import annotations

import os
from pathlib import Path
from typing import TYPE_CHECKING, cast

from PySide6.QtCore import QLibraryInfo
from PySide6.QtWidgets import QApplication, QProxyStyle

if TYPE_CHECKING:
    from PySide6.QtGui import QColor
    from PySide6.QtWidgets import QTableView, QWidget

    class ProxyStyle(QProxyStyle):
        """The plugin's QStyle as shiboken exposes it to Python.

        Its Q_INVOKABLE methods arrive as per-instance MetaFunctions, which a
        plain QProxyStyle annotation cannot see.
        """

        def refreshTheme(self) -> None: ...
        def applyThemeToApplication(self) -> None: ...
        def applyThemeConfigJson(self, json: str) -> bool: ...
        def color(self, token: str) -> QColor: ...
        def expandQss(self, qss: str) -> str: ...
        def setTextStyle(self, widget: QWidget, preset: str) -> None: ...
        def setInstanceColors(
            self, widget: QWidget, fill: QColor, border: QColor = ..., ink: QColor = ...
        ) -> None: ...
        def applyTableStyle(self, view: QTableView, fontPointSize: float = ...) -> None: ...
        def scalePx(self, pixels: int) -> int: ...

STYLE_KEY = "commonui"
# An explicit plugin root from a build tree or a system package.
PLUGIN_ROOT_ENV = "COMMONUI_STYLE_PLUGIN_ROOT"
# Kept for the per-user install used before the package had a CMake prefix.
DEFAULT_PLUGIN_ROOT = Path(".local/lib/qt6/plugins")


def _plugin_roots() -> list[Path]:
    """Where a package, a CMake prefix, or Qt itself may have put the style."""
    override = os.environ.get(PLUGIN_ROOT_ENV)
    if override:
        return [Path(override)]
    package_root = Path(__file__).resolve().parent / "qt6" / "plugins"
    qt_root = Path(QLibraryInfo.path(QLibraryInfo.LibraryPath.PluginsPath))
    return [package_root, qt_root, Path.home() / DEFAULT_PLUGIN_ROOT]


class StyleUnavailable(RuntimeError):
    """The `commonui` plugin could not be created from QStyleFactory."""


def prepare_plugin_path() -> None:
    """Adds the package, prefix, or per-user plugin root to QT_PLUGIN_PATH.

    Must run before the QApplication is constructed: Qt builds and caches its
    library paths during application startup, so a path set afterwards is never
    searched. The first root that actually contains the style wins.
    """
    root = next(
        (candidate for candidate in _plugin_roots()
         if (candidate / "styles" / "qcommonuistyle.so").is_file()),
        None,
    )
    if root is None:
        return
    current = os.environ.get("QT_PLUGIN_PATH", "")
    entries = [entry for entry in current.split(os.pathsep) if entry]
    if str(root) in entries:
        return
    # Appended, not prepended: an explicit QT_PLUGIN_PATH (a build tree, or the
    # selftest's --plugin-dir) keeps priority over the installed copy.
    os.environ["QT_PLUGIN_PATH"] = os.pathsep.join([*entries, str(root)])


def install(app: QApplication) -> ProxyStyle:
    """Selects the shared style and returns it.

    The caller keeps ownership of the application name: a shared helper that
    renamed the app would change every QStandardPaths lookup and notification
    channel of its host.

    Raises StyleUnavailable with the directory Qt searched, because the usual
    cause is a plugin that was never installed or a session that has not picked
    up QT_PLUGIN_PATH yet. When the plugin sits in the default per-user root,
    that root is added to the search path first, so a just-installed plugin is
    usable in the current shell.
    """
    selected = app.setStyle(STYLE_KEY)
    if selected is None or selected.objectName() != STYLE_KEY:
        searched = os.environ.get("QT_PLUGIN_PATH", "<unset>")
        raise StyleUnavailable(
            f"Qt could not load the '{STYLE_KEY}' style plugin.\n"
            f"QT_PLUGIN_PATH: {searched}\n"
            "Install the commonui package (or its qcommonuistyle plugin), then "
            "start a new login session or export QT_PLUGIN_PATH for this shell."
        )
    style = cast("ProxyStyle", selected)
    style.applyThemeToApplication()
    return style
