// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore

import CommonUi 1.0 as UI
import "../../../common" as Shared
import "../../../common/PlayerUtils.js" as PlayerUtils

// Desktop widget: album art when placed on a desktop, the shared full panel
// when expanded. The panel itself lives in ../common/MusicPlayerPanel.qml and
// is the same file the taskbar popup renders.
PlasmoidItem {
    id: root

    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground
    preferredRepresentation: fullRepresentation

    readonly property string noCoverSource: Qt.resolvedUrl("../../../../resources/nocover.svg")

    Shared.PlayerBridge {
        id: bridge
    }

    compactRepresentation: MouseArea {
        id: compactMouse

        visible: true
        implicitWidth: UI.Theme.controlHeight
        implicitHeight: UI.Theme.controlHeight
        Layout.minimumWidth: implicitWidth
        Layout.preferredWidth: UI.Theme.controlHeight
        Layout.minimumHeight: implicitHeight
        Layout.preferredHeight: UI.Theme.controlHeight
        width: implicitWidth
        height: implicitHeight
        cursorShape: Qt.PointingHandCursor
        onClicked: bridge.openWindow()

        Image {
            id: compactArtwork
            anchors.fill: parent
            source: PlayerUtils.artworkSource(bridge.artUrl, bridge.isPlayerActive,
                                              root.noCoverSource)
            fillMode: Image.PreserveAspectCrop
            sourceSize.width: Math.max(1, Math.round(compactMouse.implicitWidth * Screen.devicePixelRatio))
            sourceSize.height: Math.max(1, Math.round(compactMouse.implicitHeight * Screen.devicePixelRatio))
            asynchronous: false
            visible: status === Image.Ready
        }

        UI.Label {
            anchors.centerIn: parent
            visible: !compactArtwork.visible
            text: "♫"
            font.pixelSize: UI.Theme.xsFontSize
            color: bridge.isPlaying ? UI.Theme.accent : UI.Theme.dimText
        }
    }

    fullRepresentation: Shared.MusicPlayerPanel {
        player: bridge
        noCoverSource: root.noCoverSource
    }
}
