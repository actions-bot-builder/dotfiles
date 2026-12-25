"""Drive the native widgets through PySide6."""

import os
import re
import unittest
from pathlib import Path

import pytest

if not os.environ.get("COMMON_QT_TEST_QT_LIB_DIR"):
    pytest.skip(
        "run make test-python-bindings to build the widgets", allow_module_level=True
    )

import shiboken6
from commonui_widgets import (
    ColorRole,
    InlineCompleter,
    IssueLog,
    IssueSeverity,
    MediaCard,
    ScoreBadge,
    SearchLineEdit,
    SearchListController,
    SyntaxHighlighterAdapter,
    TagChipEditor,
    TextAutoSaveBuffer,
    ThemeTools,
)
from PySide6.QtCore import QLibraryInfo, Qt
from PySide6.QtTest import QSignalSpy, QTest
from PySide6.QtWidgets import (
    QApplication,
    QLineEdit,
    QListWidget,
    QPlainTextEdit,
    QWidget,
)


@pytest.fixture(scope="module", autouse=True)
def isolated_user_paths(tmp_path_factory):
    """Keep widgets that persist settings away from the developer's home."""
    home = tmp_path_factory.mktemp("commonui-widgets-home")
    names = (
        "HOME",
        "XDG_CONFIG_HOME",
        "XDG_DATA_HOME",
        "XDG_STATE_HOME",
        "XDG_CACHE_HOME",
    )
    previous = {name: os.environ.get(name) for name in names}
    os.environ["HOME"] = str(home)
    for name, relative in (
        ("XDG_CONFIG_HOME", ".config"),
        ("XDG_DATA_HOME", ".local/share"),
        ("XDG_STATE_HOME", ".local/state"),
        ("XDG_CACHE_HOME", ".cache"),
    ):
        directory = home / relative
        directory.mkdir(parents=True, exist_ok=True)
        os.environ[name] = str(directory)
    try:
        yield
    finally:
        for name, value in previous.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value


def test_style_variant_table_matches_the_bound_enum():
    from commonui import STYLE_VARIANTS

    common_qt = Path(__file__).resolve().parents[2]
    source = (common_qt / "src/ui/style/generated_style_variants.inc").read_text(
        encoding="utf-8"
    )
    cpp_names = dict(re.findall(r'\{StyleVariant::(\w+),\s*"([^"]+)"\s*\}', source))
    python_names = {variant.name: name for name, variant in STYLE_VARIANTS.items()}
    assert python_names == cpp_names
    assert len(STYLE_VARIANTS) == len(python_names)


def test_python_theme_config_matches_widgets_validation(tmp_path, monkeypatch):
    from commonui import theme_config, theme_path

    monkeypatch.setenv("XDG_CONFIG_HOME", str(tmp_path))
    path = tmp_path / "commonui" / "theme.json"
    assert theme_path() == path
    defaults = theme_config()
    assert len(defaults["score_colors"]) > 0

    path.parent.mkdir()
    path.write_text("[]", encoding="utf-8")
    assert theme_config() == defaults

    path.write_text(
        '{"colors":{"accent":"invalid","text":"#123456"},'
        '"score_colors":{"NaN":"#333333","8":"#556677","9":"invalid"},'
        '"base_font_px":true,"control_height_px":19.5,"corner_radius_px":999}',
        encoding="utf-8",
    )
    config = theme_config()
    assert config["colors"]["accent"] == defaults["colors"]["accent"]
    assert config["colors"]["text"] == "#123456"
    assert config["score_colors"] == {"8": "#556677"}
    assert config["base_font_px"] == defaults["base_font_px"]
    assert config["control_height_px"] == defaults["control_height_px"]
    assert config["corner_radius_px"] == 24


class SearchWidgetTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.app = QApplication([])
        qt_lib_dir = QLibraryInfo.path(QLibraryInfo.LibraryPath.LibrariesPath)
        expected = os.environ["COMMON_QT_TEST_QT_LIB_DIR"]
        assert Path(qt_lib_dir).resolve() == Path(expected).resolve()
        style = cls.app.setStyle("commonui")
        assert style is not None and style.objectName() == "commonui"

    def test_native_search_widget_handles_navigation_and_clear(self):
        edit = SearchLineEdit("Search")
        edit.setDebounceInterval(20)
        self.assertIsInstance(edit, QLineEdit)
        self.assertEqual(edit.style().objectName(), "commonui")

        cleared = QSignalSpy(edit.cleared)
        escaped = QSignalSpy(edit.escapePressed)
        down = QSignalSpy(edit.downArrowPressed)
        up = QSignalSpy(edit.upArrowPressed)
        queued = QSignalSpy(edit.filterQueued)
        QTest.keyClicks(edit, "artist name", delay=0)
        self.assertTrue(queued.wait(1000))
        self.assertEqual(edit.text(), "artist name")
        QTest.keyClick(edit, Qt.Key.Key_Down)
        QTest.keyClick(edit, Qt.Key.Key_Up)
        QTest.keyClick(edit, Qt.Key.Key_Escape)
        self.assertEqual(edit.text(), "")
        self.assertEqual(
            (cleared.count(), escaped.count(), down.count(), up.count()), (1, 0, 1, 1)
        )
        QTest.keyClick(edit, Qt.Key.Key_Escape)
        self.assertEqual(escaped.count(), 1)

    def test_edits_coalesce_and_pending_search_can_be_cancelled(self):
        edit = SearchLineEdit()
        edit.setDebounceInterval(20)
        queries = []
        edit.filterQueued.connect(lambda: queries.append(edit.text()))
        queued = QSignalSpy(edit.filterQueued)

        QTest.keyClicks(edit, "beatles", delay=0)
        self.assertTrue(queued.wait(1000))
        self.assertEqual(queries, ["beatles"])

        edit.setText("cancel me")
        self.assertTrue(edit.flushFilter())
        self.assertFalse(queued.wait(100))
        self.assertEqual(queries, ["beatles"])

    def test_inline_completion_uses_the_line_edit_history(self):
        edit = SearchLineEdit()
        completer = InlineCompleter(edit)
        completer.setPrefixCandidates(["The Beatles"])
        completer.attachTo(edit)

        QTest.keyClicks(edit, "the bea", delay=0)
        QTest.keyClick(edit, Qt.Key.Key_Right)
        self.assertEqual(edit.text(), "The Beatles")

        control = Qt.KeyboardModifier.ControlModifier
        QTest.keyClick(edit, Qt.Key.Key_Z, control)
        self.assertEqual(edit.text(), "the bea")
        QTest.keyClick(edit, Qt.Key.Key_Z, control | Qt.KeyboardModifier.ShiftModifier)
        self.assertEqual(edit.text(), "The Beatles")

    def test_list_controller_flushes_search_before_activating_visible_result(self):
        host = QWidget()
        edit = SearchLineEdit("Search", host)
        edit.setDebounceInterval(1000)
        results = QListWidget(host)
        results.addItems(["Alpha", "Beta"])
        controller = SearchListController(edit, results, host)
        order = []

        def filter_results():
            order.append("filter")
            for row in range(results.count()):
                item = results.item(row)
                item.setHidden(edit.text().lower() not in item.text().lower())

        controller.searchFlushed.connect(filter_results)
        controller.activated.connect(lambda index: order.append(index.data()))
        QTest.keyClicks(edit, "beta")
        QTest.keyClick(edit, Qt.Key.Key_Return)
        self.assertEqual(order, ["filter", "Beta"])
        self.assertFalse(edit.flushFilter())

    def test_qt_parent_destroys_the_wrapped_widget(self):
        host = QWidget()
        edit = SearchLineEdit("Search", host)
        edit.setDebounceInterval(20)
        queued = QSignalSpy(edit.filterQueued)
        edit.setText("unfinished search")

        shiboken6.delete(host)
        self.assertFalse(shiboken6.isValid(edit))
        QTest.qWait(100)
        self.assertEqual(queued.count(), 0)

    def test_native_auto_save_buffer_coalesces_and_flushes_in_stage_order(self):
        host = QWidget()
        buffer = TextAutoSaveBuffer(1000, host)
        committed = QSignalSpy(buffer.committed)

        buffer.stage("first", "draft")
        buffer.stage("second", "other")
        buffer.stage("first", "final")
        self.assertTrue(buffer.hasPendingWrites())
        self.assertTrue(buffer.isDirty("first"))
        self.assertEqual(buffer.dirtyKeys(), ["first", "second"])

        buffer.flushNow()

        self.assertEqual(committed.count(), 2)
        self.assertEqual(committed.at(0), ["first", "final"])
        self.assertEqual(committed.at(1), ["second", "other"])
        self.assertFalse(buffer.hasPendingWrites())
        self.assertFalse(buffer.isDirty("first"))

    def test_native_issue_log_tracks_severity_and_deduplicates_keys(self):
        host = QWidget()
        log = IssueLog(host)
        changed = QSignalSpy(log.changed)

        log.add("backend", IssueSeverity.Warning, "Backend slow", "First report")
        log.add("backend", IssueSeverity.Warning, "Backend slow", "Repeated report")
        log.add("syntax", IssueSeverity.Error, "Syntax error", "Broken file")

        self.assertEqual(log.totalCount(), 2)
        self.assertEqual(log.warningCount(), 1)
        self.assertEqual(log.errorCount(), 1)
        self.assertEqual(log.highestSeverity(), IssueSeverity.Error)
        self.assertEqual(changed.count(), 3)
        issues = {entry.key: entry for entry in log.issues()}
        self.assertEqual(set(issues), {"backend", "syntax"})
        self.assertEqual(issues["backend"].count, 2)
        self.assertEqual(issues["backend"].detail, "Repeated report")

        log.remove("syntax")
        self.assertEqual(log.highestSeverity(), IssueSeverity.Warning)

    def test_public_media_widgets_keep_their_python_api(self):
        tags = TagChipEditor()
        changed = QSignalSpy(tags.tagsChanged)

        self.assertTrue(tags.addTag("Python"))
        self.assertEqual(tags.tags(), ["Python"])
        self.assertEqual(changed.count(), 1)
        self.assertEqual(changed.at(0)[0], ["Python"])

        tags.undo()
        self.assertEqual(tags.tags(), [])
        self.assertEqual(changed.count(), 2)
        self.assertEqual(changed.at(1)[0], [])

        badge = ScoreBadge()
        badge.setScore(8.7, "IMDb: 8.7")
        self.assertEqual(badge.score(), 8.7)
        self.assertEqual(badge.text(), "IMDb: 8.7")

        card = MediaCard()
        card.setPosterHeight(210)
        card.setPosterFixedWidth(150)
        poster = card.posterLabel()
        self.assertEqual((poster.minimumHeight(), poster.maximumHeight()), (210, 210))
        self.assertEqual((poster.minimumWidth(), poster.maximumWidth()), (150, 150))

    def test_theme_algorithms_and_syntax_highlighter_are_native(self):
        first = ThemeTools.tagStyle("ANIME")
        again = ThemeTools.tagStyle("ANIME")
        other = ThemeTools.tagStyle("MOVIE")
        self.assertEqual(first.bg, again.bg)
        self.assertEqual(first.border, again.border)
        self.assertTrue(first.bg.isValid())
        self.assertNotEqual(first.bg, first.border)
        self.assertNotEqual(first.bg, other.bg)
        self.assertTrue(ThemeTools.scoreColor(9.5).isValid())
        self.assertTrue(ThemeTools.scoreInkColor(9.5).isValid())
        self.assertTrue(ThemeTools.themeColor(ColorRole.PrimaryText).isValid())

        editor = QPlainTextEdit()
        highlighter = SyntaxHighlighterAdapter(editor.document(), "Markdown", editor)
        editor.setPlainText("# highlighted title\n\nprint('hello')")
        highlighter.setDefinitionName("Python")
        highlighter.rehighlight()
        self.assertTrue(
            highlighter.setDefinitionForFile("example.py", "def main():\n    return 42")
        )


if __name__ == "__main__":
    unittest.main()
