import QtQuick
import QtQuick.Templates as T

// PE_FrameGroupBox: a 1px @artwork-border frame with the theme radius plus one,
// no fill of its own, and the title in the body ink. Qt Quick Controls'
// GroupBox has neither `checkable` nor `checked`, so the module adds QGroupBox's
// pair, including its rule that an unchecked group disables its content.
T.GroupBox {
    id: control

    property bool checkable: false
    property bool checked: true

    readonly property bool contentEnabled: !control.checkable || control.checked

    topPadding: control.label ? control.label.implicitHeight + Theme.space8 : Theme.padding
    bottomPadding: Theme.padding
    leftPadding: Theme.padding
    rightPadding: Theme.padding

    // T.GroupBox's own content item is a plain Item and reports no implicit
    // size, so a group placed in a layout collapsed to its padding and stacked
    // its neighbours on top of it. Measuring the content is what makes a
    // GroupBox size itself from the page inside it.
    readonly property real contentImplicitWidth: {
        let widest = 0
        for (let i = 0; i < control.contentItem.children.length; ++i)
            widest = Math.max(widest, control.contentItem.children[i].implicitWidth)
        return widest
    }
    readonly property real contentImplicitHeight: {
        let tallest = 0
        for (let i = 0; i < control.contentItem.children.length; ++i)
            tallest = Math.max(tallest, control.contentItem.children[i].implicitHeight)
        return tallest
    }

    implicitWidth: Math.max(contentImplicitWidth, label ? label.implicitWidth : 0)
                   + leftPadding + rightPadding
    implicitHeight: contentImplicitHeight + topPadding + bottomPadding

    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize
    font.weight: Theme.fontWeight

    // QGroupBox disables its children when it is unchecked, instead of hiding
    // them, so their layout is stable while the group is off.
    Binding {
        target: control.contentItem
        property: "enabled"
        value: control.contentEnabled
        when: control.contentItem !== null
        restoreMode: Binding.RestoreNone
    }

    // The frame's title gap, forwarded from the label so the Canvas below can
    // read a property qmllint sees on the GroupBox itself rather than one it
    // cannot resolve through the base Item type.
    readonly property real titleBlockX: labelItem.titleBlockX
    readonly property real titleBlockWidth: labelItem.titleBlockWidth

    label: Item {
        id: labelItem
        x: control.leftPadding
        width: control.availableWidth
        implicitHeight: labelText.implicitHeight
        implicitWidth: labelText.implicitWidth + (control.checkable ? 16 + 6 : 0)

        Rectangle {
            id: indicator
            visible: control.checkable
            anchors.verticalCenter: parent.verticalCenter
            width: 16
            height: 16
            radius: 3
            color: control.checked ? Theme.selection : Theme.surface
            border.width: 1
            border.color: control.checked ? Theme.accent : Theme.border

            Canvas {
                id: mark
                anchors.fill: parent
                visible: control.checked

                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.strokeStyle = Theme.text
                    ctx.lineWidth = Math.max(1.4, width / 11)
                    ctx.lineCap = "round"
                    ctx.lineJoin = "round"
                    const x = width * 0.16
                    const y = height * 0.16
                    const w = width * 0.68
                    const h = height * 0.68
                    ctx.beginPath()
                    ctx.moveTo(x + w * 0.22, y + h * 0.52)
                    ctx.lineTo(x + w * 0.43, y + h * 0.73)
                    ctx.lineTo(x + w * 0.78, y + h * 0.30)
                    ctx.stroke()
                }

                Connections {
                    target: control
                    function onCheckedChanged() { mark.requestPaint() }
                }
            }
        }

        // The span the frame's top edge skips, so the title sits on the line
        // instead of being crossed by it (PE_FrameGroupBox clips its frame
        // around the title this way rather than painting a fill behind it).
        readonly property real titleBlockX: control.checkable ? indicator.x : 0
        readonly property real titleBlockWidth: (control.checkable ? indicator.width + 6 : 0)
                                                + labelText.implicitWidth

        Text {
            renderType: Text.NativeRendering
            id: labelText
            x: control.checkable ? indicator.width + 6 : 0
            width: parent.width - x
            anchors.verticalCenter: parent.verticalCenter
            text: control.title
            textFormat: Text.PlainText
            font: control.font
            color: control.enabled ? Theme.text : Theme.dimText
            elide: Text.ElideRight
        }

        MouseArea {
            anchors.fill: parent
            enabled: control.checkable
            cursorShape: control.checkable ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: control.checked = !control.checked
        }
    }

    // PE_FrameGroupBox: a 1px @artwork-border rounded frame with the top edge
    // interrupted under the title. Drawn instead of a Rectangle border because
    // only part of that edge is stroked, and no background colour is assumed
    // for the page the group sits on.
    background: Canvas {
        id: frame

        y: control.label ? control.label.implicitHeight / 2 : 0
        width: control.width
        height: Math.max(0, control.height - y)
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        Connections {
            target: control
            function onTitleChanged() { frame.requestPaint() }
            function onCheckableChanged() { frame.requestPaint() }
            function onCheckedChanged() { frame.requestPaint() }
        }

        // The gap in the top edge is measured from the label's laid-out width,
        // which can settle after the first paint (a title set at construction
        // time, or a font that resolves late). Without this the frame is drawn
        // straight through the title until something else repaints it.
        Connections {
            target: labelText
            function onImplicitWidthChanged() { frame.requestPaint() }
        }

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            if (width <= 2 || height <= 2)
                return

            const radius = Math.min(Theme.radius + 2, width / 2, height / 2)
            const left = 0.5
            const right = width - 0.5
            const top = 0.5
            const bottom = height - 0.5

            // The gap the title occupies, in this canvas' coordinates.
            const gapLeft = control.label
                    ? control.leftPadding + control.titleBlockX - Theme.space4 : -1
            const gapRight = control.label
                    ? gapLeft + control.titleBlockWidth + 2 * Theme.space4 : -1
            const hasGap = control.title.length > 0 && gapRight > left && gapLeft < right

            ctx.beginPath()
            ctx.moveTo(hasGap ? Math.max(left + radius, gapRight) : left + radius, top)
            ctx.lineTo(right - radius, top)
            ctx.quadraticCurveTo(right, top, right, top + radius)
            ctx.lineTo(right, bottom - radius)
            ctx.quadraticCurveTo(right, bottom, right - radius, bottom)
            ctx.lineTo(left + radius, bottom)
            ctx.quadraticCurveTo(left, bottom, left, bottom - radius)
            ctx.lineTo(left, top + radius)
            ctx.quadraticCurveTo(left, top, left + radius, top)
            if (hasGap && gapLeft > left + radius) {
                // The remainder of the top edge, left of the title.
                ctx.moveTo(left + radius, top)
                ctx.lineTo(Math.min(gapLeft, right - radius), top)
            }

            ctx.strokeStyle = Theme.artworkBorder
            ctx.lineWidth = 1
            ctx.stroke()
        }
    }
}
