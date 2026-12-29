import QtQuick
import Watchers.Native

// Interactive waveform surface. Peak decoding is asynchronous and cached by
// NativeWaveform; seeking and edits remain caller-owned.
Item {
    id: control

    property string audioFile: ""
    property int peakCount: 340
    property var peaks: []
    property var rmsValues: []
    property string decodeError: ""
    property string requestId: ""
    property real durationMs: 0
    property real positionMs: 0
    property bool externalPosition: false
    property real loopAMs: -1
    property real loopBMs: -1
    property bool rangeSelectionEnabled: true
    property real rangeDragThresholdPx: Theme.space4
    property bool hasUnsavedEdits: false
    property bool timestampVisible: false
    property real hoverX: -1
    property real selectionStartMs: -1
    property real selectionEndMs: -1

    readonly property bool hasSelection: selectionStartMs >= 0 && selectionEndMs > selectionStartMs
    readonly property real progress: durationMs > 0 ? Math.max(0, Math.min(1, positionMs / durationMs)) : 0
    readonly property real displayedTimeMs: hoverX >= 0 && durationMs > 0 ? timeAt(hoverX) : positionMs
    readonly property string displayedTimestamp: formatTimestamp(displayedTimeMs)

    signal seekRequested(real positionMs)
    signal loopPointRequested(real positionMs)
    signal rangeSelected(real startMs, real endMs)
    signal editRequested(string action, real startMs, real endMs)
    signal applyEditsRequested()
    signal discardEditsRequested()
    signal trackMenuRequested(real globalX, real globalY)
    signal peaksLoadFailed(string path, string error)

    implicitWidth: Tokens.meterPreferredWidth
    implicitHeight: Tokens.geometryControlHeightPx * 2

    function setAudioFile(path) {
        const nextPath = String(path || "")
        if (nextPath === audioFile)
            return
        if (requestId.length > 0)
            NativeWaveform.cancel(requestId)
        requestId = ""
        audioFile = nextPath
    }

    function loadPeaks() {
        if (requestId.length > 0)
            NativeWaveform.cancel(requestId)
        requestId = ""
        peaks = []
        rmsValues = []
        decodeError = ""
        waveform.requestPaint()
        if (audioFile.length === 0)
            return
        requestId = NativeWaveform.requestPeaks(audioFile, Math.max(1, peakCount))
    }

    function timeAt(x) {
        return durationMs > 0 && width > 0
                ? Math.max(0, Math.min(durationMs, Math.round(x / width * durationMs))) : 0
    }

    function formatTimestamp(ms) {
        const value = Math.max(0, Number(ms) || 0)
        const totalSeconds = Math.floor(value / 1000)
        const minutes = Math.floor(totalSeconds / 60)
        const seconds = totalSeconds % 60
        return minutes + ":" + (seconds < 10 ? "0" + seconds : String(seconds))
    }

    function setLoopPoints(aMs, bMs) {
        let a = Number(aMs)
        let b = Number(bMs)
        if (b >= 0 && a > b) {
            const swap = a
            a = b
            b = swap
        }
        loopAMs = a
        loopBMs = b
        waveform.requestPaint()
    }

    function updateSelection(x) {
        const next = timeAt(x)
        selectionStartMs = Math.min(dragStartMs, next)
        selectionEndMs = Math.max(dragStartMs, next)
        waveform.requestPaint()
    }

    property real dragStartMs: -1
    property real dragStartX: -1
    property bool dragging: false

    onAudioFileChanged: loadPeaks()
    onPeakCountChanged: if (audioFile.length > 0) loadPeaks()
    onPeaksChanged: waveform.requestPaint()
    onRmsValuesChanged: waveform.requestPaint()
    onDurationMsChanged: waveform.requestPaint()
    onPositionMsChanged: waveform.requestPaint()
    onHoverXChanged: waveform.requestPaint()
    onLoopAMsChanged: waveform.requestPaint()
    onLoopBMsChanged: waveform.requestPaint()
    onSelectionStartMsChanged: waveform.requestPaint()
    onSelectionEndMsChanged: waveform.requestPaint()

    Connections {
        target: NativeWaveform
        function onPeaksReady(id, path, values, rms, error) {
            if (id !== control.requestId || String(path) !== control.audioFile)
                return
            control.requestId = ""
            if (error && String(error).length > 0) {
                control.decodeError = String(error)
                control.peaksLoadFailed(control.audioFile, control.decodeError)
                return
            }
            control.peaks = values || []
            control.rmsValues = rms || []
            control.decodeError = ""
        }
    }

    Component.onDestruction: {
        if (requestId.length > 0)
            NativeWaveform.cancel(requestId)
    }

    Rectangle {
        anchors.fill: parent
        radius: 3
        color: Theme.surface
        clip: true

        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            height: Math.min(5, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.204) }
                GradientStop { position: 1; color: "transparent" }
            }
        }
        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Math.min(5, parent.width / 2)
            gradient: Gradient {
                GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.094) }
                GradientStop { position: 1; color: "transparent" }
            }
        }
        Rectangle {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Math.min(5, parent.width / 2)
            gradient: Gradient {
                GradientStop { position: 0; color: "transparent" }
                GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.094) }
            }
        }
        Rectangle {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            height: Math.min(10, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0; color: "transparent" }
                GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.255) }
            }
        }
    }

    Canvas {
        id: waveform
        anchors.fill: parent

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            const centerY = height / 2
            const peakHalfHeight = Math.floor(height * 0.4)
            const count = control.peaks.length > 0 ? control.peaks.length : 340
            let maximumPeak = 0
            for (let i = 0; i < control.peaks.length; ++i)
                maximumPeak = Math.max(maximumPeak, Number(control.peaks[i]) || 0)
            const peakScale = peakHalfHeight / (maximumPeak > 0 ? maximumPeak : 1)

            if (control.durationMs > 0 && control.loopAMs >= 0 && control.loopBMs > control.loopAMs) {
                const left = Math.max(0, Math.min(width, control.loopAMs / control.durationMs * width))
                const right = Math.max(0, Math.min(width, control.loopBMs / control.durationMs * width))
                ctx.fillStyle = Theme.accent.toString()
                ctx.globalAlpha = 65 / 255
                ctx.fillRect(left, 0, Math.max(0, right - left), height)
                ctx.globalAlpha = 1
            }

            if (control.hasSelection && control.durationMs > 0) {
                const left = control.selectionStartMs / control.durationMs * width
                const right = control.selectionEndMs / control.durationMs * width
                ctx.fillStyle = Theme.warning.toString()
                ctx.globalAlpha = 50 / 255
                ctx.fillRect(left, 0, Math.max(0, right - left), height)
                ctx.globalAlpha = 1
            }

            if (count > 0) {
                const barSlot = width / count
                const barWidth = Math.max(1, barSlot * 0.75)
                for (let i = 0; i < count; ++i) {
                    const peak = control.peaks.length > 0
                        ? Math.max(0, Math.min(1, Number(control.peaks[i]) || 0)) : 0.18
                    const halfHeight = Math.max(2, Math.floor(peak * peakScale))
                    const x = i * barSlot
                    const played = x <= control.progress * width
                    ctx.fillStyle = played ? Theme.accent.toString() : Theme.selection.toString()
                    const top = centerY - halfHeight
                    const bottom = centerY + halfHeight
                    const radius = Math.min(0.8, barWidth / 2, halfHeight)
                    ctx.beginPath()
                    ctx.moveTo(x + radius, top)
                    ctx.lineTo(x + barWidth - radius, top)
                    ctx.quadraticCurveTo(x + barWidth, top, x + barWidth, top + radius)
                    ctx.lineTo(x + barWidth, bottom - radius)
                    ctx.quadraticCurveTo(x + barWidth, bottom, x + barWidth - radius, bottom)
                    ctx.lineTo(x + radius, bottom)
                    ctx.quadraticCurveTo(x, bottom, x, bottom - radius)
                    ctx.lineTo(x, top + radius)
                    ctx.quadraticCurveTo(x, top, x + radius, top)
                    ctx.closePath()
                    ctx.fill()

                    if (i < control.rmsValues.length) {
                        const rms = Math.max(0, Math.min(peak, Number(control.rmsValues[i]) || 0))
                        const rmsHeight = Math.max(1, Math.floor(rms * peakScale))
                        ctx.fillStyle = Theme.text.toString()
                        ctx.globalAlpha = 0.38
                        ctx.fillRect(x, centerY - rmsHeight, barWidth, rmsHeight * 2)
                        ctx.globalAlpha = 1
                    }
                }
            }

            const currentX = control.progress * width
            if (control.hoverX >= 0 && control.hoverX <= width
                    && Math.round(control.hoverX) !== Math.round(currentX)) {
                ctx.save()
                ctx.strokeStyle = Theme.accent.toString()
                ctx.globalAlpha = 90 / 255
                ctx.lineWidth = 1
                ctx.setLineDash([4, 3])
                ctx.beginPath()
                ctx.moveTo(control.hoverX, 4)
                ctx.lineTo(control.hoverX, height - 4)
                ctx.stroke()
                ctx.restore()
            }

            if (control.durationMs > 0) {
                ctx.fillStyle = Theme.accent.toString()
                if (control.loopAMs >= 0) {
                    const aX = control.loopAMs / control.durationMs * width
                    ctx.fillRect(aX - 1, 0, 2, height)
                    ctx.font = "bold 11px " + Theme.fontFamily
                    ctx.textAlign = "left"
                    ctx.textBaseline = "alphabetic"
                    ctx.fillText("A", aX + 3, 13)
                }
                if (control.loopBMs >= 0) {
                    const bX = control.loopBMs / control.durationMs * width
                    ctx.fillRect(bX - 1, 0, 2, height)
                    ctx.textAlign = "left"
                    ctx.fillText("B", bX - 14, 13)
                }
            }
        }
    }

    Rectangle {
        x: Math.max(0, Math.min(control.width - width,
                                control.progress * control.width - width / 2))
        width: 2
        anchors.top: parent.top
        anchors.bottom: parent.bottom
        color: Theme.text
        visible: control.durationMs > 0
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.LeftButton | Qt.MiddleButton | Qt.RightButton
        hoverEnabled: true
        cursorShape: pressedButtons & Qt.LeftButton ? Qt.PointingHandCursor : Qt.ArrowCursor

        onEntered: control.hoverX = mouseX
        onExited: control.hoverX = -1

        onPressed: function(mouse) {
            const position = control.timeAt(mouse.x)
            if (mouse.button === Qt.RightButton) {
                const global = control.mapToGlobal(mouse.x, mouse.y)
                control.trackMenuRequested(global.x, global.y)
                mouse.accepted = true
                return
            }
            if (mouse.button === Qt.MiddleButton) {
                control.loopPointRequested(position)
                mouse.accepted = true
                return
            }
            control.dragStartMs = position
            control.dragStartX = mouse.x
            control.dragging = true
            if (control.rangeSelectionEnabled)
                control.selectionStartMs = control.selectionEndMs = position
        }

        onPositionChanged: function(mouse) {
            control.hoverX = mouse.x
            if (control.dragging && control.rangeSelectionEnabled)
                control.updateSelection(mouse.x)
        }

        onReleased: function(mouse) {
            if (mouse.button !== Qt.LeftButton || !control.dragging)
                return
            control.dragging = false
            const position = control.timeAt(mouse.x)
            if (control.rangeSelectionEnabled
                    && Math.abs(mouse.x - control.dragStartX) > control.rangeDragThresholdPx) {
                control.updateSelection(mouse.x)
                control.rangeSelected(control.selectionStartMs, control.selectionEndMs)
            } else {
                control.selectionStartMs = -1
                control.selectionEndMs = -1
                if (!control.externalPosition)
                    control.positionMs = position
                control.seekRequested(position)
            }
        }

        onCanceled: {
            control.dragging = false
            control.hoverX = -1
        }
    }

    Text {
        objectName: "waveformTimestampLabel"
        anchors.bottom: parent.bottom
        anchors.right: parent.right
        anchors.bottomMargin: Theme.space4
        anchors.rightMargin: Theme.space6
        visible: control.timestampVisible
        text: control.displayedTimestamp
        textFormat: Text.PlainText
        renderType: Text.NativeRendering
        color: Theme.text
        opacity: 0.35
        font.family: Theme.monoFontFamily
        font.pixelSize: Theme.xsFontSize
        font.bold: true
        z: 2
    }

    Row {
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        anchors.margins: Theme.space4
        spacing: Theme.space4
        visible: control.hasUnsavedEdits

        Button {
            compact: true
            variant: "success"
            text: qsTr("Apply")
            onClicked: control.applyEditsRequested()
        }
        Button {
            compact: true
            variant: "flat"
            text: qsTr("Discard")
            onClicked: control.discardEditsRequested()
        }
    }
}
