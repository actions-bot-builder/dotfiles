import QtQuick

// Lays out CommonUi.Button children as one connected control and keeps their
// shared inner edges square. Direct child buttons are indexed from left to
// right and receive segmentPosition values automatically.
Item {
    id: control

    default property alias contentData: buttonRow.data
    property alias spacing: buttonRow.spacing
    property bool exclusive: true
    property bool checkable: true
    property int checkedIndex: -1
    property var checkedIndices: []

    signal buttonClicked(int index)
    signal selectionChanged(int index)

    implicitWidth: buttonRow.implicitWidth
    implicitHeight: buttonRow.implicitHeight

    function buttons() {
        return buttonRow.children.filter(function (child) {
            return child && child.segmentPosition !== undefined
        })
    }

    function updateButtons() {
        const list = buttons()
        for (let i = 0; i < list.length; ++i) {
            const button = list[i]
            button.segmentPosition = list.length === 1 ? 0
                                      : i === 0 ? 1
                                      : i === list.length - 1 ? 3 : 2
            button.checkable = control.checkable
            if (connectedButtons.indexOf(button) === -1) {
                button.clicked.connect(function () { control.handleClick(button) })
                connectedButtons.push(button)
            }
        }
        connectedButtons = connectedButtons.filter(function (button) {
            return list.indexOf(button) !== -1
        })
        syncCheckedState(list)
    }

    function syncCheckedState(list) {
        const actual = list || buttons()
        if (exclusive) {
            for (let i = 0; i < actual.length; ++i)
                actual[i].checked = i === checkedIndex
            checkedIndices = checkedIndex >= 0 ? [checkedIndex] : []
        } else {
            const selected = []
            for (let i = 0; i < actual.length; ++i) {
                if (checkedIndices.indexOf(i) !== -1) {
                    actual[i].checked = true
                    selected.push(i)
                } else {
                    actual[i].checked = false
                }
            }
            const unchanged = checkedIndices.length === selected.length
                    && selected.every(function (index, position) {
                        return checkedIndices[position] === index
                    })
            if (!unchanged)
                checkedIndices = selected
        }
    }

    function handleClick(button) {
        const list = buttons()
        const index = list.indexOf(button)
        if (index < 0)
            return

        if (exclusive) {
            // Clicking the selected item clears it, matching setCheckedId(-1).
            checkedIndex = button.checked ? index : -1
            syncCheckedState(list)
            selectionChanged(checkedIndex)
        } else {
            const next = checkedIndices.slice()
            const current = next.indexOf(index)
            if (button.checked && current === -1)
                next.push(index)
            else if (!button.checked && current !== -1)
                next.splice(current, 1)
            checkedIndices = next
            syncCheckedState(list)
            selectionChanged(index)
        }
        buttonClicked(index)
    }

    property var connectedButtons: []

    onChildrenChanged: Qt.callLater(updateButtons)
    onExclusiveChanged: Qt.callLater(updateButtons)
    onCheckableChanged: Qt.callLater(updateButtons)
    onCheckedIndexChanged: syncCheckedState()
    onCheckedIndicesChanged: if (!exclusive) syncCheckedState()

    Component.onCompleted: Qt.callLater(updateButtons)

    Row {
        id: buttonRow
        anchors.fill: parent
        spacing: 0
    }
}
