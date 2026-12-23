import QtQuick
import QtQuick.Layouts

// Standard label, arbitrary control and optional wrapped help text.
ColumnLayout {
    id: control

    default property alias contentData: fieldContent.data
    property string label: ""
    property string hint: ""
    property int fieldSpacing: Tokens.space4

    spacing: control.fieldSpacing
    implicitWidth: Math.max(labelText.implicitWidth,
                            fieldContent.implicitWidth,
                            hintText.implicitWidth)
    implicitHeight: (labelText.visible ? labelText.implicitHeight + spacing : 0)
                     + (hintText.visible ? hintText.implicitHeight + spacing : 0)
                     + fieldContent.implicitHeight

    Label {
        id: labelText
        visible: control.label.length > 0
        Layout.fillWidth: true
        text: control.label
        textStyle: "section"
    }

    Label {
        id: hintText
        visible: control.hint.length > 0
        Layout.fillWidth: true
        text: control.hint
        textStyle: "muted"
        wrapMode: Text.Wrap
    }

    Item {
        id: fieldContent
        Layout.fillWidth: true
        implicitWidth: childrenRect.width
        implicitHeight: childrenRect.height
    }
}
