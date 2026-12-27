import QtQuick
import QtQuick.Templates as T

// PE_IndicatorCheckBox in `style_controls.cpp`: a 16px box on the surface fill
// with a 1px border, turning into the selection fill with an accent border when
// checked, and a light check mark (three dots for the partial state).
T.CheckBox {
    id: control

    spacing: Theme.contractChoiceCheckboxLabelSpacingPx

    font.family: Theme.fontFamily
    // CE_CheckBoxLabel paints the label one type step below the UI text.
    font.pixelSize: Theme.smFontSize
    font.weight: Theme.fontWeight

    implicitWidth: contentItem.implicitWidth + leftPadding + rightPadding
    implicitHeight: Math.max(contentItem.implicitHeight, Theme.contractChoiceCheckboxSizePx) + topPadding + bottomPadding

    readonly property bool marked: control.checkState !== Qt.Unchecked

    indicator: Rectangle {
        implicitWidth: Theme.contractChoiceCheckboxSizePx
        implicitHeight: Theme.contractChoiceCheckboxSizePx
        x: control.leftPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        radius: Theme.contractChoiceCheckboxRadiusPx
        color: control.marked ? Theme.controlChoiceCheckedFill : Theme.controlChoiceSurface
        border.width: 1
        border.color: control.marked || control.hovered ? Theme.controlChoiceCheckedBorder : Theme.controlChoiceUncheckedBorder
        opacity: control.enabled ? 1 : 0.55

        Canvas {
            id: mark

            anchors.fill: parent
            visible: control.marked
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.strokeStyle = Theme.text
                ctx.fillStyle = Theme.text
                if (control.checkState === Qt.PartiallyChecked) {
                    const radius = Math.max(0.75, width / 14)
                    for (let i = -1; i <= 1; ++i) {
                        ctx.beginPath()
                        ctx.arc(width / 2 + i * width / 4, height / 2, radius, 0, 2 * Math.PI)
                        ctx.fill()
                    }
                    return
                }
                // drawCheckMark(): the path below inset by 16% on each side.
                const x = width * 0.16
                const y = height * 0.16
                const w = width * 0.68
                const h = height * 0.68
                ctx.lineWidth = Math.max(1.4, width / 11)
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                ctx.beginPath()
                ctx.moveTo(x + w * 0.22, y + h * 0.52)
                ctx.lineTo(x + w * 0.43, y + h * 0.73)
                ctx.lineTo(x + w * 0.78, y + h * 0.30)
                ctx.stroke()
            }

            Connections {
                target: control
                function onCheckStateChanged() { mark.requestPaint() }
            }
        }
    }

    contentItem: Text {
        // indicator.right() + 1 + the label spacing, as the label painter does.
        leftPadding: control.indicator.width + 1 + control.spacing
        text: control.text
        textFormat: Text.PlainText
        font: control.font
        color: control.enabled ? Theme.controlChoiceLabel : Theme.controlChoiceLabelDisabled
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
