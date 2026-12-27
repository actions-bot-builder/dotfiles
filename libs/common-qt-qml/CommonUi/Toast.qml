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
    property int timeout: Theme.contractToastDefaultDurationMs
    property bool closeVisible: false

    /// The stack this toast was posted into; `post()` fills it in.
    property Item stack: null

    readonly property color tint: severity === "error" ? Theme.danger
                                : severity === "warning" ? Theme.warning
                                : severity === "success" ? Theme.success
                                                         : Theme.info
    readonly property color accent: severity === "error" ? Theme.danger
                                   : severity === "warning" ? Theme.warningBorder
                                   : severity === "success" ? Theme.successHover
                                                             : Theme.accent
    readonly property string glyph: severity === "success" ? "✓"
                                   : severity === "warning" ? "⚠︎"
                                   : severity === "error" ? "✕" : ""

    readonly property int paddingH: Tokens.popoverPaddingX
    readonly property int paddingV: Tokens.popoverPaddingY

    implicitWidth: Math.min(Theme.contractToastMaxWidthPx,
                            Math.max(Theme.contractToastMinWidthPx,
                                     2 * paddingH + Math.max(titleLabel.implicitWidth + (glyph.length ? 22 : 0),
                                                             messageLabel.implicitWidth)))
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
        radius: Theme.contractToastRadiusPx
        color: Theme.surface
        clip: true

        Rectangle {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Theme.contractToastAccentWidthPx
            color: control.accent
        }

        InsetShadow {
            anchors.fill: parent
            topOpacity: 0.09
            bottomOpacity: 0.11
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
                id: titleLabel
                width: Math.max(0, parent.width - (control.glyph.length ? 22 : 0))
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
            id: messageLabel
            width: parent.width
            visible: control.message.length > 0
            text: control.message
            textFormat: Text.PlainText
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            font.weight: Theme.fontWeight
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
