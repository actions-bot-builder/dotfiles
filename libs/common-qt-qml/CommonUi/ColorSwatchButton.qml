import QtQuick

Button {
    id: control

    property color colorValue: "transparent"
    property bool showValue: true

    signal colorRequested()

    readonly property color inkColor: ColorUtils.contrastTextColor(colorValue, Theme.text,
                                                                  Theme.textOnAccent)

    implicitWidth: showValue ? 92 : 36
    implicitHeight: Tokens.geometryControlHeightPx
    text: showValue ? control.colorValue.toString().toUpperCase() : ""
    font.family: Theme.monoFontFamily
    font.pixelSize: Theme.xsFontSize
    font.weight: Theme.fontWeight
    Accessible.name: showValue ? qsTr("Choose color %1").arg(text) : qsTr("Choose color")
    onClicked: colorRequested()

    contentItem: Text {
        text: control.text
        font: control.font
        color: control.inkColor
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
        leftPadding: Theme.space4
        rightPadding: Theme.space4
    }

    background: Rectangle {
        radius: Theme.xsRadius
        color: !control.enabled ? Theme.elevated
             : control.down ? Qt.darker(control.colorValue, 1.14)
             : control.hovered ? Qt.lighter(control.colorValue, 1.08)
             : control.colorValue
        border.width: 1
        border.color: Theme.border
    }
}
