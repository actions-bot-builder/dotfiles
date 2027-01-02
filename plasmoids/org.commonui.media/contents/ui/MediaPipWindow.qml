// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
// Watchers.Native preview metadata is provided by the native plugin build.
// qmllint disable import unresolved-type
import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Window

import CommonUi 1.0 as UI
import Watchers.Native 1.0 as Native
import "MediaUtils.js" as MediaUtils

// Floating always-on-top Picture-in-Picture window mimicking Chrome's PiP UX.
Window {
    id: root

    property var previewHub: null
    property string playerId: ""
    property var playerData: ({})
    property bool active: false

    property int pipWidth: 384
    property int pipHeight: 216
    property int preferredWidth: 384
    property bool hasCustomPosition: false
    property bool hasCustomSize: false
    property bool draggingWindow: false
    property bool resizingWindow: false
    property bool syncingGeometry: false
    property var preferredScreenBounds: null

    signal playPauseRequested()
    signal focusRequested()
    signal volumeToggleRequested()
    signal volumeChangeRequested(double value)
    signal seekToRequested(double positionSeconds)
    signal seekByRequested(double deltaSeconds)
    signal nextRequested()
    signal previousRequested()
    signal closePipRequested()

    readonly property string site: String(playerData.site || "")
    readonly property string title: String(playerData.title || "")
    readonly property string artist: String(playerData.artist || "")
    readonly property string url: String(playerData.url || "")
    readonly property bool playing: Boolean(playerData.playing)
    readonly property bool paused: Boolean(playerData.paused)
    readonly property bool muted: Boolean(playerData.muted)
    readonly property bool live: Boolean(playerData.live)
    readonly property bool canSeek: Boolean(playerData.canSeek)
    readonly property double position: Number(playerData.position) || 0
    readonly property double duration: Number(playerData.duration) || 0
    readonly property double volume: playerData.volume !== undefined ? Number(playerData.volume) : 1.0
    readonly property bool isMpris: Boolean(playerData.isMpris)
    readonly property bool canGoNext: Boolean(playerData.canGoNext)
    readonly property bool canGoPrevious: Boolean(playerData.canGoPrevious)
    readonly property int mediaWidth: Number(playerData.mediaWidth) || 0
    readonly property int mediaHeight: Number(playerData.mediaHeight) || 0
    readonly property string displayTitle: MediaUtils.displayTitle(title, url)
    readonly property string subtitleText: MediaUtils.subtitleText(artist, site, isMpris)
    readonly property bool controlsVisible: pipHover.hovered || draggingWindow || resizingWindow
        || backTabHover.hovered || closePipHover.hovered
        || prevHover.hovered || playPauseHover.hovered || nextHover.hovered
        || muteHover.hovered
        || seekArea.containsMouse || seekArea.pressed
        || volArea.containsMouse || volArea.pressed
        || backTabHover.hovered || closePipHover.hovered
        || prevHover.hovered || playPauseHover.hovered || nextHover.hovered
        || muteHover.hovered
        || seekArea.containsMouse || seekArea.pressed
        || volArea.containsMouse || volArea.pressed

    function colorWithOpacity(color, opacity) {
        return Qt.rgba(color.r, color.g, color.b, opacity)
    }

    title: "Media Picture-in-Picture"
    flags: Qt.Window | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint
    color: "transparent"
    minimumWidth: 240
    minimumHeight: 135
    maximumWidth: 960
    maximumHeight: 640
    visible: active && playerId.length > 0

    function screenBounds() {
        if (!hasCustomPosition && preferredScreenBounds
                && Number(preferredScreenBounds.width) > 0
                && Number(preferredScreenBounds.height) > 0) {
            return preferredScreenBounds
        }
        return MediaUtils.resolveScreenBounds(
            frame.Screen.virtualX,
            frame.Screen.virtualY,
            frame.Screen.width,
            frame.Screen.height,
            frame.Screen.desktopAvailableWidth,
            frame.Screen.desktopAvailableHeight)
    }

    function syncGeometry() {
        if (syncingGeometry)
            return
        syncingGeometry = true
        try {
            const bounds = screenBounds()
            const sized = MediaUtils.pipAspectSize(
                mediaWidth, mediaHeight, hasCustomSize ? preferredWidth : 384, 240, 960, 135, 480)
            let targetW = sized.width
            let targetH = sized.height
            let targetX = root.x
            let targetY = root.y
            if (!hasCustomPosition) {
                const pos = MediaUtils.defaultPipPosition(
                    targetW, targetH, bounds.x, bounds.y, bounds.width, bounds.height, 24)
                targetX = pos.x
                targetY = pos.y
                targetW = pos.width
                targetH = pos.height
            } else {
                const clamped = MediaUtils.clampPipGeometry(
                    root.x, root.y, targetW, targetH, bounds.x, bounds.y, bounds.width, bounds.height, 4)
                targetX = clamped.x
                targetY = clamped.y
                targetW = clamped.width
                targetH = clamped.height
            }
            pipWidth = targetW
            pipHeight = targetH
            root.width = targetW
            root.height = targetH
            root.x = targetX
            root.y = targetY
        } finally {
            syncingGeometry = false
        }
    }

    function applyResizeFrom(edges, startX, startY, startW, startH, dx, dy) {
        if (syncingGeometry)
            return
        const bounds = screenBounds()
        const hasLeft = (edges & Qt.LeftEdge) !== 0
        const hasRight = (edges & Qt.RightEdge) !== 0
        const hasTop = (edges & Qt.TopEdge) !== 0
        const hasBottom = (edges & Qt.BottomEdge) !== 0
        const next = MediaUtils.resizePipGeometry(
            hasLeft, hasRight, hasTop, hasBottom,
            startX, startY, startW, startH, dx, dy,
            mediaWidth, mediaHeight,
            bounds.x, bounds.y, bounds.width, bounds.height, 4)

        syncingGeometry = true
        try {
            pipWidth = next.width
            pipHeight = next.height
            root.width = next.width
            root.height = next.height
            root.x = next.x
            root.y = next.y
            preferredWidth = next.width
            hasCustomSize = true
            hasCustomPosition = true
        } finally {
            syncingGeometry = false
        }
    }

    onVisibleChanged: {
        if (visible) {
            syncGeometry()
            frame.forceActiveFocus()
            Qt.callLater(function() {
                if (root.visible && !root.hasCustomPosition && !root.draggingWindow && !root.resizingWindow)
                    root.syncGeometry()
            })
        } else {
            singleClickTimer.stop()
            draggingWindow = false
            resizingWindow = false
            dragArea.systemMoveActive = false
        }
    }

    onWidthChanged: {
        if (!syncingGeometry && visible && width >= 240 && Math.round(width) !== pipWidth) {
            pipWidth = Math.round(width)
            preferredWidth = pipWidth
            hasCustomSize = true
        }
    }

    onHeightChanged: {
        if (!syncingGeometry && visible && height >= 135 && Math.round(height) !== pipHeight) {
            pipHeight = Math.round(height)
            hasCustomSize = true
        }
    }

    onPlayerIdChanged: {
        if (visible && !draggingWindow && !resizingWindow && !dragArea.systemMoveActive)
            syncGeometry()
    }

    onMediaWidthChanged: {
        if (visible && !resizingWindow && !draggingWindow && !dragArea.systemMoveActive)
            syncGeometry()
    }

    onMediaHeightChanged: {
        if (visible && !resizingWindow && !draggingWindow && !dragArea.systemMoveActive)
            syncGeometry()
    }

    component ResizeHandle: MouseArea {
        id: handle
        required property int edges
        property real pressGlobalX: 0
        property real pressGlobalY: 0
        property int pressWinX: 0
        property int pressWinY: 0
        property int pressWinW: 0
        property int pressWinH: 0

        acceptedButtons: Qt.LeftButton
        cursorShape: {
            const horizontal = (edges & (Qt.LeftEdge | Qt.RightEdge)) !== 0
            const vertical = (edges & (Qt.TopEdge | Qt.BottomEdge)) !== 0
            if (horizontal && vertical) {
                const left = (edges & Qt.LeftEdge) !== 0
                const top = (edges & Qt.TopEdge) !== 0
                return left === top ? Qt.SizeFDiagCursor : Qt.SizeBDiagCursor
            }
            return horizontal ? Qt.SizeHorCursor : Qt.SizeVerCursor
        }
        hoverEnabled: true
        preventStealing: true
        z: 20

        onPressed: (mouse) => {
            singleClickTimer.stop()
            root.hasCustomSize = true
            root.hasCustomPosition = true
            if (typeof root.startSystemResize === "function" && root.startSystemResize(handle.edges)) {
                root.resizingWindow = false
                mouse.accepted = true
                return
            }
            const globalPos = handle.mapToGlobal(mouse.x, mouse.y)
            pressGlobalX = globalPos.x
            pressGlobalY = globalPos.y
            pressWinX = root.x
            pressWinY = root.y
            pressWinW = root.pipWidth
            pressWinH = root.pipHeight
            root.resizingWindow = true
        }
        onPositionChanged: (mouse) => {
            if (pressed && root.resizingWindow) {
                const globalPos = handle.mapToGlobal(mouse.x, mouse.y)
                root.applyResizeFrom(
                    handle.edges, pressWinX, pressWinY, pressWinW, pressWinH,
                    globalPos.x - pressGlobalX, globalPos.y - pressGlobalY)
            }
        }
        onReleased: root.resizingWindow = false
        onCanceled: root.resizingWindow = false
    }

    Rectangle {
        id: frame

        anchors.fill: parent
        radius: 10
        color: UI.Theme.window
        border.width: 1
        border.color: root.controlsVisible
            ? UI.Theme.accent : root.colorWithOpacity(UI.Theme.text, 0.16)
        clip: true
        focus: true

        Keys.onPressed: (event) => {
            switch (event.key) {
            case Qt.Key_Space:
            case Qt.Key_K:
                root.playPauseRequested()
                event.accepted = true
                break
            case Qt.Key_Left:
                root.seekByRequested(-5.0)
                event.accepted = true
                break
            case Qt.Key_Right:
                root.seekByRequested(5.0)
                event.accepted = true
                break
            case Qt.Key_M:
                root.volumeToggleRequested()
                event.accepted = true
                break
            case Qt.Key_O:
            case Qt.Key_T:
                root.focusRequested()
                event.accepted = true
                break
            case Qt.Key_N:
                root.nextRequested()
                event.accepted = true
                break
            case Qt.Key_P:
                root.previousRequested()
                event.accepted = true
                break
            case Qt.Key_Escape:
                root.closePipRequested()
                event.accepted = true
                break
            }
        }

        HoverHandler {
            id: pipHover
        }

        Native.NativeMediaPreview {
            id: preview
            anchors.fill: parent
            anchors.margins: 1
            cornerRadius: Math.max(0, frame.radius - 1)
            hub: root.previewHub
            playerId: root.playerId
            livePreview: true
        }

        Column {
            anchors.centerIn: parent
            width: parent.width - 32
            spacing: 6
            visible: !preview.hasImage

            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                visible: root.site.length > 0
                height: 20
                width: fallbackSite.implicitWidth + 14
                radius: 4
                color: UI.Theme.surface
                border.width: 1
                border.color: UI.Theme.border

                Text {
                    id: fallbackSite
                    anchors.centerIn: parent
                    text: root.site.toUpperCase()
                    textFormat: Text.PlainText
                    color: UI.Theme.muted
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: UI.Theme.xxsFontSize
                    font.weight: Font.Bold
                }
            }

            Text {
                width: parent.width
                text: root.displayTitle
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                color: UI.Theme.text
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.fontSize
                font.weight: Font.Bold
            }

            Text {
                width: parent.width
                visible: root.subtitleText.length > 0
                text: root.subtitleText
                textFormat: Text.PlainText
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideRight
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.xsFontSize
            }
        }

        Rectangle {
            x: 8
            y: 8
            height: 16
            width: idleBadgeText.implicitWidth + 10
            radius: 4
            visible: root.paused && !root.controlsVisible
            color: root.colorWithOpacity(UI.Theme.window, 0.72)

            Text {
                id: idleBadgeText
                anchors.centerIn: parent
                text: "PAUSED"
                textFormat: Text.PlainText
                color: UI.Theme.warning
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.xxsFontSize
                font.weight: Font.Bold
            }
        }

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: 1
            height: 2
            visible: !root.controlsVisible && root.canSeek && root.duration > 0
            color: root.colorWithOpacity(UI.Theme.text, 0.2)

            Rectangle {
                width: parent.width * Math.max(0, Math.min(1, root.duration > 0 ? root.position / root.duration : 0))
                height: parent.height
                color: UI.Theme.accent
            }
        }

        Timer {
            id: singleClickTimer
            interval: Math.max(180, Math.min(350, Number(Qt.styleHints.mouseDoubleClickInterval) || 250))
            repeat: false
            onTriggered: {
                if (root.visible && !root.draggingWindow && !root.resizingWindow)
                    root.playPauseRequested()
            }
        }

        MouseArea {
            id: dragArea
            anchors.fill: parent
            z: 1
            acceptedButtons: Qt.LeftButton | Qt.MiddleButton
            hoverEnabled: true
            cursorShape: root.draggingWindow ? Qt.ClosedHandCursor : Qt.PointingHandCursor

            property real pressLocalX: 0
            property real pressLocalY: 0
            property real pressGlobalX: 0
            property real pressGlobalY: 0
            property int pressWindowX: 0
            property int pressWindowY: 0
            property int pressButton: Qt.NoButton
            property bool moved: false
            property bool systemMoveActive: false
            property bool doubleClickHandled: false
            readonly property int dragThreshold: 6

            function beginSystemMoveIfSupported() {
                root.hasCustomPosition = true
                if (typeof root.startSystemMove === "function" && root.startSystemMove()) {
                    // Hand the move to the compositor so Wayland/KWin keeps the
                    // surface visible without a local-coordinate feedback loop.
                    systemMoveActive = true
                    pressButton = Qt.NoButton
                    root.draggingWindow = false
                    return true
                }
                return false
            }

            onPressed: (mouse) => {
                singleClickTimer.stop()
                const globalPos = dragArea.mapToGlobal(mouse.x, mouse.y)
                pressLocalX = mouse.x
                pressLocalY = mouse.y
                pressGlobalX = globalPos.x
                pressGlobalY = globalPos.y
                pressWindowX = root.x
                pressWindowY = root.y
                pressButton = mouse.button
                moved = false
                systemMoveActive = false
                doubleClickHandled = false
                frame.forceActiveFocus()
                mouse.accepted = true
                if (MediaUtils.shouldStartImmediateMove(
                        mouse.button === Qt.LeftButton,
                        (mouse.modifiers & Qt.MetaModifier) !== 0)) {
                    moved = true
                    if (!beginSystemMoveIfSupported())
                        root.draggingWindow = true
                }
            }

            onPositionChanged: (mouse) => {
                if (systemMoveActive || !(mouse.buttons & Qt.LeftButton) || pressButton !== Qt.LeftButton)
                    return
                const localDx = mouse.x - pressLocalX
                const localDy = mouse.y - pressLocalY
                if (!moved && MediaUtils.exceedsDragThreshold(localDx, localDy, dragThreshold)) {
                    moved = true
                    singleClickTimer.stop()
                    if (beginSystemMoveIfSupported())
                        return
                    root.draggingWindow = true
                }
                if (moved) {
                    const globalPos = dragArea.mapToGlobal(mouse.x, mouse.y)
                    const dx = globalPos.x - pressGlobalX
                    const dy = globalPos.y - pressGlobalY
                    const bounds = root.screenBounds()
                    const next = MediaUtils.clampPipGeometry(
                        pressWindowX + dx, pressWindowY + dy, root.pipWidth, root.pipHeight,
                        bounds.x, bounds.y, bounds.width, bounds.height, 4)
                    root.x = next.x
                    root.y = next.y
                }
            }

            onReleased: {
                const action = MediaUtils.pipReleaseAction(
                    pressButton === Qt.LeftButton,
                    pressButton === Qt.MiddleButton,
                    moved,
                    systemMoveActive,
                    doubleClickHandled)
                moved = false
                systemMoveActive = false
                pressButton = Qt.NoButton
                doubleClickHandled = false
                root.draggingWindow = false
                if (action === "play_pause")
                    singleClickTimer.restart()
                else if (action === "focus")
                    root.focusRequested()
            }

            onCanceled: {
                moved = false
                systemMoveActive = false
                pressButton = Qt.NoButton
                doubleClickHandled = false
                root.draggingWindow = false
            }

            onDoubleClicked: (mouse) => {
                if (mouse.button === Qt.LeftButton && !moved && !systemMoveActive) {
                    singleClickTimer.stop()
                    doubleClickHandled = true
                    root.focusRequested()
                }
            }

            onWheel: (wheel) => {
                const delta = wheel.angleDelta.y
                if (delta !== 0) {
                    root.seekByRequested(delta > 0 ? 3.0 : -3.0)
                    wheel.accepted = true
                }
            }
        }

        Item {
            id: overlay
            anchors.fill: parent
            z: 2
            opacity: root.controlsVisible ? 1 : 0
            visible: opacity > 0

            Behavior on opacity {
                NumberAnimation { duration: 140 }
            }

            Rectangle {
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                height: 48
                gradient: Gradient {
                    GradientStop { position: 0.0; color: root.colorWithOpacity(UI.Theme.window, 0.80) }
                    GradientStop { position: 1.0; color: "transparent" }
                }
            }

            Rectangle {
                anchors.bottom: parent.bottom
                anchors.left: parent.left
                anchors.right: parent.right
                height: 60
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "transparent" }
                    GradientStop { position: 1.0; color: root.colorWithOpacity(UI.Theme.window, 0.86) }
                }
            }

            Item {
                id: topBar
                z: 10
                anchors.top: parent.top
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.topMargin: 8
                anchors.leftMargin: 10
                anchors.rightMargin: 8
                height: 26

                Rectangle {
                    id: livePill
                    anchors.left: parent.left
                    anchors.verticalCenter: parent.verticalCenter
                    visible: root.live
                    height: 16
                    width: liveLabel.implicitWidth + 10
                    radius: 4
                    color: Qt.rgba(UI.Theme.danger.r, UI.Theme.danger.g, UI.Theme.danger.b, 0.25)

                    Text {
                        id: liveLabel
                        anchors.centerIn: parent
                        text: "LIVE"
                        textFormat: Text.PlainText
                        color: UI.Theme.danger
                        font.family: UI.Theme.fontFamily
                        font.pixelSize: UI.Theme.xxsFontSize
                        font.weight: Font.Bold
                    }
                }

                Text {
                    anchors.left: livePill.visible ? livePill.right : parent.left
                    anchors.leftMargin: livePill.visible ? 6 : 0
                    anchors.right: backTabBtn.left
                    anchors.rightMargin: 8
                    anchors.verticalCenter: parent.verticalCenter
                    text: root.displayTitle
                    textFormat: Text.PlainText
                    elide: Text.ElideRight
                    color: UI.Theme.text
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: UI.Theme.xsFontSize
                    font.weight: Font.Bold
                }

                Rectangle {
                    id: backTabBtn
                    anchors.right: closePipBtn.left
                    anchors.rightMargin: 4
                    anchors.verticalCenter: parent.verticalCenter
                    width: 26
                    height: 26
                    radius: 6
                    color: backTabHover.hovered
                        ? root.colorWithOpacity(UI.Theme.text, 0.22)
                        : root.colorWithOpacity(UI.Theme.window, 0.45)

                    Canvas {
                        anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            const s = Math.min(width, height) * 0.65 / 24.0
                            ctx.save()
                            ctx.translate(width / 2, height / 2)
                            ctx.scale(s, s)
                            ctx.translate(-12, -12)
                            ctx.strokeStyle = UI.Theme.text.toString()
                            ctx.lineWidth = 2.0
                            ctx.lineCap = "round"
                            ctx.lineJoin = "round"
                            ctx.strokeRect(4, 4, 16, 16)
                            ctx.beginPath()
                            ctx.moveTo(15, 15)
                            ctx.lineTo(9, 9)
                            ctx.moveTo(9, 13.5)
                            ctx.lineTo(9, 9)
                            ctx.lineTo(13.5, 9)
                            ctx.stroke()
                            ctx.restore()
                        }
                    }

                    HoverHandler {
                        id: backTabHover
                        cursorShape: Qt.PointingHandCursor
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.PointingHandCursor
                        preventStealing: true
                        onPressed: (mouse) => {
                            if (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.MetaModifier))
                                mouse.accepted = false
                        }
                        onClicked: (mouse) => {
                            if (mouse.button !== Qt.LeftButton)
                                return
                            singleClickTimer.stop()
                            root.focusRequested()
                        }
                    }

                    QQC.ToolTip.visible: backTabHover.hovered
                    QQC.ToolTip.delay: 400
                    QQC.ToolTip.text: "Back to tab"
                }

                Rectangle {
                    id: closePipBtn
                    anchors.right: parent.right
                    anchors.verticalCenter: parent.verticalCenter
                    width: 26
                    height: 26
                    radius: 6
                    color: closePipHover.hovered
                        ? Qt.rgba(UI.Theme.danger.r, UI.Theme.danger.g, UI.Theme.danger.b, 0.85)
                        : root.colorWithOpacity(UI.Theme.window, 0.45)

                    Canvas {
                        anchors.fill: parent
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            const s = Math.min(width, height) * 0.62 / 24.0
                            ctx.save()
                            ctx.translate(width / 2, height / 2)
                            ctx.scale(s, s)
                            ctx.translate(-12, -12)
                            ctx.strokeStyle = UI.Theme.text.toString()
                            ctx.lineWidth = 2.2
                            ctx.lineCap = "round"
                            ctx.beginPath()
                            ctx.moveTo(6.5, 6.5)
                            ctx.lineTo(17.5, 17.5)
                            ctx.moveTo(17.5, 6.5)
                            ctx.lineTo(6.5, 17.5)
                            ctx.stroke()
                            ctx.restore()
                        }
                    }

                    HoverHandler {
                        id: closePipHover
                        cursorShape: Qt.PointingHandCursor
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.PointingHandCursor
                        preventStealing: true
                        onPressed: (mouse) => {
                            if (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.MetaModifier))
                                mouse.accepted = false
                        }
                        onClicked: (mouse) => {
                            if (mouse.button !== Qt.LeftButton)
                                return
                            singleClickTimer.stop()
                            root.closePipRequested()
                        }
                    }

                    QQC.ToolTip.visible: closePipHover.hovered
                    QQC.ToolTip.delay: 400
                    QQC.ToolTip.text: "Close Picture-in-Picture (Esc)"
                }
            }

            Row {
                anchors.horizontalCenter: parent.horizontalCenter
                anchors.verticalCenter: parent.verticalCenter
                anchors.verticalCenterOffset: root.canSeek && root.duration > 0 ? -6 : 0
                spacing: 14

                Rectangle {
                    id: prevBtn
                    anchors.verticalCenter: parent.verticalCenter
                    width: frame.height < 165 ? 28 : 34
                    height: width
                    radius: width / 2
                    visible: root.canGoPrevious || root.canSeek
                    color: prevHover.hovered
                        ? root.colorWithOpacity(UI.Theme.window, 0.78)
                        : root.colorWithOpacity(UI.Theme.window, 0.54)
                    border.width: 1
                    border.color: root.colorWithOpacity(
                        UI.Theme.text, prevHover.hovered ? 0.4 : 0.16)

                    Canvas {
                        id: prevCanvas
                        anchors.fill: parent
                        readonly property bool trackMode: root.isMpris && root.canGoPrevious
                        onTrackModeChanged: requestPaint()
                        Component.onCompleted: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            const s = Math.min(width, height) * 0.55 / 24.0
                            ctx.save()
                            ctx.translate(width / 2, height / 2)
                            ctx.scale(s, s)
                            ctx.translate(-12, -12)
                            ctx.fillStyle = UI.Theme.text.toString()
                            ctx.strokeStyle = UI.Theme.text.toString()
                            ctx.lineWidth = 2.0
                            ctx.lineCap = "round"
                            ctx.lineJoin = "round"
                            if (prevCanvas.trackMode) {
                                ctx.fillRect(5, 6, 2.5, 12)
                                ctx.beginPath()
                                ctx.moveTo(18, 6)
                                ctx.lineTo(9.5, 12)
                                ctx.lineTo(18, 18)
                                ctx.closePath()
                                ctx.fill()
                            } else {
                                ctx.beginPath()
                                ctx.moveTo(12, 6)
                                ctx.lineTo(5, 12)
                                ctx.lineTo(12, 18)
                                ctx.moveTo(19, 6)
                                ctx.lineTo(12, 12)
                                ctx.lineTo(19, 18)
                                ctx.stroke()
                            }
                            ctx.restore()
                        }
                    }

                    HoverHandler {
                        id: prevHover
                        cursorShape: Qt.PointingHandCursor
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.PointingHandCursor
                        preventStealing: true
                        onPressed: (mouse) => {
                            if (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.MetaModifier))
                                mouse.accepted = false
                        }
                        onClicked: (mouse) => {
                            if (mouse.button !== Qt.LeftButton)
                                return
                            singleClickTimer.stop()
                            if (root.isMpris && root.canGoPrevious)
                                root.previousRequested()
                            else
                                root.seekByRequested(-5.0)
                        }
                    }

                    QQC.ToolTip.visible: prevHover.hovered
                    QQC.ToolTip.delay: 400
                    QQC.ToolTip.text: root.isMpris && root.canGoPrevious ? "Previous track" : "Seek back 5s"
                }

                Rectangle {
                    id: playPauseBtn
                    anchors.verticalCenter: parent.verticalCenter
                    width: frame.height < 165 ? 36 : 46
                    height: width
                    radius: width / 2
                    color: playPauseHover.hovered
                        ? root.colorWithOpacity(UI.Theme.window, 0.82)
                        : root.colorWithOpacity(UI.Theme.window, 0.60)
                    border.width: 1
                    border.color: root.colorWithOpacity(
                        UI.Theme.text, playPauseHover.hovered ? 0.5 : 0.22)

                    Canvas {
                        id: playPauseCanvas
                        anchors.fill: parent
                        readonly property bool isPlaying: root.playing
                        onIsPlayingChanged: requestPaint()
                        Component.onCompleted: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            const s = Math.min(width, height) * 0.54 / 24.0
                            ctx.save()
                            ctx.translate(width / 2, height / 2)
                            ctx.scale(s, s)
                            ctx.translate(-12, -12)
                            ctx.fillStyle = UI.Theme.text.toString()
                            if (playPauseCanvas.isPlaying) {
                                ctx.fillRect(6.5, 5, 4, 14)
                                ctx.fillRect(13.5, 5, 4, 14)
                            } else {
                                ctx.beginPath()
                                ctx.moveTo(8, 4.5)
                                ctx.lineTo(19.5, 12)
                                ctx.lineTo(8, 19.5)
                                ctx.closePath()
                                ctx.fill()
                            }
                            ctx.restore()
                        }
                    }

                    HoverHandler {
                        id: playPauseHover
                        cursorShape: Qt.PointingHandCursor
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.PointingHandCursor
                        preventStealing: true
                        onPressed: (mouse) => {
                            if (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.MetaModifier))
                                mouse.accepted = false
                        }
                        onClicked: (mouse) => {
                            if (mouse.button !== Qt.LeftButton)
                                return
                            singleClickTimer.stop()
                            root.playPauseRequested()
                        }
                    }

                    QQC.ToolTip.visible: playPauseHover.hovered
                    QQC.ToolTip.delay: 400
                    QQC.ToolTip.text: root.playing ? "Pause (Space)" : "Play (Space)"
                }

                Rectangle {
                    id: nextBtn
                    anchors.verticalCenter: parent.verticalCenter
                    width: frame.height < 165 ? 28 : 34
                    height: width
                    radius: width / 2
                    visible: root.canGoNext || root.canSeek
                    color: nextHover.hovered
                        ? root.colorWithOpacity(UI.Theme.window, 0.78)
                        : root.colorWithOpacity(UI.Theme.window, 0.54)
                    border.width: 1
                    border.color: root.colorWithOpacity(
                        UI.Theme.text, nextHover.hovered ? 0.4 : 0.16)

                    Canvas {
                        id: nextCanvas
                        anchors.fill: parent
                        readonly property bool trackMode: root.isMpris && root.canGoNext
                        onTrackModeChanged: requestPaint()
                        Component.onCompleted: requestPaint()
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            const s = Math.min(width, height) * 0.55 / 24.0
                            ctx.save()
                            ctx.translate(width / 2, height / 2)
                            ctx.scale(s, s)
                            ctx.translate(-12, -12)
                            ctx.fillStyle = UI.Theme.text.toString()
                            ctx.strokeStyle = UI.Theme.text.toString()
                            ctx.lineWidth = 2.0
                            ctx.lineCap = "round"
                            ctx.lineJoin = "round"
                            if (nextCanvas.trackMode) {
                                ctx.beginPath()
                                ctx.moveTo(6, 6)
                                ctx.lineTo(14.5, 12)
                                ctx.lineTo(6, 18)
                                ctx.closePath()
                                ctx.fill()
                                ctx.fillRect(16.5, 6, 2.5, 12)
                            } else {
                                ctx.beginPath()
                                ctx.moveTo(5, 6)
                                ctx.lineTo(12, 12)
                                ctx.lineTo(5, 18)
                                ctx.moveTo(12, 6)
                                ctx.lineTo(19, 12)
                                ctx.lineTo(12, 18)
                                ctx.stroke()
                            }
                            ctx.restore()
                        }
                    }

                    HoverHandler {
                        id: nextHover
                        cursorShape: Qt.PointingHandCursor
                    }

                    MouseArea {
                        anchors.fill: parent
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.PointingHandCursor
                        preventStealing: true
                        onPressed: (mouse) => {
                            if (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.MetaModifier))
                                mouse.accepted = false
                        }
                        onClicked: (mouse) => {
                            if (mouse.button !== Qt.LeftButton)
                                return
                            singleClickTimer.stop()
                            if (root.isMpris && root.canGoNext)
                                root.nextRequested()
                            else
                                root.seekByRequested(5.0)
                        }
                    }

                    QQC.ToolTip.visible: nextHover.hovered
                    QQC.ToolTip.delay: 400
                    QQC.ToolTip.text: root.isMpris && root.canGoNext ? "Next track" : "Seek forward 5s"
                }
            }

            Column {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                anchors.leftMargin: 10
                anchors.rightMargin: 10
                anchors.bottomMargin: 8
                spacing: 6

                Item {
                    id: seekWrap
                    width: parent.width
                    height: 12
                    visible: root.canSeek && root.duration > 0

                    readonly property double progress: root.duration > 0
                        ? Math.max(0, Math.min(1, root.position / root.duration)) : 0

                    Rectangle {
                        id: seekTrack
                        anchors.left: parent.left
                        anchors.right: parent.right
                        anchors.verticalCenter: parent.verticalCenter
                        height: seekArea.containsMouse || seekArea.pressed ? 6 : 4
                        radius: height / 2
                        color: root.colorWithOpacity(UI.Theme.text, 0.28)

                        Rectangle {
                            width: parent.width * seekWrap.progress
                            height: parent.height
                            radius: parent.radius
                            color: UI.Theme.accent
                        }

                        Rectangle {
                            x: parent.width * seekWrap.progress - width / 2
                            anchors.verticalCenter: parent.verticalCenter
                            width: seekArea.containsMouse || seekArea.pressed ? 11 : 8
                            height: width
                            radius: width / 2
                            color: UI.Theme.text
                        }
                    }

                    MouseArea {
                        id: seekArea
                        anchors.fill: parent
                        anchors.topMargin: -4
                        anchors.bottomMargin: -4
                        hoverEnabled: true
                        acceptedButtons: Qt.LeftButton
                        cursorShape: Qt.PointingHandCursor
                        preventStealing: true

                        function seekAt(mouseX) {
                            if (seekTrack.width <= 0 || root.duration <= 0)
                                return
                            const frac = Math.max(0, Math.min(1, mouseX / seekTrack.width))
                            root.seekToRequested(frac * root.duration)
                        }

                        onPressed: (mouse) => seekAt(mouse.x)
                        onPositionChanged: (mouse) => {
                            if (pressed)
                                seekAt(mouse.x)
                        }
                    }
                }

                Item {
                    width: parent.width
                    height: 24

                    Rectangle {
                        id: muteBtn
                        anchors.left: parent.left
                        anchors.verticalCenter: parent.verticalCenter
                        width: 24
                        height: 24
                        radius: 6
                        color: muteHover.hovered
                            ? root.colorWithOpacity(UI.Theme.text, 0.22)
                            : root.colorWithOpacity(UI.Theme.window, 0.45)

                        Canvas {
                            id: pipSpeakerIcon
                            anchors.fill: parent
                            readonly property bool isMuted: root.muted || root.volume <= 0
                            onIsMutedChanged: requestPaint()
                            Component.onCompleted: requestPaint()
                            onPaint: {
                                const ctx = getContext("2d")
                                ctx.reset()
                                const s = Math.min(width, height) * 0.68 / 24.0
                                ctx.save()
                                ctx.translate(width / 2, height / 2)
                                ctx.scale(s, s)
                                ctx.translate(-12, -12)
                                ctx.fillStyle = UI.Theme.text.toString()
                                ctx.beginPath()
                                ctx.moveTo(3, 9)
                                ctx.lineTo(7, 9)
                                ctx.lineTo(12, 5)
                                ctx.lineTo(12, 19)
                                ctx.lineTo(7, 15)
                                ctx.lineTo(3, 15)
                                ctx.closePath()
                                ctx.fill()
                                ctx.strokeStyle = UI.Theme.text.toString()
                                ctx.lineWidth = 1.6
                                ctx.lineCap = "round"
                                if (pipSpeakerIcon.isMuted) {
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
                            id: muteHover
                            cursorShape: Qt.PointingHandCursor
                        }

                        MouseArea {
                            anchors.fill: parent
                            acceptedButtons: Qt.LeftButton
                            cursorShape: Qt.PointingHandCursor
                            preventStealing: true
                            onPressed: (mouse) => {
                                if (mouse.button === Qt.LeftButton && (mouse.modifiers & Qt.MetaModifier))
                                    mouse.accepted = false
                            }
                            onClicked: (mouse) => {
                                if (mouse.button !== Qt.LeftButton)
                                    return
                                singleClickTimer.stop()
                                root.volumeToggleRequested()
                            }
                        }

                        QQC.ToolTip.visible: muteHover.hovered
                        QQC.ToolTip.delay: 400
                        QQC.ToolTip.text: root.muted || root.volume <= 0 ? "Unmute (M)" : "Mute (M)"
                    }

                    Item {
                        id: volControl
                        anchors.left: muteBtn.right
                        anchors.leftMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        width: root.pipWidth >= 290 ? 56 : 0
                        height: 18
                        visible: width > 0

                        readonly property double frac: root.muted ? 0 : Math.max(0, Math.min(1, root.volume))

                        Rectangle {
                            id: pipVolTrack
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.verticalCenter: parent.verticalCenter
                            height: 4
                            radius: 2
                            color: root.colorWithOpacity(UI.Theme.text, 0.28)

                            Rectangle {
                                width: parent.width * volControl.frac
                                height: parent.height
                                radius: parent.radius
                                color: UI.Theme.text
                            }

                            Rectangle {
                                x: parent.width * volControl.frac - width / 2
                                anchors.verticalCenter: parent.verticalCenter
                                width: 9
                                height: 9
                                radius: 4.5
                                color: UI.Theme.text
                            }
                        }

                        MouseArea {
                            id: volArea
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.LeftButton
                            cursorShape: Qt.PointingHandCursor
                            preventStealing: true

                            function emitAt(mouseX) {
                                if (pipVolTrack.width <= 0)
                                    return
                                root.volumeChangeRequested(Math.max(0, Math.min(1, mouseX / pipVolTrack.width)))
                            }

                            onPressed: (mouse) => emitAt(mouse.x)
                            onPositionChanged: (mouse) => {
                                if (pressed)
                                    emitAt(mouse.x)
                            }
                        }
                    }

                    Text {
                        anchors.left: volControl.visible ? volControl.right : muteBtn.right
                        anchors.leftMargin: 8
                        anchors.right: gripHint.left
                        anchors.rightMargin: 6
                        anchors.verticalCenter: parent.verticalCenter
                        text: root.canSeek && root.duration > 0
                            ? (MediaUtils.formatMediaTime(root.position) + " / " + MediaUtils.formatMediaTime(root.duration))
                            : (root.live ? "Live" : "")
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: root.colorWithOpacity(UI.Theme.text, 0.85)
                        font.family: UI.Theme.fontFamily
                        font.pixelSize: UI.Theme.xxsFontSize
                    }

                    Canvas {
                        id: gripHint
                        anchors.right: parent.right
                        anchors.bottom: parent.bottom
                        width: 10
                        height: 10
                        onPaint: {
                            const ctx = getContext("2d")
                            ctx.reset()
                            ctx.strokeStyle =
                                root.colorWithOpacity(UI.Theme.text, 0.45).toString()
                            ctx.lineWidth = 1.3
                            ctx.lineCap = "round"
                            ctx.beginPath()
                            ctx.moveTo(3, 9)
                            ctx.lineTo(9, 3)
                            ctx.moveTo(6.5, 9)
                            ctx.lineTo(9, 6.5)
                            ctx.stroke()
                        }
                    }
                }
            }
        }

        ResizeHandle {
            edges: Qt.LeftEdge
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: 8
            anchors.bottomMargin: 8
            width: 5
            cursorShape: Qt.SizeHorCursor
        }
        ResizeHandle {
            edges: Qt.RightEdge
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            anchors.topMargin: 8
            anchors.bottomMargin: 8
            width: 5
            cursorShape: Qt.SizeHorCursor
        }
        ResizeHandle {
            edges: Qt.TopEdge
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            height: 5
            cursorShape: Qt.SizeVerCursor
        }
        ResizeHandle {
            edges: Qt.BottomEdge
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.leftMargin: 8
            anchors.rightMargin: 8
            height: 5
            cursorShape: Qt.SizeVerCursor
        }
        ResizeHandle {
            edges: Qt.LeftEdge | Qt.TopEdge
            anchors.left: parent.left
            anchors.top: parent.top
            width: 8
            height: 8
            cursorShape: Qt.SizeFDiagCursor
        }
        ResizeHandle {
            edges: Qt.RightEdge | Qt.TopEdge
            anchors.right: parent.right
            anchors.top: parent.top
            width: 8
            height: 8
            cursorShape: Qt.SizeBDiagCursor
        }
        ResizeHandle {
            edges: Qt.LeftEdge | Qt.BottomEdge
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            width: 8
            height: 8
            cursorShape: Qt.SizeBDiagCursor
        }
        ResizeHandle {
            edges: Qt.RightEdge | Qt.BottomEdge
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: 8
            height: 8
            cursorShape: Qt.SizeFDiagCursor
        }
    }
}
