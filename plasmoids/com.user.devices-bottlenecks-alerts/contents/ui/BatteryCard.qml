// A battery card: the device icon, model name and charge meter.
import QtQuick
import QtQuick.Layouts

import CommonUi 1.0 as UI
import "BottleneckUtils.js" as BottleneckUtils

UI.Card {
    id: root

    property var battery: null

    readonly property bool hasPct: !!battery && battery.percentage !== undefined
    readonly property int pct: hasPct ? Number(battery.percentage) : 0
    readonly property string modelName: battery && battery.model ? battery.model : "Unknown Device"
    readonly property bool isLow: !!(battery && battery.is_low)
    readonly property color barFill: isLow ? UI.Theme.danger
        : (pct <= 30 ? UI.Theme.warning : UI.Theme.success)
    readonly property string iconType: (battery && battery.type)
        || BottleneckUtils.deviceIconType(modelName)
    readonly property string iconColor: isLow ? UI.Theme.danger.toString()
        : UI.Theme.accent.toString()

    radius: UI.Theme.radius
    color: isLow ? UI.Theme.dangerSurface : UI.Theme.surface
    border.color: isLow ? UI.Theme.danger : UI.Theme.border
    implicitHeight: batteryLayout.implicitHeight + 2 * UI.Theme.space8

    RowLayout {
        id: batteryLayout
        anchors.fill: parent
        anchors.margins: UI.Theme.space8
        spacing: UI.Theme.space8

        Image {
            id: batteryIcon
            objectName: "batteryIcon"
            // The icon is square: let it fill the row height and preserve its
            // aspect ratio instead of compressing it to a fixed-width slot.
            Layout.alignment: Qt.AlignVCenter
            Layout.preferredWidth: height
            Layout.preferredHeight: UI.Theme.space32
            Layout.fillHeight: true
            sourceSize.width: 32
            sourceSize.height: 32
            fillMode: Image.PreserveAspectFit
            source: BottleneckUtils.deviceIconSource(root.iconType, root.iconColor)
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignVCenter
            spacing: UI.Theme.space4

            Text {
                objectName: "batteryModel"
                Layout.fillWidth: true
                text: root.modelName
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: root.isLow ? UI.Theme.danger : UI.Theme.text
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smFontSize
                font.weight: Font.DemiBold
            }

            UI.MeterBar {
                id: batteryMeter
                objectName: "batteryMeter"
                Layout.fillWidth: true
                value: root.hasPct ? root.pct / 100 : 0
                fillColor: root.barFill
            }

            Binding {
                target: batteryMeter
                property: "barHeight"
                value: UI.Theme.space4
                when: "barHeight" in batteryMeter
            }
        }
    }
}
