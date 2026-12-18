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
import "../../../common-ui" as UI

UI.Panel {
    id: fullRepresentation

    property int imageWidth: widgetWidth
    property int imageHeight: widgetHeight

    property double defaultFontPixelSize: UI.Theme.fontSize
    property double footerHeight: defaultFontPixelSize

    property int headingHeight: defaultFontPixelSize * 2
    property string fullRepresentationAlias: main.fullRepresentationAlias

    // Configured sizes are the natural size, not a hard size: a desktop
    // containment can give the widget more room and the meteogram then fills it.
    implicitWidth: main.widgetWidth + UI.Theme.padding * 2
    implicitHeight: main.widgetHeight + headingHeight + footerHeight + 56 + UI.Theme.padding * 2

    Layout.minimumWidth: implicitWidth
    Layout.minimumHeight: implicitHeight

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

        RowLayout {
            id: headerBar
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            spacing: UI.Theme.spacing

            Image {
                source: Qt.resolvedUrl("../../../common-ui/icons/weather.svg")
                Layout.preferredWidth: 18
                Layout.preferredHeight: 18
                sourceSize.width: 36
                sourceSize.height: 36
                fillMode: Image.PreserveAspectFit
            }

            Text {
                id: currentLocationText
                Layout.fillWidth: true
                verticalAlignment: Text.AlignVCenter
                color: UI.Theme.text
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.titleFontSize
                font.weight: Font.DemiBold
                elide: Text.ElideRight

                text: ""
                Component.onCompleted: {
                    dbgprint2("FullRepresentation")
                    dbgprint((main.currentPlace.alias))
                    dbgprint2(currentLocationText.text)
                    nextDaysCount = nextDaysModel.count
                }
            }

            Text {
                id: prevLocationText
                verticalAlignment: Text.AlignVCenter
                visible: (placesCount > 1)
                color: prevLocMouse.containsMouse ? UI.Theme.borderHover : UI.Theme.accent
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                font.underline: prevLocMouse.containsMouse
                text: "<< " + i18n("Previous Location")

                MouseArea {
                    id: prevLocMouse
                    cursorShape: (prevLocationText.visible) ? Qt.PointingHandCursor : Qt.ArrowCursor
                    anchors.fill: parent
                    enabled: prevLocationText.visible

                    onClicked: {
                        dbgprint('clicked previous location')
                        main.setNextPlace(false, "-")
                    }
                }
            }

            Text {
                id: nextLocationText
                verticalAlignment: Text.AlignVCenter
                visible: (placesCount > 1)
                color: nextLocMouse.containsMouse ? UI.Theme.borderHover : UI.Theme.accent
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize
                font.underline: nextLocMouse.containsMouse
                text: i18n("Next Location") + " >>"

                MouseArea {
                    id: nextLocMouse
                    cursorShape: (nextLocationText.visible) ? Qt.PointingHandCursor : Qt.ArrowCursor
                    anchors.fill: parent
                    enabled: nextLocationText.visible

                    onClicked: {
                        dbgprint('clicked next location')
                        main.setNextPlace(false, "+")
                    }
                }
            }
        }

        Meteogram {
            id: meteogram2
            anchors.top: parent.top
            anchors.topMargin: headingHeight
            anchors.left: parent.left
            anchors.leftMargin: -4
            anchors.right: parent.right
            anchors.bottom: creditText.top
            anchors.bottomMargin: 64
        }

        /*
         *
         * FOOTER
         *
         */

        MouseArea {
            anchors.left: parent.left
            anchors.bottom: parent.bottom

            width: Math.max(lastReloadedTextComponent.contentWidth, reloadTextComponent.contentWidth)
            height: Math.max(lastReloadedTextComponent.contentHeight, reloadTextComponent.contentHeight)

            cursorShape: Qt.PointingHandCursor

            Text {
                id: lastReloadedTextComponent
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                verticalAlignment: Text.AlignBottom
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smallFontSize

                text: lastReloadedText
            }

            Text {
                id: reloadTextComponent
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                verticalAlignment: Text.AlignBottom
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
            color: creditMouse.containsMouse ? UI.Theme.accent : UI.Theme.muted
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.smallFontSize
            font.underline: creditMouse.containsMouse

            text: currentPlace.creditLabel

            MouseArea {
                id: creditMouse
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
