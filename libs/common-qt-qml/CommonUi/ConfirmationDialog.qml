import QtQuick

MessageDialog {
    id: control

    severity: "question"
    confirmation: true
    acceptText: qsTr("Continue")
}
