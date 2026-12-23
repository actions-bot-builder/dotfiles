from __future__ import annotations

from PySide6.QtCore import (
    QModelIndex,
    QRect,
    QSize,
    Qt,
)
from PySide6.QtGui import (
    QColor,
    QFont,
    QIcon,
    QPainter,
    QPixmap,
    QStandardItem,
    QStandardItemModel,
)
from PySide6.QtWidgets import (
    QAbstractItemView,
    QComboBox,
    QHBoxLayout,
    QHeaderView,
    QLabel,
    QListView,
    QStyle,
    QStyledItemDelegate,
    QTableWidget,
    QTableWidgetItem,
    QTreeWidget,
    QTreeWidgetItem,
    QVBoxLayout,
    QWidget,
)
import commonui


class InteractiveCardDelegate(commonui.InteractiveCardDelegate):
    """Python card drawing with the shared native hit tracking and dispatch."""

    PLAY, PIN, DELETE = 1, 2, 3

    def sizeHint(self, option, index) -> QSize:  # noqa: N802 - Qt override
        return QSize(240, 52)

    def actionAreas(self, option, index):  # noqa: N802 - Qt override
        from commonui_widgets import CardAction

        cell = option.rect.adjusted(4, 2, -4, -2)
        button_height = 24
        play = QRect(
            cell.right() - 56,
            cell.top() + (cell.height() - button_height) // 2,
            52,
            button_height,
        )
        pin = QRect(play.left() - 32, play.top(), 28, button_height)
        delete = QRect(pin.left() - 32, play.top(), 28, button_height)
        areas = []
        for rect, action_id, tooltip in (
            (play, self.PLAY, "Play Item"),
            (pin, self.PIN, "Toggle Pin"),
            (delete, self.DELETE, "Remove Item"),
        ):
            action = CardAction()
            action.rect = rect
            action.actionId = action_id
            action.tooltip = tooltip
            action.cursor = Qt.CursorShape.PointingHandCursor
            areas.append(action)
        return areas

    def paint(self, painter, option, index) -> None:  # noqa: N802 - Qt override
        from commonui_widgets import ColorRole, ThemeTools

        color = ThemeTools.themeColor
        painter.save()
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, True)
        cell = option.rect.adjusted(4, 2, -4, -2)
        selected = bool(option.state & QStyle.StateFlag.State_Selected)
        hovered = bool(option.state & QStyle.StateFlag.State_MouseOver)
        background = (
            color(ColorRole.Selection)
            if selected
            else color(ColorRole.ElevatedSurface if hovered else ColorRole.Surface)
        )
        painter.setBrush(background)
        painter.setPen(color(ColorRole.Accent if selected else ColorRole.Border))
        painter.drawRoundedRect(cell, 4, 4)

        stripe = color(ColorRole.Success if index.row() % 2 == 0 else ColorRole.Accent)
        painter.setBrush(stripe)
        painter.setPen(Qt.PenStyle.NoPen)
        painter.drawRoundedRect(QRect(cell.left(), cell.top() + 2, 4, cell.height() - 4), 2, 2)

        thumb = QRect(cell.left() + 8, cell.top() + 8, 50, 36)
        painter.setBrush(color(ColorRole.Surface))
        painter.setPen(color(ColorRole.Border))
        painter.drawRoundedRect(thumb, 3, 3)
        painter.setPen(color(ColorRole.SecondaryText))
        thumb_font = QFont(option.font)
        thumb_font.setPointSize(7)
        painter.setFont(thumb_font)
        painter.drawText(thumb, Qt.AlignmentFlag.AlignCenter, "MEDIA")

        left = thumb.right() + 8
        right = cell.right() - 130
        text_width = max(20, right - left)
        title_font = QFont(option.font)
        title_font.setPointSize(10)
        title_font.setBold(True)
        painter.setFont(title_font)
        painter.setPen(color(ColorRole.PrimaryText))
        painter.drawText(
            QRect(left, cell.top() + 6, text_width, 20),
            Qt.AlignmentFlag.AlignLeft | Qt.AlignmentFlag.AlignVCenter,
            index.data(Qt.ItemDataRole.DisplayRole),
        )
        subtitle_font = QFont(option.font)
        subtitle_font.setPointSize(8)
        painter.setFont(subtitle_font)
        painter.setPen(color(ColorRole.Accent))
        painter.drawText(
            QRect(left, cell.top() + 28, text_width, 18),
            Qt.AlignmentFlag.AlignLeft | Qt.AlignmentFlag.AlignVCenter,
            f"Card Row {index.row()}  •  Interactive Area",
        )

        for action in self.actionAreas(option, index):
            action_hovered = (
                self.hoveredIndex() == index
                and self.hoveredActionId() == action.actionId
            )
            painter.setBrush(
                color(ColorRole.Selection if action_hovered else ColorRole.FocusedSurface)
            )
            painter.setPen(color(ColorRole.Accent if action_hovered else ColorRole.Border))
            painter.drawRoundedRect(action.rect, 3, 3)
            icon_name = {
                self.PLAY: "play",
                self.PIN: "pin",
                self.DELETE: "remove",
            }.get(action.actionId)
            if icon_name:
                icon = ThemeTools.icon(icon_name)
                if not icon.isNull():
                    icon.paint(painter, action.rect, Qt.AlignmentFlag.AlignCenter)
        painter.restore()

class BaseCardDelegate(commonui.BaseCardDelegate):
    """Supply gallery-specific data to CommonQt's shared card painter."""

    def extractOptions(self, option, index):  # noqa: N802 - Qt override
        from commonui_widgets import CardDrawOptions, ColorRole, ThemeTools

        color = ThemeTools.themeColor
        options = CardDrawOptions()
        options.title = index.data(Qt.ItemDataRole.DisplayRole) or ""
        options.subtitle = f"BaseCard subtitle • Season {index.row() + 1}"
        options.isSelected = bool(option.state & QStyle.StateFlag.State_Selected)
        options.isHovered = bool(option.state & QStyle.StateFlag.State_MouseOver)
        options.stripeColor = color(
            ColorRole.Success if index.row() % 2 == 0 else ColorRole.Warning
        )
        options.badgeText = "ACTIVE" if index.row() % 2 == 0 else "PENDING"
        options.badgeColor = color(
            ColorRole.Success if index.row() % 2 == 0 else ColorRole.Error
        )
        options.showPin = index.row() == 0
        options.showAction = True
        options.actionText = "Open"
        cell = option.rect.adjusted(2, 1, -2, -1)
        options.actionRect = QRect(
            cell.right() - 58, cell.top() + (cell.height() - 22) // 2, 50, 22
        )
        options.placeholderText = "CARD"
        return options

class StatusCellDelegate(QStyledItemDelegate):
    def updateEditorGeometry(self, editor, option, index) -> None:  # noqa: N802
        editor.setGeometry(option.rect)


def build_tab(window) -> QWidget:
    from PySide6.QtCore import QSortFilterProxyModel
    from commonui_widgets import (
        ColorRole,
        DesktopActions,
        ThemeTools,
        GripSplitter,
        SearchLineEdit,
        SearchListController,
        SmallButton,
        StandardListItemDelegate,
        StandardListItemRole,
    )

    page = QWidget()
    layout = QVBoxLayout(page)
    layout.setContentsMargins(8, 8, 8, 8)
    layout.setSpacing(6)

    search_row = QWidget(page)
    search_layout = QHBoxLayout(search_row)
    search_layout.setContentsMargins(0, 0, 0, 0)
    search = SearchLineEdit("Filter items…", search_row)
    search.setObjectName("viewsSearch")
    search.setDebounceInterval(120)
    search_layout.addWidget(search, 1)
    view_mode = SmallButton("Switch view", search_row)
    view_mode.setObjectName("viewsModeToggle")
    search_layout.addWidget(view_mode)
    copy_selected = SmallButton("Copy selection", search_row)
    copy_selected.setObjectName("viewsCopySelected")
    search_layout.addWidget(copy_selected)
    layout.addWidget(search_row)

    splitter = GripSplitter(Qt.Orientation.Horizontal, page)

    first_column = QWidget(splitter)
    first_layout = QVBoxLayout(first_column)
    first_layout.setContentsMargins(0, 0, 4, 0)
    first_layout.addWidget(
        QLabel("List items", first_column)
    )
    standard_list = QListView(first_column)
    standard_list.setObjectName("standardDelegateList")
    standard_list.setSelectionMode(
        QAbstractItemView.SelectionMode.ExtendedSelection
    )
    standard_model = QStandardItemModel(standard_list)
    list_rows = (
        ("Media library", "~/Videos", "128 items", False, False, False, True, None),
        ("Catalog provider", "External metadata", "API", True, False, False, True, None),
        ("The Last Garden", "Poster not found", "ERROR", False, True, False, True, None),
        ("Theme accent", "Blue palette token", "#4263EB", False, False, False, False, ThemeTools.themeColor(ColorRole.Accent)),
        ("Recently added", "3 of 8 selected", "GROUP", False, False, True, True, None),
        ("Pinned titles", "Always shown first", "PINNED", True, False, False, False, None),
    )
    for title, subtitle, trailing, pinned, error, dashed, second_line, swatch in list_rows:
        item = QStandardItem(title)
        item.setData(subtitle, StandardListItemRole.SubtitleRole.value)
        item.setData(trailing, StandardListItemRole.TrailingTextRole.value)
        item.setData(pinned, StandardListItemRole.PinnedRole.value)
        item.setData(error, StandardListItemRole.ErrorRole.value)
        item.setData(dashed, StandardListItemRole.BorderDashedRole.value)
        item.setData(second_line, StandardListItemRole.SubtitleOnSecondLineRole.value)
        item.setData(54 if second_line else 44, StandardListItemRole.HeightRole.value)
        if swatch is not None:
            item.setData(swatch, StandardListItemRole.SwatchRole.value)
        else:
            thumbnail = QPixmap(120, 80)
            thumbnail.fill(ThemeTools.themeColor(ColorRole.FocusedSurface))
            painter = QPainter(thumbnail)
            painter.setPen(ThemeTools.themeColor(ColorRole.PrimaryText))
            font = painter.font()
            font.setPointSize(9)
            font.setBold(True)
            painter.setFont(font)
            painter.drawText(thumbnail.rect(), Qt.AlignmentFlag.AlignCenter, trailing)
            painter.end()
            item.setData(thumbnail, StandardListItemRole.ThumbnailRole.value)
            item.setData(QSize(56, 36), StandardListItemRole.ThumbnailSizeRole.value)
            item.setData("NO THUMB", StandardListItemRole.PlaceholderTextRole.value)
        standard_model.appendRow(item)
    standard_list.setModel(standard_model)
    filtered_model = QSortFilterProxyModel(standard_list)
    filtered_model.setSourceModel(standard_model)
    filtered_model.setFilterCaseSensitivity(Qt.CaseSensitivity.CaseInsensitive)
    standard_list.setModel(filtered_model)
    standard_list.setItemDelegate(StandardListItemDelegate(standard_list))
    first_layout.addWidget(standard_list, 1)
    splitter.addWidget(first_column)

    second_column = QWidget(splitter)
    second_layout = QVBoxLayout(second_column)
    second_layout.setContentsMargins(4, 0, 4, 0)
    second_layout.addWidget(
        QLabel("InteractiveCardDelegate && BaseCardDelegate:", second_column)
    )
    card_list = QListView(second_column)
    card_list.setObjectName("interactiveCardList")
    card_list.setMouseTracking(True)
    card_model = QStandardItemModel(card_list)
    for number in range(1, 7):
        card_model.appendRow(QStandardItem(f"Media Card Entry {number}"))
    card_list.setModel(card_model)
    card_delegate = InteractiveCardDelegate(card_list)
    card_delegate.actionClicked.connect(
        lambda index, action_id: on_interactive_action(window, index, action_id)
    )
    card_list.setItemDelegate(card_delegate)
    second_layout.addWidget(card_list, 1)
    base_list = QListView(second_column)
    base_list.setObjectName("baseCardList")
    base_list.setMouseTracking(True)
    base_model = QStandardItemModel(base_list)
    for number in range(1, 4):
        base_model.appendRow(QStandardItem(f"BaseCard Model Item #{number}"))
    base_list.setModel(base_model)
    base_list.setItemDelegate(BaseCardDelegate(base_list))
    second_layout.addWidget(base_list, 1)
    splitter.addWidget(second_column)

    third_column = QWidget(splitter)
    third_layout = QVBoxLayout(third_column)
    third_layout.setContentsMargins(4, 0, 0, 0)
    third_layout.addWidget(QLabel("Folders and items", third_column))
    tree = QTreeWidget()
    tree.setObjectName("viewsTree")
    tree.setHeaderLabels(["Name", "Count", "Type"])
    root = QTreeWidgetItem(tree, ["Media library", "28 items", "Folder"])
    root.setIcon(0, QIcon.fromTheme("folder"))
    shows = QTreeWidgetItem(root, ["Shows", "21 items", "Folder"])
    shows.setIcon(0, QIcon.fromTheme("folder"))
    favorite = QTreeWidgetItem(shows, ["The Last Garden", "24 episodes", "Show"])
    favorite.setCheckState(0, Qt.CheckState.Checked)
    QTreeWidgetItem(root, ["Movies", "7 items", "Folder"])
    root.setExpanded(True)
    shows.setExpanded(True)
    third_layout.addWidget(tree, 1)
    third_layout.addWidget(QLabel("Editable table cells:", third_column))
    table = QTableWidget(4, 4, third_column)
    table.setObjectName("editableStatusTable")
    table.setHorizontalHeaderLabels(["ID", "Title", "Rating", "Status"])
    table.verticalHeader().setVisible(False)
    table.horizontalHeader().setSectionResizeMode(QHeaderView.ResizeMode.Stretch)
    table.setItemDelegateForColumn(3, StatusCellDelegate(table))
    rows = (
        ("tt01", "Example Series A", 8.7, "Running"),
        ("tt02", "Example Movie: Part Two", 8.6, "Ended"),
        ("tt03", "Example Series F", 9.1, "Completed"),
        ("tt04", "Boring Film", 4.8, "Archived"),
    )
    statuses = ["Running", "Ended", "Completed", "Archived"]
    for row_index, (identifier, title, rating, status) in enumerate(rows):
        table.setItem(row_index, 0, QTableWidgetItem(identifier))
        table.setItem(row_index, 1, QTableWidgetItem(title))
        score = QTableWidgetItem(f"{rating:.1f}")
        score.setForeground(QColor("white"))
        score.setTextAlignment(Qt.AlignmentFlag.AlignCenter)
        table.setItem(row_index, 2, score)
        status_item = QTableWidgetItem(status)
        status_item.setFlags(
            status_item.flags() & ~Qt.ItemFlag.ItemIsEditable
        )
        table.setItem(row_index, 3, status_item)
        status_combo = QComboBox(table)
        status_combo.addItems(statuses)
        status_combo.setCurrentText(status)
        status_combo.currentTextChanged.connect(status_item.setText)
        table.setCellWidget(row_index, 3, status_combo)
    table.verticalHeader().setSectionResizeMode(QHeaderView.ResizeMode.ResizeToContents)
    table.horizontalHeader().setSectionResizeMode(3, QHeaderView.ResizeMode.ResizeToContents)
    third_layout.addWidget(table, 1)
    splitter.addWidget(third_column)
    splitter.setSizes([400, 420, 500])
    layout.addWidget(splitter, 1)

    controller = SearchListController(search, standard_list, page)
    controller.activated.connect(
        lambda index: window._note(f"Selected list row {index.row()}")
    )

    search.filterQueued.connect(
        lambda: filtered_model.setFilterFixedString(search.text())
    )
    copy_selected.clicked.connect(
        lambda: copy_selected_rows(window, standard_list, DesktopActions)
    )
    view_mode.clicked.connect(lambda: toggle_list_mode(window, standard_list))
    return page


def copy_selected_rows(window, view: QListView, gallery_actions) -> None:
    if gallery_actions.copySelectedRowsText(view):
        window._note("Copied selected list rows to clipboard")


def toggle_list_mode(window, view: QListView) -> None:
    icon_mode = view.viewMode() == QListView.ViewMode.IconMode
    view.setViewMode(
        QListView.ViewMode.ListMode if icon_mode else QListView.ViewMode.IconMode
    )
    window._note(f"Switched view mode to: {'ListMode' if icon_mode else 'IconMode'}")


def on_interactive_action(window, index: QModelIndex, action_id: int) -> None:
    action_name = {
        InteractiveCardDelegate.PLAY: "Play",
        InteractiveCardDelegate.PIN: "Pin",
        InteractiveCardDelegate.DELETE: "Delete",
    }.get(action_id, "Unknown")
    window._note(f"Card action '{action_name}' fired on row {index.row()}")
