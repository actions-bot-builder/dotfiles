"""
CommonQt Python helpers - shared by all PySide6 apps using the commonui style.

This module is installed alongside the shiboken bindings and provides the same
contract helpers that C++ apps use via CommonUi::variant(), setTextStyle(),
instanceColors(), etc.
"""

from __future__ import annotations

import json
import os
import sys
from pathlib import Path
from typing import TYPE_CHECKING, cast

from commonui_plugin import (
    DEFAULT_PLUGIN_ROOT,  # noqa: F401
    PLUGIN_ROOT_ENV,  # noqa: F401
    STYLE_KEY,  # noqa: F401
    StyleUnavailable,
    install,
    prepare_plugin_path,
)
from PySide6.QtCore import QObject
from PySide6.QtGui import QColor
from PySide6.QtWidgets import QAbstractScrollArea, QApplication, QFrame, QWidget

if TYPE_CHECKING:
    from commonui_plugin import ProxyStyle

# Re-export the shiboken module so consumers get one import. The generated
# Shiboken stub makes these wildcard exports visible to type checkers too.
from commonui_widgets import *

__version__ = "0.0.3"

VARIANT_PROPERTY = "variant"
SMALL_BUTTON_PROPERTY = "smallButton"
VALIDATION_PROPERTY = "commonUiValidation"
SEGMENT_POSITION_PROPERTY = "segmentPosition"
SEGMENT_TOGGLE_COLOR_PROPERTY = "segmentToggleColor"
INSTANCE_FILL_PROPERTY = "commonUiFill"
INSTANCE_BORDER_PROPERTY = "commonUiBorder"
INSTANCE_INK_PROPERTY = "commonUiInk"



# The names CommonUi::StyleVariant spells in the style contract, mapped to the
# bound enum values so callers pass the same name a C++ app would.
STYLE_VARIANTS = {
    "panel": StyleVariant.Panel,
    "divider": StyleVariant.Divider,
    "pane": StyleVariant.Pane,
    "card": StyleVariant.Card,
    "compact": StyleVariant.Compact,
    "flat": StyleVariant.Flat,
    "success": StyleVariant.Success,
    "danger": StyleVariant.Danger,
    "error": StyleVariant.Error,
    "primary": StyleVariant.Primary,
    "accent": StyleVariant.Accent,
    "muted": StyleVariant.Muted,
    "panelButton": StyleVariant.PanelButton,
    "gold": StyleVariant.Gold,
    "warning": StyleVariant.Warning,
    "darkGreen": StyleVariant.DarkGreen,
    "purple": StyleVariant.Purple,
    "blue": StyleVariant.Blue,
    "pill": StyleVariant.Pill,
    "colorPickerEmpty": StyleVariant.ColorPickerEmpty,
    "dashedAdd": StyleVariant.DashedAdd,
    "section": StyleVariant.Section,
    "header": StyleVariant.Header,
    "title": StyleVariant.Title,
    "titleLarge": StyleVariant.TitleLarge,
    "cardTitle": StyleVariant.CardTitle,
    "status": StyleVariant.Status,
    "statusSuccess": StyleVariant.StatusSuccess,
    "hint": StyleVariant.Hint,
    "empty": StyleVariant.Empty,
    "multiline": StyleVariant.Multiline,
    "multiline-muted": StyleVariant.MultilineMuted,
}


from commonui_tokens import METRIC_DEFAULTS


def repolish(widget: QWidget) -> None:
    """Re-applies the style after a contract property changed."""
    style = widget.style()
    if style is not None:
        style.unpolish(widget)
        style.polish(widget)
    widget.update()


def variant(widget: QWidget, name: str) -> None:
    """A button variant or a label role, e.g. 'primary' or 'hint'."""
    try:
        style_variant = STYLE_VARIANTS[name]
    except KeyError:
        raise ValueError(f"unknown style variant: {name!r}") from None
    ThemeTools.setStyleVariant(widget, style_variant)


def small_button(button: QWidget, dense: bool = True) -> None:
    """The dense control height shared by SmallButton and `compact` inputs."""
    button.setProperty(SMALL_BUTTON_PROPERTY, dense)
    repolish(button)


def validation(widget: QWidget, error: bool = True) -> None:
    """Mark an editor invalid, or clear its error tint and underline."""
    ThemeTools.setValidationError(widget, error)


def segment(
    button: QWidget,
    position: SegmentPosition,
    toggle_colour: str | None = None,
) -> None:
    """A segment shares its inner edges: only the row's ends are rounded."""
    button.setProperty(SEGMENT_POSITION_PROPERTY, int(position.value))
    if toggle_colour is not None:
        button.setProperty(SEGMENT_TOGGLE_COLOR_PROPERTY, toggle_colour)
    repolish(button)


def make_flat(widget: QWidget) -> None:
    """No fill and no border, so whatever is behind the widget shows through."""
    widget.setProperty(VARIANT_PROPERTY, "flat")
    if isinstance(widget, QAbstractScrollArea):
        widget.setFrameShape(QFrame.Shape.NoFrame)
        viewport = widget.viewport()
        if viewport is not None:
            viewport.setAutoFillBackground(False)
    repolish(widget)


def instance_colors(
    widget: QWidget,
    fill,
    border=None,
    ink=None,
) -> None:
    """Set per-widget data colours while leaving painting to the common style."""
    ThemeTools.setInstanceColors(
        widget,
        fill,
        border if border is not None else QColor(),
        ink if ink is not None else QColor(),
    )


def refresh_theme(app: QApplication) -> None:
    """Re-reads theme.json and repaints every window (Q_INVOKABLE on the style)."""
    style = app.style()
    if isinstance(style, QObject) and hasattr(style, "refreshTheme"):
        cast("ProxyStyle", style).refreshTheme()


def set_ui_scale(app: QApplication, scale: float) -> None:
    """Scales every metric of the style, then repaints."""
    style = app.style()
    if isinstance(style, QObject) and style.metaObject().indexOfProperty("uiScale") >= 0:
        style.setProperty("uiScale", float(scale))
    else:
        refresh_theme(app)


def theme_path() -> Path:
    """The file the style reads, matching CommonUi::themeConfigPath()."""
    config_home = os.environ.get("XDG_CONFIG_HOME") or str(Path.home() / ".config")
    return Path(config_home) / "commonui" / "theme.json"


def theme_config() -> dict:
    """The user's theme.json merged over the library defaults."""
    config = {"colors": {}, "score_colors": {}, **METRIC_DEFAULTS}
    try:
        stored = json.loads(theme_path().read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return config
    if isinstance(stored.get("colors"), dict):
        config["colors"] = {
            str(name): str(value) for name, value in stored["colors"].items()
        }
    if isinstance(stored.get("score_colors"), dict):
        parsed_scores = {}
        for name, value in stored["score_colors"].items():
            try:
                float(name)
            except (TypeError, ValueError):
                continue
            parsed_scores[str(name)] = str(value)
        config["score_colors"] = parsed_scores
    for key in METRIC_DEFAULTS:
        value = stored.get(key)
        if isinstance(value, int):
            config[key] = value
    return config


def themed_qss(qss: str) -> str:
    """Expand @role tokens in a stylesheet snippet using the current theme."""
    return ThemeTools.themedQss(qss)


def set_text_style(
    widget: QWidget,
    color_role: ColorRole = ColorRole.PrimaryText,
    font_scale: FontScale = FontScale.Inherit,
    bold: bool = False,
    monospace: bool = False,
) -> None:
    """The CommonUi::setTextStyle() contract, resolved by the style."""
    ThemeTools.applyTextStyle(widget, color_role, font_scale, bold, monospace)


def _application(argv: list[str]) -> QApplication:
    app = QApplication.instance()
    if app is None:
        return QApplication(argv)
    if not isinstance(app, QApplication):
        raise TypeError("A QCoreApplication exists, but it is not a QApplication")
    return app


def create_app(argv: list[str], application_name: str) -> QApplication:
    """Bootstrap a Qt application on the shared style.

    Must be called before any window exists: Qt caches its plugin paths during
    QApplication startup, so `prepare_plugin_path()` has to run first. The name
    is set here, not by `install()`, because each app owns its own identity.
    Main windows and custom dialogs receive the themed client titlebar.

    Exits with the install diagnostic when the plugin cannot be loaded, so an
    app's `main()` stays a plain sequence instead of repeating the try/except.
    """
    prepare_plugin_path()
    app = _application(argv)
    app.setApplicationName(application_name)
    app.setProperty("_commonUiThemedApplicationWindows", True)
    try:
        install(app)
    except StyleUnavailable as exc:
        sys.stderr.write(f"{exc}\n")
        raise SystemExit(1) from exc
    return app


def enable_window_chrome(window: QWidget) -> None:
    """Request a themed titlebar for a custom QWidget-based app window."""
    window.setProperty("_commonUiClientWindowChromeRequested", True)


def main(argv: list[str] | None = None) -> int:
    app = _application(argv if argv is not None else sys.argv)
    install(app)
    return 0


if __name__ == "__main__":  # pragma: no cover - manual probe
    raise SystemExit(main())
