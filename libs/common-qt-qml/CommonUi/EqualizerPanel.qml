import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts

// Ten-band equalizer surface. Effects remain owned by the caller; every edit
// emits a complete snapshot suitable for a Rust/Qt bridge.
Card {
    id: control

    default property alias headerContent: headerExtra.data
    property var bandFrequencies: [31, 62, 125, 250, 500, 1000, 2000, 4000, 8000, 16000]
    property var gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
    property real preampDb: 0
    property real tempoPercent: 100
    property real pitchSemitones: 0
    property var presets: []
    property bool showTempo: true
    property bool showPitch: true
    property bool showDownload: true
    property real minimumGain: -12
    property real maximumGain: 12

    signal effectsChanged(var effects)
    signal downloadRequested()

    implicitWidth: 520
    implicitHeight: panelLayout.implicitHeight + 2 * Theme.padding

    function emitEffectsChanged() {
        effectsChanged({
            gains: gains.slice(),
            preampDb: preampDb,
            tempoPercent: tempoPercent,
            pitchSemitones: pitchSemitones
        })
    }

    function setEffects(effects) {
        if (!effects)
            return
        if (effects.gains && effects.gains.length === bandFrequencies.length)
            gains = effects.gains.slice()
        if (effects.preampDb !== undefined)
            preampDb = Number(effects.preampDb)
        if (effects.tempoPercent !== undefined)
            tempoPercent = Number(effects.tempoPercent)
        if (effects.pitchSemitones !== undefined)
            pitchSemitones = Number(effects.pitchSemitones)
        graph.requestPaint()
    }

    function setGain(index, value) {
        if (index < 0 || index >= bandFrequencies.length)
            return
        const next = gains.slice()
        while (next.length < bandFrequencies.length)
            next.push(0)
        next[index] = Math.max(minimumGain, Math.min(maximumGain, Number(value)))
        gains = next
        graph.requestPaint()
        emitEffectsChanged()
    }

    function applyPreset(index) {
        if (index < 0 || index >= presets.length)
            return
        const preset = presets[index]
        if (!preset || !preset.gains || preset.gains.length !== bandFrequencies.length)
            return
        gains = preset.gains.slice()
        preampDb = Number(preset.preampDb || 0)
        graph.requestPaint()
        emitEffectsChanged()
    }

    ColumnLayout {
        id: panelLayout
        anchors.fill: parent
        anchors.margins: Theme.padding
        spacing: Theme.space8

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space8

            Label { text: qsTr("Equalizer"); textStyle: "section" }

            ComboBox {
                Layout.preferredWidth: 160
                model: control.presets.map(function (preset) { return String(preset.name || "") })
                onActivated: (index) => control.applyPreset(index)
            }

            Item { id: headerExtra; Layout.fillWidth: true; implicitWidth: childrenRect.width }

            Button {
                visible: control.showTempo
                text: qsTr("Tempo")
                compact: true
                variant: "flat"
                onClicked: tempoPopup.open()
            }
            Button {
                visible: control.showPitch
                text: qsTr("Pitch")
                compact: true
                variant: "flat"
                onClicked: pitchPopup.open()
            }
            Button {
                visible: control.showDownload
                text: qsTr("Download")
                compact: true
                variant: "flat"
                onClicked: control.downloadRequested()
            }
        }

        Item {
            id: graphFrame
            Layout.fillWidth: true
            Layout.preferredHeight: 180

            Rectangle {
                anchors.fill: parent
                radius: Theme.xsRadius
                color: Theme.window
                border.width: Tokens.geometryBorderWidth
                border.color: Theme.borderSubtle
            }

            Canvas {
                id: graph
                anchors.fill: parent
                anchors.margins: Theme.space8

                function yForGain(gain) {
                    const range = control.maximumGain - control.minimumGain
                    return height - (gain - control.minimumGain) / range * height
                }

                function xForBand(index) {
                    return control.bandFrequencies.length <= 1 ? width / 2
                           : index / (control.bandFrequencies.length - 1) * width
                }

                onPaint: {
                    const ctx = getContext("2d")
                    ctx.clearRect(0, 0, width, height)
                    ctx.strokeStyle = Theme.borderSubtle.toString()
                    ctx.lineWidth = 1
                    const levels = [control.minimumGain, -6, 0, 6, control.maximumGain]
                    for (let i = 0; i < levels.length; ++i) {
                        const y = yForGain(levels[i])
                        ctx.beginPath()
                        ctx.moveTo(0, y + 0.5)
                        ctx.lineTo(width, y + 0.5)
                        ctx.stroke()
                    }

                    if (control.gains.length === 0)
                        return
                    ctx.strokeStyle = Theme.accent.toString()
                    ctx.lineWidth = 2
                    ctx.beginPath()
                    for (let band = 0; band < control.bandFrequencies.length; ++band) {
                        const x = xForBand(band)
                        const y = yForGain(Number(control.gains[band] || 0))
                        if (band === 0)
                            ctx.moveTo(x, y)
                        else
                            ctx.lineTo(x, y)
                    }
                    ctx.stroke()

                    ctx.fillStyle = Theme.accentHover.toString()
                    for (let band = 0; band < control.bandFrequencies.length; ++band) {
                        ctx.beginPath()
                        ctx.arc(xForBand(band), yForGain(Number(control.gains[band] || 0)), 4, 0, Math.PI * 2)
                        ctx.fill()
                    }
                }
            }

            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.SizeVerCursor
                onPressed: (mouse) => control.dragGain(mouse.x, mouse.y)
                onPositionChanged: (mouse) => {
                    if (pressed)
                        control.dragGain(mouse.x, mouse.y)
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Label { text: qsTr("Preamp") }
            Slider {
                Layout.fillWidth: true
                from: control.minimumGain
                to: control.maximumGain
                value: control.preampDb
                onMoved: {
                    control.preampDb = value
                    control.emitEffectsChanged()
                }
            }
            Label { text: control.preampDb.toFixed(1) + " dB"; textStyle: "mono" }
        }
    }

    function dragGain(x, y) {
        const graphX = x - graph.x
        const graphY = y - graph.y
        const index = Math.max(0, Math.min(bandFrequencies.length - 1,
                                           Math.round(graphX / Math.max(1, graph.width) * (bandFrequencies.length - 1))))
        const ratio = 1 - graphY / Math.max(1, graph.height)
        setGain(index, minimumGain + ratio * (maximumGain - minimumGain))
    }

    QQC.Popup {
        id: tempoPopup
        parent: control
        x: control.width - width
        y: control.height
        width: Theme.space48 + Theme.space32
        padding: Theme.space8
        background: Rectangle { radius: Theme.smallRadius; color: Theme.elevated; border.color: Theme.border }
        contentItem: ColumnLayout {
            Label { text: qsTr("Tempo: %1%" ).arg(control.tempoPercent.toFixed(0)); textStyle: "section" }
            Slider {
                Layout.fillWidth: true
                from: 50
                to: 150
                value: control.tempoPercent
                onMoved: { control.tempoPercent = value; control.emitEffectsChanged() }
            }
        }
    }

    QQC.Popup {
        id: pitchPopup
        parent: control
        x: control.width - width
        y: control.height
        width: Theme.space48 + Theme.space32
        padding: Theme.space8
        background: Rectangle { radius: Theme.smallRadius; color: Theme.elevated; border.color: Theme.border }
        contentItem: ColumnLayout {
            Label { text: qsTr("Pitch: %1 semitones").arg(control.pitchSemitones.toFixed(1)); textStyle: "section" }
            Slider {
                Layout.fillWidth: true
                from: -12
                to: 12
                value: control.pitchSemitones
                onMoved: { control.pitchSemitones = value; control.emitEffectsChanged() }
            }
        }
    }
}
