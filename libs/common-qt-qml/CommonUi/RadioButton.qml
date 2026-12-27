import QtQuick
import QtQuick.Templates as T

// PE_IndicatorRadioButton: an 18px disc on the surface fill, turning into the
// selection fill with an accent ring and a light centre dot when checked.
T.RadioButton {
    id: control

    spacing: Theme.contractChoiceRadioLabelSpacingPx

    font.family: Theme.fontFamily
    // CE_RadioButtonLabel paints the label one type step below the UI text.
    font.pixelSize: Theme.smFontSize
    font.weight: Theme.fontWeight

    implicitWidth: contentItem.implicitWidth + leftPadding + rightPadding
    implicitHeight: Math.max(contentItem.implicitHeight, Theme.contractChoiceRadioSizePx) + topPadding + bottomPadding

    indicator: Rectangle {
        implicitWidth: Theme.contractChoiceRadioSizePx
        implicitHeight: Theme.contractChoiceRadioSizePx
        x: control.leftPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        radius: width / 2
        color: control.checked ? Theme.selection : Theme.surface
        border.width: 1
        border.color: control.checked || control.hovered ? Theme.accent : Theme.border
        opacity: control.enabled ? 1 : 0.55

        Rectangle {
            anchors.centerIn: parent
            visible: control.checked
            width: Math.round(parent.width * 0.42)
            height: width
            radius: width / 2
            color: Theme.text
        }
    }

    contentItem: Text {
        // indicator.right() + 1 + the label spacing, as the label painter does.
        leftPadding: control.indicator.width + 1 + control.spacing
        text: control.text
        textFormat: Text.PlainText
        font: control.font
        color: control.enabled ? Theme.text : Theme.dimText
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
