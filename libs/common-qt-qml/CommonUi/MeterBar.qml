import QtQuick

Item {
    id: control

    property real value: 0
    property color fillColor: Theme.controlMeterFillDefault
    /// Track thickness. The shared contract keeps the default 8 px; a dense
    /// row can ask for a thinner bar without changing its fill geometry.
    property real barHeight: Theme.contractMeterHeightPx
    property bool indeterminate: false
    property string caption: ""
    property string captionPosition: "above" // above | aside
    property bool showValue: false
    property string valueFormat: "percent" // percent | fraction | integer

    readonly property string displayCaption: caption.length > 0 ? caption
                                               : showValue ? formatValue(value) : ""
    readonly property real fraction: Math.max(0, Math.min(1, value))
    property real indeterminateOffset: 0

    implicitWidth: captionPosition === "aside"
                   ? Theme.contractMeterPreferredWidthPx + Theme.space48 + Theme.contractMeterCaptionGapPx
                   : Theme.contractMeterPreferredWidthPx
    implicitHeight: displayCaption.length === 0 ? control.barHeight
                    : captionPosition === "above"
                      ? control.barHeight + Theme.contractMeterCaptionGapPx + captionLabel.implicitHeight
                      : Math.max(control.barHeight, captionLabel.implicitHeight)

    function formatValue(number) {
        const safeValue = Number.isFinite(number) ? number : 0
        if (valueFormat === "fraction")
            return safeValue.toFixed(2)
        if (valueFormat === "integer")
            return String(Math.round(safeValue))
        return Math.round(safeValue * 100) + "%"
    }

    NumberAnimation on indeterminateOffset {
        from: 0
        to: 1.0
        duration: Theme.contractMeterIndeterminateSlideMs
        easing.type: Easing.InOutSine
        loops: Animation.Infinite
        running: control.indeterminate && control.visible
    }

    Text {
        renderType: Text.NativeRendering
        id: captionLabel
        visible: control.displayCaption.length > 0
        text: control.displayCaption
        color: Theme.muted
        font.family: Theme.fontFamily
        font.pixelSize: Theme.xxsFontSize
        elide: Text.ElideRight
        verticalAlignment: Text.AlignVCenter
        x: 0
        y: control.captionPosition === "above" ? 0 : (control.height - height) / 2
        width: control.captionPosition === "aside"
               ? Math.min(Theme.space48, implicitWidth)
               : control.width
        height: implicitHeight
        horizontalAlignment: Text.AlignRight
    }

    Rectangle {
        id: track
        objectName: "meterBarTrack"
        x: control.captionPosition === "aside" && captionLabel.visible
           ? captionLabel.width + Theme.contractMeterCaptionGapPx : 0
        y: control.captionPosition === "above" && captionLabel.visible
           ? captionLabel.height + Theme.contractMeterCaptionGapPx
           : Math.max(0, (control.height - height) / 2)
        width: Math.max(0, control.width - x)
        height: control.barHeight
        radius: height / 2
        color: Theme.controlMeterTrack
        clip: true

        Rectangle {
            id: fill
            x: control.indeterminate ? (track.width - width) * control.indeterminateOffset : 0
            width: control.indeterminate ? track.width * Theme.contractMeterSlideFraction
                  : control.fraction > 0 ? Math.min(track.width, Math.max(track.width * control.fraction, track.height)) : 0
            height: parent.height
            radius: parent.radius
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.lighter(control.fillColor, Theme.contractMeterFaceLighteningFactor) }
                GradientStop { position: 1.0; color: control.fillColor }
            }
        }
    }
}
