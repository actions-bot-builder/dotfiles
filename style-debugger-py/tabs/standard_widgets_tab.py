from __future__ import annotations

from PySide6.QtCore import (
    Qt,
    QTime,
    QDate,
    QDateTime,
)
from PySide6.QtGui import (
    QIcon,
    QKeySequence,
)
from PySide6.QtWidgets import (
    QButtonGroup,
    QCalendarWidget,
    QCheckBox,
    QComboBox,
    QCommandLinkButton,
    QDateEdit,
    QDateTimeEdit,
    QDoubleSpinBox,
    QDial,
    QFontComboBox,
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QLCDNumber,
    QMenu,
    QProgressBar,
    QPushButton,
    QDialogButtonBox,
    QRadioButton,
    QScrollBar,
    QScrollArea,
    QSlider,
    QSpinBox,
    QTimeEdit,
    QTextBrowser,
    QToolButton,
    QKeySequenceEdit,
    QVBoxLayout,
    QWidget,
)
import commonui


def build_tab(window) -> QWidget:
    from commonui_widgets import BadgeButton, SmallButton

    page = QScrollArea()
    page.setWidgetResizable(True)
    container = QWidget(page)
    grid = QGridLayout(container)
    grid.setContentsMargins(12, 12, 12, 12)
    grid.setSpacing(12)

    def make_group(title: str) -> tuple[QGroupBox, QVBoxLayout]:
        box = QGroupBox(title, container)
        return box, QVBoxLayout(box)

    def row_in(layout: QVBoxLayout, spacing: int = 6) -> QHBoxLayout:
        """A bare row layout: a wrapper widget would center its children."""
        row = QHBoxLayout()
        row.setSpacing(spacing)
        layout.addLayout(row)
        return row

    buttons, button_layout = make_group("QPushButton && SmallButton Variants")
    standard = QPushButton("Standard QPushButton", buttons)
    standard.clicked.connect(lambda: window._note("Standard QPushButton clicked"))
    button_layout.addWidget(standard)
    accent = QPushButton("Accent Primary Action", buttons)
    commonui.variant(accent, "success")
    accent.clicked.connect(lambda: window._note("Accent button clicked"))
    button_layout.addWidget(accent)
    warning = QPushButton("Warning / Remove Action", buttons)
    commonui.variant(warning, "danger")
    button_layout.addWidget(warning)
    toggle = QPushButton("Checkable Button (Toggle On)", buttons)
    toggle.setCheckable(True)
    toggle.setChecked(True)
    button_layout.addWidget(toggle)
    disabled = QPushButton("Disabled QPushButton", buttons)
    disabled.setEnabled(False)
    button_layout.addWidget(disabled)

    small_row = row_in(button_layout)
    small_row.addWidget(SmallButton("SmallButton", buttons))
    save = SmallButton("Save", buttons)
    save.setIcon(QIcon.fromTheme("document-save"))
    small_row.addWidget(save)
    small_disabled = SmallButton("Disabled", buttons)
    small_disabled.setEnabled(False)
    small_row.addWidget(small_disabled)

    # A button off its default value re-inks long before its owner opens a
    # popover to say what changed.
    changed_small = BadgeButton("Changed", buttons)
    changed_small.setChangesPending(True)
    small_row.addWidget(changed_small)

    tool_row = row_in(button_layout)
    tool_button = QToolButton(buttons)
    tool_button.setText("ToolButton")
    tool_row.addWidget(tool_button)
    auto_raise = QToolButton(buttons)
    auto_raise.setText("AutoRaise")
    auto_raise.setAutoRaise(True)
    tool_row.addWidget(auto_raise)
    menu_button = QToolButton(buttons)
    menu_button.setText("Menu Action ▾")
    menu_button.setPopupMode(QToolButton.ToolButtonPopupMode.InstantPopup)
    popup_menu = QMenu(menu_button)
    popup_menu.addAction("Popup Item 1")
    popup_menu.addAction("Popup Item 2")
    menu_button.setMenu(popup_menu)
    tool_row.addWidget(menu_button)

    button_layout.addSpacing(4)
    button_layout.addWidget(QLabel("Segmented QButtonGroup Selection:", buttons))
    segment_row = row_in(button_layout, 0)
    segment_group = QButtonGroup(buttons)
    segment_group.setExclusive(True)
    for index, (name, position) in enumerate(
        (
            ("Day", commonui.SegmentPosition.First),
            ("Week", commonui.SegmentPosition.Middle),
            ("Month", commonui.SegmentPosition.Middle),
            ("Year", commonui.SegmentPosition.Last),
        )
    ):
        button = QPushButton(name, buttons)
        button.setCheckable(True)
        commonui.segment(button, position)
        if index == 1:
            button.setChecked(True)
        segment_group.addButton(button, index)
        segment_row.addWidget(button)
    grid.addWidget(buttons, 0, 0)

    toggles, toggle_layout = make_group("QCheckBox && QRadioButton Controls")
    for text, checked, enabled, partial in (
        ("Unchecked QCheckBox", False, True, False),
        ("Checked QCheckBox", True, True, False),
        ("Tristate (Partially Checked)", False, True, True),
        ("Disabled Checked", True, False, False),
        ("Disabled Unchecked", False, False, False),
    ):
        checkbox = QCheckBox(text, toggles)
        checkbox.setChecked(checked)
        checkbox.setEnabled(enabled)
        if partial:
            checkbox.setTristate(True)
            checkbox.setCheckState(Qt.CheckState.PartiallyChecked)
        toggle_layout.addWidget(checkbox)
    toggle_layout.addSpacing(8)
    for text, checked, enabled in (
        ("Radio Option A (Active)", True, True),
        ("Radio Option B", False, True),
        ("Radio Option C (Disabled)", False, False),
    ):
        radio = QRadioButton(text, toggles)
        radio.setChecked(checked)
        radio.setEnabled(enabled)
        toggle_layout.addWidget(radio)
    grid.addWidget(toggles, 0, 1)

    inputs, input_layout = make_group("QLineEdit && QComboBox Validation States")
    normal_edit = QLineEdit(inputs)
    normal_edit.setPlaceholderText("Standard QLineEdit with placeholder…")
    input_layout.addWidget(normal_edit)
    clear_edit = QLineEdit("Editable text with clear button", inputs)
    clear_edit.setClearButtonEnabled(True)
    input_layout.addWidget(clear_edit)
    action_row = row_in(input_layout)
    action_row.addWidget(QLineEdit("~/Projects/my-app", inputs), 1)
    action_row.addWidget(SmallButton("Browse", inputs))
    valid = QLineEdit("Valid input: /home/user/Documents", inputs)
    commonui.set_text_style(valid, commonui.ColorRole.SuccessText)
    input_layout.addWidget(valid)
    invalid = QLineEdit("Error: Invalid directory path not found", inputs)
    commonui.validation(invalid)
    input_layout.addWidget(invalid)
    password = QLineEdit("Example password", inputs)
    password.setEchoMode(QLineEdit.EchoMode.Password)
    input_layout.addWidget(password)
    disabled_edit = QLineEdit("Disabled Line Edit", inputs)
    disabled_edit.setEnabled(False)
    input_layout.addWidget(disabled_edit)
    combo = QComboBox(inputs)
    combo.addItems(["Selection Option 1", "Selection Option 2", "Selection Option 3"])
    input_layout.addWidget(combo)
    editable_combo = QComboBox(inputs)
    editable_combo.setEditable(True)
    editable_combo.addItems(["Editable Combo Entry A", "Editable Combo Entry B"])
    input_layout.addWidget(editable_combo)
    grid.addWidget(inputs, 0, 2)

    numeric, numeric_layout = make_group("Numeric, Sliders, Dials && Progress")
    spin_row = row_in(numeric_layout)
    spin = QSpinBox(numeric)
    spin.setRange(0, 1000)
    spin.setValue(42)
    spin.setPrefix("$ ")
    spin_row.addWidget(spin)
    double_spin = QDoubleSpinBox(numeric)
    double_spin.setRange(0.0, 100.0)
    double_spin.setValue(75.5)
    double_spin.setSuffix(" %")
    spin_row.addWidget(double_spin)
    disabled_spin = QSpinBox(numeric)
    disabled_spin.setValue(10)
    disabled_spin.setEnabled(False)
    spin_row.addWidget(disabled_spin)

    slider_row = row_in(numeric_layout)
    horizontal = QSlider(Qt.Orientation.Horizontal, numeric)
    horizontal.setRange(0, 100)
    horizontal.setValue(65)
    horizontal.setTickPosition(QSlider.TickPosition.TicksBelow)
    horizontal.setTickInterval(10)
    slider_row.addWidget(horizontal, 1)
    dial = QDial(numeric)
    dial.setRange(0, 100)
    dial.setValue(65)
    dial.setNotchesVisible(True)
    dial.setFixedSize(50, 50)
    slider_row.addWidget(dial)
    lcd = QLCDNumber(numeric)
    lcd.setSegmentStyle(QLCDNumber.SegmentStyle.Flat)
    lcd.display(65)
    lcd.setFixedHeight(30)
    horizontal.valueChanged.connect(lcd.display)
    horizontal.valueChanged.connect(dial.setValue)
    dial.valueChanged.connect(horizontal.setValue)
    slider_row.addWidget(lcd)

    vertical_row = row_in(numeric_layout)
    vertical_slider = QSlider(Qt.Orientation.Vertical, numeric)
    vertical_slider.setRange(0, 100)
    vertical_slider.setValue(80)
    vertical_slider.setFixedHeight(70)
    vertical_row.addWidget(vertical_slider)
    vertical_progress = QProgressBar(numeric)
    vertical_progress.setOrientation(Qt.Orientation.Vertical)
    vertical_progress.setRange(0, 100)
    vertical_progress.setValue(80)
    vertical_progress.setFixedSize(22, 70)
    vertical_slider.valueChanged.connect(vertical_progress.setValue)
    vertical_row.addWidget(vertical_progress)
    progress_column = QVBoxLayout()
    progress_column.setSpacing(6)
    progress = QProgressBar(numeric)
    progress.setRange(0, 100)
    progress.setValue(65)
    horizontal.valueChanged.connect(progress.setValue)
    progress_column.addWidget(progress)
    busy = QProgressBar(numeric)
    busy.setRange(0, 0)
    busy.setFixedHeight(16)
    progress_column.addWidget(busy)
    vertical_row.addLayout(progress_column, 1)

    scroll_row = row_in(numeric_layout)
    scroll_bar = QScrollBar(Qt.Orientation.Horizontal, numeric)
    scroll_bar.setRange(0, 100)
    scroll_bar.setValue(40)
    scroll_row.addWidget(scroll_bar, 1)
    grid.addWidget(numeric, 1, 0)

    dates, dates_layout = make_group("QDateTimeEdit && Calendar")
    date_time = QDateTimeEdit(sample_date_time(), dates)
    date_time.setCalendarPopup(True)
    dates_layout.addWidget(date_time)
    date_row = row_in(dates_layout)
    date_edit = QDateEdit(sample_date_time().date(), dates)
    date_edit.setCalendarPopup(True)
    date_row.addWidget(date_edit)
    time_edit = QTimeEdit(sample_date_time().time(), dates)
    date_row.addWidget(time_edit)
    calendar = QCalendarWidget(dates)
    calendar.setGridVisible(True)
    calendar.setVerticalHeaderFormat(QCalendarWidget.VerticalHeaderFormat.NoVerticalHeader)
    calendar.setSelectedDate(sample_date_time().date())
    dates_layout.addWidget(calendar)
    grid.addWidget(dates, 1, 1)

    typography, typography_layout = make_group("Typography, Badges && Checkable Groups")
    heading = QLabel("Heading 1 — 15px Bold Accent", typography)
    heading.setStyleSheet(
        commonui.themed_qss("color: @accent; font-size: 15px; font-weight: bold;")
    )
    typography_layout.addWidget(heading)
    subheading = QLabel("Section Heading — 12px DemiBold", typography)
    subheading.setStyleSheet(
        commonui.themed_qss("color: @accent; font-weight: bold; font-size: @font-sm;")
    )
    typography_layout.addWidget(subheading)
    typography_layout.addWidget(QLabel("Standard Body Text (@text on @window)", typography))
    muted = QLabel("Muted descriptive text (@muted)", typography)
    commonui.set_text_style(muted, commonui.ColorRole.SecondaryText, commonui.FontScale.Xs)
    typography_layout.addWidget(muted)
    badge_row = row_in(typography_layout)
    for label, bg_token, text_token in (
        (" SUCCESS ", "@success", "@on-accent"),
        (" WARNING ", "@warning", "@on-accent"),
        (" ERROR ", "@danger", "@text"),
    ):
        badge = QLabel(label, typography)
        badge.setStyleSheet(
            commonui.themed_qss(
                f"background: {bg_token}; color: {text_token}; "
                "border-radius: @radius-xs; font-weight: bold; font-size: 10px; "
                "padding: @space-2 @space-4;"
            )
        )
        badge_row.addWidget(badge)
    badge_row.addStretch(1)
    checkable_group = QGroupBox("Checkable Group Container", typography)
    checkable_group.setCheckable(True)
    checkable_group.setChecked(True)
    checkable_layout = QVBoxLayout(checkable_group)
    checkable_layout.addWidget(QLineEdit("Controlled by groupbox checkbox", checkable_group))
    typography_layout.addWidget(checkable_group)
    grid.addWidget(typography, 1, 2)

    advanced, advanced_layout = make_group("Advanced Inputs && Buttons")
    advanced_layout.addWidget(
        QCommandLinkButton(
            "Command Link Button",
            "Action description text below title",
            advanced,
        )
    )
    advanced_layout.addWidget(QFontComboBox(advanced))
    advanced_layout.addWidget(QKeySequenceEdit(QKeySequence("Ctrl+Shift+X"), advanced))
    advanced_layout.addWidget(
        QDialogButtonBox(
            QDialogButtonBox.StandardButton.Ok
            | QDialogButtonBox.StandardButton.Cancel
            | QDialogButtonBox.StandardButton.Apply,
            parent=advanced,
        )
    )
    grid.addWidget(advanced, 2, 0)

    text_display, text_layout = make_group("Text Display && Browsers")
    browser = QTextBrowser(text_display)
    browser.setOpenExternalLinks(True)
    browser.setHtml(
        "<b>Rich text</b> supported in <i>QTextBrowser</i>.<br/>"
        "<a href='https://doc.qt.io/qt-6/qdesktopservices.html'>Clickable external links</a><br/>"
        "<ul><li>List item 1</li><li>List item 2</li></ul>"
    )
    text_layout.addWidget(browser)
    grid.addWidget(text_display, 2, 1)

    grid.setRowStretch(3, 1)
    page.setWidget(container)
    return page


def sample_date_time() -> QDateTime:
    """A fixed sample for the date and time widgets.

    The gallery is also the reference the shared snapshots are rendered
    from, so "now" would make those depend on when they run.
    """
    return QDateTime(QDate(2025, 11, 19), QTime(15, 41))
