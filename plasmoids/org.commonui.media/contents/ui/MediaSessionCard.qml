// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
// Watchers.Native preview metadata is provided by the native plugin build.
// qmllint disable import unresolved-type
import QtQuick
import QtQuick.Controls as QQC

import CommonUi 1.0 as UI
import Watchers.Native 1.0 as Native
import "MediaUtils.js" as MediaUtils

// Exact Plasma/QML counterpart of a card painted by pie_menu's MediaMenuWindow.
Rectangle {
    id: root

    required property int index
    required property string playerId
    required property string site
    required property string title
    required property string artist
    required property string url
    required property bool playing
    required property bool paused
    required property bool muted
    required property bool live
    required property bool canSeek
    required property double position
    required property double duration
    required property double volume
    required property bool isMpris
    required property bool isMpv
    required property bool isKdeConnect

    property var previewHub: null
    // Set false to freeze the first captured frame as a static preview.
    property bool previewVideo: true
    property bool selected: false
    property bool volumeSliderOpen: false
    property bool pipActive: false

    signal playPauseRequested()
    signal focusRequested()
    signal volumeToggleRequested()
    signal volumeChangeRequested(double value)
    signal seekByRequested(double deltaSeconds)
    signal pipToggleRequested()
    signal closeRequested()

    readonly property bool cardHovered: bodyHover.hovered || volHover.hovered || pipHover.hovered || closeBtn.hovered || sliderHover.hovered
    readonly property string stateLabel: MediaUtils.stateLabel(live, playing)
    readonly property color stateColor: live && playing
                                        ? UI.Theme.danger
                                        : (playing ? UI.Theme.success : UI.Theme.warning)
    readonly property string displayTitle: MediaUtils.displayTitle(title, url)
    readonly property string subtitleText: MediaUtils.subtitleText(artist, site, isMpris)

    function mix(base, tint, amount) {
        return Qt.rgba(base.r + amount * (tint.r - base.r),
                       base.g + amount * (tint.g - base.g),
                       base.b + amount * (tint.b - base.b), 1)
    }

    function formatMediaTime(seconds) {
        return MediaUtils.formatMediaTime(seconds)
    }

    function formatVolumeDb(vol) {
        return MediaUtils.formatVolumeDb(vol)
    }

    implicitHeight: 96
    height: 96
    radius: 8
    color: isKdeConnect ? UI.Theme.violetDeep
         : (playing ? mix(UI.Theme.window, UI.Theme.accent, 0.46) : UI.Theme.button)
    border.width: selected || cardHovered ? 1.4 : 1
    border.color: selected || cardHovered ? UI.Theme.accent : UI.Theme.border

    HoverHandler {
        id: bodyHover
        cursorShape: Qt.PointingHandCursor
    }

    MouseArea {
        anchors.fill: parent
        z: 0
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        cursorShape: Qt.PointingHandCursor
        onClicked: (mouse) => {
            if (mouse.button === Qt.LeftButton)
                root.playPauseRequested()
            else
                root.focusRequested()
        }
    }

    WheelHandler {
        onWheel: (wheel) => {
            const delta = wheel.angleDelta.y
            if (delta !== 0) {
                root.seekByRequested(delta > 0 ? 3.0 : -3.0)
                wheel.accepted = true
            }
        }
    }

    // Unified 144x81 thumbnail slot; narrower art centers uncropped over a blurred backdrop.
    Item {
        id: thumbSlot
        x: 8
        anchors.verticalCenter: parent.verticalCenter
        width: Math.min(144, Math.max(80, (root.width - 18) * 0.4))
        height: width * 9 / 16

        Rectangle {
            id: previewFrame
            anchors.fill: parent
            radius: 4
            color: UI.Theme.surface
            border.width: 1
            border.color: UI.Theme.border
            clip: true

            Native.NativeMediaPreview {
                id: previewImage
                anchors.fill: parent
                anchors.margins: 1
                cornerRadius: Math.max(0, previewFrame.radius - 1)
                hub: root.previewHub
                playerId: root.playerId
                livePreview: root.previewVideo
            }

            Text {
                anchors.centerIn: parent
                width: parent.width - 8
                visible: !previewImage.hasImage
                text: root.site.length > 0 ? root.site.toUpperCase() : "No frame"
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.xxsFontSize
            }

            Rectangle {
                x: 4
                y: 4
                height: 15
                width: pillText.implicitWidth + 10
                radius: 4
                color: Qt.rgba(UI.Theme.window.r, UI.Theme.window.g, UI.Theme.window.b, 205 / 255)

                Text {
                    id: pillText
                    anchors.centerIn: parent
                    text: root.stateLabel
                    textFormat: Text.PlainText
                    color: root.stateColor
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: UI.Theme.xxsFontSize
                    font.weight: Font.Bold
                }
            }
        }
    }

    Item {
        id: infoArea
        anchors.left: thumbSlot.right
        anchors.leftMargin: 10
        anchors.right: parent.right
        anchors.rightMargin: 8
        anchors.top: parent.top
        anchors.bottom: parent.bottom

        Text {
            id: titleLabel
            y: 6
            width: parent.width
            height: 18
            text: root.displayTitle
            textFormat: Text.PlainText
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            color: UI.Theme.text
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.fontSize
            font.weight: Font.Bold
        }

        Text {
            id: subtitleLabel
            y: 25
            width: parent.width
            height: 16
            text: root.subtitleText
            textFormat: Text.PlainText
            elide: Text.ElideRight
            verticalAlignment: Text.AlignVCenter
            color: UI.Theme.muted
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.xsFontSize
        }

        // Volume slider (when toggled) or display-only progress bar.
        Item {
            id: barArea
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: actionRow.top
            anchors.bottomMargin: 2
            height: 12

            HoverHandler {
                id: sliderHover
                enabled: root.volumeSliderOpen
                cursorShape: Qt.PointingHandCursor
            }

            // Volume slider mode
            Item {
                anchors.fill: parent
                visible: root.volumeSliderOpen

                Text {
                    id: volumeDbLabel
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.min(62, parent.width / 2)
                    text: root.formatVolumeDb(root.volume)
                    textFormat: Text.PlainText
                    horizontalAlignment: Text.AlignRight
                    verticalAlignment: Text.AlignVCenter
                    color: UI.Theme.muted
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: UI.Theme.xxsFontSize
                }

                Rectangle {
                    id: volTrack
                    anchors.left: parent.left
                    anchors.leftMargin: 6
                    anchors.right: volumeDbLabel.left
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    height: 5
                    radius: 2.5
                    color: Qt.rgba(UI.Theme.text.r, UI.Theme.text.g, UI.Theme.text.b, 55 / 255)

                    readonly property double frac: Math.max(0, Math.min(1, root.volume))

                    Rectangle {
                        width: parent.width * parent.frac
                        height: parent.height
                        radius: parent.radius
                        color: UI.Theme.text
                    }

                    Rectangle {
                        x: parent.width * parent.frac - width / 2
                        anchors.verticalCenter: parent.verticalCenter
                        width: 10
                        height: 10
                        radius: 5
                        color: UI.Theme.text
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    cursorShape: Qt.PointingHandCursor
                    preventStealing: true

                    function emitAt(mouseX) {
                        if (volTrack.width <= 0)
                            return
                        const localX = mouseX - volTrack.x
                        const frac = Math.max(0, Math.min(1, localX / volTrack.width))
                        root.volumeChangeRequested(frac)
                    }

                    onPressed: (mouse) => emitAt(mouse.x)
                    onPositionChanged: (mouse) => {
                        if (pressed)
                            emitAt(mouse.x)
                    }
                }
            }

            // Playback progress mode
            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: 5
                radius: 2.5
                visible: !root.volumeSliderOpen && root.canSeek && root.duration > 0
                color: Qt.rgba(UI.Theme.text.r, UI.Theme.text.g, UI.Theme.text.b, 35 / 255)

                Rectangle {
                    width: parent.width * Math.max(0, Math.min(1, root.duration > 0 ? root.position / root.duration : 0))
                    height: parent.height
                    radius: parent.radius
                    color: UI.Theme.accent
                }
            }
        }

        // Bottom action row: volume button, time/live status, Close confirm button.
        Item {
            id: actionRow
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.bottomMargin: 6
            height: 22

            Rectangle {
                id: volBtn
                anchors.left: parent.left
                width: 22
                height: 22
                radius: 4
                color: volHover.hovered
                    ? UI.Theme.selectionHover
                    : (root.volumeSliderOpen ? root.mix(UI.Theme.window, UI.Theme.accent, 0.28) : UI.Theme.selection)
                border.width: volHover.hovered ? 1.2 : 0.9
                border.color: volHover.hovered ? UI.Theme.borderHover : UI.Theme.border

                Canvas {
                    id: speakerIcon
                    anchors.fill: parent
                    readonly property bool isMuted: root.muted || root.volume <= 0

                    onIsMutedChanged: requestPaint()
                    Component.onCompleted: requestPaint()

                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        const iconSize = Math.min(width, height) * 0.72
                        const scale = iconSize / 24.0
                        ctx.save()
                        ctx.translate(width / 2, height / 2)
                        ctx.scale(scale, scale)
                        ctx.translate(-12, -12)

                        const ink = UI.Theme.text.toString()
                        ctx.fillStyle = ink
                        ctx.beginPath()
                        ctx.moveTo(3, 9)
                        ctx.lineTo(7, 9)
                        ctx.lineTo(12, 5)
                        ctx.lineTo(12, 19)
                        ctx.lineTo(7, 15)
                        ctx.lineTo(3, 15)
                        ctx.closePath()
                        ctx.fill()

                        ctx.strokeStyle = ink
                        ctx.lineWidth = 1.4
                        ctx.lineCap = "round"
                        if (speakerIcon.isMuted) {
                            ctx.beginPath()
                            ctx.moveTo(16, 9)
                            ctx.lineTo(22, 15)
                            ctx.moveTo(22, 9)
                            ctx.lineTo(16, 15)
                            ctx.stroke()
                        } else {
                            ctx.beginPath()
                            ctx.arc(13, 12, 4, -55 * Math.PI / 180, 55 * Math.PI / 180)
                            ctx.stroke()
                            ctx.beginPath()
                            ctx.arc(16, 12, 9, -55 * Math.PI / 180, 55 * Math.PI / 180)
                            ctx.stroke()
                        }
                        ctx.restore()
                    }
                }

                HoverHandler {
                    id: volHover
                    cursorShape: Qt.PointingHandCursor
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    cursorShape: Qt.PointingHandCursor
                    preventStealing: true
                    onClicked: root.volumeToggleRequested()
                }
            }

            Rectangle {
                id: pipBtn
                anchors.left: volBtn.right
                anchors.leftMargin: 4
                width: 22
                height: 22
                radius: 4
                color: pipHover.hovered
                    ? UI.Theme.selectionHover
                    : (root.pipActive ? root.mix(UI.Theme.window, UI.Theme.accent, 0.28) : UI.Theme.selection)
                border.width: pipHover.hovered || root.pipActive ? 1.2 : 0.9
                border.color: pipHover.hovered ? UI.Theme.borderHover : (root.pipActive ? UI.Theme.accent : UI.Theme.border)

                Canvas {
                    id: pipIcon
                    anchors.fill: parent
                    readonly property color inkColor: root.pipActive ? UI.Theme.accentText : UI.Theme.text

                    onInkColorChanged: requestPaint()
                    Component.onCompleted: requestPaint()

                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        const iconSize = Math.min(width, height) * 0.72
                        const scale = iconSize / 24.0
                        ctx.save()
                        ctx.translate(width / 2, height / 2)
                        ctx.scale(scale, scale)
                        ctx.translate(-12, -12)

                        const ink = pipIcon.inkColor.toString()
                        ctx.strokeStyle = ink
                        ctx.lineWidth = 1.6
                        ctx.lineJoin = "round"
                        ctx.strokeRect(3, 5, 18, 14)

                        ctx.fillStyle = ink
                        ctx.fillRect(11.5, 11, 7, 5.5)
                        ctx.restore()
                    }
                }

                HoverHandler {
                    id: pipHover
                    cursorShape: Qt.PointingHandCursor
                }

                MouseArea {
                    anchors.fill: parent
                    acceptedButtons: Qt.LeftButton
                    cursorShape: Qt.PointingHandCursor
                    preventStealing: true
                    onClicked: root.pipToggleRequested()
                }

                QQC.ToolTip.visible: pipHover.hovered
                QQC.ToolTip.delay: 500
                QQC.ToolTip.text: root.pipActive
                    ? "Close Picture-in-Picture"
                    : "Pop out Picture-in-Picture (I)"
            }

            Text {
                anchors.left: pipBtn.right
                anchors.leftMargin: 6
                anchors.right: closeBtn.left
                anchors.rightMargin: 6
                anchors.verticalCenter: parent.verticalCenter
                text: root.canSeek && root.duration > 0
                    ? (root.formatMediaTime(root.position) + " / " + root.formatMediaTime(root.duration))
                    : (root.live ? "Live stream" : "")
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.xxsFontSize
            }

            UI.ConfirmButton {
                id: closeBtn
                anchors.right: parent.right
                height: 22
                implicitHeight: 22
                width: Math.max(56, implicitWidth)
                leftPadding: 4
                rightPadding: 4
                font.pixelSize: UI.Theme.xsFontSize
                text: "Close"
                promptText: "Confirm"
                timeoutMs: 3000
                variant: "danger"
                confirmVariant: "danger"
                QQC.ToolTip.visible: hovered
                QQC.ToolTip.delay: 500
                QQC.ToolTip.text: "Double-click to close a browser tab or stop an MPRIS player"
                onConfirmed: root.closeRequested()
            }
        }
    }

    // Matches MediaMenuWindow + MediaCloseButton paused dimming overlay without intercepting input.
    Rectangle {
        anchors.fill: parent
        radius: root.radius
        visible: root.paused
        color: Qt.rgba(UI.Theme.pressed.r, UI.Theme.pressed.g, UI.Theme.pressed.b, 0.40)
        z: 10
    }
}
