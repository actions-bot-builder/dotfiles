pragma ComponentBehavior: Bound

import QtQuick

// Edge-driven counterpart of DragAutoScroller. The host forwards pointer
// coordinates from its drag handler and applies scrollRequested to its view.
Item {
    id: control

    width: 0
    height: 0
    visible: false

    property int edgeMargin: 50
    property int step: 18
    property int intervalMs: 35
    property bool dragActive: false
    property real pointerY: 0
    property real viewportHeight: 0

    readonly property int direction: {
        if (!dragActive || viewportHeight <= 0)
            return 0
        if (pointerY < edgeMargin)
            return -1
        if (pointerY > viewportHeight - edgeMargin)
            return 1
        return 0
    }

    signal scrollRequested(int direction, int step)

    function updatePointer(y, height) {
        pointerY = Number(y)
        viewportHeight = Math.max(0, Number(height))
    }

    function stop() {
        dragActive = false
    }

    onEdgeMarginChanged: if (edgeMargin < 0) edgeMargin = 0
    onStepChanged: if (step < 1) step = 1
    onIntervalMsChanged: if (intervalMs < 1) intervalMs = 1

    Timer {
        interval: control.intervalMs
        repeat: true
        running: control.direction !== 0
        onTriggered: control.scrollRequested(control.direction, control.step)
    }
}
