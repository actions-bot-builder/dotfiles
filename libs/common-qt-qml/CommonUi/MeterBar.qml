import QtQuick

Item {
    id: control

    property real value: 0
    property color fillColor: Tokens.meterFillColor
    property bool indeterminate: false
    property string caption: ""
    property string captionPosition: "above" // above | aside
    property bool showValue: false
    property string valueFormat: "percent" // percent | fraction | integer

    readonly property string displayCaption: caption.length > 0 ? caption
                                               : showValue ? formatValue(value) : ""
    readonly property real fraction: Math.max(0, Math.min(1, value))
    property real indeterminateOffset: -0.3

    implicitWidth: captionPosition === "aside"
                   ? Tokens.meterPreferredWidth + Theme.space48 + Tokens.meterCaptionGap
                   : Tokens.meterPreferredWidth
    implicitHeight: displayCaption.length === 0 ? Tokens.meterHeight
                    : captionPosition === "above"
                      ? Tokens.meterHeight + Tokens.meterCaptionGap + captionLabel.implicitHeight
                      : Math.max(Tokens.meterHeight, captionLabel.implicitHeight)

    function formatValue(number) {
        const safeValue = Number.isFinite(number) ? number : 0
        if (valueFormat === "fraction")
            return safeValue.toFixed(2)
        if (valueFormat === "integer")
            return String(Math.round(safeValue))
        return Math.round(safeValue * 100) + "%"
    }

    NumberAnimation on indeterminateOffset {
        from: -0.3
        to: 1.0
        duration: Tokens.motionDurationIndeterminateSlide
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
        x: control.captionPosition === "aside" && captionLabel.visible
           ? captionLabel.width + Tokens.meterCaptionGap : 0
        y: control.captionPosition === "above" && captionLabel.visible
           ? captionLabel.height + Tokens.meterCaptionGap
           : Math.max(0, (control.height - height) / 2)
        width: Math.max(0, control.width - x)
        height: Tokens.meterHeight
        radius: height / 2
        color: Tokens.meterTrackColor
        clip: true

        Rectangle {
            id: fill
            x: control.indeterminate ? track.width * control.indeterminateOffset : 0
            width: control.indeterminate ? Math.min(track.width, Tokens.progressIndeterminateChunkWidth)
                                         : track.width * control.fraction
            height: parent.height
            radius: parent.radius
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.lighter(control.fillColor, 1.12) }
                GradientStop { position: 1.0; color: control.fillColor }
            }
        }
    }
}
