import QtQuick

Item {
    id: control

    property string text: ""
    property string textStyle: "body"
    property bool editable: true
    property bool editing: false
    property string accessibleName: ""

    signal committed(string value)
    signal canceled()

    implicitWidth: editing ? editor.implicitWidth : label.implicitWidth
    implicitHeight: Math.max(label.implicitHeight, editor.implicitHeight)
    focus: true
    activeFocusOnTab: true

    function beginEdit() {
        if (!editable || editing)
            return
        editor.text = text
        editing = true
        Qt.callLater(function() {
            editor.forceActiveFocus()
            editor.selectAll()
        })
    }

    function commitEdit() {
        if (!editing)
            return
        text = editor.text
        editing = false
        committed(text)
        forceActiveFocus()
    }

    function cancelEdit() {
        if (!editing)
            return
        editor.text = text
        editing = false
        canceled()
        forceActiveFocus()
    }

    Label {
        id: label

        anchors.fill: parent
        text: control.text
        textStyle: control.textStyle
        visible: !control.editing
        Accessible.name: control.accessibleName.length > 0 ? control.accessibleName : control.text
        Accessible.role: control.editable ? Accessible.EditableText : Accessible.StaticText

        MouseArea {
            anchors.fill: parent
            acceptedButtons: Qt.LeftButton
            cursorShape: control.editable ? Qt.IBeamCursor : Qt.ArrowCursor
            onClicked: control.forceActiveFocus()
            onDoubleClicked: control.beginEdit()
        }
    }

    TextField {
        id: editor

        anchors.fill: parent
        visible: control.editing
        selectByMouse: true
        Accessible.name: control.accessibleName.length > 0 ? control.accessibleName : qsTr("Edit label")
        onAccepted: control.commitEdit()
        onEditingFinished: {
            if (control.editing)
                control.commitEdit()
        }
        Keys.onEscapePressed: event => {
            control.cancelEdit()
            event.accepted = true
        }
    }

    Keys.onReturnPressed: control.beginEdit()
    Keys.onEnterPressed: control.beginEdit()
    Accessible.name: control.accessibleName.length > 0 ? control.accessibleName : control.text
    Accessible.role: control.editable ? Accessible.EditableText : Accessible.StaticText
}
