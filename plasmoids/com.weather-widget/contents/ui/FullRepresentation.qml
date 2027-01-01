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
import QtQuick.Layouts
import CommonUi 1.0 as UI

UI.Panel {
    id: fullRepresentation
    showInsetShadow: false

    property int imageWidth: widgetWidth
    property int imageHeight: widgetHeight

    property double defaultFontPixelSize: UI.Theme.fontSize
    property double footerHeight: defaultFontPixelSize

    property int headingHeight: defaultFontPixelSize * 2
    property string fullRepresentationAlias: main.fullRepresentationAlias

    // Configured sizes are the natural size, not a hard size: a desktop
    // containment can give the widget more or less room and the meteogram then
    // fills it, so keep the minimum open instead of locking it to the config.
    implicitWidth: main.widgetWidth + UI.Theme.padding * 2
    implicitHeight: main.widgetHeight + headingHeight + footerHeight + 56 + UI.Theme.padding * 2

    Layout.minimumWidth: 0
    Layout.minimumHeight: 0

    Item {
        id: contentFrame
        anchors.fill: parent
        anchors.margins: UI.Theme.padding

        Item {
            id: headerBar
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: Math.max(weatherIcon.height, locationComboBox.implicitHeight, currentLocationText.implicitHeight)

            Image {
                id: weatherIcon
                source: UI.Theme.iconUrl("weather.svg")
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: 18
                height: 18
                sourceSize.width: 36
                sourceSize.height: 36
                fillMode: Image.PreserveAspectFit
            }

            UI.ComboBox {
                id: locationComboBox
                visible: main.placesCount > 0
                anchors.left: parent.left
                anchors.leftMargin: Math.max(weatherIcon.width + UI.Theme.spacing,
                                             meteogram2.x + meteogram2.labelWidth)
                anchors.verticalCenter: parent.verticalCenter
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.fontSize
                font.weight: Font.DemiBold
                leftPadding: UI.Theme.space8
                rightPadding: indicator.width + leftPadding + UI.Theme.space4
                topPadding: 0
                bottomPadding: 0
                implicitHeight: Math.ceil(locationComboMetrics.height) + UI.Theme.space6
                width: Math.min(Math.max(120, contentFrame.width - anchors.leftMargin - UI.Theme.space16),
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
                anchors.left: weatherIcon.right
                anchors.leftMargin: UI.Theme.spacing
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                verticalAlignment: Text.AlignVCenter
                color: UI.Theme.text
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.titleFontSize
                font.weight: Font.DemiBold
                elide: Text.ElideRight

                text: main.formatFullRepresentationTitle()
                Component.onCompleted: {
                    dbgprint2("FullRepresentation")
                    dbgprint((main.currentPlace.alias))
                    dbgprint2(currentLocationText.text)
                    nextDaysCount = nextDaysModel.count
                }
            }

            Text {
                id: titleSuffixText
                visible: main.placesCount > 0 && UI.Theme.isDevelopment
                anchors.left: locationComboBox.right
                anchors.leftMargin: UI.Theme.spacing
                anchors.right: parent.right
                anchors.verticalCenter: locationComboBox.verticalCenter
                verticalAlignment: Text.AlignVCenter
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                elide: Text.ElideRight
                text: UI.Theme.developmentSuffix.trim()
            }
        }

        Meteogram {
            id: meteogram2
            anchors.top: headerBar.bottom
            anchors.topMargin: UI.Theme.space12
            anchors.left: parent.left
            anchors.leftMargin: -4
            anchors.right: parent.right
            anchors.bottom: weatherFooter.top
            anchors.bottomMargin: 64
        }

        WeatherFooter {
            id: weatherFooter
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            onReloadRequested: main.loadDataFromInternet()
        }
    }
}
