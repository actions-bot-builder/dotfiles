import QtQuick

// Message-only notification for a failed API request. Clicking the surface
// asks the host to open its error details view; timeout and explicit dismiss
// hide the toast without consuming the error payload.
Item {
    id: control

    property var error: ({})
    property int timeoutMs: 8000
    property bool shown: true

    readonly property string message: error && error.message !== undefined
                                      && String(error.message).length > 0
                                      ? String(error.message) : qsTr("Request failed")
    readonly property color tintColor: Qt.rgba(
        Theme.window.r + 0.18 * (Theme.danger.r - Theme.window.r),
        Theme.window.g + 0.18 * (Theme.danger.g - Theme.window.g),
        Theme.window.b + 0.18 * (Theme.danger.b - Theme.window.b), 1)

    signal detailsRequested(var error)
    signal clicked(var error)
    signal dismissed()

    implicitWidth: 340
    implicitHeight: messageLabel.implicitHeight + 2 * Theme.space8
    visible: shown

    function dismiss() {
        if (!shown)
            return
        shown = false
        dismissed()
    }

    Timer {
        id: expiry

        interval: Math.max(0, control.timeoutMs)
        running: control.shown && control.visible && control.timeoutMs > 0
        repeat: false
        onTriggered: control.dismiss()
    }

    Rectangle {
        anchors.fill: parent
        radius: Math.max(0, Theme.radius - 1)
        color: control.tintColor
        border.width: Tokens.geometryBorderWidth
        border.color: Theme.dangerHover
    }

    Text {
        renderType: Text.NativeRendering
        id: messageLabel

        anchors.fill: parent
        anchors.leftMargin: Tokens.space10
        anchors.rightMargin: Tokens.space10
        anchors.topMargin: Theme.space8
        anchors.bottomMargin: Theme.space8
        text: control.message
        textFormat: Text.PlainText
        color: Theme.text
        font.family: Theme.fontFamily
        font.pixelSize: Theme.fontSize
        font.weight: Theme.fontWeight
        wrapMode: Text.Wrap
        Accessible.ignored: true
    }

    HoverHandler {
        cursorShape: Qt.PointingHandCursor
    }

    TapHandler {
        acceptedButtons: Qt.LeftButton
        onTapped: {
            if (control.shown) {
                control.clicked(control.error)
                control.detailsRequested(control.error)
            }
        }
    }

    Accessible.role: Accessible.AlertMessage
    Accessible.name: messageLabel.text
    Accessible.description: qsTr("Click to view error details")
}
