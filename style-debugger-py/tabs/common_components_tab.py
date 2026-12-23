from __future__ import annotations

from PySide6.QtCore import (
    QModelIndex,
    QSize,
    Qt,
)
from PySide6.QtGui import (
    QIcon,
    QStandardItem,
    QStandardItemModel,
)
from PySide6.QtWidgets import (
    QFrame,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QListWidget,
    QPlainTextEdit,
    QPushButton,
    QScrollArea,
    QSizePolicy,
    QStyle,
    QVBoxLayout,
    QWidget,
)
import commonui
from ._common import section


def build_tab(window) -> QWidget:
    from commonui_widgets import (
        ColorRole,
        ThemeTools,
        GripSplitter,
        SearchLineEdit,
        MasterDetailView,
        PathCompleter,
        ResizableTextEdit,
        SearchListController,
        TextAutoSaveBuffer,
        SmallButton,
        StatusController,
        StyleVariant,
        TextStyle,
        TagChipEditor,
    )
    page = QWidget()
    layout = QVBoxLayout(page)
    layout.setContentsMargins(8, 8, 8, 8)
    layout.setSpacing(8)
    splitter = GripSplitter(Qt.Orientation.Horizontal, page)

    left = QWidget(splitter)
    left_layout = QVBoxLayout(left)
    left_layout.setContentsMargins(0, 0, 4, 0)

    master_detail = MasterDetailView(left)
    master_detail.setSearchPlaceholder("Search records…")
    # A photograph of the tab cannot depend on a splitter that fills its panes
    # from a size hint: pin the master/detail ratio the snapshot shows.
    master_detail.setInitialSplitterSizes([260, 300])
    model = QStandardItemModel(master_detail)
    for number in range(1, 25):
        item = QStandardItem(f"Document Record #{number}")
        item.setData(
            f"Details for record #{number}.\n\n"
            "This record is ready for review.",
            Qt.ItemDataRole.UserRole,
        )
        model.appendRow(item)
    master_detail.setModel(model)

    # Parented at creation: a parentless box would be owned by Python and
    # collected once this builder returns, taking the detail pane with it.
    detail_box = QWidget(master_detail)
    detail_layout = QVBoxLayout(detail_box)
    detail_title = QLabel("Select a record", detail_box)
    commonui.set_text_style(
        detail_title, ColorRole.Accent, commonui.FontScale.Md, True
    )
    detail = QPlainTextEdit(detail_box)
    detail.setReadOnly(True)
    detail_layout.addWidget(detail_title)
    detail_layout.addWidget(detail, 1)
    master_detail.setDetailWidget(detail_box)

    def show_record(current: QModelIndex, _previous: QModelIndex) -> None:
        if not current.isValid():
            return
        detail_title.setText(current.data(Qt.ItemDataRole.DisplayRole) or "")
        detail.setPlainText(current.data(Qt.ItemDataRole.UserRole) or "")

    master_detail.currentChanged.connect(show_record)

    left_layout.addWidget(master_detail)
    splitter.addWidget(left)

    right = QScrollArea(splitter)
    right.setWidgetResizable(True)
    content = QWidget(right)
    right_layout = QVBoxLayout(content)
    right_layout.setContentsMargins(8, 8, 8, 8)
    right_layout.setSpacing(12)

    suggestions = TagChipEditor(content)
    suggestions.setSuggestions(
        ["Favorites", "Watch later", "Animation", "Drama", "Classic", "Family"]
    )
    suggestions.setTags(["Favorites", "Watch later", "Animation"])
    suggestions.tagsChanged.connect(lambda _tags: window._note("Tags updated"))
    right_layout.addWidget(section("Suggested tags", suggestions))

    custom = TagChipEditor(content)
    custom.setAllowCustomTags(True)
    custom.setTags(["Recently added", "Award winner"])
    custom.tagsChanged.connect(lambda _tags: window._note("Tags updated"))
    right_layout.addWidget(section("Custom tags", custom))

    readonly = TagChipEditor(content)
    readonly.setTags(["Classics", "Award winners", "Staff picks"])
    readonly.setEditable(False)
    right_layout.addWidget(section("Read-only tags", readonly))

    notes = ResizableTextEdit(
        "Notes", "Drag the dotted grip handle below to expand or shrink", content
    )
    notes.setItems(["~/Videos/Example Show", "~/Videos/Example Movie", "~/Downloads/Media"])
    right_layout.addWidget(section("Notes", notes))

    path_edit = QLineEdit(content)
    path_edit.setPlaceholderText(
        "Type path (e.g. ~/ or /tmp/) and press Tab to autocomplete…"
    )
    completer = PathCompleter(content)
    completer.attachTo(path_edit)
    right_layout.addWidget(
        section("Path", path_edit)
    )

    save_group = QGroupBox("Auto save", content)
    save_layout = QVBoxLayout(save_group)
    save_edit = QLineEdit(save_group)
    save_edit.setPlaceholderText("Write a note")
    flush = SmallButton("Save now", save_group)
    save_status = QLabel("Ready", save_group)
    ThemeTools.applyTextStyle(
        save_status, ColorRole.SecondaryText, commonui.FontScale.Xs, False, False
    )
    auto_save = TextAutoSaveBuffer(1500, save_group)
    auto_save.setObjectName("nativeAutoSaveBuffer")
    def stage_save(text: str) -> None:
        auto_save.stage("demo-key", text)
        save_status.setText("Saving…")
    def finish_save(_key: str, _text: str) -> None:
        save_status.setText("Saved")
        window._note("Note saved")
    save_edit.textChanged.connect(stage_save)
    auto_save.committed.connect(finish_save)
    flush.clicked.connect(auto_save.flushNow)
    # A bare row layout: a wrapper widget would add its own margins and
    # make the group taller than the C++ gallery's.
    save_row_layout = QHBoxLayout()
    save_row_layout.addWidget(save_edit, 1)
    save_row_layout.addWidget(flush)
    save_layout.addLayout(save_row_layout)
    save_layout.addWidget(save_status)
    right_layout.addWidget(save_group)

    status_group = QGroupBox("Status", content)
    status_layout = QVBoxLayout(status_group)
    status_text = QLabel("Ready", status_group)
    # The controller owns the label's typography, so pass the TextStyle in the
    # constructor exactly as the C++ gallery does.
    status_style = TextStyle()
    status_style.colour = ColorRole.SecondaryText
    status_style.scale = commonui.FontScale.Xs
    status = StatusController(status_text, status_style, status_group)
    status.setDefaultText("Ready")
    controls_layout = QHBoxLayout()
    for label, method, message in (
        ("Success", status.showSuccess, "Changes saved."),
        ("Warning", status.showWarning, "Some artwork is missing."),
        ("Error", status.showError, "Connection refused."),
        ("Neutral", status.showNeutral, "No changes to save."),
    ):
        button = QPushButton(label, status_group)
        button.clicked.connect(
            lambda _checked=False, fn=method, text=message: fn(text, 2000)
        )
        controls_layout.addWidget(button)
    status_layout.addWidget(status_text)
    status_layout.addLayout(controls_layout)
    right_layout.addWidget(status_group)

    search_group = QGroupBox("Search", content)
    search_layout = QVBoxLayout(search_group)
    search_layout.setContentsMargins(9, 4, 9, 4)
    search_layout.setSpacing(1)
    search = SearchLineEdit("Filter records", search_group)
    listing = QListWidget(search_group)
    listing.addItems(
        ["The Last Garden", "Summer Roads", "Quiet City", "Blue Horizon", "The Long Weekend"]
    )
    # Its own height, not the scroll area's leftover space: the photograph
    # must not depend on how much room the container happens to have.
    listing.setFixedHeight(150)
    def filter_items(text: str) -> None:
        query = text.casefold()
        for index in range(listing.count()):
            item = listing.item(index)
            item.setHidden(query not in item.text().casefold())
    search.textChanged.connect(filter_items)
    controller = SearchListController(search, listing, search_group)
    controller.activated.connect(lambda index: window._note(f"Selected row {index.row()}"))
    search_layout.addWidget(search)
    search_layout.addWidget(listing)
    right_layout.addWidget(search_group)

    # Inset panels with actions and dividers.
    panel_group = QGroupBox("Inset panels", content)
    panel_group_layout = QVBoxLayout(panel_group)

    def panel_row() -> tuple[QFrame, QHBoxLayout]:
        panel = QFrame(panel_group)
        ThemeTools.setStyleVariant(panel, StyleVariant.Panel)
        row = QHBoxLayout(panel)
        row.setContentsMargins(8, 1, 8, 1)
        row.setSpacing(6)
        panel.setSizePolicy(QSizePolicy.Policy.Expanding, QSizePolicy.Policy.Fixed)
        return panel, row

    def add_divider(panel: QFrame, row: QHBoxLayout) -> None:
        divider = QFrame(panel)
        ThemeTools.setStyleVariant(divider, StyleVariant.Divider)
        divider.setFixedWidth(1)
        divider.setSizePolicy(
            QSizePolicy.Policy.Fixed, QSizePolicy.Policy.Expanding
        )
        row.addWidget(divider)

    def panel_button(text: str, icon: QIcon, parent: QWidget) -> SmallButton:
        button = SmallButton(text, parent)
        button.setIcon(icon)
        button.setIconSize(QSize(14, 14))
        ThemeTools.setStyleVariant(button, StyleVariant.PanelButton)
        ThemeTools.applyTextStyle(
            button, ColorRole.SecondaryText, commonui.FontScale.Xxs, True, False
        )
        return button

    def themed_icon(name: str, fallback: QStyle.StandardPixmap) -> QIcon:
        return QIcon.fromTheme(name, page.style().standardIcon(fallback))

    status_panel, status_row = panel_row()
    status_icon = QLabel(status_panel)
    status_icon.setFixedSize(16, 16)
    status_icon.setPixmap(
        themed_icon(
            "dialog-information", QStyle.StandardPixmap.SP_MessageBoxInformation
        ).pixmap(16, 16)
    )
    status_row.addWidget(status_icon)
    status_text = QLabel("Media index is up to date", status_panel)
    ThemeTools.applyTextStyle(
        status_text, ColorRole.SecondaryText, commonui.FontScale.Xs, True, False
    )
    status_row.addWidget(status_text, 1)
    status_row.addWidget(
        panel_button(
            "Details",
            themed_icon("folder-sync", QStyle.StandardPixmap.SP_BrowserReload),
            status_panel,
        )
    )
    panel_group_layout.addWidget(status_panel)

    location_panel, location_row = panel_row()
    folder_icon = QLabel(location_panel)
    folder_icon.setFixedSize(16, 16)
    folder_icon.setPixmap(
        themed_icon("folder-open", QStyle.StandardPixmap.SP_DirOpenIcon).pixmap(16, 16)
    )
    location_row.addWidget(folder_icon)
    location_label = QLabel("Media folder", location_panel)
    ThemeTools.applyTextStyle(
        location_label, ColorRole.SecondaryText, commonui.FontScale.Xxs, True, False
    )
    location_row.addWidget(location_label)
    add_divider(location_panel, location_row)
    location_value = QLabel("~/Videos", location_panel)
    ThemeTools.applyTextStyle(
        location_value, ColorRole.SecondaryText, commonui.FontScale.Xs, False, False
    )
    location_row.addWidget(location_value, 1)
    location_row.addWidget(
        panel_button(
            "Browse",
            themed_icon("folder-open", QStyle.StandardPixmap.SP_DirOpenIcon),
            location_panel,
        )
    )
    panel_group_layout.addWidget(location_panel)

    actions_panel, actions_row = panel_row()
    actions_row.addWidget(
        panel_button(
            "Refresh",
            themed_icon("view-refresh", QStyle.StandardPixmap.SP_BrowserReload),
            actions_panel,
        )
    )
    add_divider(actions_panel, actions_row)
    actions_row.addWidget(
        panel_button(
            "Rebuild index",
            themed_icon("folder-sync", QStyle.StandardPixmap.SP_BrowserReload),
            actions_panel,
        )
    )
    add_divider(actions_panel, actions_row)
    actions_row.addWidget(
        panel_button(
            "Settings",
            themed_icon(
                "preferences-system", QStyle.StandardPixmap.SP_FileDialogDetailedView
            ),
            actions_panel,
        )
    )
    panel_group_layout.addWidget(actions_panel)
    right_layout.addWidget(panel_group)

    right.setWidget(content)
    splitter.addWidget(right)

    splitter.setSizes([600, 680])
    layout.addWidget(splitter, 1)
    return page
