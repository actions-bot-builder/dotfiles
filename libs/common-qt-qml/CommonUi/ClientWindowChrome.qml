import QtQuick
import QtQuick.Window

// QML port of `libs/common-qt/src/ui/style/client_window_chrome.cpp`.
//
// A frameless host puts this at its root: a rounded window frame on
// @window-background, a 24px @elevated-surface titlebar with the 16px icon, a
// centred demi-bold 11px title and three 32x24 control cells. The cells meet
// edge to edge, the hover fill is @selection, the press fill is
// @selection-hover, and the close glyph re-inks in the danger colour on hover,
// exactly as ChromeButton::paintEvent does.
//
// The titlebar drags the window through the compositor; the edge strips call
// startSystemResize(), which replaces the four WindowResizeHandle widgets.
Item {
    id: root

    property string title: ""
    property url iconSource
    property bool maximized: false

    signal minimizeRequested()
    signal maximizeRequested()
    signal closeRequested()

    /// The application content below the titlebar.
    default property alias contentData: contentItem.data

    readonly property int controlCellWidth: Tokens.windowButtonSize
                                              + 2 * Tokens.windowTitlebarSideInset
    readonly property int titleReserve: 3 * controlCellWidth

    implicitWidth: 800
    implicitHeight: 560

    component ChromeButton: Item {
        id: button

        // 0 minimize, 1 maximize/restore, 2 close.
        property int kind: 0
        property bool maximized: false
        property int cellWidth: 32
        signal activated()

        width: button.cellWidth
        height: Tokens.windowTitlebarHeight
        readonly property bool hovered: area.containsMouse
        readonly property color ink: kind === 2 && hovered ? Theme.danger : Theme.text

        Rectangle {
            anchors.fill: parent
            color: area.pressed ? Theme.selectionHover
                                : area.containsMouse ? Theme.selection : "transparent"
        }

        Canvas {
            id: glyph

            anchors.centerIn: parent
            width: Tokens.windowButtonSize
            height: Tokens.windowButtonSize

            Connections {
                target: button
                function onInkChanged() { glyph.requestPaint() }
                function onMaximizedChanged() { glyph.requestPaint() }
            }

            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                const cx = width / 2
                const cy = height / 2
                ctx.strokeStyle = button.ink
                ctx.lineWidth = 1.6
                ctx.lineCap = "round"
                ctx.lineJoin = "round"

                if (button.kind === 0) {
                    ctx.beginPath()
                    ctx.moveTo(cx - 5, cy + 3.5)
                    ctx.lineTo(cx + 5, cy + 3.5)
                    ctx.stroke()
                } else if (button.kind === 1) {
                    if (button.maximized) {
                        // Restore: the back window and the two edges peeking
                        // out from behind the front one.
                        ctx.beginPath()
                        ctx.moveTo(cx - 5, cy - 2)
                        ctx.lineTo(cx - 5, cy + 4.5)
                        ctx.lineTo(cx + 1.5, cy + 4.5)
                        ctx.moveTo(cx - 3, cy - 2)
                        ctx.lineTo(cx - 3, cy - 5.5)
                        ctx.lineTo(cx + 3, cy - 5.5)
                        ctx.lineTo(cx + 3, cy + 1)
                        ctx.stroke()
                        ctx.strokeRect(cx - 1.5, cy - 1.5, 7, 7)
                    } else {
                        ctx.strokeRect(cx - 5, cy - 5, 10, 10)
                    }
                } else {
                    ctx.beginPath()
                    ctx.moveTo(cx - 4.5, cy - 4.5)
                    ctx.lineTo(cx + 4.5, cy + 4.5)
                    ctx.moveTo(cx + 4.5, cy - 4.5)
                    ctx.lineTo(cx - 4.5, cy + 4.5)
                    ctx.stroke()
                }
            }
        }

        MouseArea {
            id: area
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: button.activated()
        }
    }

    Rectangle {
        id: frame

        anchors.fill: parent
        radius: root.maximized ? 0 : Tokens.windowCornerRadius
        color: Theme.window
        clip: true

        Rectangle {
            id: titleBar

            width: parent.width
            height: Tokens.windowTitlebarHeight
            color: "transparent"

            // Rounded top edge, square where the titlebar meets the page.
            Rectangle {
                anchors.fill: parent
                radius: root.maximized ? 0 : Tokens.windowCornerRadius
                color: Theme.elevated
            }
            Rectangle {
                y: Tokens.windowCornerRadius
                width: parent.width
                height: parent.height - Tokens.windowCornerRadius
                color: Theme.elevated
            }

            // Drag anywhere on the bar; the controls are declared later, so
            // they keep their own clicks. A titlebar drag is not a link, so the
            // arrow cursor stays.
            // click-cursor: exempt
            MouseArea {
                anchors.fill: parent
                acceptedButtons: Qt.LeftButton
                onPressed: if (Window.window)
                               Window.window.startSystemMove()
                onDoubleClicked: root.maximizeRequested()
            }

            Image {
                id: icon
                x: Tokens.windowTitlebarSideInset
                anchors.verticalCenter: parent.verticalCenter
                width: Tokens.windowIconSize
                height: Tokens.windowIconSize
                source: root.iconSource
                sourceSize.width: 2 * Tokens.windowIconSize
                sourceSize.height: 2 * Tokens.windowIconSize
                fillMode: Image.PreserveAspectFit
                visible: source.toString().length > 0
            }

            Text {
                renderType: Text.NativeRendering
                visible: !icon.visible
                x: Tokens.windowTitlebarSideInset
                anchors.verticalCenter: parent.verticalCenter
                width: Tokens.windowIconSize
                height: Tokens.windowIconSize
                text: "◈"
                color: Theme.accent
                font.pixelSize: 12
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
            }

            Text {
                renderType: Text.NativeRendering
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.leftMargin: root.titleReserve
                anchors.rightMargin: root.titleReserve
                anchors.verticalCenter: parent.verticalCenter
                text: Theme.formatDevTitle(root.title)
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Tokens.windowTitlebarFontSize
                font.weight: Font.DemiBold
                horizontalAlignment: Text.AlignHCenter
                elide: Text.ElideMiddle
            }

            Row {
                id: controls

                anchors.right: parent.right
                height: parent.height
                spacing: 0

                ChromeButton {
                    kind: 0
                    cellWidth: root.controlCellWidth
                    onActivated: root.minimizeRequested()
                }
                ChromeButton {
                    kind: 1
                    cellWidth: root.controlCellWidth
                    maximized: root.maximized
                    onActivated: root.maximizeRequested()
                }
                ChromeButton {
                    kind: 2
                    cellWidth: root.controlCellWidth
                    onActivated: root.closeRequested()
                }
            }
        }

        Item {
            id: contentItem

            anchors.top: titleBar.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.bottom: parent.bottom
        }

        // The frame's resize strips: the C++ WindowResizeHandle equivalent.
        // They sit above the content, like the widgets do.
        MouseArea {
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Tokens.windowResizeInset
            cursorShape: Qt.SizeHorCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.LeftEdge)
        }
        MouseArea {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Tokens.windowResizeInset
            cursorShape: Qt.SizeHorCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.RightEdge)
        }
        MouseArea {
            anchors.top: parent.top
            anchors.left: parent.left
            anchors.right: parent.right
            height: Tokens.windowResizeInset
            cursorShape: Qt.SizeVerCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.TopEdge)
        }
        MouseArea {
            anchors.bottom: parent.bottom
            anchors.left: parent.left
            anchors.right: parent.right
            height: Tokens.windowResizeInset
            cursorShape: Qt.SizeVerCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.BottomEdge)
        }
        MouseArea {
            anchors.left: parent.left
            anchors.top: parent.top
            width: Tokens.windowResizeInset + Tokens.windowCornerRadius
            height: Tokens.windowResizeInset + Tokens.windowCornerRadius
            cursorShape: Qt.SizeFDiagCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.LeftEdge | Qt.TopEdge)
        }
        MouseArea {
            anchors.right: parent.right
            anchors.top: parent.top
            width: Tokens.windowResizeInset + Tokens.windowCornerRadius
            height: Tokens.windowResizeInset + Tokens.windowCornerRadius
            cursorShape: Qt.SizeBDiagCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.RightEdge | Qt.TopEdge)
        }
        MouseArea {
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            width: Tokens.windowResizeInset + Tokens.windowCornerRadius
            height: Tokens.windowResizeInset + Tokens.windowCornerRadius
            cursorShape: Qt.SizeBDiagCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.LeftEdge | Qt.BottomEdge)
        }
        MouseArea {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            width: Tokens.windowResizeInset + Tokens.windowCornerRadius
            height: Tokens.windowResizeInset + Tokens.windowCornerRadius
            cursorShape: Qt.SizeFDiagCursor
            enabled: !root.maximized
            onPressed: if (Window.window)
                           Window.window.startSystemResize(Qt.RightEdge | Qt.BottomEdge)
        }
    }
}
