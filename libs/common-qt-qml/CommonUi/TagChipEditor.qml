pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

Flow {
    id: control

    property var tags: []
    property var suggestions: []
    property bool editable: true
    property int maxUndoSteps: 100
    property int inputWidth: 110
    property bool updatingTags: false

    readonly property var matchingSuggestions: {
        const query = addField.text.trim().toLocaleLowerCase()
        if (query.length === 0)
            return []
        return Array.from(suggestions || []).filter(item => {
            const value = cleanTag(item)
            return value.toLocaleLowerCase().indexOf(query) === 0 && !containsTag(value)
        })
    }
    readonly property bool canUndo: undoStack.length > 0
    readonly property bool canRedo: redoStack.length > 0

    signal tagsEdited(var newTags)

    property var undoStack: []
    property var redoStack: []

    onTagsChanged: {
        if (updatingTags)
            return
        undoStack = []
        redoStack = []
        const normalized = normalizeTags(tags)
        if (!sameTags(tags, normalized)) {
            updatingTags = true
            tags = normalized
            updatingTags = false
        }
    }

    spacing: Tokens.space6

    function cleanTag(tag) {
        let value = String(tag || "").trim()
        while (value.startsWith("#"))
            value = value.slice(1).trim()
        return value
    }

    function normalizeTags(values) {
        const next = []
        const seen = new Set()
        for (const raw of Array.from(values || [])) {
            const value = cleanTag(raw)
            const folded = value.toLocaleLowerCase()
            if (value.length > 0 && !seen.has(folded)) {
                seen.add(folded)
                next.push(value)
            }
        }
        return next
    }

    function copyTags(values) {
        return normalizeTags(values)
    }

    function sameTags(left, right) {
        if (left.length !== right.length)
            return false
        for (let i = 0; i < left.length; ++i) {
            if (left[i] !== right[i])
                return false
        }
        return true
    }

    function containsTag(tag) {
        const folded = cleanTag(tag).toLocaleLowerCase()
        return tags.some(item => String(item).toLocaleLowerCase() === folded)
    }

    function rememberUndo() {
        const next = undoStack.slice()
        next.push(copyTags(tags))
        if (next.length > maxUndoSteps)
            next.splice(0, next.length - maxUndoSteps)
        undoStack = next
        redoStack = []
    }

    function applyTags(values) {
        const next = normalizeTags(values)
        if (sameTags(tags, next))
            return false
        updatingTags = true
        tags = next
        updatingTags = false
        tagsEdited(next.slice())
        return true
    }

    function addTag(tag) {
        if (!editable)
            return false
        const value = cleanTag(tag)
        if (value.length === 0 || containsTag(value))
            return false
        rememberUndo()
        const next = copyTags(tags)
        next.push(value)
        applyTags(next)
        return true
    }

    function removeTag(index) {
        if (!editable || index < 0 || index >= tags.length)
            return false
        rememberUndo()
        const next = copyTags(tags)
        next.splice(index, 1)
        applyTags(next)
        return true
    }

    function undo() {
        if (!canUndo)
            return false
        const nextUndo = undoStack.slice()
        const previous = nextUndo.pop()
        const nextRedo = redoStack.slice()
        nextRedo.push(copyTags(tags))
        undoStack = nextUndo
        redoStack = nextRedo
        applyTags(previous)
        return true
    }

    function redo() {
        if (!canRedo)
            return false
        const nextRedo = redoStack.slice()
        const next = nextRedo.pop()
        const nextUndo = undoStack.slice()
        nextUndo.push(copyTags(tags))
        if (nextUndo.length > maxUndoSteps)
            nextUndo.splice(0, nextUndo.length - maxUndoSteps)
        undoStack = nextUndo
        redoStack = nextRedo
        applyTags(next)
        return true
    }

    Repeater {
        model: control.tags

        Rectangle {
            id: chip

            required property string modelData
            required property int index

            height: Tokens.geometryControlHeightPx
            width: chipContent.implicitWidth + Theme.space6 + Theme.space4
            radius: Theme.radius - 1
            color: TagStyle.background(modelData)
            clip: true
            Accessible.role: Accessible.ListItem
            Accessible.name: modelData

            Rectangle {
                anchors.fill: parent
                radius: parent.radius
                color: "transparent"

                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.top: parent.top
                    height: Math.min(5, parent.height / 2)
                    gradient: Gradient {
                        GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.092) }
                        GradientStop { position: 1; color: "transparent" }
                    }
                }
                Rectangle {
                    anchors.left: parent.left
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: Math.min(5, parent.width / 2)
                    gradient: Gradient {
                        GradientStop { position: 0; color: Qt.rgba(0, 0, 0, 0.042) }
                        GradientStop { position: 1; color: "transparent" }
                    }
                }
                Rectangle {
                    anchors.right: parent.right
                    anchors.top: parent.top
                    anchors.bottom: parent.bottom
                    width: Math.min(5, parent.width / 2)
                    gradient: Gradient {
                        GradientStop { position: 0; color: "transparent" }
                        GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.042) }
                    }
                }
                Rectangle {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    height: Math.min(10, parent.height / 2)
                    gradient: Gradient {
                        GradientStop { position: 0; color: "transparent" }
                        GradientStop { position: 1; color: Qt.rgba(0, 0, 0, 0.115) }
                    }
                }
            }

            Row {
                id: chipContent

                anchors.verticalCenter: parent.verticalCenter
                x: 7
                spacing: Theme.space2

                Text {
                    renderType: Text.NativeRendering
                    anchors.verticalCenter: parent.verticalCenter
                    text: chip.modelData
                    color: TagStyle.text(chip.modelData)
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.xsFontSize
                    font.weight: Font.DemiBold
                }

                Button {
                    id: removeButton
                    anchors.verticalCenter: parent.verticalCenter
                    width: 18
                    height: 18
                    visible: control.editable
                    compact: true
                    variant: "flat"
                    text: "×"
                    font.pixelSize: 12
                    contentItem: Text {
                        text: removeButton.text
                        color: TagStyle.text(chip.modelData)
                        font.family: Theme.fontFamily
                        font.pixelSize: 12
                        horizontalAlignment: Text.AlignHCenter
                        verticalAlignment: Text.AlignVCenter
                    }
                    Accessible.name: qsTr("Remove tag %1").arg(chip.modelData)
                    onClicked: control.removeTag(chip.index)
                }
            }
        }
    }

    TextField {
        id: addField

        visible: control.editable
        width: control.inputWidth
        height: Tokens.geometryControlHeightPx
        compact: true
        placeholderText: qsTr("Add tag…")
        Accessible.name: qsTr("Add tag")
        onAccepted: {
            const value = control.matchingSuggestions.length > 0 && suggestionsPopup.opened
                ? String(control.matchingSuggestions[0]) : text.trim()
            if (control.addTag(value))
                text = ""
            suggestionsPopup.close()
        }
        Keys.onPressed: event => {
            if (event.key !== Qt.Key_Comma || event.modifiers !== Qt.NoModifier)
                return
            const values = text.split(",")
            for (let i = 0; i < values.length; ++i)
                control.addTag(values[i])
            text = ""
            suggestionsPopup.close()
            event.accepted = true
        }

        Shortcut {
            sequence: "Ctrl+Z"
            enabled: addField.activeFocus && addField.text.length === 0 && control.canUndo
            onActivated: control.undo()
        }

        Shortcut {
            sequence: "Ctrl+Y"
            enabled: addField.activeFocus && addField.text.length === 0 && control.canRedo
            onActivated: control.redo()
        }

        Shortcut {
            sequence: "Ctrl+Shift+Z"
            enabled: addField.activeFocus && addField.text.length === 0 && control.canRedo
            onActivated: control.redo()
        }

        QQC.Popup {
            id: suggestionsPopup

            parent: addField
            x: 0
            y: addField.height
            width: addField.width
            height: Math.min(list.contentHeight, 6 * Tokens.geometryControlHeightPx)
            padding: Tokens.space4
            modal: false
            focus: false
            closePolicy: QQC.Popup.CloseOnPressOutside | QQC.Popup.CloseOnEscape
            visible: control.matchingSuggestions.length > 0 && addField.activeFocus

            background: Rectangle {
                radius: Theme.cardRadius
                color: Theme.comboPopupBackground
                border.width: 1
                border.color: Theme.border
            }

            contentItem: ListView {
                id: list

                clip: true
                model: control.matchingSuggestions
                implicitHeight: Math.min(contentHeight, 6 * Tokens.geometryControlHeightPx)
                boundsBehavior: Flickable.StopAtBounds

                delegate: Rectangle {
                    required property string modelData
                    width: list.width
                    height: Tokens.geometryControlHeightPx
                    radius: Theme.xsRadius
                    color: pointer.containsMouse ? Theme.rowHover : "transparent"

                    Label {
                        anchors.fill: parent
                        anchors.leftMargin: Theme.space8
                        text: modelData
                        verticalAlignment: Text.AlignVCenter
                    }

                    MouseArea {
                        id: pointer

                        anchors.fill: parent
                        hoverEnabled: true
                        cursorShape: Qt.PointingHandCursor
                        onClicked: {
                            if (control.addTag(modelData))
                                addField.text = ""
                            suggestionsPopup.close()
                            addField.forceActiveFocus()
                        }
                    }
                }
            }
        }
    }

    Button {
        visible: control.editable && control.canUndo
        compact: true
        variant: "flat"
        icon.name: "edit-undo"
        Accessible.name: qsTr("Undo tag change")
        onClicked: control.undo()
    }

    Button {
        visible: control.editable && control.canRedo
        compact: true
        variant: "flat"
        icon.name: "edit-redo"
        Accessible.name: qsTr("Redo tag change")
        onClicked: control.redo()
    }
}
