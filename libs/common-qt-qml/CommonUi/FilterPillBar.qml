pragma ComponentBehavior: Bound

import QtQuick

// Horizontally scrollable filter pills. Items may be strings or maps with
// id, label/text, count, iconName, visible and tooltip fields.
Flickable {
    id: control

    property var items: []
    property bool exclusive: true
    property var selectedId: -1
    property var selectedIds: []
    property int pillSpacing: Tokens.space6

    signal selectionChanged(var selectedIds)

    implicitWidth: contentRow.implicitWidth
    implicitHeight: contentRow.implicitHeight
    contentWidth: contentRow.implicitWidth
    contentHeight: contentRow.implicitHeight
    clip: true
    boundsBehavior: Flickable.StopAtBounds
    interactive: contentWidth > width

    function itemId(item, index) {
        return item && item.id !== undefined ? item.id : index
    }

    function isSelected(id) {
        return exclusive ? selectedId === id : selectedIds.indexOf(id) !== -1
    }

    function choose(id, checked) {
        if (exclusive) {
            selectedId = checked ? id : -1
            selectedIds = selectedId === -1 ? [] : [selectedId]
        } else {
            const next = selectedIds.slice()
            const index = next.indexOf(id)
            if (checked && index === -1)
                next.push(id)
            else if (!checked && index !== -1)
                next.splice(index, 1)
            selectedIds = next
        }
        selectionChanged(selectedIds.slice())
    }

    Row {
        id: contentRow
        spacing: control.pillSpacing

        Repeater {
            id: pillRepeater
            model: control.items

            delegate: Button {
                id: pill
                required property var modelData
                required property int index

                readonly property var entry: modelData
                readonly property var pillId: control.itemId(entry, index)
                readonly property string label: typeof entry === "string"
                                                ? entry : (entry.label || entry.text || "")
                readonly property int count: typeof entry === "object" && entry.count !== undefined
                                             ? Number(entry.count) : -1

                visible: typeof entry !== "object" || entry.visible !== false
                text: label + (count >= 0 ? " (" + count + ")" : "")
                checkable: true
                compact: true
                variant: "flat"
                checked: control.isSelected(pillId)
                Accessible.name: typeof entry === "object" && entry.tooltip
                                 ? entry.tooltip : label
                icon.name: typeof entry === "object" ? (entry.iconName || "") : ""

                onClicked: control.choose(pillId, checked)
            }
        }
    }
}
