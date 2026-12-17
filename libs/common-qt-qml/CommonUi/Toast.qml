import QtQuick

// InAppToast::postStacked(): a surface card at the window's bottom right with
// a left severity stripe, a glyph, and a title above the body text. The accent
// follows the severity; the card itself stays the shared surface colour.
//
// A toast posts itself into the stack of its parent window and removes itself
// when its timer runs out.
Item {
    id: control

    property string severity: "success" // success | warning | error | info
    property string title: ""
    property string message: ""
    property int timeout: Tokens.motionDurationToastDefault
    property bool closeVisible: false

    /// The stack this toast was posted into; `post()` fills it in.
    property Item stack: null

    readonly property color tint: severity === "error" ? Theme.danger
                                : severity === "warning" ? Theme.warning
                                : severity === "success" ? Theme.success
                                                         : Theme.info
    readonly property color accent: severity === "error" ? Theme.danger
                                   : severity === "warning" ? Theme.warningBorder
                                   : severity === "success" ? Theme.success
                                                             : Theme.accent
    readonly property string glyph: severity === "success" ? "✓"
                                   : severity === "warning" ? "⚠︎"
                                   : severity === "error" ? "✕" : ""

    readonly property int paddingH: 14
    readonly property int paddingV: 10

    implicitWidth: 240
    implicitHeight: content.implicitHeight + 2 * paddingV

    // Leave the stack as soon as the last toast is gone, so the window is not
    // left with an empty overlay swallowing clicks.
    function dismiss() { ToastStack.dismiss(control) }

    Timer {
        interval: control.timeout
        running: control.timeout > 0
        onTriggered: control.dismiss()
    }

    Rectangle {
        anchors.fill: parent
        radius: 8
        color: Theme.surface
        clip: true

        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 4
            color: control.accent
        }

        Rectangle {
            width: parent.width
            height: Math.min(5, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.09) }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }

        Rectangle {
            width: parent.width
            y: parent.height - Math.min(10, parent.height / 2)
            height: Math.min(10, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.11) }
            }
        }
    }

    Column {
        id: content

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.leftMargin: control.paddingH
        anchors.rightMargin: control.paddingH
        anchors.topMargin: control.paddingV
        spacing: 3

        Row {
            width: parent.width
            spacing: 6

            Text {
                renderType: Text.NativeRendering
                width: 16
                visible: control.glyph.length > 0
                text: control.glyph
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSize
                font.weight: Font.DemiBold
            }

            Text {
                renderType: Text.NativeRendering
                width: parent.width - 16 - 6
                text: control.title
                textFormat: Text.PlainText
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSize
                font.weight: Font.DemiBold
                wrapMode: Text.Wrap
            }
        }

        Text {
            renderType: Text.NativeRendering
            width: parent.width
            visible: control.message.length > 0
            text: control.message
            textFormat: Text.PlainText
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            wrapMode: Text.Wrap
        }
    }

    // Optional dismiss affordance for hosts that opt into it; the C++ toast
    // itself carries none.
    Text {
        renderType: Text.NativeRendering
        anchors.right: parent.right
        anchors.top: parent.top
        anchors.margins: Theme.space8
        text: "×"
        visible: control.closeVisible
        color: closeArea.containsMouse ? Theme.text : Theme.dimText
        font.family: Theme.fontFamily
        font.pixelSize: 14

        MouseArea {
            id: closeArea
            anchors.fill: parent
            anchors.margins: -4
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: control.dismiss()
        }
    }
}
