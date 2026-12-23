import QtQuick
import QtQuick.Templates as T

// SeekBar: the shared media transport control. It maps a playback position onto
// the style's slider skin, previews a drag locally, and commits the seek when
// the pointer is released. Keyboard and wheel steps commit immediately.
//
// The host owns playback state: bind `durationMs` and `positionMs`, then apply
// `seekRequested(positionMs)`. Set `compact` for the 4px mini bar and
// `showHandle: false` where a thumb would not fit.
T.Slider {
    id: control

    property real positionMs: 0
    property real durationMs: 0
    property bool interactive: true
    property bool compact: false
    property bool showHandle: true

    readonly property real fraction: durationMs > 0
        ? Math.max(0, Math.min(1, positionMs / durationMs)) : 0
    readonly property real barThickness: Math.min(compact ? 4 : 6, height)
    readonly property real handleRadius: Tokens.sliderHandleRadius
    readonly property real centerY: Math.floor((height - 1) / 2)

    signal seekRequested(real positionMs)

    from: 0
    to: durationMs > 0 ? durationMs : 1
    stepSize: durationMs > 0 ? durationMs / 100 : 1
    enabled: interactive && durationMs > 0
    leftPadding: showHandle ? handleRadius : 0
    rightPadding: showHandle ? handleRadius : 0
    implicitWidth: Tokens.sliderPreferredLength
    implicitHeight: compact ? 14 : Theme.controlHeight

    // Follow the host while it updates the position, but let the pointer own
    // the value during a drag so the handle does not fight the playback tick.
    Binding {
        target: control
        property: "value"
        value: control.positionMs
        when: !control.pressed
        restoreMode: Binding.RestoreNone
    }

    // Keyboard and wheel steps move the value without a press; commit them at
    // once. Pointer drags preview locally and commit on release.
    onMoved: if (!pressed && interactive && durationMs > 0) seekRequested(value)
    onPressedChanged: {
        if (!pressed && interactive && durationMs > 0)
            seekRequested(value)
    }

    Accessible.role: Accessible.Slider
    Accessible.name: qsTr("Playback position")

    background: Rectangle {
        x: control.leftPadding
        y: control.centerY - height / 2
        width: control.availableWidth
        height: control.barThickness
        radius: height / 2
        color: Theme.elevated

        Rectangle {
            width: control.visualPosition * parent.width
            height: parent.height
            radius: parent.radius
            color: control.enabled ? Theme.accent : Theme.muted
        }
    }

    handle: Rectangle {
        visible: control.showHandle
        x: control.leftPadding
           + control.visualPosition * (control.availableWidth - width)
        y: control.centerY - height / 2
        implicitWidth: 2 * control.handleRadius
        implicitHeight: 2 * control.handleRadius
        radius: width / 2
        color: control.enabled ? Theme.accent : Theme.muted
        border.width: Tokens.sliderHandleBorderWidth
        border.color: Theme.surface
    }
}
