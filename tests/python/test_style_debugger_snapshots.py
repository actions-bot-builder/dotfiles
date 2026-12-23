"""Pixel snapshots of every PySide6 gallery tab.

Each tab is photographed at one full-size canvas and compared with the same
reference files the C++ debugger uses from this app tree.
The two galleries are meant to be one showcase rendered twice through the same
style, so a tab that drifts in either implementation fails here.
"""

import os
from pathlib import Path

import pytest

if not os.environ.get("DOTFILES_TEST_STYLE_DEBUGGER_PY"):
    pytest.skip("run make -C style-debugger-py test-snapshots to build the gallery", allow_module_level=True)

from PySide6.QtCore import QLocale, QSize, QStandardPaths, Qt
from PySide6.QtGui import QFont, QFontDatabase, QIcon, QImage
from PySide6.QtTest import QTest
from PySide6.QtWidgets import QAbstractScrollArea, QApplication, QPlainTextEdit

import commonui
from commonui_widgets import ThemeTools
from main import GalleryWindow

# The canvas mirrors style-debugger/tests/gallery_snapshot_test.cpp: wide
# and tall enough that no tab has to scroll at the default scale.
CANVAS = QSize(1200, 1000)
# A small antialiasing allowance for the cross-language comparison. Anything
# beyond 1% of the tab is a real parity failure.
CHANNEL_TOLERANCE = 12
PIXEL_BUDGET_PERCENT = 1

APP_ROOT = Path(__file__).resolve().parents[2]
SNAPSHOT_DIR_OVERRIDE = os.environ.get("STYLE_DEBUGGER_SNAPSHOT_DIR")
SNAPSHOT_DIR = Path(SNAPSHOT_DIR_OVERRIDE) if SNAPSHOT_DIR_OVERRIDE else next(
    (
        path
        for path in (APP_ROOT / "tests" / "snapshots" / "style-debugger",)
        if path.is_dir()
    ),
    APP_ROOT / "tests" / "snapshots" / "style-debugger",
)
SNAPSHOT_FONT_DIR = next(
    (
        path
        for path in (APP_ROOT / "libs" / "common-qt" / "tests" / "snapshots" / "fonts",)
        if path.is_dir()
    ),
    APP_ROOT / "libs" / "common-qt" / "tests" / "snapshots" / "fonts",
)

# Each GalleryWindow builder delegates to a module matching the C++ tab.
TABS = (
    ("standard-widgets", "_standard_widgets_tab"),
    ("views-delegates", "_views_tab"),
    ("common-components", "_common_components_tab"),
    ("ratings-meters", "_ratings_tab"),
    ("dialogs-toasts", "_dialogs_tab"),
    ("theme-contrast", "_theme_tab"),
    ("editor-syntax", "_editors_tab"),
)


def build_app():
    QLocale.setDefault(QLocale.c())
    commonui.prepare_plugin_path()
    app = QApplication.instance() or QApplication([])

    font_family = "Atkinson Hyperlegible Next"
    for weight in ("Regular", "Bold"):
        font_path = SNAPSHOT_FONT_DIR / f"AtkinsonHyperlegibleNext-{weight}.ttf"
        font_id = QFontDatabase.addApplicationFont(str(font_path))
        assert font_family in QFontDatabase.applicationFontFamilies(font_id), font_path

    # Offscreen Qt may expose only resource icons without a platform theme.
    QIcon.setThemeSearchPaths(QStandardPaths.locateAll(
        QStandardPaths.StandardLocation.GenericDataLocation,
        "icons",
        QStandardPaths.LocateOption.LocateDirectory,
    ))
    QIcon.setThemeName("breeze")
    style = commonui.install(app)
    # The references belong to the checkout, not to this machine's theme: both
    # galleries are photographed in the library's default theme at scale 1.
    config = ThemeTools.defaultThemeConfig()
    assert style.applyThemeConfigJson(ThemeTools.themeConfigJson(config))
    commonui.set_ui_scale(app, 1.0)
    style.applyThemeToApplication()
    # Subpixel antialiasing is a display preference; the C++ gallery resolves it
    # differently on the same machine, and a comparison between them needs one
    # text rasterizer.
    font = app.font()
    font.setFamily(font_family)
    font.setStyleStrategy(
        QFont.StyleStrategy(QFont.StyleStrategy.PreferAntialias | QFont.StyleStrategy.NoSubpixelAntialias)
    )
    app.setFont(font)
    app.processEvents()
    return app


def capture(page, app):
    page.resize(CANVAS)
    page.show()
    assert QTest.qWaitForWindowExposed(page), "the tab page never appeared"
    app.processEvents()
    if isinstance(page, QAbstractScrollArea):
        assert page.horizontalScrollBar().maximum() == 0, "the tab needs horizontal scrolling"
        assert page.verticalScrollBar().maximum() == 0, "the tab needs vertical scrolling"
    # The first field of a fresh page takes focus on show and blinks a caret in
    # and out of the capture; the gallery is about its widgets, not about which
    # one happens to be focused.
    page.setFocus(Qt.FocusReason.OtherFocusReason)
    app.processEvents()
    return page.grab().toImage().convertToFormat(QImage.Format.Format_ARGB32_Premultiplied)


def differing_pixels(actual: QImage, expected: QImage) -> int:
    differing = 0
    for y in range(actual.height()):
        row_actual = actual.scanLine(y)
        row_expected = expected.scanLine(y)
        if bytes(row_actual) == bytes(row_expected):
            continue
        actual_pixels = memoryview(row_actual).cast("I")
        expected_pixels = memoryview(row_expected).cast("I")
        for x in range(actual.width()):
            lhs = actual_pixels[x]
            rhs = expected_pixels[x]
            channel = max(
                abs(((lhs >> 16) & 0xFF) - ((rhs >> 16) & 0xFF)),
                abs(((lhs >> 8) & 0xFF) - ((rhs >> 8) & 0xFF)),
                abs((lhs & 0xFF) - (rhs & 0xFF)),
            )
            if channel > CHANNEL_TOLERANCE:
                differing += 1
    return differing


def save_artifacts(name: str, actual: QImage, expected: QImage | None = None) -> Path:
    output = Path.cwd() / f"style-gallery-snapshot-{name}"
    output.mkdir(exist_ok=True)
    actual.save(str(output / f"{name}.actual.png"))
    if expected is not None and not expected.isNull():
        expected.save(str(output / f"{name}.expected.png"))
    if expected is not None and not expected.isNull() and actual.size() == expected.size():
        diff = QImage(actual.size(), QImage.Format.Format_RGB32)
        for y in range(actual.height()):
            for x in range(actual.width()):
                lhs = actual.pixel(x, y)
                rhs = expected.pixel(x, y)
                channel = max(
                    abs(((lhs >> 16) & 0xFF) - ((rhs >> 16) & 0xFF)),
                    abs(((lhs >> 8) & 0xFF) - ((rhs >> 8) & 0xFF)),
                    abs((lhs & 0xFF) - (rhs & 0xFF)),
                )
                diff.setPixel(x, y, 0xFFFF00FF if channel > CHANNEL_TOLERANCE else 0xFF000000)
        diff.save(str(output / f"{name}.diff.png"))
    return output


def test_each_gallery_tab_matches_its_reference():
    app = build_app()
    window = GalleryWindow()
    # Every tab is compared even after one drifts: a single run should report
    # the whole parity gap, not just its first tab.
    failures = []

    for name, builder in TABS:
        page = getattr(window, builder)()
        if name == "editor-syntax":
            editor = page.findChild(QPlainTextEdit)
            assert editor is not None
            editor_font = QFont("DejaVu Sans Mono")
            editor_font.setPointSize(13)
            editor_font.setStyleStrategy(
                QFont.StyleStrategy(QFont.StyleStrategy.PreferAntialias | QFont.StyleStrategy.NoSubpixelAntialias)
            )
            editor.setFont(editor_font)
        actual = capture(page, app)
        page.deleteLater()
        reference = SNAPSHOT_DIR / f"{name}.png"
        expected = QImage(str(reference))

        if expected.isNull():
            failures.append(f"{reference}: no reference image. Actual: {save_artifacts(name, actual)}")
            continue
        expected = expected.convertToFormat(actual.format())
        if actual.size() != expected.size():
            failures.append(
                f"{reference}: expected {expected.width()}x{expected.height()}, "
                f"rendered {actual.width()}x{actual.height()}. "
                f"Artifacts: {save_artifacts(name, actual, expected)}"
            )
            continue

        differing = differing_pixels(actual, expected)
        pixels = actual.width() * actual.height()
        budget = pixels * PIXEL_BUDGET_PERCENT // 100
        if differing > budget:
            failures.append(
                f"{reference} differs in {differing} of {pixels} pixels "
                f"(budget {budget}). Artifacts: {save_artifacts(name, actual, expected)}"
            )

    assert not failures, "\n".join(failures)
