// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts

import CommonUi 1.0 as UI
import "BottleneckUtils.js" as ChurnUtils

UI.Card {
    id: root

    property var entries: []
    // At most three rows are visible; the rest of the list scrolls.
    readonly property int visibleRows: 3

    visible: entries.length > 0
    radius: UI.Theme.radius
    border.color: UI.Theme.warningBorder
    implicitHeight: churnLayout.implicitHeight + 2 * UI.Theme.space8

    ColumnLayout {
        id: churnLayout
        anchors.fill: parent
        anchors.margins: UI.Theme.space8
        spacing: UI.Theme.space4

        RowLayout {
            Layout.fillWidth: true
            spacing: UI.Theme.space6

            Text {
                Layout.fillWidth: true
                text: "SSD write churn"
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: UI.Theme.text
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.smFontSize
                font.weight: Font.DemiBold
            }

            Text {
                objectName: "churnCount"
                text: root.entries.length
                textFormat: Text.PlainText
                color: UI.Theme.muted
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.xsFontSize
            }
        }

        ListView {
            id: churnList
            objectName: "churnList"

            Layout.fillWidth: true
            Layout.preferredHeight: root.visibleRows * UI.Theme.listRowHeightCompact
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            model: root.entries

            QQC.ScrollBar.vertical: UI.ScrollBar {
                id: churnBar
            }

            delegate: Rectangle {
                objectName: "churnRow_" + index
                required property var modelData
                required property int index

                width: churnList.width - (churnBar.visible && churnBar.size < 1.0
                    ? churnBar.width + UI.Theme.space4 : 0)
                height: UI.Theme.listRowHeightCompact
                radius: UI.Theme.xsRadius
                color: index % 2 === 0 ? "transparent" : UI.Theme.alternate

                RowLayout {
                    anchors.fill: parent
                    anchors.leftMargin: UI.Theme.space4
                    anchors.rightMargin: UI.Theme.space4
                    spacing: UI.Theme.space6

                    Text {
                        objectName: "churnLabel"
                        Layout.fillWidth: true
                        text: modelData.label
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: UI.Theme.text
                        font.family: UI.Theme.fontFamily
                        font.pixelSize: UI.Theme.smFontSize
                    }

                    Text {
                        objectName: "churnRate"
                        text: ChurnUtils.churnRateText(modelData)
                        textFormat: Text.PlainText
                        color: UI.Theme.warning
                        font.family: UI.Theme.fontFamily
                        font.pixelSize: UI.Theme.xsFontSize
                    }

                    Text {
                        objectName: "churnAge"
                        text: ChurnUtils.churnAgeText(modelData.detectedAt)
                        textFormat: Text.PlainText
                        color: UI.Theme.muted
                        font.family: UI.Theme.fontFamily
                        font.pixelSize: UI.Theme.xsFontSize
                    }
                }

                HoverHandler {
                    id: churnHover
                }

                QQC.ToolTip.visible: churnHover.hovered
                QQC.ToolTip.delay: 400
                QQC.ToolTip.text: ChurnUtils.churnTooltip(modelData)
            }
        }
    }
}
