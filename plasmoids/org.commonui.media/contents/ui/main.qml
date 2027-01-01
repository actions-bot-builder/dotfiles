// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import org.kde.kwindowsystem
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore

import CommonUi 1.0 as UI
import Watchers.Native 1.0 as Native
import "MediaUtils.js" as MediaUtils

PlasmoidItem {
    id: root

    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground

    property int selectedIndex: 0
    property string selectedPlayerId: ""
    property string volumeSliderPlayerId: ""
    property string pipPlayerId: ""
    property var pipPlayerData: ({})

    // On the desktop, stream live video previews only while the user is showing
    // the desktop (Peek at Desktop / Meta+D), while the card list itself stays
    // current. In a panel, refresh everything while expanded or while PiP is open.
    readonly property bool pipActive: pipPlayerId.length > 0
    readonly property bool livePreviewActive: (Plasmoid.formFactor === PlasmaCore.Types.Planar
        ? Boolean(KWindowSystem.showingDesktop) : root.expanded) || root.pipActive
    readonly property bool itemUpdatesActive: Plasmoid.formFactor === PlasmaCore.Types.Planar
        || root.expanded || root.pipActive

    function mix(base, tint, amount) {
        return Qt.rgba(base.r + amount * (tint.r - base.r),
                       base.g + amount * (tint.g - base.g),
                       base.b + amount * (tint.b - base.b), 1)
    }

    function syncPipPlayer() {
        if (pipPlayerId.length === 0) {
            pipPlayerData = ({})
            return
        }
        for (let i = 0; i < hub.count; ++i) {
            const row = hub.playerAt(i)
            if (row && row.playerId === pipPlayerId) {
                pipPlayerData = row
                return
            }
        }
        pipPlayerData = ({})
    }

    function togglePip(playerId) {
        if (!playerId || playerId.length === 0)
            return
        if (pipPlayerId === playerId) {
            pipPlayerId = ""
            pipPlayerData = ({})
            return
        }
        pipPlayerId = playerId
        syncPipPlayer()
        if (root.expanded)
            root.expanded = false
    }

    function syncSelection() {
        const playerIds = []
        for (let i = 0; i < hub.count; ++i) {
            const row = hub.playerAt(i)
            playerIds.push(row && row.playerId !== undefined ? row.playerId : "")
        }
        const next = MediaUtils.selectionState(playerIds, selectedPlayerId, volumeSliderPlayerId, pipPlayerId)
        selectedIndex = next.selectedIndex
        selectedPlayerId = next.selectedPlayerId
        volumeSliderPlayerId = next.volumeSliderPlayerId
        pipPlayerId = next.pipPlayerId
        syncPipPlayer()
    }

    function selectIndex(idx) {
        if (hub.count === 0)
            return
        const wrapped = MediaUtils.wrapIndex(idx, hub.count)
        selectedIndex = wrapped
        const row = hub.playerAt(wrapped)
        selectedPlayerId = row && row.playerId ? row.playerId : ""
    }

    function focusAndMaybeClose(playerId, isMpris) {
        hub.focusPlayer(playerId)
        if (!isMpris && root.expanded)
            root.expanded = false
    }

    Native.NativeMediaHub {
        id: hub
        streaming: root.livePreviewActive

        onCountChanged: root.syncSelection()
        onRowsMoved: root.syncSelection()
        onRowsRemoved: root.syncSelection()
        onRowsInserted: root.syncSelection()
        onDataChanged: root.syncPipPlayer()
    }

    MediaPipWindow {
        id: pipWindow
        previewHub: hub
        playerId: root.pipPlayerId
        playerData: root.pipPlayerData
        active: root.pipActive
        preferredScreenBounds: MediaUtils.resolveScreenBounds(
            root.Screen.virtualX,
            root.Screen.virtualY,
            root.Screen.width,
            root.Screen.height,
            root.Screen.desktopAvailableWidth,
            root.Screen.desktopAvailableHeight)

        onPlayPauseRequested: {
            if (root.pipPlayerId.length > 0)
                hub.sendCommand(root.pipPlayerId, "play_pause")
        }
        onFocusRequested: {
            if (root.pipPlayerId.length > 0) {
                const targetId = root.pipPlayerId
                const isMpris = Boolean(root.pipPlayerData.isMpris)
                root.pipPlayerId = ""
                root.pipPlayerData = ({})
                root.focusAndMaybeClose(targetId, isMpris)
            }
        }
        onVolumeToggleRequested: {
            if (root.pipPlayerId.length > 0)
                hub.sendCommand(root.pipPlayerId, "toggle_mute")
        }
        onVolumeChangeRequested: (value) => {
            if (root.pipPlayerId.length > 0)
                hub.sendCommandWithValue(root.pipPlayerId, "set_volume", value)
        }
        onSeekToRequested: (positionSeconds) => {
            if (root.pipPlayerId.length === 0)
                return
            if (root.pipPlayerData.isMpris) {
                const currentPos = Number(root.pipPlayerData.position) || 0
                hub.sendCommandWithValue(root.pipPlayerId, "seek_by", positionSeconds - currentPos)
            } else {
                hub.sendCommandWithValue(root.pipPlayerId, "seek", positionSeconds)
            }
        }
        onSeekByRequested: (deltaSeconds) => {
            if (root.pipPlayerId.length > 0)
                hub.sendCommandWithValue(root.pipPlayerId, "seek_by", deltaSeconds)
        }
        onNextRequested: {
            if (root.pipPlayerId.length > 0)
                hub.sendCommand(root.pipPlayerId, "next")
        }
        onPreviousRequested: {
            if (root.pipPlayerId.length > 0)
                hub.sendCommand(root.pipPlayerId, root.pipPlayerData.isMpris ? "previous" : "prev")
        }
        onClosePipRequested: {
            root.pipPlayerId = ""
            root.pipPlayerData = ({})
        }
    }

    // Older commonui-sdk builds do not expose updatesEnabled yet; guard the
    // binding so mixed SDK/widget versions still load.
    Binding {
        target: hub
        property: "updatesEnabled"
        value: root.itemUpdatesActive
        when: "updatesEnabled" in hub
    }

    compactRepresentation: MouseArea {
        id: compactMouse

        visible: true
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton
        cursorShape: Qt.PointingHandCursor

        readonly property int iconSize: UI.Theme.controlHeight
        implicitWidth: iconSize
        implicitHeight: iconSize
        Layout.minimumWidth: iconSize
        Layout.preferredWidth: iconSize
        Layout.maximumWidth: iconSize
        Layout.minimumHeight: iconSize
        Layout.preferredHeight: iconSize
        Layout.maximumHeight: iconSize
        Layout.alignment: Qt.AlignVCenter

        onClicked: (mouse) => {
            if (mouse.button === Qt.MiddleButton) {
                hub.pauseAll()
                return
            }
            root.expanded = !root.expanded
        }

        Rectangle {
            anchors.fill: parent
            radius: UI.Theme.smallRadius
            color: compactMouse.pressed ? UI.Theme.pressed
                : (root.expanded ? UI.Theme.selection : "transparent")
            border.width: root.expanded ? UI.Theme.borderWidth : 0
            border.color: UI.Theme.accent

            Image {
                anchors.centerIn: parent
                width: parent.width - UI.Theme.space4
                height: parent.height - UI.Theme.space4
                sourceSize.width: 48
                sourceSize.height: 48
                fillMode: Image.PreserveAspectFit
                source: Qt.resolvedUrl("../images/media.svg")
            }

            Rectangle {
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.margins: 2
                width: 6
                height: 6
                radius: 3
                visible: hub.anyPlaying
                color: UI.Theme.success
            }
        }
    }

    fullRepresentation: UI.Panel {
        id: panel
        showInsetShadow: false
        border.color: "transparent"
        Layout.minimumWidth: 320
        Layout.minimumHeight: 180
        Layout.preferredWidth: 500
        Layout.preferredHeight: Math.min(680,
            2 * UI.Theme.padding + 32 + UI.Theme.spacing + 1 + UI.Theme.spacing
            + (hub.count === 0 ? 74 : hub.count * 96 + Math.max(0, hub.count - 1) * UI.Theme.spacing))
        focus: true

        Keys.onPressed: (event) => {
            if (hub.count === 0)
                return
            const row = hub.playerAt(root.selectedIndex)
            const currentId = row.playerId || ""
            switch (event.key) {
            case Qt.Key_Down:
            case Qt.Key_J:
                root.selectIndex(root.selectedIndex + 1)
                event.accepted = true
                break
            case Qt.Key_Up:
            case Qt.Key_K:
                root.selectIndex(root.selectedIndex - 1)
                event.accepted = true
                break
            case Qt.Key_Space:
            case Qt.Key_Return:
            case Qt.Key_Enter:
                if (currentId.length > 0)
                    hub.sendCommand(currentId, "play_pause")
                event.accepted = true
                break
            case Qt.Key_Left:
                if (currentId.length > 0)
                    hub.sendCommandWithValue(currentId, "seek_by", -5.0)
                event.accepted = true
                break
            case Qt.Key_Right:
                if (currentId.length > 0)
                    hub.sendCommandWithValue(currentId, "seek_by", 5.0)
                event.accepted = true
                break
            case Qt.Key_M:
                if (currentId.length > 0)
                    hub.sendCommand(currentId, "toggle_mute")
                event.accepted = true
                break
            case Qt.Key_O:
            case Qt.Key_T:
                if (currentId.length > 0)
                    root.focusAndMaybeClose(currentId, !!row.isMpris)
                event.accepted = true
                break
            case Qt.Key_N:
                if (currentId.length > 0)
                    hub.sendCommand(currentId, "next")
                event.accepted = true
                break
            case Qt.Key_P:
                if (currentId.length > 0)
                    hub.sendCommand(currentId, row.isMpris ? "previous" : "prev")
                event.accepted = true
                break
            case Qt.Key_I:
                if (currentId.length > 0)
                    root.togglePip(currentId)
                event.accepted = true
                break
            }
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: UI.Theme.padding
            spacing: UI.Theme.spacing

            RowLayout {
                Layout.fillWidth: true
                Layout.preferredHeight: 32
                spacing: 10

                UI.Header {
                    Layout.fillWidth: true
                    title: "Media"
                    iconSource: Qt.resolvedUrl("../images/media.svg")
                }

                Rectangle {
                    visible: !hub.bridgeConnected
                    Layout.preferredHeight: 20
                    Layout.preferredWidth: badgeLabel.implicitWidth + 14
                    radius: 10
                    readonly property color statusCol: !hub.daemonConnected
                        ? UI.Theme.danger : UI.Theme.warning
                    color: root.mix(UI.Theme.window, statusCol, 0.25)

                    Text {
                        id: badgeLabel
                        anchors.centerIn: parent
                        text: !hub.daemonConnected ? "daemon offline" : "Chrome disconnected"
                        textFormat: Text.PlainText
                        color: parent.statusCol
                        font.family: UI.Theme.fontFamily
                        font.pixelSize: UI.Theme.xsFontSize
                        font.weight: Font.Bold
                    }
                }

                Item {
                    Layout.fillWidth: true
                }

                UI.Button {
                    visible: hub.anyPlaying
                    compact: true
                    implicitWidth: 80
                    implicitHeight: 24
                    text: "Pause all"
                    onClicked: hub.pauseAll()
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: 1
                color: UI.Theme.border
            }

            Item {
                Layout.fillWidth: true
                Layout.fillHeight: true

                Text {
                    anchors.fill: parent
                    visible: hub.count === 0
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                    wrapMode: Text.WordWrap
                    textFormat: Text.PlainText
                    color: UI.Theme.muted
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: UI.Theme.smFontSize
                    text: !hub.daemonConnected
                        ? "watchers daemon is not running.\nStart with: systemctl --user start watchers.service"
                        : (!hub.bridgeConnected
                            ? "Chrome extension not connected.\nLoad watchers/chrome-media-extension and run:\nwatchers media install-host <extension-id>"
                            : "No active media players.\nStart a browser video or audio player to control it here.")
                }

                ListView {
                    id: mediaList
                    anchors.fill: parent
                    visible: hub.count > 0
                    clip: true
                    spacing: UI.Theme.spacing
                    boundsBehavior: Flickable.StopAtBounds
                    keyNavigationEnabled: false
                    model: hub

                    readonly property int scrollbarGutter: vbar.visible && vbar.size < 1.0
                        ? vbar.width + UI.Theme.space4 : 0

                    QQC.ScrollBar.vertical: UI.ScrollBar {
                        id: vbar
                    }

                    delegate: MediaSessionCard {
                        width: mediaList.width - mediaList.scrollbarGutter
                        previewHub: hub
                        previewVideo: root.livePreviewActive
                        selected: index === root.selectedIndex
                        volumeSliderOpen: root.volumeSliderPlayerId === playerId
                        pipActive: root.pipPlayerId === playerId

                        onPlayPauseRequested: {
                            panel.forceActiveFocus()
                            root.selectedIndex = index
                            root.selectedPlayerId = playerId
                            hub.sendCommand(playerId, "play_pause")
                        }

                        onFocusRequested: {
                            panel.forceActiveFocus()
                            root.selectedIndex = index
                            root.selectedPlayerId = playerId
                            root.focusAndMaybeClose(playerId, isMpris)
                        }

                        onVolumeToggleRequested: {
                            panel.forceActiveFocus()
                            root.selectedIndex = index
                            root.selectedPlayerId = playerId
                            root.volumeSliderPlayerId = root.volumeSliderPlayerId === playerId ? "" : playerId
                        }

                        onVolumeChangeRequested: (value) => {
                            hub.sendCommandWithValue(playerId, "set_volume", value)
                        }

                        onSeekByRequested: (deltaSeconds) => {
                            hub.sendCommandWithValue(playerId, "seek_by", deltaSeconds)
                        }

                        onPipToggleRequested: {
                            panel.forceActiveFocus()
                            root.selectedIndex = index
                            root.selectedPlayerId = playerId
                            root.togglePip(playerId)
                        }

                        onCloseRequested: {
                            hub.closePlayer(playerId)
                        }
                    }
                }
            }
        }
    }
}
