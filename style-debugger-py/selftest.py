"""Render the commonui style through the Qt plugin in an offscreen process."""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def _preparse(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--plugin-dir",
        help="Directory holding qcommonuistyle.so (its parent becomes QT_PLUGIN_PATH).",
    )
    parser.add_argument("--verbose", action="store_true", help="Print every check's values.")
    return parser.parse_args(argv)


ARGS = _preparse(sys.argv[1:])
if ARGS.plugin_dir:
    styles = Path(ARGS.plugin_dir).resolve()
    os.environ["QT_PLUGIN_PATH"] = str(styles.parent)
os.environ.update(
    QT_QPA_PLATFORM="offscreen",
    QT_SCALE_FACTOR="1",
    QT_SCREEN_SCALE_FACTORS="",
    QT_FONT_DPI="96",
    QT_STYLE_OVERRIDE="",
    QT_QPA_PLATFORMTHEME="",
)

sys.path.insert(0, str(Path(__file__).resolve().parent))
import commonui  # noqa: E402

# Qt caches its plugin paths at startup, so the per-user install has to be
# added before the QApplication below.
commonui.prepare_plugin_path()

from PySide6.QtCore import QPoint, QSize, Qt  # noqa: E402
from PySide6.QtGui import QColor, QIcon, QPainter, QPalette, QPen, QPixmap  # noqa: E402
from PySide6.QtTest import QTest  # noqa: E402
from PySide6.QtWidgets import (  # noqa: E402
    QApplication,
    QCheckBox,
    QComboBox,
    QCompleter,
    QLabel,
    QLineEdit,
    QListWidget,
    QMenu,
    QPushButton,
    QStyle,
    QStyleFactory,
    QStyleOptionFrame,
    QTableWidget,
    QWidget,
)

checks: list[tuple[str, str | None]] = []


def check(name: str, problem: str | None = None) -> None:
    checks.append((name, problem))


def pixel(image, x: int, y: int):
    return image.pixelColor(int(x), int(y))


def token(colours: dict[str, str], name: str) -> QColor:
    """A theme.json colour, or an invalid colour when the token is not set."""
    value = colours.get(name)
    return QColor(value) if value else QColor()


def ink_pixels(image, target: QColor, tolerance: int = 60) -> int:
    """Pixels close enough to `target` to be that ink rather than a blend."""
    count = 0
    for y in range(image.height()):
        for x in range(image.width()):
            colour = pixel(image, x, y)
            if (
                abs(colour.red() - target.red()) <= tolerance
                and abs(colour.green() - target.green()) <= tolerance
                and abs(colour.blue() - target.blue()) <= tolerance
            ):
                count += 1
    return count


def host_window(app: QApplication) -> QWidget:
    host = QWidget()
    host.resize(360, 220)
    host.show()
    app.processEvents()
    return host


def main() -> int:
    with TemporaryDirectory() as config_home:
        os.environ["XDG_CONFIG_HOME"] = config_home
        path = commonui.theme_path()
        path.parent.mkdir(parents=True)
        path.write_bytes(Path(__file__).with_name("selftest_theme.json").read_bytes())
        return check_style()


def check_style() -> int:
    app = QApplication([])
    try:
        style = commonui.install(app)
    except commonui.StyleUnavailable as exc:
        sys.stderr.write(f"{exc}\n")
        return 1
    config = commonui.theme_config()
    colours = {name: value for name, value in config["colors"].items()}
    palette = app.palette()

    if "commonui" not in QStyleFactory.keys():
        check("plugin registers 'commonui'", "not listed by QStyleFactory")
        return report()
    check("plugin registers 'commonui'")
    check(
        "style instance",
        None if style.objectName() == "commonui" else f"objectName is {style.objectName()!r}",
    )

    expected_window = colours.get("window")
    if expected_window:
        painted = palette.color(QPalette.ColorRole.Window).name()
        check(
            "palette follows theme.json",
            None if painted == expected_window else f"{painted} != {expected_window}",
        )
    else:
        check("palette follows theme.json", "theme.json has no @window token")

    host = host_window(app)
    surface = palette.color(QPalette.ColorRole.Base)
    # The focus underline uses ColorRole::Accent; QPalette::Highlight carries the
    # selection colour, which is what an unfocused button is filled with.
    accent = token(colours, "accent")

    edit = QLineEdit("probe", host)
    edit.clearFocus()
    app.processEvents()
    image = edit.grab().toImage()
    top = pixel(image, image.width() // 2, 0)
    left = pixel(image, 0, image.height() // 2)
    right = pixel(image, image.width() - 1, image.height() // 2)
    bottom = pixel(image, image.width() // 2, image.height() - 1)
    problem = None
    # The field's own fill is the style's to choose (ColorRole::InputSurface),
    # so what this asserts is the shape: one flat fill on all three edges, a
    # fill that is not the panel behind it, and a rule along the bottom. A
    # fallback to QCommonStyle fails on the frame without naming a colour.
    if top != left or top != right:
        problem = f"edges {top.name()}/{left.name()}/{right.name()} are not one fill"
    elif top == surface:
        problem = "the field does not stand out from the panel behind it"
    elif bottom == top:
        problem = "no bottom underline at rest"
    check("line edit is borderless with a rest underline", problem)

    # An offscreen window never becomes active, so no widget can hold focus.
    # Paint the panel with State_HasFocus set instead: that is the same code
    # path a focused editor takes, only the focus delivery is skipped.
    option = QStyleOptionFrame()
    option.initFrom(edit)
    option.rect = edit.rect()
    option.state |= QStyle.StateFlag.State_HasFocus
    focused_pixmap = QPixmap(edit.size())
    focused_pixmap.fill(Qt.GlobalColor.transparent)
    painter = QPainter(focused_pixmap)
    style.drawPrimitive(QStyle.PrimitiveElement.PE_PanelLineEdit, option, painter, edit)
    painter.end()
    focused = focused_pixmap.toImage()
    first = pixel(focused, focused.width() // 2, focused.height() - 1)
    second = pixel(focused, focused.width() // 2, focused.height() - 2)
    check(
        "focused editor shows the 2 px accent underline",
        None
        if second == accent and first != pixel(focused, focused.width() // 2, focused.height() - 4)
        else f"{first.name()}/{second.name()} != {accent.name()}",
    )

    # The error ink is a style mapping (ColorRole::ErrorText), so this checks the
    # painted change: a different underline plus a tinted fill, reverted when the
    # state is cleared.
    tone_edit = QLineEdit("/missing", host)
    tone_edit.clearFocus()
    app.processEvents()
    rest_underline = pixel(
        tone_edit.grab().toImage(), tone_edit.width() // 2, tone_edit.height() - 1
    )
    commonui.validation(tone_edit)
    app.processEvents()
    tone = tone_edit.grab().toImage()
    error_underline = pixel(tone, tone.width() // 2, tone.height() - 1)
    error_fill = pixel(tone, tone.width() - 12, tone.height() // 2)
    commonui.validation(tone_edit, False)
    app.processEvents()
    cleared = pixel(
        tone_edit.grab().toImage(), tone_edit.width() // 2, tone_edit.height() - 1
    )
    problem = None
    if error_underline == rest_underline:
        problem = "the underline did not change"
    elif error_fill == surface:
        problem = "the fill was not tinted"
    elif cleared != rest_underline:
        problem = f"clearing the state left {cleared.name()}"
    check("validation=error tints the editor and its underline", problem)

    def fill_of(button: QWidget):
        shot = button.grab().toImage()
        return pixel(shot, 6, shot.height() // 2)

    plain = QPushButton("plain", host)
    app.processEvents()
    check(
        "plain button uses the selection fill",
        None if fill_of(plain) == palette.color(QPalette.ColorRole.Button) else f"{fill_of(plain).name()}",
    )

    for name, role in (("primary", "accent"), ("danger", "danger"), ("success", "success")):
        button = QPushButton(name, host)
        commonui.variant(button, name)
        app.processEvents()
        expected = token(colours, role)
        painted = fill_of(button)
        check(
            f'variant="{name}" paints @{role}',
            None if painted == expected else f"{painted.name()} != {expected.name()}",
        )

    dense = QPushButton("dense", host)
    commonui.small_button(dense)
    app.processEvents()
    expected_height = config["control_height_px"]
    check(
        "smallButton uses the dense height",
        None
        if dense.sizeHint().height() == expected_height
        else f"{dense.sizeHint().height()} != {expected_height}",
    )
    check(
        "regular controls are taller than dense ones",
        None
        if plain.sizeHint().height() > expected_height
        else f"{plain.sizeHint().height()} <= {expected_height}",
    )

    segments = []
    for position in (commonui.SegmentPosition.First, commonui.SegmentPosition.Middle):
        segment = QPushButton(position.name.lower(), host)
        segment.setCheckable(True)
        segment.setChecked(True)
        commonui.segment(segment, position)
        segments.append(segment)
    app.processEvents()
    first_shot = segments[0].grab().toImage()
    middle_shot = segments[1].grab().toImage()
    corner = pixel(first_shot, 0, 0)
    middle_corner = pixel(middle_shot, 0, 0)
    check(
        "segmentPosition rounds only the row's ends",
        None
        if corner != pixel(first_shot, first_shot.width() // 2, 0)
        and middle_corner == pixel(middle_shot, middle_shot.width() // 2, 0)
        else "corner pixels do not follow segmentPosition",
    )

    box = QCheckBox("probe", host)
    unchecked = box.grab().toImage()
    box.setChecked(True)
    app.processEvents()
    checked = box.grab().toImage()
    check(
        "checked indicator paints a check mark",
        None if unchecked != checked else "checked and unchecked render identically",
    )

    label = QLabel("Hint", host)
    commonui.variant(label, "hint")
    app.processEvents()
    default_label = QLabel("Hint", host)
    app.processEvents()
    check(
        'variant="hint" re-inks a label',
        None
        if label.palette().color(QPalette.ColorRole.WindowText)
        != default_label.palette().color(QPalette.ColorRole.WindowText)
        else "hint label kept the body ink",
    )

    # QPushButton paints the whole control through one style element; a panel
    # without the label leaves every button blank.
    body_ink = palette.color(QPalette.ColorRole.WindowText)
    check(
        "button paints its label",
        None if ink_pixels(plain.grab().toImage(), body_ink) > 40 else "no label pixels",
    )

    glyph = QPixmap(16, 16)
    glyph.fill(Qt.GlobalColor.transparent)
    glyph_painter = QPainter(glyph)
    glyph_painter.setPen(QPen(QColor("#ff00ff"), 3))
    glyph_painter.drawLine(2, 2, 13, 13)
    glyph_painter.end()
    icon_button = QPushButton(host)
    icon_button.setIcon(QIcon(glyph))
    icon_button.setIconSize(QSize(16, 16))
    app.processEvents()
    check(
        "button paints its icon",
        None
        if ink_pixels(icon_button.grab().toImage(), body_ink) > 15
        else "no icon pixels",
    )

    combo = QComboBox(host)
    combo.addItems(["First choice", "Second"])
    app.processEvents()
    check(
        "combo box paints its current text",
        None if ink_pixels(combo.grab().toImage(), body_ink) > 40 else "no label pixels",
    )

    # A compact editor is the dense height, so it lines up with the dense
    # buttons beside it (the path editor's add row).
    regular_edit = QLineEdit("regular", host)
    compact_edit = QLineEdit("dense", host)
    commonui.variant(compact_edit, "compact")
    app.processEvents()
    expected_dense = dense.sizeHint().height()
    check(
        'variant="compact" editors take the dense height',
        None
        if compact_edit.sizeHint().height() == expected_dense
        else f"{compact_edit.sizeHint().height()} != {expected_dense}",
    )
    check(
        "dense editors are shorter than regular ones",
        None
        if compact_edit.sizeHint().height() < regular_edit.sizeHint().height()
        else "a compact field is not shorter than a regular one",
    )

    menu = QMenu()
    first_action = menu.addAction("Rename")
    menu.addAction("Remove")
    separator = menu.addSeparator()
    menu.addAction("Duplicate playlist and associated files")
    menu.popup(QPoint(20, 20))
    app.processEvents()
    shot = menu.grab().toImage()
    menu_edge = pixel(shot, 4, shot.height() // 2)
    check(
        "menu panel is painted by the style",
        None if menu_edge == surface else f"{menu_edge.name()} != {surface.name()}",
    )

    check(
        "menu uses a more compact font than the editor",
        None
        if menu.fontMetrics().height() < edit.fontMetrics().height()
        else f"menu {menu.fontMetrics().height()}px vs editor {edit.fontMetrics().height()}px",
    )

    rule = menu.actionGeometry(separator)
    border = token(colours, "border")
    rows = 0
    for y in range(rule.top(), rule.bottom() + 1):
        if pixel(shot, rule.center().x(), y) == border:
            rows += 1
    check(
        "menu separator is a one-pixel hairline",
        None if rows == 1 and rule.height() <= 9 else f"{rows} rows in {rule.height()}px",
    )

    menu.setActiveAction(first_action)
    app.processEvents()
    hovered = menu.grab().toImage()
    item = menu.actionGeometry(first_action)
    selected_fill = token(colours, "selection")
    # The longer label on the last action leaves clear space on this row.
    probe_x, probe_y = item.right() - 5, item.center().y()
    before = pixel(shot, probe_x, probe_y)
    after = pixel(hovered, probe_x, probe_y)
    check(
        "menu highlights the active entry",
        None
        if before != selected_fill and after == selected_fill
        else f"{before.name()} → {after.name()}, expected {selected_fill.name()} on activation",
    )
    menu.close()

    completion_input = QLineEdit(host)
    completion_input.setGeometry(30, 30, 220, 30)
    completion_input.show()
    completer = QCompleter(["First", "Second"], completion_input)
    completion_input.setCompleter(completer)
    completer.complete()
    app.processEvents()
    popup = completer.popup()
    shot = popup.grab().toImage()
    center = shot.width() // 2
    check(
        "completion popup paints a two-pixel outline",
        None
        if pixel(shot, center, 0) == pixel(shot, center, 1) == border
        and pixel(shot, center, 2) != border
        else "completion frame has the wrong outline",
    )
    viewport = popup.viewport()
    row = popup.visualRect(popup.model().index(1, 0))
    probe = QPoint(row.right() - 12, row.center().y())
    selected = popup.selectionModel().selectedIndexes()
    before = viewport.grab().toImage().pixelColor(probe)
    QTest.mouseMove(viewport, probe)
    app.processEvents()
    after = viewport.grab().toImage().pixelColor(probe)
    check(
        "completion row highlights without changing selection",
        None
        if after != before and popup.selectionModel().selectedIndexes() == selected
        else "hover failed to repaint the row independently of selection",
    )
    popup.hide()
    completion_input.hide()

    scroller = QListWidget()
    for index in range(300):
        scroller.addItem(f"row {index}")
    scroller.resize(240, 120)
    scroller.show()
    QTest.mouseMove(scroller.viewport(), QPoint(20, 20))
    app.processEvents()
    bar = scroller.verticalScrollBar()
    bar_shot = bar.grab().toImage()
    rail = style.color("scrollbar-track")
    check(
        "scroll bar is an 8 px rail with a 6 px handle",
        None
        if bar.width() == 8
        and pixel(bar_shot, 4, 6) == border
        and pixel(bar_shot, 0, 6) == rail
        and pixel(bar_shot, 7, 6) == rail
        else f"width {bar.width()}, {pixel(bar_shot, 0, 6).name()}/{pixel(bar_shot, 4, 6).name()}/{pixel(bar_shot, 7, 6).name()}",
    )

    panel = scroller.grab().toImage()
    check(
        "list panel rounds its corners",
        None
        if pixel(panel, panel.width() // 2, 0) != surface
        and pixel(panel, panel.width() // 2, 8) == surface
        and pixel(panel, 0, 0) != surface
        and pixel(panel, panel.width() - 1, panel.height() - 1) != surface
        else "corner pixels are square",
    )
    scroller.close()

    segment_row = []
    for text in ("Bookmarks", "Refresh"):
        segment_row.append(QPushButton(text, host))
    menu_button = QPushButton("Daemon actions", host)
    action_menu = QMenu(menu_button)
    action_menu.addAction("Force calendar sync")
    menu_button.setMenu(action_menu)
    segment_row.append(menu_button)
    for index, segment in enumerate(segment_row):
        position = (
            commonui.SegmentPosition.First
            if index == 0
            else (commonui.SegmentPosition.Last if index == 2 else commonui.SegmentPosition.Middle)
        )
        commonui.segment(segment, position)
    app.processEvents()
    # A stylesheet on one segment replaced the shared metrics, which is why the
    # menu button used to stand taller than its neighbours.
    heights = {segment.sizeHint().height() for segment in segment_row}
    check(
        "segments share one height, menu button included",
        None if len(heights) == 1 else f"heights {sorted(heights)}",
    )

    check_live_theme(app, style, dense)

    host.close()
    return report()


def check_live_theme(app: QApplication, style: QStyle, dense: QPushButton) -> None:
    if not hasattr(style, "applyTableStyle") or not hasattr(style, "refreshTheme"):
        check("Python style helpers are callable", "missing applyTableStyle or refreshTheme")
        return

    table = QTableWidget(1, 1)
    style.applyTableStyle(table, -1.0)
    previous_font = app.font()
    previous_scale = style.property("uiScale")
    previous_path = style.property("themeConfigPath")

    with TemporaryDirectory() as directory:
        path = Path(directory) / "theme.json"
        path.write_text(json.dumps({"table_row_height_px": 28}), encoding="utf-8")
        style.setProperty("themeConfigPath", str(path))
        initial_row_height = table.rowHeight(0)
        try:
            font = app.font()
            font.setFamily("monospace")
            app.setFont(font)
            path.write_text(
                json.dumps({
                    "base_font_px": 16,
                    "control_height_px": 32,
                    "table_row_height_px": 40,
                    "colors": {"window": "#263a42"},
                }),
                encoding="utf-8",
            )
            commonui.refresh_theme(app)
            check(
                "theme reload updates existing widgets and preserves the app font family",
                None
                if initial_row_height == 28
                and table.rowHeight(0) == 40
                and dense.sizeHint().height() == 32
                and app.font().pixelSize() == 16
                and app.font().family() == "monospace"
                and app.palette().color(QPalette.ColorRole.Window) == QColor("#263a42")
                else "palette, font, button height or table rows did not follow the new theme",
            )
            for scale in (0.75, 1.25, 1.5, 2.0, 1.0):
                commonui.set_ui_scale(app, scale)
                actual = (dense.sizeHint().height(), table.rowHeight(0))
                expected = (int(32 * scale), int(40 * scale))
                check(f"control and row heights at {scale:g}×",
                      None if actual == expected else f"{actual} != {expected}")
        finally:
            app.setFont(previous_font)
            style.setProperty("themeConfigPath", previous_path)
            commonui.set_ui_scale(app, previous_scale)


def report() -> int:
    failures = 0
    for name, problem in checks:
        if problem is None:
            print(f"[ok]   {name}")
        else:
            failures += 1
            print(f"[fail] {name}: {problem}")
    if failures:
        print(f"{failures} of {len(checks)} style checks failed", file=sys.stderr)
        return 1
    print(f"all {len(checks)} style checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
