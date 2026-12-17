from __future__ import annotations

from pathlib import Path

from PySide6.QtCore import QPoint, QSize, Qt, QTimer
from PySide6.QtWidgets import (
    QFrame,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QMenu,
    QPushButton,
    QToolButton,
    QVBoxLayout,
    QWidget,
)

import commonui


class _ToastPreviewPage(QWidget):
    def __init__(self) -> None:
        super().__init__()
        self._first_show_callback = None
        self._shown_toast_preview = False

    def set_first_show_callback(self, callback) -> None:
        self._first_show_callback = callback

    def showEvent(self, event) -> None:
        super().showEvent(event)
        if self._shown_toast_preview or self._first_show_callback is None:
            return
        self._shown_toast_preview = True
        QTimer.singleShot(0, self._first_show_callback)


def build_tab(window) -> QWidget:
    from commonui_widgets import (
        ApiErrorInfo,
        DesktopActions,
        ErrorDetailsDialog,
        FooterPanel,
        HoverPopover,
        IssueSeverity,
        PreviewDialog,
        SelectionPopupBox,
        SmallButton,
        StyleVariant,
        TagPopupBox,
        ThemeTools,
        ToastSeverity,
    )

    page = _ToastPreviewPage()
    layout = QVBoxLayout(page)
    layout.setContentsMargins(12, 12, 12, 12)
    layout.setSpacing(10)

    header = QLabel("Dialogs and toasts", page)
    commonui.set_text_style(
        header, commonui.ColorRole.Accent, commonui.FontScale.Base, True
    )
    layout.addWidget(header)

    actions = QGridLayout()
    actions.setSpacing(8)
    buttons = (
        ("Issues", window._open_issues),
        ("Error details", window._open_sample_error_details),
        ("Preview", window._open_sample_preview),
        ("Hover popover", window._show_hover_popover),
        ("Tag picker", window._open_tag_popup),
        ("Selection picker", window._open_selection_popup),
        ("Notification", window._send_sample_notification),
        ("Themes", window._open_themed_dialog),
    )
    for index, (text, callback) in enumerate(buttons):
        button = QPushButton(text, page)
        button.clicked.connect(callback)
        actions.addWidget(button, index // 3, index % 3)
    layout.addLayout(actions)

    context_area = QFrame(page)
    context_area.setFrameShape(QFrame.Shape.NoFrame)
    ThemeTools.setStyleVariant(context_area, StyleVariant.Panel)
    context_area.setMinimumHeight(48)
    context_area.setContextMenuPolicy(Qt.ContextMenuPolicy.CustomContextMenu)
    context_layout = QVBoxLayout(context_area)
    context_layout.setContentsMargins(8, 8, 8, 8)
    context_label = QLabel("Right-click for file actions", context_area)
    commonui.set_text_style(
        context_label, commonui.ColorRole.SecondaryText, commonui.FontScale.Xs, False
    )
    context_layout.addWidget(context_label)
    context_area.customContextMenuRequested.connect(
        lambda position: show_common_context_menu(
            context_area, position, DesktopActions
        )
    )
    layout.addWidget(context_area)

    footer_heading = QLabel("Footer", page)
    ThemeTools.setStyleVariant(footer_heading, StyleVariant.Section)
    layout.addWidget(footer_heading)

    def control_height(panel: FooterPanel) -> int:
        margins = panel.layout().contentsMargins()
        return panel.minimumHeight() - margins.top() - margins.bottom()

    def panel_button(parent: FooterPanel, text: str, callback=None) -> SmallButton:
        button = SmallButton(text, parent)
        button.setFixedHeight(control_height(parent))
        ThemeTools.setStyleVariant(button, StyleVariant.PanelButton)
        ThemeTools.applyTextStyle(
            button, commonui.ColorRole.DimText, commonui.FontScale.Xxs, False, False
        )
        if callback is not None:
            button.clicked.connect(callback)
        return button

    def issue_button(parent: FooterPanel, severity: IssueSeverity) -> QToolButton:
        button = QToolButton(parent)
        button.setAutoRaise(False)
        button.setFixedSize(control_height(parent), control_height(parent))
        commonui.small_button(button)
        ThemeTools.setStyleVariant(button, StyleVariant.PanelButton)
        button.setIcon(DesktopActions.issueSeverityIcon(severity))
        button.setIconSize(QSize(14, 14))
        button.setToolTip("Issues")
        button.clicked.connect(window._open_issues)
        return button

    untracked_panel = FooterPanel(page)
    untracked_button = panel_button(
        untracked_panel, "2 media items untracked", window._open_issues
    )
    untracked_button.setToolTip("Review untracked media")
    untracked_panel.rightLayout().addWidget(untracked_button)
    untracked_panel.addRightDivider()
    untracked_panel.rightLayout().addWidget(
        issue_button(untracked_panel, IssueSeverity.Warning)
    )
    layout.addWidget(untracked_panel)

    def add_status_footer(
        message: str, severity: IssueSeverity, role: commonui.ColorRole
    ) -> None:
        panel = FooterPanel(page)
        label = QLabel(message, panel)
        commonui.set_text_style(label, role, commonui.FontScale.Xs, False)
        panel.leftLayout().addWidget(label)
        panel.rightLayout().addWidget(
            panel_button(panel, "Review", window._open_issues)
        )
        panel.addRightDivider()
        panel.rightLayout().addWidget(issue_button(panel, severity))
        layout.addWidget(panel)

    add_status_footer(
        "Connection refused", IssueSeverity.Warning, commonui.ColorRole.WarningText
    )
    add_status_footer(
        "Metadata refresh failed", IssueSeverity.Error, commonui.ColorRole.ErrorText
    )

    divided_footer = FooterPanel(page)
    left_label = QLabel("Media", divided_footer)
    commonui.set_text_style(left_label, commonui.ColorRole.SecondaryText,
                            commonui.FontScale.Xs, False)
    divided_footer.leftLayout().addWidget(left_label)
    divided_footer.addLeftDivider()
    library_label = QLabel("Library", divided_footer)
    commonui.set_text_style(library_label, commonui.ColorRole.SecondaryText,
                            commonui.FontScale.Xs, False)
    divided_footer.leftLayout().addWidget(library_label)
    divided_footer.rightLayout().addWidget(
        panel_button(divided_footer, "Issues", window._open_issues)
    )
    divided_footer.addRightDivider()
    divided_footer.rightLayout().addWidget(
        panel_button(divided_footer, "Themes", window._open_themed_dialog)
    )
    layout.addWidget(divided_footer)

    toast_heading = QLabel("In-app toasts", page)
    ThemeTools.setStyleVariant(toast_heading, StyleVariant.Section)
    layout.addWidget(toast_heading)

    def show_warning_toast() -> None:
        title = "[Warning] Network error addIgnored"
        window._issue_log.add(
            "network:addIgnored",
            IssueSeverity.Warning,
            title,
            "Connection refused",
        )
        DesktopActions.postInAppToastStacked(
            page, title, "Connection refused", ToastSeverity.Warning, 8000
        )

    def show_error_toast() -> None:
        title = "[Error] Network error refreshItemMetadata"
        window._issue_log.add(
            "network:refreshItemMetadata",
            IssueSeverity.Error,
            title,
            "Metadata refresh failed",
        )
        DesktopActions.postInAppToastStacked(
            page, title, "Metadata refresh failed", ToastSeverity.Error, 8000
        )

    def show_toast_stack() -> None:
        DesktopActions.postInAppToastStacked(
            page,
            "Changes saved",
            "Your changes were saved.",
            ToastSeverity.Success,
            9000,
        )
        show_warning_toast()
        show_error_toast()

    page.set_first_show_callback(show_toast_stack)

    toast_buttons = QHBoxLayout()
    warning_button = QPushButton("Warning", page)
    warning_button.clicked.connect(show_warning_toast)
    toast_buttons.addWidget(warning_button)
    error_button = QPushButton("Error", page)
    error_button.clicked.connect(show_error_toast)
    toast_buttons.addWidget(error_button)
    stack_button = QPushButton("Stack three", page)
    stack_button.clicked.connect(show_toast_stack)
    toast_buttons.addWidget(stack_button)
    toast_buttons.addStretch(1)
    layout.addLayout(toast_buttons)
    layout.addStretch(1)

    window._error_details_dialog_type = ErrorDetailsDialog
    window._api_error_info_type = ApiErrorInfo
    window._preview_dialog_type = PreviewDialog
    window._hover_popover_type = HoverPopover
    window._selection_popup_type = SelectionPopupBox
    window._tag_popup_type = TagPopupBox
    window._gallery_theme_tools = ThemeTools
    window._gallery_actions = DesktopActions
    return page


def show_common_context_menu(area: QWidget, position: QPoint, actions) -> None:
    menu = QMenu(area)
    actions.populateStandardFileActions(
        menu,
        str(Path.home() / "Documents" / "example.txt"),
        "https://doc.qt.io/qt-6/qdesktopservices.html",
    )
    menu.exec(area.mapToGlobal(position))
