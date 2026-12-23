import QtQuick
import QtQuick.Templates as T

// CC_Slider: a 4px @border-subtle rail with the @accent fill up to the handle,
// and a round @accent handle ringed in the panel surface so it stays readable
// over the filled part of the rail.
T.Slider {
    id: control

    implicitWidth: control.vertical ? Theme.controlHeight : Tokens.sliderPreferredLength
    implicitHeight: control.vertical ? Tokens.sliderPreferredLength : Theme.controlHeight
    leftPadding: 0
    rightPadding: 0

    // QQuickSlider already exposes `vertical` (read-only) for its orientation;
    // the rail, fill and handle below all follow it.

    // CC_Slider draws the rail inset by the handle's radius at both ends, so the
    // painted rail stops where the handle's centre can travel; the widget's own
    // full width is what the handle maps its value across.
    readonly property real handleRadius: Tokens.sliderHandleRadius
    readonly property real railThickness: Tokens.sliderGrooveThickness
    // QRect::center().y() of the widget rect, which is what the style centres
    // the rail and the handle on: for 24 rows that is row 11, not 12.
    readonly property real centerY: Math.floor((control.height - 1) / 2)

    background: Rectangle {
        id: rail

        x: control.vertical ? control.leftPadding + control.availableWidth / 2 - width / 2
                            : control.leftPadding + (control.availableWidth - width) / 2
        y: control.vertical ? control.leftPadding + (control.availableWidth - width) / 2
                            : control.centerY - height / 2
        width: control.vertical ? control.railThickness
                                : control.availableWidth - 2 * control.handleRadius
        height: control.vertical ? control.availableHeight - 2 * control.handleRadius
                                 : control.railThickness
        radius: control.railThickness / 2
        color: Theme.controlSliderRail

        readonly property real travel: control.vertical ? parent.height : parent.width

        // The fill grows to the right horizontally and upward vertically, so a
        // vertical slider reads bottom-up like QSlider's.
        Rectangle {
            width: control.vertical ? parent.width
                                    : control.handleRadius + control.visualPosition * parent.width
            height: control.vertical
                    ? control.handleRadius + control.visualPosition * parent.height
                    : parent.height
            y: control.vertical ? parent.height - height : 0
            radius: parent.radius
            color: control.enabled ? Theme.controlSliderFill : Theme.controlSliderDisabled
        }
    }

    handle: Rectangle {
        x: control.vertical ? control.leftPadding + control.availableWidth / 2 - width / 2
                            : control.leftPadding + control.visualPosition * (control.availableWidth - width)
        y: control.vertical ? control.topPadding
                              + (1 - control.visualPosition) * (control.availableHeight - height)
                            : control.centerY - height / 2
        implicitWidth: 2 * Tokens.sliderHandleRadius
        implicitHeight: 2 * Tokens.sliderHandleRadius
        radius: width / 2
        color: control.enabled ? Theme.controlSliderFill : Theme.controlSliderDisabled
        border.width: Tokens.sliderHandleBorderWidth
        border.color: Theme.controlSliderHandleBorder
    }
}
