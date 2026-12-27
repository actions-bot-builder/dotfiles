pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Layouts

// A themed alert panel: a danger-tinted Card with an optional heading and a
// list of selectable messages. Plasmoids used to rebuild this strip by hand,
// including the accent indent, in every error path.
Card {
    id: root

    /// Optional heading; an empty string hides the heading row.
    property string title
    /// One selectable line per entry.
    property var messages: []
    /// Prefix each message with a bullet, for a list of discrete problems.
    property bool bulleted: false
    /// Visual severity: "danger" for errors (default) or "warning" for the
    /// light yellow accent used by transient/startup callouts.
    property string tone: "danger"
    readonly property bool warningTone: tone === "warning"

    color: warningTone ? Theme.warningSurface : Theme.dangerSurface
    border.color: warningTone ? Theme.warningBorder : Theme.danger
    accentColor: warningTone ? Theme.warning : Theme.danger
    radius: Theme.radius
    implicitHeight: body.implicitHeight + 2 * Theme.space8

    ColumnLayout {
        id: body
        anchors.fill: parent
        anchors.margins: Theme.space8
        anchors.leftMargin: Theme.space8 + Theme.cardAccentStripeWidth
        spacing: Theme.space4

        Text {
            renderType: Text.NativeRendering
            Layout.fillWidth: true
            visible: root.title.length > 0
            text: root.title
            textFormat: Text.PlainText
            color: root.warningTone ? Theme.warning : Theme.danger
            font.family: Theme.fontFamily
            font.pixelSize: Theme.smallFontSize
            font.weight: Font.DemiBold
            elide: Text.ElideRight
        }

        Repeater {
            model: root.messages

            delegate: TextEdit {
                required property var modelData

                Layout.fillWidth: true
                text: root.bulleted ? "\u2022 " + modelData : String(modelData)
                textFormat: TextEdit.PlainText
                readOnly: true
                selectByMouse: true
                wrapMode: TextEdit.Wrap
                color: root.warningTone ? Theme.warning : Theme.danger
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smallFontSize
            }
        }
    }
}
