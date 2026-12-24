// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore

import CommonUi 1.0 as UI
import "../../../common" as Shared
import "../../../common/PlayerUtils.js" as PlayerUtils

// Panel/taskbar widget: a compact album art item that expands into the exact
// same panel the desktop widget shows. Both packages render
// ../common/MusicPlayerPanel.qml, so the popup cannot drift from the desktop.
PlasmoidItem {
    id: root

    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground
    // Keep the small album-art item in the panel/on a desktop containment even
    // when Plasma considers the applet expanded; clicking still opens the popup.
    preferredRepresentation: compactRepresentation

    readonly property string noCoverSource: Qt.resolvedUrl("../../../../resources/nocover.svg")

    Shared.PlayerBridge {
        id: bridge
    }

    compactRepresentation: MouseArea {
        id: compactMouse

        // Always present: the empty disc is the "player is closed" state and
        // the launch target, not a hidden placeholder.
        visible: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton
        cursorShape: Qt.PointingHandCursor

        readonly property int artSize: UI.Theme.controlHeight
        implicitWidth: artSize
        implicitHeight: artSize
        Layout.minimumWidth: artSize
        Layout.preferredWidth: artSize
        Layout.maximumWidth: artSize
        Layout.minimumHeight: artSize
        Layout.preferredHeight: artSize
        Layout.maximumHeight: artSize
        Layout.alignment: Qt.AlignVCenter

        width: artSize
        height: artSize

        onClicked: (mouse) => {
            if (mouse.button === Qt.MiddleButton) {
                bridge.togglePlayPause()
                return
            }
            if (!bridge.isPlayerActive) {
                root.expanded = true
                bridge.startMinimized()
                return
            }
            if (mouse.button === Qt.LeftButton)
                root.expanded = !root.expanded
        }

        onWheel: (wheel) => {
            if (!bridge.isPlayerActive)
                return
            const delta = wheel.angleDelta.y > 0 ? 8000 : -8000
            bridge.seekRelative(delta)
        }

        Rectangle {
            anchors.fill: parent
            radius: UI.Theme.smallRadius
            color: compactMouse.pressed ? UI.Theme.pressed
                : (root.expanded ? UI.Theme.selection : UI.Theme.elevated)
            border.width: 2
            border.color: root.expanded ? UI.Theme.accent : UI.Theme.border
            clip: true

            Rectangle {
                anchors.fill: parent
                anchors.margins: 2
                radius: Math.max(0, UI.Theme.smallRadius - 2)
                color: "transparent"
                clip: true

                Image {
                    id: coverImage
                    anchors.fill: parent
                    source: PlayerUtils.artworkSource(bridge.artUrl, bridge.isPlayerActive,
                                                      root.noCoverSource)
                    fillMode: Image.PreserveAspectCrop
                    sourceSize.width: Math.max(1, Math.round(compactMouse.artSize * Screen.devicePixelRatio))
                    sourceSize.height: Math.max(1, Math.round(compactMouse.artSize * Screen.devicePixelRatio))
                    asynchronous: false
                    visible: status === Image.Ready
                }
            }

            UI.Label {
                anchors.centerIn: parent
                visible: !coverImage.visible
                text: "♫"
                font.pixelSize: UI.Theme.xsFontSize
                color: bridge.isPlaying ? UI.Theme.accent : UI.Theme.dimText
            }
        }
    }

    fullRepresentation: Shared.MusicPlayerPanel {
        player: bridge
        noCoverSource: root.noCoverSource
    }
}
