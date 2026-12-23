"""Exercise the PySide6 gallery and its bound CommonQt components."""

import os
import re
from pathlib import Path

import pytest

if not os.environ.get("DOTFILES_TEST_STYLE_DEBUGGER_PY"):
    pytest.skip("run make -C style-debugger-py test-app-integration to build the gallery", allow_module_level=True)

from PySide6.QtCore import QDate, QTime, QTimer, Qt
from PySide6.QtGui import QColor
from PySide6.QtTest import QTest
from PySide6.QtWidgets import (
    QApplication,
    QDoubleSpinBox,
    QCalendarWidget,
    QDateEdit,
    QDateTimeEdit,
    QPlainTextEdit,
    QGroupBox,
    QLabel,
    QLineEdit,
    QListView,
    QListWidget,
    QPushButton,
    QTabWidget,
    QTableWidget,
    QTreeWidget,
    QSpinBox,
    QStyleOptionViewItem,
    QWidget,
)

import commonui
from commonui_widgets import (
    BaseCardDelegate as NativeBaseCardDelegate,
    InteractiveCardDelegate as NativeInteractiveCardDelegate,
    ColorRole,
    DesktopActions,
    ScoreBadge,
    ThemeTools,
    StandardListItemDelegate,
    SyntaxHighlighterAdapter,
    TagPopupBox,
    TextAutoSaveBuffer,
)
from main import BaseCardDelegate, GalleryWindow, InteractiveCardDelegate
from theme_editor import ThemeEditorWindow
from widget_inspector import WidgetInspectorDialog


def build_gallery():
    commonui.prepare_plugin_path()
    app = QApplication.instance() or QApplication([])
    commonui.install(app)
    window = GalleryWindow()
    window.show()
    app.processEvents()
    return app, window


def apply_theme_config(config, app):
    ThemeTools.applyThemeConfig(config)
    assert app.style().applyThemeConfigJson(ThemeTools.themeConfigJson(config))


def test_pyside_gallery_matches_the_cpp_debugger_features():
    app, window = build_gallery()
    tabs = window.findChild(QTabWidget)
    titles = [tabs.tabText(index).replace("&&", "&") for index in range(tabs.count())]
    assert titles == [
        "Standard Widgets",
        "Views & Delegates",
        "Components",
        "Dialogs & Toasts",
        "Score Badges & Meters",
        "Theme & Contrast",
        "Editor & Syntax",
    ]
    cpp_source = (
        Path(__file__).resolve().parents[2] / "style-debugger/src/mainwindow.cpp"
    ).read_text(encoding="utf-8")
    cpp_titles = [
        title.replace("&&", "&")
        for title in re.findall(
            r'm_mainTabs->addTab\([\s\S]*?QStringLiteral\("([^"]+)"\)\);',
            cpp_source,
        )
    ]
    assert titles == cpp_titles
    assert all("Panel Nesting" not in title for title in titles)

    standard = tabs.widget(titles.index("Standard Widgets"))
    group_titles = [group.title() for group in standard.findChildren(QGroupBox)]
    assert group_titles == [
        "QPushButton && SmallButton Variants",
        "QCheckBox && QRadioButton Controls",
        "QLineEdit && QComboBox Validation States",
        "Numeric, Sliders, Dials && Progress",
        "QDateTimeEdit && Calendar",
        "Typography, Badges && Checkable Groups",
        "Checkable Group Container",
        "Advanced Inputs && Buttons",
        "Text Display && Browsers",
    ]
    sample_date = QDate(2025, 11, 19)
    date_time = standard.findChild(QDateTimeEdit)
    assert date_time.date() == sample_date
    assert date_time.time() == QTime(15, 41)
    assert standard.findChild(QDateEdit).date() == sample_date
    assert standard.findChild(QCalendarWidget).selectedDate() == sample_date

    standard_labels = {label.text(): label for label in standard.findChildren(QLabel)}
    heading_qss = standard_labels["Heading 1 — 15px Bold Accent"].styleSheet()
    assert ThemeTools.themeColor(ColorRole.Accent).name() in heading_qss
    assert "15px" in heading_qss
    assert "bold" in heading_qss
    assert "@" not in heading_qss

    valid_input = next(
        edit for edit in standard.findChildren(QLineEdit) if edit.text().startswith("Valid input:")
    )
    assert (
        valid_input.palette().color(valid_input.foregroundRole()).name()
        == ThemeTools.themeColor(ColorRole.SuccessText).name()
    )

    for text, role in (
        (" SUCCESS ", ColorRole.Success),
        (" WARNING ", ColorRole.Warning),
        (" ERROR ", ColorRole.Error),
    ):
        badge_qss = standard_labels[text].styleSheet()
        assert ThemeTools.themeColor(role).name() in badge_qss
        assert "@" not in badge_qss

    views = tabs.widget(titles.index("Views & Delegates"))
    standard_list = views.findChild(QListView, "standardDelegateList")
    card_list = views.findChild(QListView, "interactiveCardList")
    base_list = views.findChild(QListView, "baseCardList")
    assert isinstance(standard_list.itemDelegate(), StandardListItemDelegate)
    assert isinstance(card_list.itemDelegate(), InteractiveCardDelegate)
    assert isinstance(base_list.itemDelegate(), BaseCardDelegate)
    assert isinstance(card_list.itemDelegate(), NativeInteractiveCardDelegate)
    assert isinstance(base_list.itemDelegate(), NativeBaseCardDelegate)
    assert views.findChild(QTableWidget, "editableStatusTable").rowCount() == 4
    search = views.findChild(QLineEdit, "viewsSearch")
    search.setDebounceInterval(20)
    QTest.keyClicks(search, "media library")
    QTest.qWait(60)
    filtered_model = standard_list.model()
    assert filtered_model.rowCount() == 1
    assert filtered_model.index(0, 0).data() == "Media library"
    search.clear()
    QTest.qWait(60)
    standard_list.setCurrentIndex(standard_list.model().index(0, 0))
    window._copy_selected_rows(standard_list, DesktopActions)
    assert app.clipboard().text() == "Media library"

    tabs.setCurrentIndex(titles.index("Views & Delegates"))
    app.processEvents()
    card_delegate = card_list.itemDelegate()
    first_card = card_list.model().index(0, 0)
    card_option = QStyleOptionViewItem()
    card_option.rect = card_list.visualRect(first_card)
    action_areas = card_delegate.actionAreas(card_option, first_card)
    assert [action.actionId for action in action_areas] == [
        card_delegate.PLAY,
        card_delegate.PIN,
        card_delegate.DELETE,
    ]
    clicked_actions = []
    card_delegate.actionClicked.connect(
        lambda index, action_id: clicked_actions.append((index.row(), action_id))
    )
    QTest.mouseClick(
        card_list.viewport(),
        Qt.MouseButton.LeftButton,
        Qt.KeyboardModifier.NoModifier,
        action_areas[0].rect.center(),
    )
    assert clicked_actions == [(0, card_delegate.PLAY)]

    tabs.setCurrentIndex(titles.index("Components"))
    components = tabs.currentWidget()
    search_edit = next(
        edit
        for edit in components.findChildren(QLineEdit)
        if edit.metaObject().className() == "CommonUi::SearchLineEdit"
    )
    search_list = search_edit.parentWidget().findChild(QListWidget)
    assert search_list is not None
    QTest.keyClicks(search_edit, "long")
    assert [
        search_list.item(row).text()
        for row in range(search_list.count())
        if not search_list.item(row).isHidden()
    ] == ["The Long Weekend"]
    auto_save = components.findChild(TextAutoSaveBuffer, "nativeAutoSaveBuffer")
    assert auto_save is not None
    auto_save.stage("gallery-test", "pending value")
    assert auto_save.hasPendingWrites()
    auto_save.flushNow()
    assert not auto_save.hasPendingWrites()

    tabs.setCurrentIndex(titles.index("Dialogs & Toasts"))
    error_toast_button = next(
        button
        for button in tabs.currentWidget().findChildren(QPushButton)
        if button.text() == "Error"
    )
    error_toast_button.click()
    assert window.findChildren(QWidget, "commonUiInAppToast")
    assert window._issue_log.totalCount() == 1
    window._open_tag_popup()
    assert window.findChildren(TagPopupBox)
    window._add_issue("Warning")
    assert window._issue_log.totalCount() == 2
    assert window._issue_button.isVisible()
    window._clear_issues()
    assert window._issue_log.isEmpty()
    assert not window._issue_button.isVisible()

    tabs.setCurrentIndex(titles.index("Theme & Contrast"))
    theme = tabs.currentWidget()
    theme_groups = [group.title() for group in theme.findChildren(QGroupBox)]
    assert theme_groups == [
        "Score Color Ramp && Contrast Interpolation (0.0 – 10.0)",
        "Tag Style Semantic Hashing && Dynamic Preview",
        "WCAG 2.1 Contrast Ratio Calculator",
    ]
    assert not any("ColorRole Palette Matrix" in title for title in theme_groups)
    assert not any("Palette (theme.json)" in title for title in theme_groups)
    sample = theme.findChild(QLabel, "wcagContrastSample")
    assert sample.height() >= 56
    assert sample.height() >= sample.fontMetrics().height() + 2 * sample.margin()
    assert sample.grab().toImage().pixelColor(12, sample.height() // 2) == QColor(46, 125, 50)

    aa_badge = next(
        label for label in theme.findChildren(QLabel) if label.text().strip() == "AA PASS"
    )
    aaa_badge = next(
        label for label in theme.findChildren(QLabel) if label.text().strip() == "AAA FAIL"
    )
    assert ThemeTools.themeColor(ColorRole.Success).name() in aa_badge.styleSheet()
    assert ThemeTools.themeColor(ColorRole.Error).name() in aaa_badge.styleSheet()
    assert "@" not in aa_badge.styleSheet()

    # The preview is the real ScoreBadge: its colours are data properties, not
    # a hand-written stylesheet.
    score = theme.findChild(ScoreBadge, "scoreColorPreview")
    assert score is not None
    assert score.score() == 7.5
    assert score.property("commonUiFill").name() == ThemeTools.scoreColor(7.5).name()
    assert score.property("commonUiInk").name() == ThemeTools.scoreInkColor(7.5).name()
    tag_input = theme.findChild(QLineEdit, "themeTagInput")
    tag_preview = theme.findChild(QLabel, "dynamicTagPreview")
    tag_input.setText("ANIME")
    tag_style = ThemeTools.tagStyle("ANIME")
    tag_qss = tag_preview.styleSheet()
    assert tag_style.bg.name() in tag_qss
    assert tag_style.border.name() in tag_qss
    assert tag_style.text.name() in tag_qss
    assert "@" not in tag_qss

    tabs.setCurrentIndex(titles.index("Editor & Syntax"))
    editor_page = tabs.currentWidget()
    editor = editor_page.findChild(QPlainTextEdit, "syntaxCodeEditor")
    assert editor is not None
    assert editor.lineNumbersVisible()
    assert editor_page.findChild(QLabel, "syntaxDocumentStats").text().startswith("Lines:")
    assert editor_page.findChild(SyntaxHighlighterAdapter)

    window._open_theme_editor()
    assert any(
        widget.windowTitle() == "Theme editor" and widget.isVisible()
        for widget in app.topLevelWidgets()
    )
    window._open_widget_inspector()
    assert any(
        widget.windowTitle() == "Component debug tree" and widget.isVisible()
        for widget in app.topLevelWidgets()
    )

    app.closeAllWindows()
    window.deleteLater()
    app.processEvents()


def test_theme_editor_previews_undoes_and_requires_save_confirmation():
    app = QApplication.instance() or QApplication([])
    commonui.install(app)
    defaults = ThemeTools.defaultThemeConfig()
    apply_theme_config(defaults, app)
    editor = ThemeEditorWindow()

    radius = editor.findChild(QSpinBox, "themeCornerRadius")
    save = editor.findChild(QPushButton, "themeSaveButton")
    assert radius is not None and save is not None
    assert app.style().objectName() == "commonui"
    assert not save.isEnabled()
    radius.setValue(9)
    assert ThemeTools.currentThemeConfig().cornerRadiusPx == 9
    assert "9px" in app.style().expandQss("border-radius: @radius;")
    assert app.style().objectName() == "commonui"
    assert save.isEnabled()

    editor._undo_stack.undo()
    assert ThemeTools.currentThemeConfig().cornerRadiusPx == defaults.cornerRadiusPx
    assert radius.value() == defaults.cornerRadiusPx
    assert f"{defaults.cornerRadiusPx}px" in app.style().expandQss("border-radius: @radius;")
    editor._undo_stack.redo()
    assert ThemeTools.currentThemeConfig().cornerRadiusPx == 9

    config_path = Path(ThemeTools.themeConfigPath())
    assert not config_path.exists()

    QTimer.singleShot(
        0,
        lambda: QApplication.activeModalWidget()
        .findChild(QPushButton, "themeDiffCancel")
        .click(),
    )
    editor.saveToFile()
    assert not config_path.exists()

    QTimer.singleShot(
        0,
        lambda: QApplication.activeModalWidget()
        .findChild(QPushButton, "themeDiffConfirm")
        .click(),
    )
    editor.saveToFile()
    assert ThemeTools.loadThemeConfig().cornerRadiusPx == 9
    apply_theme_config(defaults, app)
    editor.close()
    editor.deleteLater()
    app.processEvents()


def test_theme_editor_score_thresholds_are_native_and_undoable():
    app = QApplication.instance() or QApplication([])
    commonui.install(app)
    defaults = ThemeTools.defaultThemeConfig()
    apply_theme_config(defaults, app)
    editor = ThemeEditorWindow()

    initial_count = len(editor.findChildren(QWidget, "themeScoreRow"))
    editor.findChild(QPushButton, "themeAddScoreColor").click()
    assert len(editor.findChildren(QWidget, "themeScoreRow")) == initial_count + 1
    assert len(ThemeTools.currentThemeConfig().scoreColors) == initial_count + 1

    threshold = next(
        spin
        for spin in editor.findChildren(QDoubleSpinBox)
        if spin.objectName().startswith("themeScoreThreshold_")
    )
    threshold.setValue(8.75)
    assert 8.75 in ThemeTools.currentThemeConfig().scoreColors
    editor._undo_stack.undo()
    assert 8.75 not in ThemeTools.currentThemeConfig().scoreColors
    editor._undo_stack.redo()
    assert 8.75 in ThemeTools.currentThemeConfig().scoreColors
    apply_theme_config(defaults, app)
    editor.close()
    editor.deleteLater()
    app.processEvents()


def test_widget_inspector_filters_highlights_picks_and_shows_live_properties():
    app, window = build_gallery()
    target = QPushButton("Inspect me")
    target.setObjectName("inspectorTarget")
    target.resize(120, 40)
    target.show()

    clicks = []
    target.clicked.connect(lambda: clicks.append(True))
    inspector = WidgetInspectorDialog(window)
    inspector.show()
    app.processEvents()

    tree = inspector.findChild(QTreeWidget, "widgetDebugTree")
    assert tree is not None
    item = tree.findItems("inspectorTarget", Qt.MatchFlag.MatchExactly | Qt.MatchFlag.MatchRecursive)[0]
    assert item.text(1) == "QPushButton"
    other = tree.findItems("viewsSearch", Qt.MatchFlag.MatchExactly | Qt.MatchFlag.MatchRecursive)[0]
    inspector.findChild(QLineEdit, "widgetDebugFilter").setText("inspectorTarget")
    assert not item.isHidden()
    assert other.isHidden()

    inspector.findChild(QLineEdit, "widgetDebugFilter").clear()
    tree.setCurrentItem(item)
    app.processEvents()
    overlay = target.findChild(QWidget, "widgetDebugHighlight")
    assert overlay is not None
    assert overlay.geometry() == target.rect()
    target.resize(155, 48)
    app.processEvents()
    assert overlay.geometry() == target.rect()

    inspector._show_runtime_values(item)
    properties = inspector.findChild(QTreeWidget, "widgetPropertiesTree")
    assert properties is not None
    geometry = properties.findItems("geometry", Qt.MatchFlag.MatchExactly | Qt.MatchFlag.MatchRecursive)
    assert len(geometry) == 1 and "155×48" in geometry[0].text(1)

    inspector._set_picking(True)
    QTest.mouseClick(target, Qt.MouseButton.LeftButton)
    assert clicks == []
    assert not inspector._picking
    assert inspector._highlighted is target
    inspector.close()
    app.processEvents()
    assert target.findChild(QWidget, "widgetDebugHighlight") is None
    window.close()
