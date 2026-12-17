"""Python UI for editing the CommonQt theme through its native config API."""

from __future__ import annotations

import time

import commonui
from PySide6.QtCore import Qt, Signal
from PySide6.QtGui import QColor, QKeySequence, QShortcut, QUndoCommand, QUndoStack
from PySide6.QtWidgets import (
    QApplication,
    QDialog,
    QDoubleSpinBox,
    QGridLayout,
    QHBoxLayout,
    QLabel,
    QPushButton,
    QScrollArea,
    QSpinBox,
    QVBoxLayout,
    QWidget,
)

from commonui_widgets import ColorRole, FormField, ThemeTools, SmallButton, ThemeConfig


def _copy_config(source: ThemeConfig) -> ThemeConfig:
    copied = ThemeConfig()
    copied.colors = dict(source.colors)
    copied.scoreColors = dict(source.scoreColors)
    copied.baseFontPx = source.baseFontPx
    copied.hintIndentPx = source.hintIndentPx
    copied.cornerRadiusPx = source.cornerRadiusPx
    copied.controlHeightPx = source.controlHeightPx
    copied.tableRowHeightPx = source.tableRowHeightPx
    copied.codeFontPx = source.codeFontPx
    return copied


class _ThemeChangeCommand(QUndoCommand):
    def __init__(self, editor, before: ThemeConfig, after: ThemeConfig, title: str, merge_key: int):
        super().__init__(title)
        self.editor = editor
        self.before = _copy_config(before)
        self.after = _copy_config(after)
        self.merge_key = merge_key
        self.changed_at = time.monotonic()
        self.first_redo = True

    def id(self) -> int:  # noqa: N802 - Qt override
        return 1

    def mergeWith(self, other) -> bool:  # noqa: N802 - Qt override
        if (
            not isinstance(other, _ThemeChangeCommand)
            or self.merge_key < 0
            or self.merge_key != other.merge_key
            or time.monotonic() - self.changed_at > 1.2
        ):
            return False
        self.after = _copy_config(other.after)
        self.changed_at = time.monotonic()
        return True

    def undo(self) -> None:
        self.editor._apply_config(self.before)

    def redo(self) -> None:
        if self.first_redo:
            self.first_redo = False
            return
        self.editor._apply_config(self.after)


class _ThemeDiffDialog(QDialog):
    def __init__(self, changes, config_path: str, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("themeDiffDialog")
        self.setWindowTitle("Save theme")
        self.resize(620, 560)

        root = QVBoxLayout(self)
        root.setContentsMargins(12, 12, 12, 12)
        root.setSpacing(10)
        intro = QLabel(f"These settings differ from {config_path}:", self)
        intro.setWordWrap(True)
        intro.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
        root.addWidget(intro)

        scroll = QScrollArea(self)
        scroll.setWidgetResizable(True)
        content = QWidget(scroll)
        grid = QGridLayout(content)
        grid.setContentsMargins(2, 2, 2, 2)
        grid.setHorizontalSpacing(10)
        grid.setVerticalSpacing(6)
        for column, title in enumerate(("Setting", "Before", "After")):
            label = QLabel(title, content)
            commonui.variant(label, "section")
            grid.addWidget(label, 0, column)

        for row, change in enumerate(changes, start=1):
            grid.addWidget(QLabel(change.label, content), row, 0)
            grid.addWidget(self._value_chip(change.before, change.beforeColor, content), row, 1)
            grid.addWidget(self._value_chip(change.after, change.afterColor, content), row, 2)
        grid.setColumnStretch(0, 1)
        scroll.setWidget(content)
        root.addWidget(scroll, 1)

        buttons = QHBoxLayout()
        buttons.addStretch(1)
        cancel = QPushButton("Cancel", self)
        cancel.setObjectName("themeDiffCancel")
        confirm = QPushButton("Save theme", self)
        confirm.setObjectName("themeDiffConfirm")
        commonui.variant(confirm, "success")
        confirm.setDefault(True)
        cancel.clicked.connect(self.reject)
        confirm.clicked.connect(self.accept)
        buttons.addWidget(cancel)
        buttons.addWidget(confirm)
        root.addLayout(buttons)

    @staticmethod
    def _value_chip(text: str, color: QColor, parent: QWidget) -> QLabel:
        chip = QLabel(text, parent)
        chip.setAlignment(Qt.AlignmentFlag.AlignCenter)
        chip.setMinimumWidth(90)
        # Scalar values use the shared small bold body style; a colour chip gets
        # its own data colours below.
        commonui.set_text_style(
            chip, commonui.ColorRole.PrimaryText, commonui.FontScale.Xs, True
        )
        if color.isValid():
            commonui.instance_colors(
                chip,
                color,
                ThemeTools.themeColor(ColorRole.Border),
                ThemeTools.contrastTextColor(color),
            )
        else:
            commonui.variant(chip, "title")
        return chip


class ThemeEditorWindow(QDialog):
    """Modeless theme editor with immediate native preview, undo, and save review."""

    statusMessage = Signal(str, bool)

    _METRICS = (
        ("baseFontPx", "Base font size:", "themeBaseFont", 9, 24),
        ("hintIndentPx", "Help text indent:", "themeHintIndent", 0, 40),
        ("cornerRadiusPx", "Corner radius:", "themeCornerRadius", 0, 24),
        ("controlHeightPx", "Control height:", "themeControlHeight", 16, 48),
        ("tableRowHeightPx", "Table row height:", "themeTableRowHeight", 0, 64),
        ("codeFontPx", "Code font size:", "themeCodeFontSize", 9, 32),
    )
    _METRIC_TOOLTIPS = {
        "cornerRadiusPx": "Corner radius shared by inputs, buttons, lists and menus",
        "controlHeightPx": "Height of compact controls and SmallButton",
        "tableRowHeightPx": "Fixed table row height; automatic follows the font",
        "codeFontPx": "Code font size in editors, diffs and code previews",
    }

    def __init__(self, parent: QWidget | None = None):
        super().__init__(parent)
        self.setObjectName("themeEditorWindow")
        self.setWindowTitle("Theme editor")
        self.setModal(False)
        self._updating = False
        self._color_buttons: dict[str, QPushButton] = {}
        self._score_rows: list[dict] = []
        self._next_score_id = 0
        self._undo_stack = QUndoStack(self)

        root = QVBoxLayout(self)
        root.setContentsMargins(12, 12, 12, 12)
        root.setSpacing(10)
        title = QLabel("Common UI theme", self)
        commonui.variant(title, "title")
        root.addWidget(title)

        intro = QLabel(
            f"Shared by every app: {ThemeTools.themeConfigPath()}\n"
            "Every change is previewed instantly. "
            "The theme file is only written when you save.",
            self,
        )
        intro.setWordWrap(True)
        intro.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
        commonui.variant(intro, "hint")
        root.addWidget(intro)

        self._dirty_label = QLabel(self)
        self._dirty_label.setObjectName("themeDirtyLabel")
        root.addWidget(self._dirty_label)

        self._spins: dict[str, QSpinBox] = {}
        first_row = QHBoxLayout()
        first_row.setSpacing(10)
        second_row = QHBoxLayout()
        second_row.setSpacing(10)
        for index, (field, label, name, minimum, maximum) in enumerate(self._METRICS):
            spin = QSpinBox(self)
            spin.setObjectName(name)
            spin.setRange(minimum, maximum)
            spin.setSuffix(" px")
            if field == "tableRowHeightPx":
                spin.setSpecialValueText("automatic")
            tooltip = self._METRIC_TOOLTIPS.get(field)
            if tooltip is not None:
                spin.setToolTip(tooltip)
            self._spins[field] = spin
            form_field = FormField(label, spin, self)
            row = first_row if index < 3 else second_row
            row.addWidget(form_field)
            spin.valueChanged.connect(
                lambda _value, title=label.rstrip(":"), merge_key=100 + index: self._preview(
                    title, merge_key
                )
            )
        root.addLayout(first_row)
        root.addLayout(second_row)

        scroll = QScrollArea(self)
        scroll.setWidgetResizable(True)
        content = QWidget(scroll)
        content_layout = QVBoxLayout(content)
        content_layout.setContentsMargins(0, 0, 0, 0)
        content_layout.setSpacing(12)

        colors_title = QLabel("Colours", content)
        commonui.variant(colors_title, "section")
        content_layout.addWidget(colors_title)
        colors_grid = QGridLayout()
        colors_grid.setContentsMargins(0, 0, 0, 0)
        colors_grid.setHorizontalSpacing(10)
        colors_grid.setVerticalSpacing(4)
        for index, token in enumerate(ThemeTools.themeColorTokenNames()):
            label = ThemeTools.themeColorTokenLabel(token)
            colors_grid.addWidget(QLabel(label, content), index, 0)
            button = QPushButton(content)
            button.setObjectName(f"themeSwatch_{token}")
            button.setMinimumWidth(120)
            self._color_buttons[token] = button
            button.clicked.connect(lambda _checked=False, key=token: self._pick_color(key))
            colors_grid.addWidget(button, index, 1)
        content_layout.addLayout(colors_grid)

        score_heading = QHBoxLayout()
        score_heading.setContentsMargins(0, 0, 0, 0)
        score_title = QLabel("Score colours", content)
        commonui.variant(score_title, "section")
        score_heading.addWidget(score_title)
        score_heading.addStretch(1)
        add_score = SmallButton("+ Add threshold", content)
        add_score.setObjectName("themeAddScoreColor")
        commonui.variant(add_score, "dashedAdd")
        add_score.clicked.connect(self._add_score_row)
        score_heading.addWidget(add_score)
        content_layout.addLayout(score_heading)
        score_container = QWidget(content)
        self._score_container_layout = QVBoxLayout(score_container)
        self._score_container_layout.setContentsMargins(0, 0, 0, 0)
        self._score_container_layout.setSpacing(4)
        content_layout.addWidget(score_container)
        content_layout.addStretch(1)
        scroll.setWidget(content)
        root.addWidget(scroll, 1)

        actions = QHBoxLayout()
        self._save_button = QPushButton("Save theme…", self)
        self._save_button.setObjectName("themeSaveButton")
        commonui.variant(self._save_button, "success")
        reload_button = QPushButton("Reload from File", self)
        commonui.variant(reload_button, "muted")
        reset_button = QPushButton("Reset to Defaults", self)
        commonui.variant(reset_button, "danger")
        undo_button = SmallButton("Undo", self)
        redo_button = SmallButton("Redo", self)
        undo_button.setEnabled(False)
        redo_button.setEnabled(False)
        actions.addWidget(self._save_button)
        actions.addWidget(reload_button)
        actions.addWidget(reset_button)
        actions.addSpacing(12)
        actions.addWidget(undo_button)
        actions.addWidget(redo_button)
        actions.addStretch(1)
        root.addLayout(actions)

        self._save_button.clicked.connect(self.saveToFile)
        reload_button.clicked.connect(self.reloadFromFile)
        reset_button.clicked.connect(self.resetToDefaults)
        undo_button.clicked.connect(self._undo_stack.undo)
        redo_button.clicked.connect(self._undo_stack.redo)
        self._undo_stack.canUndoChanged.connect(undo_button.setEnabled)
        self._undo_stack.canRedoChanged.connect(redo_button.setEnabled)

        # Same keyboard contract as the C++ editor: Ctrl+Z / Ctrl+Shift+Z.
        undo_shortcut = QShortcut(QKeySequence.StandardKey.Undo, self)
        undo_shortcut.activated.connect(self._undo_stack.undo)
        redo_shortcut = QShortcut(QKeySequence.StandardKey.Redo, self)
        redo_shortcut.activated.connect(self._undo_stack.redo)

        self._refresh_controls(ThemeTools.currentThemeConfig())
        self._update_dirty_state()

    def _config_from_controls(self) -> ThemeConfig:
        config = ThemeConfig()
        config.colors = dict(self._colors)
        config.scoreColors = {
            row["spin"].value(): row["color"]
            for row in self._score_rows
            if row["color"].isValid()
        }
        for field, spin in self._spins.items():
            setattr(config, field, spin.value())
        return config

    def _refresh_controls(self, config: ThemeConfig) -> None:
        self._updating = True
        self._colors = dict(config.colors)
        for field, spin in self._spins.items():
            spin.setValue(getattr(config, field))
        for token, button in self._color_buttons.items():
            self._refresh_swatch(token, button)
        for row in self._score_rows:
            self._score_container_layout.removeWidget(row["widget"])
            row["widget"].setParent(None)
            row["widget"].deleteLater()
        self._score_rows.clear()
        while self._score_container_layout.count():
            item = self._score_container_layout.takeAt(0)
            if item.widget():
                item.widget().deleteLater()
        for threshold, color in sorted(dict(config.scoreColors).items()):
            self._create_score_row(float(threshold), color)
        self._updating = False
        self._update_dirty_state()

    def _refresh_swatch(self, token: str, button: QPushButton) -> None:
        color = self._colors[token]
        button.setText(color.name().upper())
        commonui.instance_colors(
            button,
            color,
            ThemeTools.themeColor(ColorRole.Border),
            ThemeTools.contrastTextColor(color),
        )

    def _pick_color(self, token: str) -> None:
        color = ThemeTools.pickColor(
            self._colors[token], self, f"Choose {ThemeTools.themeColorTokenLabel(token)}"
        )
        if color.isValid():
            self._colors[token] = color
            self._refresh_swatch(token, self._color_buttons[token])
            self._preview(f"Change {ThemeTools.themeColorTokenLabel(token)}")

    def _create_score_row(self, threshold: float, color: QColor) -> None:
        row_widget = QWidget(self)
        row_widget.setObjectName("themeScoreRow")
        row_layout = QHBoxLayout(row_widget)
        row_layout.setContentsMargins(0, 0, 0, 0)
        row_layout.setSpacing(8)
        row_layout.addWidget(QLabel(">=", row_widget))
        spin = QDoubleSpinBox(row_widget)
        spin.setObjectName(f"themeScoreThreshold_{self._next_score_id}")
        spin.setProperty("id", self._next_score_id)
        self._next_score_id += 1
        spin.setRange(0.01, 100.0)
        spin.setDecimals(2)
        spin.setSingleStep(0.5)
        spin.setMinimumWidth(90)
        spin.setValue(threshold)
        row_layout.addWidget(spin)
        swatch = QPushButton(row_widget)
        swatch.setObjectName(f"themeScoreSwatch_{self._next_score_id}")
        swatch.setMinimumWidth(120)
        row_layout.addWidget(swatch, 1)
        remove = QPushButton("Remove", row_widget)
        remove.setObjectName(f"themeScoreRemove_{self._next_score_id}")
        commonui.variant(remove, "danger")
        row_layout.addWidget(remove)
        record = {"widget": row_widget, "spin": spin, "swatch": swatch, "remove": remove, "color": color}
        self._score_rows.append(record)
        self._score_container_layout.addWidget(row_widget)
        self._refresh_score_swatch(record)
        spin.valueChanged.connect(lambda _value, item=record: self._score_threshold_changed(item))
        swatch.clicked.connect(lambda _checked=False, item=record: self._pick_score_color(item))
        remove.clicked.connect(lambda _checked=False, item=record: self._remove_score_row(item))

    def _refresh_score_swatch(self, row: dict) -> None:
        color = row["color"]
        row["swatch"].setText(color.name().upper())
        commonui.instance_colors(
            row["swatch"],
            color,
            ThemeTools.themeColor(ColorRole.Border),
            ThemeTools.contrastTextColor(color),
        )

    def _pick_score_color(self, row: dict) -> None:
        color = ThemeTools.pickColor(row["color"], self, "Choose score colour")
        if color.isValid():
            row["color"] = color
            self._refresh_score_swatch(row)
            self._preview("Change score colour")

    def _score_threshold_changed(self, row: dict) -> None:
        self._preview("Change score threshold", 200 + row["spin"].property("id"))

    def _add_score_row(self) -> None:
        used = {row["spin"].value() for row in self._score_rows}
        candidate = 1.0
        while candidate in used:
            candidate += 0.5
        self._create_score_row(candidate, ThemeTools.themeColor(ColorRole.Accent))
        self._preview("Add score threshold")

    def _remove_score_row(self, row: dict) -> None:
        self._score_rows.remove(row)
        self._score_container_layout.removeWidget(row["widget"])
        row["widget"].setParent(None)
        row["widget"].deleteLater()
        self._preview("Remove score threshold")

    def _preview(self, label: str, merge_key: int = -1) -> None:
        if self._updating:
            return
        before = ThemeTools.currentThemeConfig()
        after = self._config_from_controls()
        if not ThemeTools.diffThemeConfigs(before, after):
            return
        self._apply_config(after)
        self._undo_stack.push(_ThemeChangeCommand(self, before, after, label, merge_key))
        self._update_dirty_state()

    def _apply_config(self, config: ThemeConfig) -> None:
        copied = _copy_config(config)
        ThemeTools.applyThemeConfig(copied)
        style = QApplication.instance().style()
        if not style.applyThemeConfigJson(ThemeTools.themeConfigJson(copied)):
            raise ValueError("CommonQt rejected a theme config generated from its own model")
        self._refresh_controls(config)

    def _update_dirty_state(self) -> None:
        saved = ThemeTools.loadThemeConfig()
        dirty = bool(ThemeTools.diffThemeConfigs(saved, self._config_from_controls()))
        self._dirty_label.setText(
            "Live preview — not saved to disk" if dirty else "Theme file is up to date"
        )
        commonui.variant(self._dirty_label, "gold" if dirty else "hint")
        self._save_button.setText("Save theme…" if dirty else "No changes")
        self._save_button.setEnabled(dirty)

    def reloadFromFile(self) -> None:  # noqa: N802 - Qt naming parity
        config = ThemeTools.loadThemeConfig()
        self._undo_stack.clear()
        self._apply_config(config)
        self.statusMessage.emit(f"Theme reloaded from {ThemeTools.themeConfigPath()}", False)

    def resetToDefaults(self) -> None:  # noqa: N802 - Qt naming parity
        before = ThemeTools.currentThemeConfig()
        after = ThemeTools.defaultThemeConfig()
        if not ThemeTools.diffThemeConfigs(before, after):
            return
        self._apply_config(after)
        self._undo_stack.push(_ThemeChangeCommand(self, before, after, "Reset to defaults", -1))
        self.statusMessage.emit("Theme reset to Palette defaults (not saved)", False)

    def saveToFile(self) -> None:  # noqa: N802 - Qt naming parity
        edit = self._config_from_controls()
        saved = ThemeTools.loadThemeConfig()
        changes = ThemeTools.diffThemeConfigs(saved, edit)
        if not changes:
            self.statusMessage.emit("No changes to save", False)
            return
        dialog = _ThemeDiffDialog(changes, ThemeTools.themeConfigPath(), self)
        if dialog.exec() != QDialog.DialogCode.Accepted:
            self.statusMessage.emit("Save cancelled; the preview is still live", False)
            return
        if ThemeTools.saveThemeConfig(edit):
            self._undo_stack.clear()
            self._update_dirty_state()
            self.statusMessage.emit(f"Saved {ThemeTools.themeConfigPath()}", False)
        else:
            self.statusMessage.emit(f"Could not write {ThemeTools.themeConfigPath()}", True)
