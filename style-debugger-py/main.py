#!/usr/bin/env python3
"""Component gallery for the shared common-qt style, in PySide6.

This is the Python counterpart of style-debugger. PySide6 builds the
application UI, the commonui QStyle plugin paints it, and Shiboken exposes the
shared native widgets and theme logic.

    make install-commonui-style install-style-debugger-py
    style-debugger-py
"""

from __future__ import annotations

import os
import sys
from pathlib import Path

from PySide6.QtCore import (
    QModelIndex,
    Qt,
    QUrl,
    qVersion,
)
from PySide6.QtGui import (
    QCursor,
    QDesktopServices,
    QIcon,
    QPainter,
    QPixmap,
)
from PySide6.QtWidgets import (
    QApplication,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListView,
    QMainWindow,
    QPlainTextEdit,
    QStyle,
    QToolBar,
    QToolButton,
    QVBoxLayout,
    QWidget,
)

import commonui
from theme_editor import ThemeEditorWindow
from widget_inspector import WidgetInspectorDialog

from tabs.common_components_tab import build_tab as build_common_components_tab
from tabs.dialogs_toasts_tab import build_tab as build_dialogs_toasts_tab
from tabs.editor_syntax_tab import build_tab as build_editor_syntax_tab
from tabs.ratings_meters_tab import build_tab as build_ratings_meters_tab
from tabs.standard_widgets_tab import build_tab as build_standard_widgets_tab
from tabs.views_delegates_tab import (
    BaseCardDelegate,
    InteractiveCardDelegate,
    build_tab as build_views_delegates_tab,
    copy_selected_rows as copy_selected_rows_tab,
    on_interactive_action as on_interactive_action_tab,
    toggle_list_mode as toggle_list_mode_tab,
)
from tabs.theme_contrast_tab import build_tab as build_theme_contrast_tab

def development_build() -> bool:
    override = os.environ.get("DOTFILES_DEV_BUILD")
    if override is not None:
        return override.strip().lower() in {"1", "true", "yes", "on"}
    if os.environ.get("DOTFILES_TEST_STYLE_DEBUGGER_PY"):
        return False
    return any(
        (candidate / "release-components.json").is_file()
        and (candidate / "libs" / "common-qt").is_dir()
        for candidate in Path(__file__).resolve().parents
    )


class GalleryWindow(QMainWindow):
    def __init__(self) -> None:
        super().__init__()
        title = "Style Debugger"
        if development_build():
            title += " (DEVELOPMENT)"
        self.setWindowTitle(title)
        self.resize(1440, 920)
        self._config = commonui.theme_config()
        from commonui_widgets import IssueLog

        self._issue_log = IssueLog(self)
        self._issue_counter = 0
        self._theme_editor: ThemeEditorWindow | None = None

        self._setup_menus()
        self._setup_toolbar()
        self._setup_status_bar()

        from commonui_widgets import TabWidget

        self._tabs = TabWidget()
        self._tabs.setDocumentMode(True)
        style = QApplication.instance().style()
        self._tabs.addTab(
            self._standard_widgets_tab(),
            QIcon.fromTheme("widgets", style.standardIcon(QStyle.StandardPixmap.SP_FileDialogContentsView)),
            "Standard Widgets",
        )
        self._tabs.addTab(
            self._views_tab(),
            QIcon.fromTheme("view-list-details", style.standardIcon(QStyle.StandardPixmap.SP_FileDialogListView)),
            "Views && Delegates",
        )
        self._tabs.addTab(
            self._common_components_tab(),
            QIcon.fromTheme("applications-system"),
            "Components",
        )
        # Tab order matches the C++ debugger one-to-one.
        self._tabs.addTab(
            self._dialogs_tab(),
            QIcon.fromTheme("dialog-information", style.standardIcon(QStyle.StandardPixmap.SP_MessageBoxInformation)),
            "Dialogs && Toasts",
        )
        self._tabs.addTab(
            self._ratings_tab(),
            QIcon.fromTheme("starred"),
            "Score Badges && Meters",
        )
        self._tabs.addTab(
            self._theme_tab(), QIcon.fromTheme("color-management"), "Theme && Contrast"
        )
        self._tabs.addTab(
            self._editors_tab(),
            QIcon.fromTheme("accessories-text-editor"),
            "Editor && Syntax",
        )
        central = QWidget(self)
        central_layout = QVBoxLayout(central)
        central_layout.setContentsMargins(8, 8, 8, 8)
        central_layout.setSpacing(6)
        central_layout.addWidget(self._tabs, 1)
        self.setCentralWidget(central)

        # The desktop entry's Icon= is the installed artwork; the source tree
        # has no resource bundle to fall back to.
        window_icon = QIcon.fromTheme("style-debugger")
        if not window_icon.isNull():
            self.setWindowIcon(window_icon)

        self._update_style_label()

    def _common_components_tab(self) -> QWidget:
        return build_common_components_tab(self)

    def _ratings_tab(self) -> QWidget:
        return build_ratings_meters_tab(self)

    def _dialogs_tab(self) -> QWidget:
        return build_dialogs_toasts_tab(self)

    def _standard_widgets_tab(self) -> QWidget:
        return build_standard_widgets_tab(self)

    def _editors_tab(self) -> QWidget:
        return build_editor_syntax_tab(self)

    def _views_tab(self) -> QWidget:
        return build_views_delegates_tab(self)

    def _theme_tab(self) -> QWidget:
        return build_theme_contrast_tab(self)

    def _copy_selected_rows(self, view: QListView, gallery_actions) -> None:
        copy_selected_rows_tab(self, view, gallery_actions)

    def _toggle_list_mode(self, view: QListView) -> None:
        toggle_list_mode_tab(self, view)

    def _on_interactive_action(self, index: QModelIndex, action_id: int) -> None:
        on_interactive_action_tab(self, index, action_id)

    def _setup_menus(self) -> None:
        self.menuBar().setNativeMenuBar(False)
        file_menu = self.menuBar().addMenu("&File")
        file_menu.addAction(
            "Open Qt Desktop Services Docs",
            lambda: QDesktopServices.openUrl(QUrl("https://doc.qt.io/qt-6/qdesktopservices.html")),
        )
        file_menu.addAction(
            "Reveal Home in File Manager",
            lambda: QDesktopServices.openUrl(QUrl.fromLocalFile(str(Path.home()))),
        )
        file_menu.addSeparator()
        inspect = file_menu.addAction("Component Debug Tree...")
        inspect.triggered.connect(self._open_widget_inspector)
        file_menu.addSeparator()
        quit_action = file_menu.addAction("Quit", self.close)
        quit_action.setShortcut("Ctrl+Q")

        edit_menu = self.menuBar().addMenu("&Edit")
        self._undo_action = edit_menu.addAction("Undo")
        self._undo_action.setShortcut("Ctrl+Z")
        self._undo_action.triggered.connect(self._undo)
        self._redo_action = edit_menu.addAction("Redo")
        self._redo_action.setShortcut("Ctrl+Shift+Z")
        self._redo_action.triggered.connect(self._redo)

        issues = self.menuBar().addMenu("&Issues")
        issues.addAction("Add warning", lambda: self._add_issue("Warning"))
        issues.addAction("Add error", lambda: self._add_issue("Error"))
        issues.addAction("View issues", self._open_issues)
        issues.addAction("Clear Issues", self._clear_issues)

    def _setup_toolbar(self) -> None:
        toolbar = QToolBar("Main Toolbar", self)
        toolbar.setMovable(False)
        toolbar.setToolButtonStyle(Qt.ToolButtonStyle.ToolButtonTextBesideIcon)
        self.addToolBar(toolbar)
        toolbar.addAction(self._undo_action)
        toolbar.addAction(self._redo_action)
        from commonui_widgets import SmallButton

        button = SmallButton("Theme editor")
        button.clicked.connect(self._open_theme_editor)
        toolbar.addWidget(button)

    def _setup_status_bar(self) -> None:
        from commonui_widgets import StatusController

        self._status_label = QLabel()
        self._status_controller = StatusController(self._status_label)
        self._status_controller.setDefaultText("Ready")
        self._status_controller.revert()
        self.statusBar().addWidget(self._status_label, 1)
        self._style_label = QLabel()
        commonui.variant(self._style_label, "hint")
        self.statusBar().addPermanentWidget(self._style_label)
        self._issue_button = QToolButton()
        self._issue_button.setAutoRaise(True)
        self._issue_button.setText("Issues")
        self._issue_button.hide()
        self._issue_button.clicked.connect(self._open_issues)
        self.statusBar().addPermanentWidget(self._issue_button)
        self._issue_log.changed.connect(self._sync_issue_button)

    def _sync_issue_button(self) -> None:
        from commonui_widgets import DesktopActions

        if self._issue_log.isEmpty():
            self._issue_button.hide()
            return
        self._issue_button.setIcon(
            DesktopActions.issueSeverityIcon(self._issue_log.highestSeverity())
        )
        self._issue_button.setText(f" Issues ({self._issue_log.totalCount()}) ")
        self._issue_button.setToolButtonStyle(
            Qt.ToolButtonStyle.ToolButtonTextBesideIcon
        )
        self._issue_button.show()

    def _add_issue(self, severity: str) -> None:
        from commonui_widgets import IssueSeverity

        self._issue_counter += 1
        is_error = severity == "Error"
        self._issue_log.add(
            f"issue_{self._issue_counter}",
            IssueSeverity.Error if is_error else IssueSeverity.Warning,
            "Metadata unavailable" if is_error else "Some artwork is missing",
            "The catalog could not be reached. Try again."
            if is_error
            else "Artwork could not be found for three items.",
        )
        self._status_controller.showWarning("Issue added", 3000)

    def _clear_issues(self) -> None:
        self._issue_log.clear()
        self._note("Issues cleared")

    def _open_issues(self) -> None:
        from commonui_widgets import IssuesDialog

        dialog = IssuesDialog(self._issue_log, self)
        dialog.exec()

    def _open_theme_editor(self) -> None:
        if self._theme_editor is None:
            self._theme_editor = ThemeEditorWindow(self)
            self._theme_editor.resize(680, 860)
            self._theme_editor.statusMessage.connect(self._on_theme_editor_status)
        self._theme_editor.show()
        self._theme_editor.raise_()
        self._theme_editor.activateWindow()

    def _on_theme_editor_status(self, message: str, is_error: bool) -> None:
        if is_error:
            self._status_controller.showError(message, 4000)
        else:
            self._status_controller.showSuccess(message, 3000)

    def _open_widget_inspector(self) -> None:
        dialog = WidgetInspectorDialog(self)
        dialog.setAttribute(Qt.WidgetAttribute.WA_DeleteOnClose)
        dialog.show()

    def _undo(self) -> None:
        focus = QApplication.focusWidget()
        if isinstance(focus, QPlainTextEdit):
            focus.undo()
        elif isinstance(focus, QLineEdit):
            focus.undo()

    def _redo(self) -> None:
        focus = QApplication.focusWidget()
        if isinstance(focus, QPlainTextEdit):
            focus.redo()
        elif isinstance(focus, QLineEdit):
            focus.redo()

    def _api_error(self, status: int, endpoint: str, code: str, message: str, raw: bytes):
        error = self._api_error_info_type()
        error.httpStatus = status
        error.endpoint = endpoint
        error.method = "POST"
        error.errorCode = code
        error.message = message
        error.rawResponse = raw
        return error

    def _show_error_details(self, error) -> None:
        dialog = self._error_details_dialog_type(error, self)
        dialog.exec()

    def _open_sample_error_details(self) -> None:
        error = self._api_error(
            422,
            "/api/items",
            "VALIDATION_ERROR",
            "Field 'title' must be a non-empty UTF-8 string",
            b'{"error":"Unprocessable Entity","field":"title"}',
        )
        self._show_error_details(error)

    def _open_sample_preview(self) -> None:
        from commonui_widgets import ColorRole

        pixmap = QPixmap(640, 480)
        pixmap.fill(self._gallery_theme_tools.themeColor(ColorRole.FocusedSurface))
        painter = QPainter(pixmap)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        painter.setPen(self._gallery_theme_tools.themeColor(ColorRole.Accent))
        font = painter.font()
        font.setPointSize(16)
        font.setBold(True)
        painter.setFont(font)
        painter.drawText(pixmap.rect(), Qt.AlignmentFlag.AlignCenter, "Preview")
        painter.setPen(self._gallery_theme_tools.themeColor(ColorRole.PrimaryText))
        font.setPointSize(11)
        font.setBold(False)
        painter.setFont(font)
        painter.drawText(
            pixmap.rect().adjusted(0, 60, 0, 0),
            Qt.AlignmentFlag.AlignCenter,
            "Click or press Esc to close",
        )
        painter.end()
        self._preview_dialog_type.showPreview(pixmap, "", self)

    def _show_hover_popover(self) -> None:
        if not hasattr(self, "_hover_popover"):
            content = QLabel("<b>Details</b><br/>More information appears here.")
            content.setMargin(10)
            self._hover_popover = self._hover_popover_type(self)
            self._hover_popover.setContentWidget(content)
            self._hover_popover.setAttribute(
                Qt.WidgetAttribute.WA_TransparentForMouseEvents
            )
        if self._hover_popover.isVisible():
            self._hover_popover.hide()
            return
        self._hover_popover.showAt(QCursor.pos())
        self._hover_popover.hideAfter(2000)

    def _open_tag_popup(self) -> None:
        popup = self._tag_popup_type(
            ["Favorites", "Watch later", "Animation", "Drama", "Classic", "Family"],
            ["Favorites", "Watch later"],
            self,
        )
        popup.tagsChanged.connect(
            lambda tags: self._note("Tags selected: " + ", ".join(tags))
        )
        popup.move(QCursor.pos())
        popup.show()

    def _open_selection_popup(self) -> None:
        popup = self._selection_popup_type(
            ["Small", "Medium", "Large"],
            ["Medium"],
            self,
            True,
            "Choose a size:",
        )
        popup.selectionChanged.connect(
            lambda items: self._note("Picked: " + ", ".join(items))
        )
        popup.move(QCursor.pos())
        popup.show()

    def _open_themed_dialog(self) -> None:
        from PySide6.QtWidgets import QDialog

        dialog = QDialog(self)
        dialog.setWindowTitle("Themes")
        dialog.resize(360, 180)
        layout = QVBoxLayout(dialog)
        layout.setContentsMargins(14, 14, 14, 14)
        layout.setSpacing(10)
        text = QLabel("Use Theme Editor to adjust colors, text size, and spacing.", dialog)
        text.setWordWrap(True)
        layout.addWidget(text)
        layout.addStretch(1)
        buttons = QHBoxLayout()
        buttons.addStretch(1)
        close = QPushButton("Close", dialog)
        close.setDefault(True)
        close.clicked.connect(dialog.accept)
        buttons.addWidget(close)
        layout.addLayout(buttons)
        dialog.exec()

    def _send_sample_notification(self) -> None:
        self._gallery_actions.sendNotification(
            "Style Debugger", "You have a new notification."
        )
        self._note("Notification sent")

    def _update_style_label(self) -> None:
        style = QApplication.instance().style()
        self._style_label.setText(
            f"style {style.objectName()} ({style.metaObject().className()}) · "
            f"Qt {qVersion()} · PySide6 {self._pyside_version()}"
        )

    @staticmethod
    def _pyside_version() -> str:
        import PySide6

        return PySide6.__version__

    def _note(self, text: str) -> None:
        self._status_controller.showSuccess(text, 3000)


def main(argv: list[str]) -> int:
    app = commonui.create_app(argv, "style-debugger-py")
    window = GalleryWindow()
    commonui.enable_window_chrome(window)
    window.show()
    return app.exec()

if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
