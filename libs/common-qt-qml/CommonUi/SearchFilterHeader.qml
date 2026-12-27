pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import CommonUi

Item {
    id: control

    default property alias searchRowContent: searchRow.data

    property alias searchEdit: searchField
    property alias searchRowLayout: searchRow
    property alias filterRowLayout: filterRow
    property alias statusLabel: statusLabel
    property alias statusText: statusLabel.text
    property string searchPlaceholder: qsTr("Search…")
    property int filterDebounceInterval: 0
    property alias optionCheckboxes: optionRepeater
    property var filterOptions: []

    signal searchQueued(string query)
    signal optionToggled(int index, string text, bool checked)

    implicitWidth: content.implicitWidth
    implicitHeight: content.implicitHeight

    function addOptionCheckbox(text, defaultChecked, tooltip) {
        const next = (filterOptions || []).slice()
        const initialChecked = defaultChecked === undefined ? true : !!defaultChecked
        next.push({
            text: String(text),
            checked: initialChecked,
            tooltip: String(tooltip || "")
        })
        filterOptions = next
        return next.length - 1
    }

    function addSearchWidget(widget) {
        if (!widget || widget === searchField)
            return false
        if (widget.parent !== searchRow)
            widget.parent = searchRow
        return widget.parent === searchRow
    }

    function setOptionChecked(index, checked) {
        if (index < 0 || index >= filterOptions.length)
            return false

        const next = filterOptions.slice()
        const option = Object.assign({}, next[index])
        const value = !!checked
        if (!!option.checked === value)
            return false

        option.checked = value
        next[index] = option
        filterOptions = next
        optionToggled(index, String(option.text), value)
        return true
    }

    ColumnLayout {
        id: content

        anchors.fill: parent
        spacing: Tokens.space6

        RowLayout {
            id: searchRow

            Layout.fillWidth: true
            Layout.preferredHeight: 26
            Layout.minimumHeight: 26
            Layout.maximumHeight: 26
            spacing: Tokens.space8

            SearchField {
                id: searchField

                Layout.fillWidth: true
                Layout.fillHeight: true
                placeholderText: control.searchPlaceholder
                debounceMs: Math.max(0, control.filterDebounceInterval)
                onSearchQueued: query => control.searchQueued(query)
            }
        }

        RowLayout {
            id: filterRow

            Layout.fillWidth: true
            Layout.preferredHeight: 26
            Layout.minimumHeight: 26
            Layout.maximumHeight: 26
            spacing: Tokens.space12

            Repeater {
                id: optionRepeater

                model: control.filterOptions

                delegate: CheckBox {
                    id: optionCheckBox

                    required property var modelData
                    required property int index

                    objectName: "searchFilterHeaderOption_" + index
                    Layout.fillHeight: true
                    text: String(modelData.text || "")
                    checked: modelData.checked !== false
                    property string optionToolTip: String(modelData.tooltip || "")

                    onToggled: control.setOptionChecked(index, checked)

                    QQC.ToolTip.visible: hovered && optionCheckBox.optionToolTip.length > 0
                    QQC.ToolTip.text: optionCheckBox.optionToolTip
                }
            }

            Text {
                renderType: Text.NativeRendering
                id: statusLabel

                objectName: "searchHeaderStatusLabel"
                Layout.fillHeight: true
                visible: text.length > 0
                textFormat: Text.PlainText
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSize
                font.weight: Theme.fontWeight
                color: Theme.text
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }

            Item {
                Layout.fillWidth: true
                implicitWidth: 0
                implicitHeight: 1
            }
        }
    }
}
