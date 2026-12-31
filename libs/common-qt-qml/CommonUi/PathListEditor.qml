pragma ComponentBehavior: Bound

import QtQuick

Item {
    id: control

    property var paths: []
    property bool editable: true
    property int maxUndoSteps: 100
    property int maximumListHeight: 220
    property bool updatingPaths: false

    readonly property bool canUndo: undoStack.length > 0
    readonly property bool canRedo: redoStack.length > 0

    signal pathsEdited(var newPaths)

    property var undoStack: []
    property var redoStack: []

    implicitWidth: 420
    implicitHeight: layout.implicitHeight

    onPathsChanged: {
        if (updatingPaths)
            return
        undoStack = []
        redoStack = []
    }

    function copyPaths(values) {
        return Array.from(values || [], value => String(value))
    }

    function samePaths(left, right) {
        if (left.length !== right.length)
            return false
        for (let i = 0; i < left.length; ++i) {
            if (left[i] !== right[i])
                return false
        }
        return true
    }

    function rememberUndo() {
        let next = undoStack.slice()
        next.push(copyPaths(paths))
        if (next.length > maxUndoSteps)
            next.splice(0, next.length - maxUndoSteps)
        undoStack = next
        redoStack = []
    }

    function applyPaths(values) {
        const next = copyPaths(values)
        if (samePaths(paths, next))
            return false
        updatingPaths = true
        paths = next
        updatingPaths = false
        pathsEdited(next.slice())
        return true
    }

    function addPath(path) {
        if (!editable)
            return false
        const value = String(path || "").trim()
        if (value.length === 0 || paths.indexOf(value) !== -1)
            return false
        rememberUndo()
        const next = copyPaths(paths)
        next.push(value)
        applyPaths(next)
        return true
    }

    function replacePath(index, path) {
        if (!editable || index < 0 || index >= paths.length)
            return false
        const value = String(path || "").trim()
        if (value.length === 0)
            return removePath(index)
        if (value === paths[index])
            return false
        rememberUndo()
        const next = copyPaths(paths)
        next[index] = value
        applyPaths(next)
        return true
    }

    function removePath(index) {
        if (!editable || index < 0 || index >= paths.length)
            return false
        rememberUndo()
        const next = copyPaths(paths)
        next.splice(index, 1)
        applyPaths(next)
        return true
    }

    function movePath(fromIndex, toIndex) {
        if (!editable || fromIndex < 0 || fromIndex >= paths.length || toIndex < 0 || toIndex >= paths.length
                || fromIndex === toIndex)
            return false
        rememberUndo()
        const next = copyPaths(paths)
        const value = next.splice(fromIndex, 1)[0]
        next.splice(toIndex, 0, value)
        applyPaths(next)
        return true
    }

    function undo() {
        if (!canUndo)
            return false
        const nextUndo = undoStack.slice()
        const previous = nextUndo.pop()
        let nextRedo = redoStack.slice()
        nextRedo.push(copyPaths(paths))
        undoStack = nextUndo
        redoStack = nextRedo
        applyPaths(previous)
        return true
    }

    function redo() {
        if (!canRedo)
            return false
        const nextRedo = redoStack.slice()
        const next = nextRedo.pop()
        let nextUndo = undoStack.slice()
        nextUndo.push(copyPaths(paths))
        if (nextUndo.length > maxUndoSteps)
            nextUndo.splice(0, nextUndo.length - maxUndoSteps)
        undoStack = nextUndo
        redoStack = nextRedo
        applyPaths(next)
        return true
    }

    Column {
        id: layout

        anchors.fill: parent
        spacing: Tokens.space6

        Row {
            width: parent.width
            spacing: Tokens.space4

            Label {
                anchors.verticalCenter: parent.verticalCenter
                width: Math.max(0, parent.width - undoButton.width - redoButton.width - parent.spacing * 2)
                text: qsTr("Folders")
                textStyle: "section"
            }

            Button {
                id: undoButton

                compact: true
                variant: "flat"
                icon.name: "edit-undo"
                enabled: control.canUndo
                Accessible.name: qsTr("Undo folder list change")
                onClicked: control.undo()
            }

            Button {
                id: redoButton

                compact: true
                variant: "flat"
                icon.name: "edit-redo"
                enabled: control.canRedo
                Accessible.name: qsTr("Redo folder list change")
                onClicked: control.redo()
            }
        }

        Panel {
            id: listPanel
            objectName: "pathListPanel"

            width: parent.width
            height: list.height + 2 * listPadding
            visible: list.count > 0
            readonly property int listPadding: Tokens.space4

            ListView {
                id: list

                x: listPanel.listPadding
                y: listPanel.listPadding
                width: parent.width - 2 * listPanel.listPadding
                height: Math.min(contentHeight, control.maximumListHeight)
                model: control.paths
                clip: true
                spacing: Tokens.space4
                boundsBehavior: Flickable.StopAtBounds
                ScrollBar.vertical: ScrollBar { }

                delegate: Item {
                    id: rowDelegate

                    required property string modelData
                    required property int index
                    objectName: String(index)

                    width: list.width
                    height: rowEditor.implicitHeight

                    Row {
                        anchors.fill: parent
                        spacing: Tokens.space4

                        Item {
                            id: dragHandle

                            width: Tokens.listActionButtonSize
                            height: parent.height
                            Drag.active: dragArea.drag.active
                            Drag.source: rowDelegate
                            Drag.hotSpot.x: width / 2
                            Drag.hotSpot.y: height / 2

                            Text {
                                renderType: Text.NativeRendering
                                anchors.centerIn: parent
                                text: "⠿"
                                color: dragArea.containsMouse ? Theme.accent : Theme.muted
                                font.pixelSize: Theme.fontSize
                                Accessible.ignored: true
                            }

                            MouseArea {
                                id: dragArea

                                anchors.fill: parent
                                acceptedButtons: Qt.LeftButton
                                hoverEnabled: true
                                cursorShape: Qt.SizeVerCursor
                                drag.target: dragHandle
                                drag.axis: Drag.YAxis
                            }
                        }

                        PathInputRow {
                            id: rowEditor
                            objectName: "pathListRowEditor"

                            width: Math.max(0, parent.width - dragHandle.width - removeButton.width - 2 * parent.spacing)
                            height: implicitHeight
                            path: control.paths[rowDelegate.index]
                            pickerMode: "directory"
                            compact: true
                            Accessible.name: qsTr("Folder %1").arg(rowDelegate.index + 1)
                            enabled: control.editable
                            onEditingFinished: control.replacePath(rowDelegate.index, path)
                        }

                        Button {
                            id: removeButton
                            objectName: "pathListRemoveButton"

                            width: Tokens.listActionButtonSize
                            height: rowEditor.textField.height
                            compact: true
                            variant: "flat"
                            icon.name: "list-remove"
                            visible: control.editable
                            enabled: control.editable
                            Accessible.name: qsTr("Remove folder %1").arg(rowDelegate.index + 1)
                            onClicked: control.removePath(rowDelegate.index)
                        }
                    }

                    DropArea {
                        anchors.fill: parent
                        onDropped: drop => {
                            const sourceIndex = drop.source ? Number(drop.source.objectName) : -1
                            if (sourceIndex >= 0 && sourceIndex !== rowDelegate.index)
                                control.movePath(sourceIndex, rowDelegate.index)
                        }
                        Accessible.ignored: true
                    }
                }
            }
        }

        Label {
            width: parent.width
            visible: list.count === 0
            text: qsTr("No folders added")
            textStyle: "muted"
        }

        Row {
            width: parent.width
            spacing: Tokens.space4
            visible: control.editable

            PathInputRow {
                id: newPath
                objectName: "pathListNewPath"

                width: Math.max(0, parent.width - addButton.width - parent.spacing)
                pickerMode: "directory"
                compact: true
                placeholderText: qsTr("Add a folder path…")
                Accessible.name: qsTr("New folder path")
                onAccepted: {
                    if (control.addPath(path))
                        path = ""
                }
            }

            Button {
                id: addButton
                objectName: "pathListAddButton"

                height: newPath.textField.height
                compact: true
                variant: "accent"
                icon.name: "list-add"
                text: qsTr("Add")
                enabled: newPath.path.trim().length > 0
                Accessible.name: qsTr("Add folder")
                onClicked: {
                    if (control.addPath(newPath.path))
                        newPath.path = ""
                }
            }
        }
    }
}
