pragma ComponentBehavior: Bound

import QtQuick
import Watchers.Native 1.0 as Native

// Multi-pane splitter with the common three-dot grip. Children are panes in
// declaration order. `splitRatio` is the first boundary for a two-pane view;
// `splitRatios` stores normalized boundary positions for larger layouts.
Item {
    id: root

    property int orientation: Qt.Horizontal
    property string persistenceKey: ""
    property real splitRatio: 0.5
    property var splitRatios: []
    property int minimumPaneSize: 50
    property alias contentData: paneContainer.data
    default property alias panes: paneContainer.data

    signal splitChanged(var ratios)

    readonly property int paneCount: paneContainer.children.length
    readonly property real availableLength: Math.max(0, (orientation === Qt.Horizontal ? width : height)
                                                       - Math.max(0, paneCount - 1) * Tokens.cardSplitterHandleWidth)

    property bool syncingRatios: false

    implicitWidth: 320
    implicitHeight: 180

    function currentRatios() {
        const boundaries = []
        const count = paneCount
        if (count < 2)
            return boundaries
        if (splitRatios && splitRatios.length === count - 1) {
            for (let i = 0; i < splitRatios.length; ++i)
                boundaries.push(Number(splitRatios[i]))
        } else if (count === 2) {
            boundaries.push(splitRatio)
        } else {
            for (let i = 1; i < count; ++i)
                boundaries.push(i / count)
        }

        const usable = availableLength
        const minRatio = usable > 0 ? Math.min(minimumPaneSize, usable / count) / usable : 0
        let previous = minRatio
        for (let i = 0; i < boundaries.length; ++i) {
            if (!isFinite(boundaries[i]))
                boundaries[i] = (i + 1) / count
            const maximum = Math.max(previous, 1 - minRatio * (count - i - 1))
            boundaries[i] = clamp(boundaries[i], previous, maximum)
            previous = boundaries[i] + minRatio
        }
        return boundaries
    }

    function clamp(value, low, high) {
        return Math.max(low, Math.min(high, value))
    }

    function setBoundary(index, ratio) {
        const next = currentRatios()
        if (index < 0 || index >= next.length || availableLength <= 0)
            return
        const minimum = Math.min(minimumPaneSize, availableLength / paneCount)
        const lower = index === 0 ? minimum
                                  : next[index - 1] * availableLength + minimum
        const upper = index === next.length - 1 ? availableLength - minimum
                                                : next[index + 1] * availableLength - minimum
        next[index] = clamp(ratio * availableLength, lower, upper) / availableLength
        syncingRatios = true
        splitRatios = next
        splitRatio = next[0]
        syncingRatios = false
        updatePanes()
        splitChanged(next)
        scheduleSave()
    }

    function updatePanes() {
        const panes = paneContainer.children
        const count = panes.length
        if (count === 0)
            return
        const horizontal = orientation === Qt.Horizontal
        const axisLength = horizontal ? width : height
        const handleSize = Tokens.cardSplitterHandleWidth
        const usable = Math.max(0, axisLength - Math.max(0, count - 1) * handleSize)
        const boundaries = currentRatios()
        const minimum = count > 0 ? Math.min(minimumPaneSize, usable / count) : 0
        let previous = 0

        for (let i = 0; i < count; ++i) {
            let end = usable
            if (i < count - 1)
                end = clamp(boundaries[i] * usable, previous + minimum, usable - minimum * (count - i - 1))
            const start = previous + i * handleSize
            const paneSize = Math.max(0, end - previous)
            if (horizontal) {
                panes[i].x = start
                panes[i].y = 0
                panes[i].width = paneSize
                panes[i].height = height
            } else {
                panes[i].x = 0
                panes[i].y = start
                panes[i].width = width
                panes[i].height = paneSize
            }
            previous = end
        }
    }

    function handlePosition(index) {
        const boundaries = currentRatios()
        if (index < 0 || index >= boundaries.length)
            return 0
        const position = boundaries[index] * availableLength + index * Tokens.cardSplitterHandleWidth
        return Math.round(position)
    }

    function restoreState() {
        if (persistenceKey.length === 0)
            return
        try {
            const state = Native.NativeSettings.loadState(persistenceKey)
            if (state && state.splitRatios && state.splitRatios.length === paneCount - 1) {
                syncingRatios = true
                splitRatios = state.splitRatios
                splitRatio = Number(splitRatios[0])
                syncingRatios = false
            } else if (state && state.splitRatio !== undefined && paneCount === 2) {
                splitRatio = clamp(Number(state.splitRatio), 0.05, 0.95)
                splitRatios = [splitRatio]
            }
        } catch (error) {
            // A missing or unreadable state file leaves the declared ratio in place.
        }
        updatePanes()
    }

    function saveState() {
        if (persistenceKey.length === 0 || paneCount < 2)
            return
        const ratios = currentRatios()
        Native.NativeSettings.saveState(persistenceKey, {
            splitRatio: ratios[0],
            splitRatios: ratios
        })
    }

    function scheduleSave() {
        if (persistenceKey.length > 0)
            saveTimer.restart()
    }

    onWidthChanged: updatePanes()
    onHeightChanged: updatePanes()
    onOrientationChanged: updatePanes()
    onPersistenceKeyChanged: restoreState()
    onSplitRatioChanged: {
        if (!syncingRatios && paneCount === 2) {
            syncingRatios = true
            splitRatios = [splitRatio]
            syncingRatios = false
            updatePanes()
            splitChanged(splitRatios)
            scheduleSave()
        }
    }
    onSplitRatiosChanged: {
        if (!syncingRatios && splitRatios && splitRatios.length > 0) {
            syncingRatios = true
            splitRatio = Number(splitRatios[0])
            syncingRatios = false
            updatePanes()
            splitChanged(splitRatios)
            scheduleSave()
        }
    }

    Item {
        id: paneContainer
        anchors.fill: parent
        onChildrenChanged: {
            root.updatePanes()
            if (root.persistenceKey.length > 0)
                root.restoreState()
        }
    }

    Repeater {
        model: Math.max(0, root.paneCount - 1)

        delegate: Rectangle {
            id: handle
            required property int index

            readonly property bool horizontal: root.orientation === Qt.Horizontal
            width: horizontal ? Tokens.cardSplitterHandleWidth : root.width
            height: horizontal ? root.height : Tokens.cardSplitterHandleWidth
            x: horizontal ? root.handlePosition(index) : 0
            y: horizontal ? 0 : root.handlePosition(index)
            color: Theme.surface
            z: 2

            Rectangle {
                anchors.centerIn: parent
                width: parent.horizontal ? 1 : parent.width
                height: parent.horizontal ? parent.height : 1
                color: Theme.borderSubtle
            }

            Canvas {
                anchors.centerIn: parent
                width: parent.horizontal ? 2 : 12
                height: parent.horizontal ? 12 : 2
                onPaint: {
                    const ctx = getContext("2d")
                    ctx.reset()
                    ctx.fillStyle = Theme.accentHover
                    for (let i = -1; i <= 1; ++i) {
                        if (parent.horizontal)
                            ctx.fillRect(0, 5 + i * 3, 2, 2)
                        else
                            ctx.fillRect(5 + i * 3, 0, 2, 2)
                    }
                }
            }

            MouseArea {
                id: dragArea
                anchors.fill: parent
                cursorShape: parent.horizontal ? Qt.SplitHCursor : Qt.SplitVCursor
                property real dragOffset: 0

                onPressed: (mouse) => dragOffset = parent.horizontal ? mouse.x : mouse.y
                onPositionChanged: (mouse) => {
                    if (!pressed || root.availableLength <= 0)
                        return
                    const handleStart = (parent.horizontal ? parent.x : parent.y)
                                       + (parent.horizontal ? mouse.x : mouse.y) - dragOffset
                    const boundary = handleStart - handle.index * Tokens.cardSplitterHandleWidth
                    root.setBoundary(handle.index, boundary / root.availableLength)
                }
            }
        }
    }

    Timer {
        id: saveTimer
        interval: 250
        repeat: false
        onTriggered: root.saveState()
    }

    Component.onCompleted: {
        restoreState()
        updatePanes()
    }

    Component.onDestruction: {
        saveTimer.stop()
        saveState()
    }
}
