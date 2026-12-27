pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts

// Standalone themed month calendar. MonthGrid supplies locale-aware date,
// weekday, and week-number calculations; CommonUi owns the surrounding chrome
// and interactive day buttons.
Item {
    id: control

    property date selectedDate: new Date(2025, 10, 19)
    property var locale: Qt.locale()
    property bool showWeekNumbers: false
    property bool showSelectedDate: true
    property bool gridVisible: false
    property string selectedDateFormat: "dddd, d MMMM yyyy"
    property int cellSize: 32
    property int displayedMonth: selectedDate.getMonth()
    property int displayedYear: selectedDate.getFullYear()

    readonly property string monthYearText: new Date(displayedYear, displayedMonth, 1)
        .toLocaleDateString(locale, "MMMM yyyy")
    readonly property string selectedDateText: selectedDate.toLocaleDateString(locale,
                                                                               selectedDateFormat)

    signal dateSelected(date selectedDate)

    implicitWidth: monthGrid.implicitWidth + (showWeekNumbers ? cellSize : 0)
                   + 2 * Theme.space8
    implicitHeight: calendarLayout.implicitHeight + 2 * Theme.space8

    function moveMonth(delta) {
        const next = new Date(displayedYear, displayedMonth + delta, 1)
        displayedMonth = next.getMonth()
        displayedYear = next.getFullYear()
    }

    function selectDate(date) {
        if (!date || isNaN(date.getTime()))
            return false
        selectedDate = new Date(date.getFullYear(), date.getMonth(), date.getDate())
        displayedMonth = selectedDate.getMonth()
        displayedYear = selectedDate.getFullYear()
        dateSelected(selectedDate)
        return true
    }

    onSelectedDateChanged: {
        displayedMonth = selectedDate.getMonth()
        displayedYear = selectedDate.getFullYear()
    }

    Rectangle {
        anchors.fill: parent
        radius: control.gridVisible ? 0 : Theme.cardRadius
        color: control.gridVisible ? Theme.window : Theme.surface
        border.width: Tokens.geometryBorderWidth
        border.color: Theme.border
    }

    ColumnLayout {
        id: calendarLayout
        anchors.fill: parent
        anchors.margins: Theme.space8
        spacing: Theme.space4

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space4

            Button {
                text: "‹"
                compact: true
                variant: "flat"
                Accessible.name: qsTr("Previous month")
                onClicked: control.moveMonth(-1)
            }

            Label {
                Layout.fillWidth: true
                text: control.monthYearText
                textStyle: "section"
                horizontalAlignment: Text.AlignHCenter
                Accessible.name: text
            }

            Button {
                text: "›"
                compact: true
                variant: "flat"
                Accessible.name: qsTr("Next month")
                onClicked: control.moveMonth(1)
            }
        }

        QQC.DayOfWeekRow {
            Layout.fillWidth: true
            Layout.preferredHeight: control.cellSize
            locale: control.locale
            spacing: Tokens.space2

            delegate: Text {
                required property string shortName
                width: control.cellSize
                height: control.cellSize
                text: shortName
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.xsFontSize
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.preferredHeight: 6 * control.cellSize
            spacing: Tokens.space2

            QQC.WeekNumberColumn {
                id: weekNumbers
                objectName: "calendarWeekNumberColumn"
                visible: control.showWeekNumbers
                Layout.preferredWidth: control.showWeekNumbers ? control.cellSize : 0
                Layout.minimumWidth: Layout.preferredWidth
                Layout.preferredHeight: 6 * control.cellSize
                locale: control.locale
                month: monthGrid.month
                year: monthGrid.year
                spacing: Tokens.space2

                delegate: Text {
                    required property int weekNumber
                    width: control.cellSize
                    height: control.cellSize
                    text: String(weekNumber)
                    color: Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.xsFontSize
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }

            QQC.MonthGrid {
                id: monthGrid
                objectName: "calendarMonthGrid"
                Layout.fillWidth: true
                Layout.preferredWidth: 7 * control.cellSize + 6 * monthGrid.spacing
                Layout.preferredHeight: 6 * control.cellSize
                padding: 0
                spacing: control.gridVisible ? 0 : Tokens.space2
                locale: control.locale
                month: control.displayedMonth
                year: control.displayedYear

                delegate: Button {
                    id: dayButton
                    required property date date
                    required property int day
                    required property int month
                    required property int year

                    readonly property bool inDisplayedMonth: month === control.displayedMonth
                                                               && year === control.displayedYear
                    width: control.cellSize
                    height: control.cellSize
                    text: String(day)
                    compact: true
                    variant: "flat"
                    checkable: true
                    checked: date.getFullYear() === control.selectedDate.getFullYear()
                             && date.getMonth() === control.selectedDate.getMonth()
                             && date.getDate() === control.selectedDate.getDate()
                    padding: 0
                    Accessible.name: date.toLocaleDateString(control.locale,
                                                             control.selectedDateFormat)
                    onClicked: control.selectDate(date)

                    background: Item {
                        Rectangle {
                            anchors.fill: parent
                            color: "transparent"
                            border.width: control.gridVisible ? 0.5 : 0
                            border.color: Theme.borderSubtle
                        }

                        Rectangle {
                            anchors.fill: parent
                            anchors.margins: control.gridVisible ? Tokens.space2 : 0
                            radius: Theme.xsRadius
                            color: dayButton.checked ? Theme.selection : Theme.selectionHover
                            visible: dayButton.checked || dayButton.hovered
                        }
                    }

                    contentItem: Text {
                        text: dayButton.text
                        color: dayButton.inDisplayedMonth ? Theme.text : Theme.dimText
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fontSize
                        font.weight: Theme.fontWeight
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                }
            }
        }

        Label {
            objectName: "calendarSelectedDateLabel"
            Layout.fillWidth: true
            text: qsTr("Selected: %1").arg(control.selectedDateText)
            textStyle: "caption"
            horizontalAlignment: Text.AlignHCenter
            visible: control.showSelectedDate
            Accessible.name: text
        }
    }
}
