pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts

// Qt Quick has no date editor equivalent to QDateTimeEdit. This composite
// keeps CommonUi's field chrome and supplies the editable value and calendar
// popup the Widgets control exposes.
Item {
    id: control

    property date value: new Date(2025, 10, 19, 15, 41)
    property bool showTime: true
    property bool calendarPopup: true
    property string dateFormat: "dd MM yyyy"
    property string dateTimeFormat: "dd MM yyyy HH:mm"
    property string editText: displayText

    readonly property string displayText: showTime
                                          ? Qt.formatDateTime(value, dateTimeFormat)
                                          : Qt.formatDate(value, dateFormat)
    readonly property bool popupOpen: calendar.visible
    property int displayedMonth: value.getMonth()
    property int displayedYear: value.getFullYear()

    implicitWidth: 180
    implicitHeight: field.implicitHeight

    function openCalendar() {
        if (calendarPopup)
            calendar.open()
    }

    function moveMonth(delta) {
        const next = new Date(displayedYear, displayedMonth + delta, 1)
        displayedMonth = next.getMonth()
        displayedYear = next.getFullYear()
    }

    function chooseDate(selected) {
        value = new Date(selected.getFullYear(), selected.getMonth(), selected.getDate(),
                         value.getHours(), value.getMinutes(), value.getSeconds(),
                         value.getMilliseconds())
        calendar.close()
    }

    function commitText(text) {
        const match = /^(\d{1,2})\s+(\d{1,2})\s+(\d{4})(?:\s+(\d{1,2}):(\d{2}))?$/.exec(text)
        if (!match) {
            editText = displayText
            return
        }

        const day = Number(match[1])
        const month = Number(match[2]) - 1
        const year = Number(match[3])
        const hours = showTime ? Number(match[4]) : value.getHours()
        const minutes = showTime ? Number(match[5]) : value.getMinutes()
        const parsed = new Date(year, month, day, hours, minutes)
        if (parsed.getFullYear() !== year || parsed.getMonth() !== month
                || parsed.getDate() !== day || parsed.getHours() !== hours
                || parsed.getMinutes() !== minutes) {
            editText = displayText
            return
        }
        value = parsed
    }

    onValueChanged: {
        displayedMonth = value.getMonth()
        displayedYear = value.getFullYear()
        editText = displayText
    }
    onShowTimeChanged: editText = displayText

    TextField {
        id: field
        anchors.fill: parent
        rightPadding: control.calendarPopup
                      ? Tokens.geometryControlHeightPx + Tokens.inputPaddingHorizontal
                      : Tokens.inputPaddingHorizontal
        text: control.editText
        onEditingFinished: control.commitText(text)
    }

    Button {
        id: calendarButton
        visible: control.calendarPopup
        anchors.right: parent.right
        width: Tokens.geometryControlHeightPx
        height: parent.height
        text: "▾"
        compact: true
        variant: "flat"
        onClicked: control.openCalendar()
    }

    QQC.Popup {
        id: calendar
        y: control.height
        width: 7 * Theme.space32 + 2 * Theme.space8
        padding: Theme.space8
        closePolicy: QQC.Popup.CloseOnEscape | QQC.Popup.CloseOnPressOutside

        background: Rectangle {
            radius: Tokens.popoverRadius
            color: Theme.comboPopupBackground
            border.width: Tokens.geometryBorderWidth
            border.color: Theme.border
        }

        contentItem: ColumnLayout {
            spacing: Theme.space4

            RowLayout {
                Layout.fillWidth: true
                spacing: Theme.space4

                Button {
                    text: "‹"
                    compact: true
                    variant: "flat"
                    onClicked: control.moveMonth(-1)
                }
                Label {
                    Layout.fillWidth: true
                    text: new Date(control.displayedYear, control.displayedMonth, 1)
                          .toLocaleString(Qt.locale("C"), "MMMM yyyy")
                    horizontalAlignment: Text.AlignHCenter
                    textStyle: "section"
                }
                Button {
                    text: "›"
                    compact: true
                    variant: "flat"
                    onClicked: control.moveMonth(1)
                }
            }

            QQC.DayOfWeekRow {
                Layout.fillWidth: true
                locale: Qt.locale("C")

                delegate: Text {
                    required property string shortName
                    text: shortName
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.xxsFontSize
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }

            QQC.MonthGrid {
                id: monthGrid
                Layout.fillWidth: true
                Layout.preferredHeight: 6 * Theme.space24
                locale: Qt.locale("C")
                month: control.displayedMonth
                year: control.displayedYear

                delegate: Rectangle {
                    id: dayCell
                    required property date date
                    required property int day
                    required property int month

                    readonly property bool currentMonth: month === control.displayedMonth
                    readonly property bool selected: date.getFullYear() === control.value.getFullYear()
                                                       && date.getMonth() === control.value.getMonth()
                                                       && day === control.value.getDate()

                    objectName: "calendar-day-" + date.getFullYear() + "-"
                                + (date.getMonth() + 1) + "-" + day
                    color: selected ? Theme.selection : "transparent"
                    radius: Theme.xsRadius

                    Text {
                        renderType: Text.NativeRendering
                        anchors.centerIn: parent
                        text: dayCell.day
                        color: parent.selected ? Theme.text
                               : (parent.currentMonth ? Theme.text : Theme.dimText)
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fontSize
                        font.weight: Theme.fontWeight
                    }

                    MouseArea {
                        anchors.fill: parent
                        enabled: parent.currentMonth
                        cursorShape: Qt.PointingHandCursor
                        onClicked: control.chooseDate(parent.date)
                    }
                }
            }
        }
    }
}
