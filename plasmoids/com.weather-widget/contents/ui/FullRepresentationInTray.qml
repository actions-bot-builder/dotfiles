/*
 * Copyright 2015  Martin Kotelnik <clearmartin@seznam.cz>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http: //www.gnu.org/licenses/>.
 */
// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import org.kde.kirigami as Kirigami
import QtQuick.Layouts
import QtQuick.Controls
import CommonUi 1.0 as UI

UI.Panel {
    id: fullRepresentationInTray
    showInsetShadow: false

    property int imageWidth: widgetWidth
    property int imageHeight: widgetHeight

    property double defaultFontPixelSize: UI.Theme.fontSize
    property double footerHeight: defaultFontPixelSize

    property int nextDayItemSpacing: defaultFontPixelSize * 1.2
    property int nextDaysSpacing: defaultFontPixelSize
    property int nextDayHeight: defaultFontPixelSize * 4
    property int headingHeight: defaultFontPixelSize * 2
    property string fullRepresentationAlias: main.fullRepresentationAlias

    Item {
        id: contentFrame
        anchors.fill: parent
        anchors.margins: UI.Theme.padding

        Item {
            id: headerBar
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.right: parent.right
            height: Math.max(locationComboBox.implicitHeight, currentLocationText.implicitHeight, nextDaysButton.height, meteogramButton.height)

            UI.ComboBox {
                id: locationComboBox
                visible: main.placesCount > 0
                anchors.left: parent.left
                anchors.leftMargin: meteogram3.visible ? Math.max(0, meteogram3.x + meteogram3.labelWidth) : 0
                anchors.verticalCenter: parent.verticalCenter
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.fontSize
                font.weight: Font.DemiBold
                leftPadding: UI.Theme.space8
                rightPadding: indicator.width + leftPadding + UI.Theme.space4
                topPadding: 0
                bottomPadding: 0
                implicitHeight: Math.ceil(locationComboMetrics.height) + UI.Theme.space6
                width: Math.min(Math.max(100, contentFrame.width - anchors.leftMargin - Math.max(nextDaysButton.width, meteogramButton.width) - UI.Theme.spacing),
                                Math.round((Math.ceil(locationComboMetrics.advanceWidth) + leftPadding + rightPadding + UI.Theme.space2) * 1.4))
                model: main.placeNames
                currentIndex: main.currentPlaceIndex
                popup.width: Math.max(width, Math.ceil(locationPopupMetrics.advanceWidth) + leftPadding + UI.Theme.space16)
                onActivated: function (index) {
                    if (index !== main.currentPlaceIndex) {
                        dbgprint("selected location index: " + index)
                        main.setPlaceIndex(index, true)
                    }
                }

                TextMetrics {
                    id: locationComboMetrics
                    font: locationComboBox.font
                    text: locationComboBox.displayText.length > 0 ? locationComboBox.displayText : "Ag"
                }

                TextMetrics {
                    id: locationPopupMetrics
                    font: locationComboBox.font
                    text: {
                        var longest = ""
                        for (var i = 0; i < main.placeNames.length; i++) {
                            var entry = String(main.placeNames[i] || "")
                            if (entry.length > longest.length)
                                longest = entry
                        }
                        return longest
                    }
                }
            }

            Text {
                id: currentLocationText
                visible: main.placesCount === 0
                anchors.left: parent.left
                anchors.right: nextDaysButton.visible ? nextDaysButton.left : meteogramButton.left
                anchors.rightMargin: UI.Theme.spacing
                anchors.verticalCenter: parent.verticalCenter
                verticalAlignment: Text.AlignVCenter
                color: UI.Theme.text
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.titleFontSize
                font.weight: Font.DemiBold
                elide: Text.ElideRight

                text: main.formatFullRepresentationTitle()
                Component.onCompleted: {
                    dbgprint2("FullRepresentationInTray")
                    dbgprint((main.currentPlace.alias))
                    dbgprint2(currentLocationText.text)
                }
            }

            Text {
                id: titleSuffixText
                visible: main.placesCount > 0 && UI.Theme.isDevelopment
                anchors.left: locationComboBox.right
                anchors.leftMargin: UI.Theme.spacing
                anchors.right: nextDaysButton.visible ? nextDaysButton.left : meteogramButton.left
                anchors.rightMargin: UI.Theme.spacing
                anchors.verticalCenter: locationComboBox.verticalCenter
                verticalAlignment: Text.AlignVCenter
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                elide: Text.ElideRight
                text: UI.Theme.developmentSuffix.trim()
            }

            UI.Button {
                id: nextDaysButton
                compact: true
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: i18n("List") + " >>"

                onClicked: {
                    dbgprint('clicked weekly forecast button')
                    meteogram3.visible = false
                    nextDays.visible = true
                    hourLegend.visible = true
                    meteogramButton.visible = true
                    nextDaysButton.visible = false
                }
            }

            UI.Button {
                id: meteogramButton
                compact: true
                visible: false
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                text: i18n("Meteogram") + " >>"

                onClicked: {
                    dbgprint('clicked meteogram button')
                    nextDays.visible = false
                    hourLegend.visible = false
                    meteogram3.visible = true
                    nextDaysButton.visible = true
                    meteogramButton.visible = false
                }
            }
        }

        Meteogram {
            id: meteogram3
            trayMode: true

            anchors.top: headerBar.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: frFooter.top

            anchors.topMargin: UI.Theme.space12
            anchors.leftMargin: -labelWidth / 2 + 2
            anchors.rightMargin: -labelWidth / 2 + 6
            anchors.bottomMargin: frFooter.height + 22

            Layout.minimumWidth: 0
            Layout.minimumHeight: 0
        }

        ListView {
            id: nextDays
            visible: false

            model: nextDaysModel

            anchors.top: headerBar.bottom
            anchors.topMargin: Kirigami.Units.gridUnit * 1.8
            anchors.bottom: frFooter.top
            anchors.bottomMargin: defaultFontPixelSize * 0.9

            width: parent.width

            orientation: Qt.Vertical
            spacing: 6
            interactive: true
            snapMode: ListView.SnapToItem
            boundsBehavior: Flickable.StopAtBounds
            displayMarginBeginning: 0
            displayMarginEnd: 0
            clip: true

            ScrollBar.vertical: UI.ScrollBar {
                id: nextDaysScroll
                anchors.top: nextDays.top
                anchors.bottom: nextDays.bottom
            }

            delegate: UI.Card {
                width: nextDays.width - (nextDaysScroll.visible && nextDaysScroll.size < 1.0 ? nextDaysScroll.width + 4 : 0)
                height: (defaultFontPixelSize * 3.8)
                radius: UI.Theme.smallRadius
                color: index % 2 ? UI.Theme.alternate : UI.Theme.surface
                border.color: UI.Theme.borderSubtle

                Text {
                    id: dayTitleText
                    anchors.top: parent.top
                    anchors.topMargin: 4
                    anchors.left: parent.left
                    anchors.leftMargin: 8
                    verticalAlignment: Text.AlignTop
                    text: dayTitle
                    textFormat: Text.PlainText
                    color: UI.Theme.accent
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: UI.Theme.smFontSize
                    font.bold: true
                }

                property double periodMargin: defaultFontPixelSize * 0.5
                property double periodItemWidth: (parent.width - 16 - (periodMargin * 4)) / 4
                property double periodItemHeight: defaultFontPixelSize * 1.5

                Item {
                    anchors.top: dayTitleText.bottom
                    anchors.topMargin: 2
                    anchors.left: parent.left
                    anchors.leftMargin: 4
                    height: periodItemHeight

                    NextDayPeriodItem {
                        id: period1

                        width: periodItemWidth
                        height: parent.height

                        temperature: temperature0
                        iconName: iconName0
                        hidden: hidden0
                        partOfDay: partOfDay0
                        pixelFontSize: defaultFontPixelSize * 1.3
                    }

                    NextDayPeriodItem {
                        id: period2

                        anchors.left: period1.right
                        anchors.leftMargin: periodMargin

                        width: periodItemWidth
                        height: parent.height

                        temperature: temperature1
                        iconName: iconName1
                        hidden: hidden1
                        partOfDay: partOfDay1
                        pixelFontSize: defaultFontPixelSize * 1.3
                    }

                    NextDayPeriodItem {
                        id: period3

                        anchors.left: period2.right
                        anchors.leftMargin: periodMargin

                        width: periodItemWidth
                        height: parent.height

                        temperature: temperature2
                        iconName: iconName2
                        hidden: hidden2
                        partOfDay: partOfDay3
                        pixelFontSize: defaultFontPixelSize * 1.3
                    }

                    NextDayPeriodItem {
                        id: period4

                        anchors.left: period3.right
                        anchors.leftMargin: periodMargin

                        width: periodItemWidth
                        height: parent.height

                        temperature: temperature3
                        iconName: iconName3
                        hidden: hidden3
                        partOfDay: partOfDay3
                        pixelFontSize: defaultFontPixelSize * 1.3
                    }
                }
            }
        }

        RowLayout {
            id: hourLegend
            visible: false
            anchors.top: headerBar.bottom
            anchors.topMargin: defaultFontPixelSize
            anchors.right: nextDays.right
            anchors.left: nextDays.left
            anchors.leftMargin: defaultFontPixelSize * 1.84
            Layout.alignment: Qt.AlignTop | Qt.AlignHCenter
            Layout.fillWidth: true
            spacing: nextDayItemSpacing * 3

            Text {
                text: twelveHourClockEnabled ? '3AM' : '3:00'
                horizontalAlignment: Text.AlignRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                Layout.preferredHeight: 12
            }
            Text {
                text: twelveHourClockEnabled ? '9AM' : '9:00'
                horizontalAlignment: Text.AlignRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                Layout.preferredHeight: 12
            }
            Text {
                text: twelveHourClockEnabled ? '3PM' : '15:00'
                horizontalAlignment: Text.AlignRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                Layout.preferredHeight: 12
            }
            Text {
                text: twelveHourClockEnabled ? '9PM' : '21:00'
                horizontalAlignment: Text.AlignRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                Layout.preferredHeight: 12
            }
        }

        WeatherFooter {
            id: frFooter
            trayMode: true
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            onReloadRequested: main.loadDataFromInternet()
        }
    }
}
