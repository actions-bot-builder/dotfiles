import QtQuick

// drawEditorUnderline() in `style_paint.cpp`: a stroked arc pinned to the
// bottom edge of a field, not a straight bar. The style caps the curve radius
// at 2.5px whatever the control's corner radius is, so the line lifts only
// slightly at the ends - that is what makes the field read as a shallow well
// rather than a box with a rule under it. 1px in @border at rest, 2px @accent
// under focus, 2px @danger-hover for an invalid field.
Item {
    id: root

    property color color: Theme.border
    property real thickness: Theme.contractInputUnderlineThicknessRestPx
    property real radius: Theme.contractInputUnderlineRadiusPx
    /// drawEditorUnderline() clips to the underline's own radius, not to the
    /// field's larger frame radius, so the rule still reaches the bottom
    /// corners instead of stopping where the frame starts to curve.
    readonly property real clipRadius: Math.min(root.radius, Theme.contractInputUnderlineRadiusPx,
                                                Math.min(width, height) / 2)

    Canvas {
        id: arc

        anchors.fill: parent
        onWidthChanged: requestPaint()
        onHeightChanged: requestPaint()

        Connections {
            target: root
            function onColorChanged() { arc.requestPaint() }
            function onThicknessChanged() { arc.requestPaint() }
        }

        onPaint: {
            const ctx = getContext("2d")
            ctx.reset()
            if (width <= 1 || height <= 1 || root.thickness <= 0)
                return

            const t = Math.min(root.thickness, height)
            // The style caps the curve radius and clips to the underline radius
            // inset by half a pixel, not to the field's larger frame radius.
            const r = Math.max(0, Math.min(root.radius, Theme.contractInputUnderlineRadiusPx,
                                           Math.min(width, height) / 2))
            // One pixel up from the bottom edge, where the style puts it.
            const baseline = height - 1

            if (root.clipRadius > 0) {
                const clipRadius = root.clipRadius
                ctx.beginPath()
                ctx.moveTo(0.5 + clipRadius, 0.5)
                ctx.arcTo(width - 0.5, 0.5, width - 0.5, height - 0.5, clipRadius)
                ctx.arcTo(width - 0.5, height - 0.5, 0.5, height - 0.5, clipRadius)
                ctx.arcTo(0.5, height - 0.5, 0.5, 0.5, clipRadius)
                ctx.arcTo(0.5, 0.5, width - 0.5, 0.5, clipRadius)
                ctx.closePath()
                ctx.clip()
            }

            ctx.beginPath()
            if (r > 0.0) {
                // Left quarter: from the left edge down to the baseline.
                ctx.moveTo(0.5, baseline - r)
                ctx.arc(0.5 + r, baseline - r, r, Math.PI, Math.PI / 2, true)
                ctx.lineTo(width - 0.5 - r, baseline)
                // Right quarter: back up to the right edge.
                ctx.arc(width - 0.5 - r, baseline - r, r, Math.PI / 2, 0, true)
            } else {
                ctx.moveTo(0.5, baseline)
                ctx.lineTo(width - 0.5, baseline)
            }

            ctx.strokeStyle = root.color
            ctx.lineWidth = t
            ctx.lineCap = "butt"
            ctx.stroke()
        }
    }
}
