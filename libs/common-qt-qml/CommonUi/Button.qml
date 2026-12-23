import QtQuick
import QtQuick.Templates as T
import QtQuick.Layouts
import org.kde.kirigami as Kirigami

// The QProxyStyle button: a borderless rounded fill, a 2px light/dark relief at
// the top and bottom edges, 12px side padding (8 when compact) and the
// selection fill while checked. The values come from
// `libs/common-qt/src/ui/style/style_controls.cpp` (drawButtonPanel) and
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
    readonly property int radius: small ? Theme.smallRadius : Theme.radius
    readonly property int sidePadding: small ? Theme.contractButtonPaddingHorizontalCompactPx : Theme.contractButtonPaddingHorizontalPx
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
    font.weight: Theme.buttonBold ? Font.Bold : Font.Normal

    TextMetrics {
        id: labelMetrics
        font.family: control.font.family
        font.pixelSize: Theme.fontSize
        text: "Ag"
    }

    // The control height is the theme font's line height plus the stylesheet's
    // 8px + 2px; the dense step is controlHeightPx.
    implicitHeight: small ? Theme.controlHeight : Math.ceil(labelMetrics.height) + 10
    padding: iconOnly ? Theme.contractButtonPaddingHorizontalToolIconPx : sidePadding
    topPadding: 0
    bottomPadding: 0
    implicitWidth: Math.max(iconOnly ? implicitHeight : (small ? Tokens.buttonMinWidthCompact : Tokens.buttonMinWidthDefault),
                            contentItem.implicitWidth + leftPadding + rightPadding)
    hoverEnabled: true

    readonly property var variantColors: {
        const name = small && variant === "default" ? "compact" : variant
        return Theme.buttonVariantColors(name, small)
    }
    readonly property color restFill: variantColors.rest
    readonly property color variantHoverFill: variantColors.hover
    readonly property color ink: {
        if (!enabled)
            return Theme.dimText
        if (changesPending)
            return Theme.danger
        if (checked)
            return Theme.contrast(Theme.controlButtonSelected)
        return down ? Theme.contrast(Theme.pressedShade(restFill)) : variantColors.ink
    }

    readonly property color fillColor: Theme.buttonFill(
        control.enabled, control.checked, restFill,
        control.segmentPosition !== 0 ? Theme.controlButtonSelected : variantHoverFill,
        control.hovered, control.down)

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
                    position: control.height > 0 ? Math.min(0.45, Theme.contractButtonReliefDepthPx / control.height) : 0.1
                    color: "transparent"
                }
                GradientStop {
                    position: control.height > 0 ? Math.max(0.55, 1 - Theme.contractButtonReliefDepthPx / control.height) : 0.9
                    color: "transparent"
                }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.20) }
            }
        }

        InsetShadow {
            anchors.fill: parent
            topOpacity: 0.20
            bottomOpacity: 0.25
            sideOpacity: 0.09
            visible: control.enabled && control.variant === "primary"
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
            spacing: control.text.length > 0 ? Theme.contractButtonIconGapPx : 0

            Kirigami.Icon {
                visible: control.hasIcon
                source: control.icon.name.length > 0 ? control.icon.name : control.icon.source
                color: control.hasUrlIcon ? "transparent" : control.ink
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth: Theme.contractButtonIconSizePx
                Layout.preferredHeight: Theme.contractButtonIconSizePx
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
