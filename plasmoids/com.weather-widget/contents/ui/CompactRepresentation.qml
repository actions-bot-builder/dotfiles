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
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import org.kde.plasma.components 3.0 as PlasmaComponents
import org.kde.plasma.core 2.0 as PlasmaCore
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import CommonUi 1.0 as UI


Loader {
    id: compactRepresentation

    anchors.fill: parent

    readonly property bool vertical: (Plasmoid.formFactor == PlasmaCore.Types.Vertical)
    property bool trayMode: false

    property int defaultWidgetSize: -1
    property int widgetOrder: main.widgetOrder
    property int layoutType: main.layoutType
    property int temperatureType: plasmoid.configuration.temperatureType
    property bool loadingDataComplete: main.loadingDataComplete

    sourceComponent: trayMode ? compactItemInTray
        : layoutType === 2 ? compactItem : widgetOrder === 1 ? compactItemReverse : compactItem

    Layout.fillWidth: compactRepresentation.vertical
    Layout.fillHeight: !compactRepresentation.vertical
    Layout.minimumWidth: item.Layout.minimumWidth // qmllint disable Quick.attached-property-type
    Layout.minimumHeight: item.Layout.minimumHeight // qmllint disable Quick.attached-property-type

    onTemperatureTypeChanged: {
        if (loadingDataComplete === true) {
        dbgprint2('TemperatureType changed')
        main.updateCompactItem()
        }
    }

    Rectangle {
        z: -1
        anchors.fill: parent
        anchors.margins: trayMode ? 1 : 2
        radius: UI.Theme.smallRadius
        color: compactMouseArea.pressed ? UI.Theme.pressed
            : (main.expanded ? UI.Theme.selection
            : (compactMouseArea.containsMouse ? UI.Theme.elevated : "transparent"))
        border.width: !trayMode && (main.expanded || compactMouseArea.containsMouse) ? 1 : 0
        border.color: main.expanded ? UI.Theme.accent : UI.Theme.border
    }

    Component {
        id: compactItem
        CompactItem {
            vertical: compactRepresentation.vertical
        }
    }

    Component {
        id: compactItemReverse
        CompactItem {
            vertical: compactRepresentation.vertical
            reverseOrder: true
        }
    }

    Component {
        id: compactItemInTray
        CompactItem {
            vertical: compactRepresentation.vertical
            trayMode: true
        }
    }

    PlasmaComponents.BusyIndicator {
        id: busyIndicator
        anchors.fill: parent
        visible: !trayMode && !loadingDataComplete
        running: !trayMode && !loadingDataComplete

        states: [
            State {
                name: 'loading'
                when: !loadingDataComplete

                PropertyChanges {
                    busyIndicator.visible: true
                    busyIndicator.running: true
                }

            }
        ]
    }

    MouseArea {
        id: compactMouseArea
        anchors.fill: parent

        acceptedButtons: Qt.LeftButton | Qt.MiddleButton

        cursorShape: Qt.PointingHandCursor

        onClicked: (mouse)=> {
            if (trayMode)
                dbgprint(main.expanded ? "Closing FullRepresentationInTray" : "Opening FullRepresentationInTray")
            if (mouse.button === Qt.MiddleButton) {
                loadingData.failedAttemptCount = 0
                main.loadDataFromInternet()
            } else {
                main.expanded = !main.expanded
            }
        }

        onEntered: main.refreshTooltipSubText()

        PlasmaCore.ToolTipArea {
            id: toolTipArea
            anchors.fill: parent
            active: !trayMode && !main.expanded
            interactive: true
            mainText: main.currentPlace.alias
            subText:  main.toolTipSubText
            textFormat: Text.RichText
        }
    }

    Component.onCompleted: {
        if ((defaultWidgetSize === -1) && (compactRepresentation.width > 0 ||  compactRepresentation.height)) {
            defaultWidgetSize = Math.min(compactRepresentation.width, compactRepresentation.height)
        }
    }
}
