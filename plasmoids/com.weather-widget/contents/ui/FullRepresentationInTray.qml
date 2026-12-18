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
import QtQuick
import org.kde.plasma.components 3.0 as PlasmaComponents
import org.kde.plasma.core as PlasmaCore
import org.kde.kirigami as Kirigami
import org.kde.plasma.plasma5support as Plasma5Support
import QtQuick.Layouts
import QtQuick.Controls
import "../../../common-ui" as UI

UI.Panel {
    id: fullRepresentationInTray

    property int imageWidth: widgetWidth
    property int imageHeight: widgetHeight

    property double defaultFontPixelSize: UI.Theme.fontSize
    property double footerHeight: defaultFontPixelSize

    property int nextDayItemSpacing: defaultFontPixelSize * 1.2
    property int nextDaysSpacing: defaultFontPixelSize
    property int nextDayHeight: defaultFontPixelSize * 4
    property int headingHeight: defaultFontPixelSize * 2
    property string fullRepresentationAlias: main.fullRepresentationAlias

    onFullRepresentationAliasChanged: {
        var t = main.fullRepresentationAlias

        switch (main.timezoneType) {
            case 0:
                t += " (" + getLocalTimeZone() + ")"
                break
            case 1:
                t += " (" + i18n("UTC") + ")"
                break
            case 2:
                if (main.currentPlace.timezoneShortName === "") {
                    main.currentPlace.timezoneShortName = "unknown"
                }
                t += " (" + main.currentPlace.timezoneShortName + ")"
                break
            default:
                t += " (" + "TBA" + ")"
                break
        }
        currentLocationText.text = t
    }

    Item {
        id: contentFrame
        anchors.fill: parent
        anchors.margins: UI.Theme.padding

        Text {
            id: currentLocationText

            anchors.left: parent.left
            anchors.top: parent.top
            anchors.right: nextDaysButton.visible ? nextDaysButton.left : meteogramButton.left
            anchors.rightMargin: UI.Theme.spacing
            height: Math.max(implicitHeight, nextDaysButton.height)
            verticalAlignment: Text.AlignVCenter
            color: UI.Theme.text
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.titleFontSize
            font.weight: Font.DemiBold
            elide: Text.ElideRight

            text: ""
            Component.onCompleted: {
                dbgprint2("FullRepresentationInTray")
                dbgprint((main.currentPlace.alias))
                dbgprint2(currentLocationText.text)
            }
        }

        UI.Button {
            id: nextDaysButton
            compact: true

            anchors.right: parent.right
            anchors.top: parent.top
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

            anchors.right: parent.right
            anchors.top: parent.top
            visible: false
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

        MeteogramInTray {
            id: meteogram3

            anchors.top: currentLocationText.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: frFooter.top

            anchors.topMargin: defaultFontPixelSize * 0.5
            anchors.leftMargin: -labelWidth / 2 + 2
            anchors.rightMargin: -labelWidth / 2 + 6
            anchors.bottomMargin: frFooter.height + 22

            Layout.minimumWidth: 460
            Layout.minimumHeight: 300
        }

        ListView {
            id: nextDays
            visible: false

            model: nextDaysModel

            anchors.top: currentLocationText.bottom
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
            anchors.top: currentLocationText.bottom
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
                height: 12
            }
            Text {
                text: twelveHourClockEnabled ? '9AM' : '9:00'
                horizontalAlignment: Text.AlignRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                height: 12
            }
            Text {
                text: twelveHourClockEnabled ? '3PM' : '15:00'
                horizontalAlignment: Text.AlignRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                height: 12
            }
            Text {
                text: twelveHourClockEnabled ? '9PM' : '21:00'
                horizontalAlignment: Text.AlignRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                height: 12
            }
        }

        /*
         *
         * FOOTER
         *
         */

        MouseArea {
            id: frFooter
            anchors.left: parent.left
            anchors.bottom: parent.bottom

            width: Math.max(lastReloadedTextComponent.contentWidth, reloadTextComponent.contentWidth)
            height: Math.max(lastReloadedTextComponent.contentHeight, reloadTextComponent.contentHeight)

            cursorShape: Qt.PointingHandCursor

            Text {
                id: lastReloadedTextComponent
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize

                text: lastReloadedText
            }

            Text {
                id: reloadTextComponent
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                color: UI.Theme.accent
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                font.weight: Font.DemiBold

                text: '\u21bb ' + i18n("Reload")
                visible: false
            }

            onClicked: {
                main.loadDataFromInternet()
            }
        }

        Text {
            id: creditText

            anchors.right: parent.right
            anchors.bottom: parent.bottom
            verticalAlignment: Text.AlignBottom
            color: creditTrayMouse.containsMouse ? UI.Theme.accent : UI.Theme.muted
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.smallFontSize
            font.underline: creditTrayMouse.containsMouse

            text: currentPlace.creditLabel

            MouseArea {
                id: creditTrayMouse
                cursorShape: Qt.PointingHandCursor
                anchors.fill: parent

                onClicked: {
                    dbgprint('opening: ', currentPlace.creditLink)
                    Qt.openUrlExternally(currentPlace.creditLink)
                }
            }
        }
    }
}
