"""Python implementation of the style debugger's live widget inspector."""

from __future__ import annotations

import os

from PySide6.QtCore import QEvent, QPoint, QRect, Qt, QTimer
from PySide6.QtGui import QColor, QCursor, QFont, QGuiApplication, QPainter, QPen
from PySide6.QtWidgets import (
    QAbstractButton,
    QApplication,
    QDialog,
    QFrame,
    QHeaderView,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QMenu,
    QPushButton,
    QTreeWidget,
    QTreeWidgetItem,
    QVBoxLayout,
    QWidget,
)

import commonui
from commonui_widgets import ColorRole, ThemeTools, SmallButton


def _widget_class(widget: QWidget) -> str:
    return widget.metaObject().className()


def _widget_label(widget: QWidget) -> str:
    if widget.objectName():
        return widget.objectName()
    detail = ""
    if isinstance(widget, QLabel):
        detail = widget.text()
    elif isinstance(widget, QAbstractButton):
        detail = widget.text()
    elif isinstance(widget, QLineEdit):
        detail = widget.placeholderText()
    if not detail:
        detail = widget.windowTitle()
    detail = " ".join(detail.replace("&", "").split())
    if len(detail) > 40:
        detail = detail[:39] + "…"
    return f"{_widget_class(widget)} — {detail}" if detail else _widget_class(widget)


def _set_subtree_hidden(item: QTreeWidgetItem, hidden: bool) -> None:
    item.setHidden(hidden)
    for index in range(item.childCount()):
        _set_subtree_hidden(item.child(index), hidden)


class _HighlightOverlay(QWidget):
    def paintEvent(self, _event) -> None:  # noqa: N802 - Qt override
        painter = QPainter(self)
        painter.setRenderHint(QPainter.RenderHint.Antialiasing, False)
        painter.setBrush(Qt.BrushStyle.NoBrush)
        painter.setPen(QPen(ThemeTools.themeColor(ColorRole.ErrorText), 1))
        painter.drawRect(self.rect().adjusted(0, 0, -1, -1))


class _RuntimePropertiesDialog(QDialog):
    _PALETTE_ROLES = (
        "Window",
        "WindowText",
        "Base",
        "AlternateBase",
        "Text",
        "Button",
        "ButtonText",
        "BrightText",
        "Highlight",
        "HighlightedText",
        "PlaceholderText",
        "ToolTipBase",
        "ToolTipText",
    )
    _ENVIRONMENT = (
        "QT_SCALE_FACTOR",
        "QT_SCREEN_SCALE_FACTORS",
        "QT_AUTO_SCREEN_SCALE_FACTOR",
        "QT_ENABLE_HIGHDPI_SCALING",
        "QT_FONT_DPI",
        "QT_QPA_PLATFORM",
        "QT_QPA_PLATFORMTHEME",
        "QT_STYLE_OVERRIDE",
        "QT_QUICK_CONTROLS_STYLE",
        "QT_COLOR_SCHEME",
        "DESKTOP_SESSION",
        "XDG_CURRENT_DESKTOP",
    )

    def __init__(self, inspected: QWidget, parent: QWidget):
        super().__init__(parent, Qt.WindowType.Tool)
        self.setObjectName("widgetPropertiesDialog")
        self.setWindowTitle("Runtime Qt values")
        self.setAttribute(Qt.WidgetAttribute.WA_DeleteOnClose)
        self.resize(520, 620)
        self._inspected: QWidget | None = inspected
        self._subtitle = QLabel(self)
        self._subtitle.setObjectName("widgetPropertiesSubtitle")
        self._subtitle.setWordWrap(True)
        commonui.variant(self._subtitle, "hint")
        self._tree = QTreeWidget(self)
        self._tree.setObjectName("widgetPropertiesTree")
        self._tree.setColumnCount(2)
        self._tree.setHeaderLabels(["Variable", "Value"])
        self._tree.setAllColumnsShowFocus(True)
        self._tree.setUniformRowHeights(True)
        self._tree.setAlternatingRowColors(False)
        self._tree.setRootIsDecorated(True)
        self._tree.header().setSectionResizeMode(0, QHeaderView.ResizeMode.ResizeToContents)
        self._tree.header().setSectionResizeMode(1, QHeaderView.ResizeMode.Stretch)
        self._tree.setEditTriggers(QTreeWidget.EditTrigger.NoEditTriggers)
        self._tree.setContextMenuPolicy(Qt.ContextMenuPolicy.CustomContextMenu)
        self._tree.customContextMenuRequested.connect(self._show_context_menu)
        # The type scale belongs to the shared style, not to a per-widget rule.
        commonui.set_text_style(
            self._tree, commonui.ColorRole.PrimaryText, commonui.FontScale.Md
        )
        layout = QVBoxLayout(self)
        layout.setContentsMargins(8, 8, 8, 8)
        layout.setSpacing(6)
        layout.addWidget(self._subtitle)
        layout.addWidget(self._tree, 1)
        inspected.destroyed.connect(self.close)
        self._timer = QTimer(self)
        self._timer.setInterval(400)
        self._timer.timeout.connect(self.refreshValues)
        self._timer.start()
        self.refreshValues()

    @staticmethod
    def _rect_text(rect: QRect) -> str:
        return f"{rect.x()},{rect.y()} {rect.width()}×{rect.height()}"

    @staticmethod
    def _value_text(value) -> str:
        if isinstance(value, QColor):
            if not value.isValid():
                return "—"
            if value.alpha() == 255:
                return value.name(QColor.NameFormat.HexArgb).upper()
            return f"{value.name(QColor.NameFormat.HexRgb).upper()} ({round(value.alphaF() * 100)}% alpha)"
        if isinstance(value, QFont):
            return (
                f"{value.family()} {value.pointSizeF():.1f}pt "
                f"({value.pixelSize()}px, weight {value.weight()})"
            )
        if isinstance(value, QRect):
            return _RuntimePropertiesDialog._rect_text(value)
        if hasattr(value, "width") and hasattr(value, "height"):
            try:
                return f"{value.width()}×{value.height()}"
            except TypeError:
                pass
        if hasattr(value, "x") and hasattr(value, "y"):
            try:
                return f"{value.x()},{value.y()}"
            except TypeError:
                pass
        text = str(value)
        return text if text else f"({type(value).__name__})"

    def _properties(self, widget: QWidget) -> list[tuple[str, str, str]]:
        rows: list[tuple[str, str, str]] = []

        def add(section: str, name: str, value) -> None:
            rows.append((section, name, self._value_text(value)))

        runtime = "Runtime"
        add(runtime, "class", _widget_class(widget))
        add(runtime, "objectName", widget.objectName() or "(unnamed)")
        add(runtime, "visible", str(widget.isVisible()).lower())
        add(runtime, "enabled", str(widget.isEnabled()).lower())
        add(runtime, "hasFocus", str(widget.hasFocus()).lower())
        add(runtime, "geometry", widget.geometry())
        add(runtime, "frameGeometry", widget.frameGeometry())
        add(runtime, "globalPosition", widget.mapToGlobal(QPoint(0, 0)))
        add(runtime, "sizeHint", widget.sizeHint())
        add(runtime, "minimumSizeHint", widget.minimumSizeHint())
        add(runtime, "sizePolicy", widget.sizePolicy())
        add(runtime, "font", widget.font())
        add(runtime, "devicePixelRatio", f"{widget.devicePixelRatioF():.2f}")
        parent = widget.parentWidget()
        add(runtime, "parent", _widget_label(parent) if parent else "—")
        add(runtime, "children", len(widget.findChildren(QWidget, options=Qt.FindChildOption.FindDirectChildrenOnly)))

        palette = widget.palette()
        for role_name in self._PALETTE_ROLES:
            role = getattr(palette.ColorRole, role_name, None)
            if role is not None:
                add("Palette", role_name, palette.color(role))

        meta = widget.metaObject()
        covered = {
            "class", "objectName", "visible", "enabled", "geometry", "frameGeometry",
            "sizeHint", "minimumSizeHint", "sizePolicy", "font",
        }
        for index in range(meta.propertyCount()):
            prop = meta.property(index)
            raw_name = prop.name()
            name = (
                raw_name
                if isinstance(raw_name, str)
                else bytes(raw_name).decode(errors="replace")
            )
            if name in covered or not prop.isReadable():
                continue
            try:
                add("Qt properties", name, prop.read(widget))
            except (RuntimeError, TypeError):
                continue

        for raw_name in sorted(widget.dynamicPropertyNames()):
            name = bytes(raw_name).decode(errors="replace")
            add("Dynamic properties", name, widget.property(name))

        app = QApplication.instance()
        add("Qt runtime", "application style", app.style().objectName() if app else "—")
        add("Qt runtime", "platform", QGuiApplication.platformName())
        add("Qt runtime", "ui scale", f"{int(round(float(app.style().property('uiScale') or 1.0) * 100))}%")
        add("Qt runtime", "theme base font", f"{ThemeTools.currentThemeConfig().baseFontPx}px")
        for name in self._ENVIRONMENT:
            if os.environ.get(name):
                add("Qt runtime", name, os.environ[name])
        return rows

    def setInspectedWidget(self, widget: QWidget) -> None:  # noqa: N802 - Qt naming parity
        if self._inspected is not widget:
            if self._inspected:
                try:
                    self._inspected.destroyed.disconnect(self.close)
                except (RuntimeError, TypeError):
                    pass
            self._inspected = widget
            widget.destroyed.connect(self.close)
            self._update_title()
        self.refreshValues()

    def _update_title(self) -> None:
        if self._inspected is None:
            self.setWindowTitle("Runtime Qt values")
            self._subtitle.setText("The inspected widget no longer exists.")
            return
        label = f"{self._inspected.objectName()} ({_widget_class(self._inspected)})" if self._inspected.objectName() else _widget_class(self._inspected)
        self.setWindowTitle(f"Runtime Qt values — {label}")
        self._subtitle.setText(
            f"Live values for <b>{label}</b> — refresh every 400 ms. "
            "Right-click a value to copy it."
        )
        commonui.variant(self._subtitle, "hint")

    def showAt(self, position: QPoint) -> None:  # noqa: N802 - Qt naming parity
        screen = QGuiApplication.screenAt(position) or QGuiApplication.primaryScreen()
        bounds = screen.availableGeometry() if screen else QRect(0, 0, 1920, 1080)
        margin = 12
        x = position.x() + 16
        y = position.y() + 16
        if x + self.width() > bounds.right() - margin:
            x = position.x() - self.width() - 16
        if y + self.height() > bounds.bottom() - margin:
            y = position.y() - self.height() - 16
        x = max(bounds.left() + margin, min(x, bounds.right() - self.width() - margin))
        y = max(bounds.top() + margin, min(y, bounds.bottom() - self.height() - margin))
        self.move(x, y)
        self.show()
        self.raise_()
        self.activateWindow()

    def refreshValues(self) -> None:  # noqa: N802 - Qt naming parity
        if not self._inspected:
            self._update_title()
            return
        self._update_title()
        scroll = self._tree.verticalScrollBar().value()
        current = self._tree.currentItem()
        current_section = current.parent().text(0) if current and current.parent() else ""
        current_name = current.text(0) if current else ""
        self._tree.clear()
        sections: dict[str, QTreeWidgetItem] = {}
        selected = None
        for section, name, value in self._properties(self._inspected):
            if section not in sections:
                group = QTreeWidgetItem(self._tree, [section])
                group.setFirstColumnSpanned(True)
                group.setFlags(Qt.ItemFlag.ItemIsEnabled)
                font = group.font(0)
                font.setBold(True)
                group.setFont(0, font)
                group.setExpanded(True)
                sections[section] = group
            item = QTreeWidgetItem(sections[section], [name, " ".join(value.split())])
            item.setToolTip(1, value)
            if section == current_section and name == current_name:
                selected = item
        self._tree.expandAll()
        if selected:
            self._tree.setCurrentItem(selected)
        self._tree.verticalScrollBar().setValue(scroll)

    def _show_context_menu(self, position: QPoint) -> None:
        item = self._tree.itemAt(position)
        if not item or not item.text(0):
            return
        menu = QMenu(self)
        copy = menu.addAction("Copy value")
        copy.triggered.connect(lambda: QApplication.clipboard().setText(item.text(1)))
        menu.exec(self._tree.viewport().mapToGlobal(position))


class WidgetInspectorDialog(QDialog):
    """Widget tree with filtering, live highlighting, component picking, and details."""

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("widgetDebugDialog")
        self.setWindowTitle("Component debug tree")
        self.resize(720, 620)
        self._picking = False
        self._highlighted: QWidget | None = None
        self._overlay: _HighlightOverlay | None = None
        self._properties_dialog: _RuntimePropertiesDialog | None = None

        layout = QVBoxLayout(self)
        layout.setContentsMargins(8, 8, 8, 8)
        layout.setSpacing(6)
        self._hint = QLabel(self)
        commonui.variant(self._hint, "hint")
        layout.addWidget(self._hint)
        self._filter = QLineEdit(self)
        self._filter.setObjectName("widgetDebugFilter")
        self._filter.setPlaceholderText("Filter by name, class or text…")
        self._filter.setClearButtonEnabled(True)
        self._filter.textChanged.connect(self._apply_filter)
        layout.addWidget(self._filter)
        self._tree = QTreeWidget(self)
        self._tree.setObjectName("widgetDebugTree")
        self._tree.setColumnCount(3)
        self._tree.setHeaderLabels(["Widget", "Class", "Geometry"])
        self._tree.setAllColumnsShowFocus(True)
        self._tree.setUniformRowHeights(True)
        self._tree.header().setSectionResizeMode(0, QHeaderView.ResizeMode.Stretch)
        self._tree.header().setSectionResizeMode(1, QHeaderView.ResizeMode.ResizeToContents)
        self._tree.header().setSectionResizeMode(2, QHeaderView.ResizeMode.ResizeToContents)
        commonui.set_text_style(
            self._tree, commonui.ColorRole.PrimaryText, commonui.FontScale.Base
        )
        self._tree.currentItemChanged.connect(self._current_item_changed)
        self._tree.itemDoubleClicked.connect(self._show_runtime_values)
        layout.addWidget(self._tree, 1)

        buttons = QHBoxLayout()
        self._picker = SmallButton("Pick component", self)
        self._picker.setObjectName("widgetDebugPicker")
        self._picker.setCheckable(True)
        self._picker.setToolTip("Click, then click any widget in the application to select it (Esc cancels).")
        self._picker.toggled.connect(self._set_picking)
        buttons.addWidget(self._picker)
        buttons.addStretch(1)
        refresh = SmallButton("Refresh", self)
        refresh.clicked.connect(self.refresh)
        close = SmallButton("Close", self)
        close.clicked.connect(self.close)
        buttons.addWidget(refresh)
        buttons.addWidget(close)
        layout.addLayout(buttons)
        self._update_hint()
        self.refresh()

    def _update_hint(self) -> None:
        if self._picking:
            self._hint.setText("Click a component to inspect it — Esc cancels.")
        else:
            color = ThemeTools.themeColor(ColorRole.ErrorText).name().upper()
            self._hint.setText(
                f"Pick a widget to outline it with the {color} debug border. "
                "Double-click a row for its live runtime values."
            )

    def refresh(self) -> None:
        self._clear_overlay()
        self._tree.clear()
        items: dict[QWidget, QTreeWidgetItem] = {}
        widgets = []
        for widget in QApplication.allWidgets():
            if widget is self or self.isAncestorOf(widget):
                continue
            item = QTreeWidgetItem(
                [
                    _widget_label(widget),
                    _widget_class(widget),
                    f"{widget.width()}x{widget.height()} at {widget.x()},{widget.y()}",
                ]
            )
            item.setData(0, Qt.ItemDataRole.UserRole, widget)
            items[widget] = item
            widgets.append(widget)
        for widget in widgets:
            item = items[widget]
            parent_item = items.get(widget.parentWidget())
            if parent_item:
                parent_item.addChild(item)
            else:
                self._tree.addTopLevelItem(item)
        self._tree.expandToDepth(0)
        self._apply_filter(self._filter.text())

    def _filter_item(self, item: QTreeWidgetItem, needle: str) -> bool:
        child_matches = False
        for index in range(item.childCount()):
            child_matches = self._filter_item(item.child(index), needle) or child_matches
        self_matches = (
            not needle
            or needle.casefold() in item.text(0).casefold()
            or needle.casefold() in item.text(1).casefold()
        )
        if self_matches:
            _set_subtree_hidden(item, False)
            return True
        item.setHidden(not child_matches)
        if child_matches:
            item.setExpanded(True)
        return child_matches

    def _apply_filter(self, text: str) -> None:
        needle = text.strip()
        for index in range(self._tree.topLevelItemCount()):
            self._filter_item(self._tree.topLevelItem(index), needle)

    def _current_item_changed(self, current, _previous) -> None:
        widget = current.data(0, Qt.ItemDataRole.UserRole) if current else None
        self._highlight(widget if isinstance(widget, QWidget) else None)

    def _highlight(self, widget: QWidget | None) -> None:
        if widget is self._highlighted:
            return
        self._clear_overlay()
        if not widget or widget is self or self.isAncestorOf(widget):
            return
        overlay = _HighlightOverlay(widget)
        overlay.setObjectName("widgetDebugHighlight")
        overlay.setAttribute(Qt.WidgetAttribute.WA_TransparentForMouseEvents)
        overlay.setAttribute(Qt.WidgetAttribute.WA_NoSystemBackground)
        overlay.setAutoFillBackground(False)
        overlay.setGeometry(widget.rect())
        overlay.show()
        overlay.raise_()
        widget.installEventFilter(self)
        self._highlighted = widget
        self._overlay = overlay

    def _clear_overlay(self) -> None:
        if self._highlighted:
            try:
                self._highlighted.removeEventFilter(self)
            except RuntimeError:
                pass
        if self._overlay:
            self._overlay.setParent(None)
            self._overlay.deleteLater()
        self._highlighted = None
        self._overlay = None

    def _find_item(self, root: QTreeWidgetItem | None, widget: QWidget):
        if not root:
            return None
        if root.data(0, Qt.ItemDataRole.UserRole) is widget:
            return root
        for index in range(root.childCount()):
            found = self._find_item(root.child(index), widget)
            if found:
                return found
        return None

    def _item_for_widget(self, widget: QWidget):
        for index in range(self._tree.topLevelItemCount()):
            found = self._find_item(self._tree.topLevelItem(index), widget)
            if found:
                return found
        return None

    def _set_picking(self, picking: bool) -> None:
        if picking == self._picking:
            return
        self._picking = picking
        if picking:
            QApplication.setOverrideCursor(Qt.CursorShape.CrossCursor)
            QApplication.instance().installEventFilter(self)
        else:
            QApplication.restoreOverrideCursor()
            QApplication.instance().removeEventFilter(self)
        self._update_hint()

    def _pick_widget(self, widget: QWidget | None) -> None:
        self._set_picking(False)
        if not widget or widget is self or self.isAncestorOf(widget):
            return
        self.refresh()
        item = self._item_for_widget(widget)
        if item:
            self._tree.scrollToItem(item)
            self._tree.setCurrentItem(item)
            item.setExpanded(True)
        else:
            self._highlight(widget)
        self.raise_()
        self.activateWindow()

    def _show_runtime_values(self, item: QTreeWidgetItem, _column: int = 0) -> None:
        widget = item.data(0, Qt.ItemDataRole.UserRole)
        if not isinstance(widget, QWidget):
            return
        if self._properties_dialog is None:
            self._properties_dialog = _RuntimePropertiesDialog(widget, self)
        else:
            self._properties_dialog.setInspectedWidget(widget)
        self._properties_dialog.showAt(QCursor.pos())

    def eventFilter(self, watched, event) -> bool:  # noqa: N802 - Qt override
        if self._picking:
            if event.type() == QEvent.Type.KeyPress and event.key() == Qt.Key.Key_Escape:
                self._set_picking(False)
                return True
            if event.type() in (QEvent.Type.MouseButtonPress, QEvent.Type.MouseButtonRelease):
                if event.button() != Qt.MouseButton.LeftButton:
                    return False
                hit = QApplication.widgetAt(event.globalPosition().toPoint())
                if hit is None and isinstance(watched, QWidget):
                    hit = watched
                while hit and hit.objectName() == "widgetDebugHighlight":
                    hit = hit.parentWidget()
                if hit is self or (hit and self.isAncestorOf(hit)):
                    self._set_picking(False)
                    return False
                if hit:
                    if event.type() == QEvent.Type.MouseButtonRelease:
                        self._pick_widget(hit)
                    return True

        if self._highlighted and watched is self._highlighted and self._overlay:
            if event.type() in (QEvent.Type.Resize, QEvent.Type.Move):
                self._overlay.setGeometry(self._highlighted.rect())
                self._overlay.raise_()
            elif event.type() == QEvent.Type.Show:
                self._overlay.show()
                self._overlay.raise_()
            elif event.type() == QEvent.Type.Hide:
                self._overlay.hide()
            elif event.type() == QEvent.Type.Destroy:
                self._highlighted = None
                self._overlay = None
                return False
        return super().eventFilter(watched, event)

    def closeEvent(self, event) -> None:  # noqa: N802 - Qt override
        self._set_picking(False)
        self._clear_overlay()
        super().closeEvent(event)
