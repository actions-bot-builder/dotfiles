pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import CommonUi
import style_debugger_rust as App

// The first tab of `apps/style-debugger`, rebuilt from the shared QML module.
// Controls without a stock Qt Quick equivalent use CommonUi composites.
QQC.ScrollView {
    id: scroll

    property date selectedDate: new Date(2025, 10, 19, 15, 41)
    property date selectedTime: new Date(2000, 0, 1, 15, 41)

    // The C++ and PySide6 galleries render in the C locale; the calendar is the
    // one place where the session locale would otherwise change the capture.
    readonly property var galleryLocale: Qt.locale("C")

    clip: true
    contentWidth: gallery.implicitWidth
    contentHeight: gallery.implicitHeight

    QQC.ScrollBar.vertical: ScrollBar {}

    GridLayout {
        id: gallery

        // The C++ tab's grid margins: 12px around the groups and 12px between
        // them. Without them every group sits 12px off the reference.
        x: Theme.padding
        y: Theme.padding
        width: scroll.availableWidth - 2 * Theme.padding
        columns: 3
        columnSpacing: Theme.space12
        rowSpacing: Theme.space12

        // --- Buttons -------------------------------------------------------
        GroupBox {
            title: qsTr("QPushButton & SmallButton Variants")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.space8

                Button {
                    text: qsTr("Standard QPushButton")
                    Layout.fillWidth: true
                    onClicked: App.Backend.announce(qsTr("Standard button clicked"))
                }

                Button {
                    text: qsTr("Accent Primary Action")
                    variant: "success"
                    Layout.fillWidth: true
                    onClicked: App.Backend.announce(qsTr("Accent button clicked"))
                }

                Button {
                    text: qsTr("Warning / Remove Action")
                    variant: "danger"
                    Layout.fillWidth: true
                }

                Button {
                    text: qsTr("Checkable Button (Toggle On)")
                    checkable: true
                    checked: true
                    Layout.fillWidth: true
                }

                Button {
                    text: qsTr("Disabled QPushButton")
                    enabled: false
                    Layout.fillWidth: true
                }

                RowLayout {
                    spacing: Theme.space4

                    Button { text: qsTr("SmallButton"); compact: true }
                    Button {
                        text: qsTr("Save")
                        compact: true
                        icon.name: "document-save"
                    }
                    Button { text: qsTr("Disabled"); compact: true; enabled: false }
                    // BadgeButton: the ink a button takes when it carries an
                    // unsaved change (a danger dot on its right edge).
                    Button {
                        text: qsTr("Changed")
                        compact: true
                        changesPending: true
                    }
                    Item { Layout.fillWidth: true }
                }

                // QToolButton: shared component supports auto-raise styling
                // and the instant popup gesture used by the C++ gallery.
                RowLayout {
                    spacing: Theme.space4

                    ToolButton {
                        objectName: "standardToolButton"
                        text: qsTr("ToolButton")
                    }
                    ToolButton {
                        objectName: "standardAutoRaiseToolButton"
                        text: qsTr("AutoRaise")
                        autoRaise: true
                    }
                    ToolButton {
                        objectName: "standardMenuToolButton"
                        text: qsTr("Menu Action")
                        popupMode: ToolButton.InstantPopup
                        menu: QQC.Menu {
                            QQC.MenuItem { text: qsTr("Popup Item 1") }
                            QQC.MenuItem { text: qsTr("Popup Item 2") }
                        }
                    }
                    Item { Layout.fillWidth: true }
                }

                Label {
                    text: qsTr("Segmented QButtonGroup Selection:")
                    textStyle: "caption"
                }

                RowLayout {
                    spacing: 0

                    QQC.ButtonGroup { id: segmentedGroup }

                    Button {
                        text: qsTr("Day")
                        objectName: "segmentedDay"
                        compact: true
                        checkable: true
                        segmentPosition: Button.First
                        QQC.ButtonGroup.group: segmentedGroup
                    }
                    Button {
                        text: qsTr("Week")
                        objectName: "segmentedWeek"
                        compact: true
                        checkable: true
                        checked: true
                        segmentPosition: Button.Middle
                        QQC.ButtonGroup.group: segmentedGroup
                    }
                    Button {
                        text: qsTr("Month")
                        objectName: "segmentedMonth"
                        compact: true
                        checkable: true
                        segmentPosition: Button.Middle
                        QQC.ButtonGroup.group: segmentedGroup
                    }
                    Button {
                        text: qsTr("Year")
                        objectName: "segmentedYear"
                        compact: true
                        checkable: true
                        segmentPosition: Button.Last
                        QQC.ButtonGroup.group: segmentedGroup
                    }
                    Item { Layout.fillWidth: true }
                }
            }
        }

        // --- Toggles -------------------------------------------------------
        GroupBox {
            title: qsTr("QCheckBox & QRadioButton Controls")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.space8

                CheckBox { text: qsTr("Unchecked QCheckBox") }
                CheckBox { text: qsTr("Checked QCheckBox"); checked: true }

                CheckBox {
                    text: qsTr("Tristate (Partially Checked)")
                    tristate: true
                    checkState: Qt.PartiallyChecked
                }

                CheckBox {
                    text: qsTr("Disabled Checked")
                    checked: true
                    enabled: false
                }
                CheckBox {
                    text: qsTr("Disabled Unchecked")
                    enabled: false
                }

                Item { Layout.preferredHeight: Theme.space4 }

                QQC.ButtonGroup { id: radioGroup }

                RadioButton {
                    text: qsTr("Radio Option A (Active)")
                    checked: true
                    QQC.ButtonGroup.group: radioGroup
                }
                RadioButton {
                    text: qsTr("Radio Option B")
                    QQC.ButtonGroup.group: radioGroup
                }
                RadioButton {
                    text: qsTr("Radio Option C (Disabled)")
                    enabled: false
                    QQC.ButtonGroup.group: radioGroup
                }
            }
        }

        // --- Text fields ---------------------------------------------------
        GroupBox {
            title: qsTr("QLineEdit & QComboBox Validation States")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.space8

                TextField {
                    Layout.fillWidth: true
                    placeholderText: qsTr("Standard QLineEdit with placeholder…")
                }

                TextField {
                    id: clearField
                    Layout.fillWidth: true
                    text: qsTr("Editable text with clear button")
                    clearButtonEnabled: true
                }

                PathInputRow {
                    Layout.fillWidth: true
                    path: qsTr("~/Projects/my-app")
                    validationEnabled: false
                    browseText: qsTr("Browse")
                    onBrowseRequested: App.Backend.announce(qsTr("Browse clicked"))
                }

                TextField {
                    Layout.fillWidth: true
                    text: qsTr("Valid input: /home/user/Documents")
                    validation: "valid"
                }

                TextField {
                    Layout.fillWidth: true
                    text: qsTr("Error: Invalid directory path not found")
                    validation: "error"
                }

                TextField {
                    Layout.fillWidth: true
                    text: qsTr("Example password")
                    passwordToggleEnabled: true
                }

                TextField {
                    Layout.fillWidth: true
                    text: qsTr("Disabled Line Edit")
                    enabled: false
                }

                ComboBox {
                    Layout.fillWidth: true
                    model: [
                        qsTr("Selection Option 1"),
                        qsTr("Selection Option 2"),
                        qsTr("Selection Option 3")
                    ]
                }

                ComboBox {
                    Layout.fillWidth: true
                    editable: true
                    model: [
                        qsTr("Editable Combo Entry A"),
                        qsTr("Editable Combo Entry B")
                    ]
                }
            }
        }

        // --- Numeric -------------------------------------------------------
        GroupBox {
            title: qsTr("Numeric, Sliders, Dials & Progress")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.space8

                RowLayout {
                    spacing: Theme.space8

                    SpinBox {
                        from: 0
                        to: 1000
                        value: 42
                        Layout.fillWidth: true
                        textFromValue: function (value) { return "$ " + value }
                        valueFromText: function (text) { return parseInt(text.replace("$", "").trim()) }
                    }
                    SpinBox {
                        from: 0
                        to: 100
                        decimals: 2
                        value: 75.5
                        Layout.fillWidth: true
                        textFromValue: function (value) { return value.toFixed(2) + " %" }
                        valueFromText: function (text) { return parseFloat(text.replace("%", "").trim()) }
                    }
                    SpinBox {
                        from: 0
                        to: 100
                        value: 10
                        enabled: false
                        Layout.fillWidth: true
                    }
                }

                RowLayout {
                    spacing: Theme.space8

                    Item {
                        id: sliderHost
                        Layout.fillWidth: true
                        implicitHeight: Theme.controlHeight

                        Slider {
                            id: slider
                            objectName: "standardHorizontalSlider"
                            anchors.fill: parent
                            from: 0
                            to: 100
                            value: 65
                        }

                        Repeater {
                            model: 11

                            Rectangle {
                                required property int index
                                readonly property real margin: Tokens.sliderHandleRadius
                                x: margin + index * (sliderHost.width - 2 * margin) / 10
                                y: sliderHost.height - 4
                                width: 1
                                height: 3
                                color: Theme.dimText
                                opacity: 0.55
                            }
                        }
                    }

                    // The C++ tab wires QSlider and QDial to each other and to a
                    // QLCDNumber readout; the dial and the readout are the same
                    // three-way link here.
                    Dial {
                        objectName: "standardDial"
                        from: 0
                        to: 100
                        value: slider.value
                        notchesVisible: true
                        onValueChanged: slider.value = value
                    }

                    LcdNumber {
                        objectName: "standardLcdNumber"
                        Layout.preferredWidth: implicitWidth
                        Layout.preferredHeight: implicitHeight
                        numDigits: 3
                        value: Math.round(slider.value)
                        segmentStyle: "flat"
                    }
                }

                // The vertical slider drives the vertical bar, as the C++ tab
                // wires them together.
                RowLayout {
                    spacing: Theme.space8

                    Slider {
                        id: verticalSlider
                        objectName: "standardVerticalSlider"
                        orientation: Qt.Vertical
                        Layout.preferredWidth: Theme.controlHeight
                        Layout.preferredHeight: Tokens.sliderVerticalLength
                        from: 0
                        to: 100
                        value: 80
                    }

                    // Qt Quick's ProgressBar is horizontal only: the vertical
                    // bar is the same two rectangles, filled from the bottom.
                    Rectangle {
                        Layout.preferredWidth: Theme.controlHeight - Theme.space2
                        Layout.preferredHeight: Tokens.sliderVerticalLength
                        radius: Theme.xsRadius
                        color: Theme.button

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: 2
                            objectName: "standardVerticalProgressFill"
                            height: (parent.height - 4) * verticalSlider.value / 100
                            radius: Theme.xsRadius
                            color: Theme.accent
                        }
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: Theme.space8

                        ProgressBar {
                            Layout.fillWidth: true
                            value: slider.value / 100
                        }

                        ProgressBar {
                            Layout.fillWidth: true
                            Layout.preferredHeight: Theme.space16
                            Layout.minimumHeight: Theme.space16
                            Layout.maximumHeight: Theme.space16
                            indeterminate: true
                        }
                    }
                }

                ScrollBar {
                    Layout.fillWidth: true
                    orientation: Qt.Horizontal
                    policy: QQC.ScrollBar.AlwaysOn
                    size: 10 / 110
                    position: 40 / 110
                }
            }
        }

        // --- Date and calendar ---------------------------------------------
        GroupBox {
            title: qsTr("QDateTimeEdit & Calendar")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.space8

                // A fixed sample, not "now": the C++ tab pins 2025-11-19. The
                // CommonUi editor provides the date field and calendar popup
                // that Qt Quick does not ship as a stock control.
                DateTimeEdit {
                    Layout.fillWidth: true
                    value: scroll.selectedDate
                    showTime: true
                    onValueChanged: scroll.selectedDate = value
                }

                RowLayout {
                    spacing: Theme.space8

                    DateTimeEdit {
                        Layout.fillWidth: true
                        value: scroll.selectedDate
                        showTime: false
                        onValueChanged: scroll.selectedDate = value
                    }
                    TimeEdit {
                        Layout.preferredWidth: 140
                        displayFormat: "HH:mm"
                        time: scroll.selectedTime
                        onTimeChanged: scroll.selectedTime = time
                    }
                }

                // Standalone calendar uses the shared QCalendarWidget port
                // and keeps selection synchronized with both date editors.
                CalendarWidget {
                    objectName: "standardCalendar"
                    Layout.fillWidth: true
                    locale: scroll.galleryLocale
                    cellSize: Theme.space24
                    gridVisible: true
                    showSelectedDate: false
                    selectedDate: scroll.selectedDate
                    onDateSelected: (date) => scroll.selectedDate = date
                }
            }
        }

        // --- Typography ----------------------------------------------------
        GroupBox {
            title: qsTr("Typography, Badges & Checkable Groups")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                // The C++ labels sit on a 45px pitch.
                spacing: 28

                Label {
                    text: qsTr("Heading 1 — 15px Bold Accent")
                    color: Theme.accent
                    font.pixelSize: Theme.titleFontSize
                    font.weight: Font.Bold
                }

                Label {
                    text: qsTr("Section Heading — 12px DemiBold")
                    color: Theme.accent
                    font.pixelSize: Theme.smFontSize
                    font.weight: Font.DemiBold
                }

                Label { text: qsTr("Standard Body Text (@text on @window)") }

                Label {
                    text: qsTr("Muted descriptive text (@muted)")
                    textStyle: "muted"
                }

                RowLayout {
                    spacing: Theme.space4

                    // The C++ chips are the taller label badges, not the list
                    // row's 18px pill.
                    Badge {
                        text: qsTr("SUCCESS"); variant: "success"
                        Layout.preferredWidth: 64
                        Layout.preferredHeight: 25
                    }
                    Badge {
                        text: qsTr("WARNING"); variant: "warning"
                        Layout.preferredWidth: 67
                        Layout.preferredHeight: 25
                    }
                    Badge {
                        text: qsTr("ERROR"); variant: "danger"
                        Layout.preferredWidth: 53
                        Layout.preferredHeight: 25
                    }
                    Item { Layout.fillWidth: true }
                }

                GroupBox {
                    title: qsTr("Checkable Group Container")
                    Layout.fillWidth: true
                    checkable: true
                    checked: true

                    TextField {
                        anchors.fill: parent
                        text: qsTr("Controlled by groupbox checkbox")
                    }
                }
            }
        }

        // --- Advanced inputs -----------------------------------------------
        GroupBox {
            title: qsTr("Advanced Inputs & Buttons")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.space8

                CommandLinkButton {
                    objectName: "standardCommandLinkButton"
                    Layout.fillWidth: true
                    text: qsTr("Command Link Button")
                    description: qsTr("Action description text below title")
                    onClicked: App.Backend.announce(qsTr("Command link clicked"))
                }

                FontComboBox {
                    Layout.fillWidth: true
                }

                KeySequenceEdit {
                    objectName: "standardKeySequenceEdit"
                    Layout.fillWidth: true
                    keySequence: "Ctrl+Shift+X"
                }

                RowLayout {
                    Layout.fillWidth: true
                    DialogButtonBox { Layout.fillWidth: true }
                }
            }
        }

        // --- Text display --------------------------------------------------
        GroupBox {
            title: qsTr("Text Display & Browsers")
            Layout.fillWidth: true
            Layout.preferredWidth: 1
            Layout.alignment: Qt.AlignTop

            ColumnLayout {
                anchors.fill: parent
                spacing: Theme.space8

                TextArea {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    leftPadding: Theme.space6
                    rightPadding: Theme.space6
                    topPadding: Theme.space6
                    bottomPadding: Theme.space6
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontSize
                    readOnly: true
                    textFormat: TextEdit.RichText
                    text: qsTr("<b>Rich text</b> supported in <i>QTextBrowser</i>.<br/>"
                               + "<a href='https://doc.qt.io/qt-6/qdesktopservices.html' style='color:%1'>"
                               + "Clickable external links</a><br/>"
                               + "<ul><li>List item 1</li><li>List item 2</li></ul>").arg(Theme.accentText)
                    onLinkActivated: function (link) { Qt.openUrlExternally(link) }
                }
            }
        }

        Item { Layout.fillWidth: true }
    }
}
