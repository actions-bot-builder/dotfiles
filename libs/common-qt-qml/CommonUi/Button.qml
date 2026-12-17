import QtQuick
import QtQuick.Templates as T
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

// The QProxyStyle button: a borderless rounded fill, a 2px light/dark relief at
// the top and bottom edges, 12px side padding (8 when compact) and the
// selection fill while checked. The values come from
// `apps/libs/common-qt/src/ui/style/style_controls.cpp` (drawButtonPanel) and
// `style_paint.cpp` (resolveVariant, drawRaisedRelief).
T.Button {
    id: control

    /// Position in a segmented row; 0 is a standalone button.
    enum Segment { None, First, Middle, Last }

    property string variant: "default" // default | accent | primary | success | warning | danger | muted | flat
    property bool compact: false
    property bool changesPending: false
    property int segmentPosition: 0

    readonly property bool small: compact
    readonly property int radius: small ? Tokens.buttonRadiusCompact : Tokens.buttonRadius
    readonly property int sidePadding: small ? Tokens.buttonPaddingHorizontalCompact : Tokens.buttonPaddingHorizontal
    readonly property bool hasUrlIcon: control.icon.source.toString().length > 0
    readonly property bool hasIcon: control.icon.name.length > 0 || hasUrlIcon
    readonly property bool iconOnly: control.text.length === 0 && hasIcon

    // A segmented row keeps the outer corners rounded and shares square inner
    // edges, so the row reads as one control (setSegmentPosition in the style).
    readonly property int cornerTopLeft: segmentPosition === 2 || segmentPosition === 3 ? 0 : radius
    readonly property int cornerBottomLeft: cornerTopLeft
    readonly property int cornerTopRight: segmentPosition === 1 || segmentPosition === 2 ? 0 : radius
    readonly property int cornerBottomRight: cornerTopRight

    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize
    font.weight: Font.Normal

    TextMetrics {
        id: labelMetrics
        font.family: control.font.family
        font.pixelSize: Theme.fontSize
        text: "Ag"
    }

    // The control height is the theme font's line height plus the stylesheet's
    // 8px + 2px; the dense step is controlHeightPx.
    implicitHeight: small ? Tokens.buttonHeightCompact : Math.ceil(labelMetrics.height) + 10
    padding: iconOnly ? (small ? Tokens.buttonPaddingHorizontalToolIcon : Theme.smallPadding) : sidePadding
    topPadding: 0
    bottomPadding: 0
    implicitWidth: Math.max(iconOnly ? implicitHeight : (small ? Tokens.buttonMinWidthCompact : Tokens.buttonMinWidthDefault),
                            contentItem.implicitWidth + leftPadding + rightPadding)
    hoverEnabled: true

    // resolveVariant(): the idle and hover fills, and the ink, per variant.
    readonly property color restFill: {
        switch (variant) {
        case "primary":
            return Theme.accent
        case "success":
            return Theme.success
        case "warning":
            return Theme.warning
        case "danger":
            return Theme.danger
        case "muted":
            return Theme.raised
        case "accent":
            return Theme.focused
        case "flat":
            return "transparent"
        default:
            return Theme.button
        }
    }

    readonly property color variantHoverFill: {
        switch (variant) {
        case "primary":
            return Theme.accentHover
        case "success":
            return Theme.successHover
        case "warning":
            return Theme.warningHover
        case "danger":
            return Theme.dangerHover
        case "muted":
            return Theme.selectionInactive
        case "accent":
            return Theme.selection
        case "flat":
            return "transparent"
        default:
            return small ? Theme.focused : Theme.selectionHover
        }
    }

    readonly property color ink: {
        if (!control.enabled)
            return Theme.dimText
        if (control.changesPending)
            return Theme.danger
        switch (variant) {
        case "primary":
        case "success":
        case "warning":
        case "danger":
            // contrastTextColor() of the pastel fills.
            return Theme.textOnAccent
        case "muted":
            return Theme.muted
        default:
            return Theme.text
        }
    }

    readonly property color fillColor: {
        if (!control.enabled)
            return Theme.window
        if (control.checked)
            return control.hovered ? Theme.selectionToggledHover : Theme.selection
        let fill = restFill
        if (control.hovered)
            fill = control.segmentPosition !== 0 ? Theme.selection : variantHoverFill
        if (control.down)
            fill = Qt.darker(restFill, 1.15)
        return fill
    }

    background: Rectangle {
        id: panel

        topLeftRadius: control.cornerTopLeft
        topRightRadius: control.cornerTopRight
        bottomLeftRadius: control.cornerBottomLeft
        bottomRightRadius: control.cornerBottomRight
        color: control.fillColor

        // drawRaisedRelief(): a 16% white band along the top and 20% black along
        // the bottom, both 2px tall and following the fill's corner radii.
        Rectangle {
            anchors.fill: parent
            topLeftRadius: panel.topLeftRadius
            topRightRadius: panel.topRightRadius
            bottomLeftRadius: panel.bottomLeftRadius
            bottomRightRadius: panel.bottomRightRadius
            visible: control.enabled && control.variant !== "flat"
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(1, 1, 1, control.hovered ? 0.20 : 0.16) }
                GradientStop {
                    position: control.height > 0 ? Math.min(0.45, Tokens.buttonReliefDepth / control.height) : 0.1
                    color: "transparent"
                }
                GradientStop {
                    position: control.height > 0 ? Math.max(0.55, 1 - Tokens.buttonReliefDepth / control.height) : 0.9
                    color: "transparent"
                }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.20) }
            }
        }

        // drawInsetShadow(): a primary action is the panel's one raised
        // surface, so the style shades it inside the fill instead of
        // lightening it. Same 5px top/side fade and 10px bottom lip as the C++
        // painter, drawn as bands because Qt Quick clips to a rect, not a path.
        Item {
            anchors.fill: parent
            visible: control.enabled && control.variant === "primary"
            clip: true

            Rectangle {
                width: parent.width
                height: Math.min(5, parent.height / 2)
                gradient: Gradient {
                    GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.20) }
                    GradientStop { position: 1.0; color: "transparent" }
                }
            }
            Rectangle {
                width: Math.min(5, parent.width / 2)
                y: 5
                height: Math.max(0, parent.height - 5)
                gradient: Gradient {
                    GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.09) }
                    GradientStop { position: 1.0; color: "transparent" }
                }
            }
            Rectangle {
                width: Math.min(5, parent.width / 2)
                x: parent.width - width
                y: 5
                height: Math.max(0, parent.height - 5)
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "transparent" }
                    GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.09) }
                }
            }
            Rectangle {
                width: parent.width
                y: parent.height - Math.min(10, parent.height / 2)
                height: Math.min(10, parent.height / 2)
                gradient: Gradient {
                    GradientStop { position: 0.0; color: "transparent" }
                    GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.25) }
                }
            }
        }

        // drawFocusRing(): a 2px accent ring, inset 1.5px, for keyboard focus.
        Rectangle {
            anchors.fill: parent
            anchors.margins: 1
            radius: Math.max(0, control.radius - 1)
            color: "transparent"
            border.width: Tokens.buttonFocusRingWidth
            border.color: Theme.accent
            visible: control.visualFocus
        }
    }

    // BadgeButton in common-qt paints this marker after the button face. Keep
    // the same bottom-right inset and diameter from the shared button tokens.
    Rectangle {
        objectName: "changesPendingIndicator"
        x: control.width - Tokens.buttonChangeIndicatorInset - width
        y: control.height - Tokens.buttonChangeIndicatorInset - height
        width: Tokens.buttonChangeIndicatorSize
        height: width
        radius: width / 2
        color: Theme.danger
        visible: control.changesPending
    }

    contentItem: Item {
        implicitWidth: contentRow.implicitWidth
        implicitHeight: contentRow.implicitHeight

        RowLayout {
            id: contentRow
            anchors.centerIn: parent
            width: Math.min(implicitWidth, parent.width)
            spacing: control.text.length > 0 ? Tokens.buttonIconGap : 0

            Kirigami.Icon {
                visible: control.hasIcon
                source: control.icon.name.length > 0 ? control.icon.name : control.icon.source
                color: control.hasUrlIcon ? "transparent" : control.ink
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth: Tokens.buttonIconSize
                Layout.preferredHeight: Tokens.buttonIconSize
            }

            Text {
                visible: control.text.length > 0
                text: control.text
                textFormat: Text.PlainText
                color: control.ink
                font: control.font
                renderType: Text.NativeRendering
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
        }
    }

    MouseArea {
        anchors.fill: parent
        acceptedButtons: Qt.NoButton
        cursorShape: control.enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
    }
}
