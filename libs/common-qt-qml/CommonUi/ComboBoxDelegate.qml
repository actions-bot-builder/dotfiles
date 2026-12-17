import QtQuick

// In-cell combo editor corresponding to CommonUi::ComboBoxDelegate. The
// owning table closes its edit state in response to commitRequested/canceled.
ComboBox {
    id: control

    property var options: []
    property var optionsProvider: null
    property var rowContext: null
    property int minimumEditorWidth: 130
    property bool actionMenu: false
    property bool editing: false
    property string originalValue: ""
    readonly property string selectedValue: currentIndex >= 0
            ? String(displayOptions[currentIndex]) : originalValue
    readonly property var displayOptions: _displayOptions
    property var _displayOptions: []
    property string _originalDisplayText: ""

    signal commitRequested(string value)
    signal cancelRequested()
    signal actionSelected(string choice)

    model: control._displayOptions

    function refreshOptions() {
        const supplied = typeof optionsProvider === "function"
                ? optionsProvider(rowContext) : options
        const copied = []
        if (supplied && typeof supplied.length === "number") {
            for (let i = 0; i < supplied.length; ++i)
                copied.push(supplied[i])
        }
        _displayOptions = copied
    }

    function matchingIndex(value) {
        const wanted = String(value).trim().toLowerCase()
        for (let i = 0; i < _displayOptions.length; ++i) {
            if (String(_displayOptions[i]).trim().toLowerCase() === wanted)
                return i
        }
        return -1
    }

    function beginEdit(value) {
        refreshOptions()
        if (actionMenu && _displayOptions.length === 0)
            return false

        originalValue = value === undefined || value === null ? currentText : String(value)
        _originalDisplayText = displayText

        if (actionMenu) {
            currentIndex = -1
            displayText = originalValue
        } else {
            let index = matchingIndex(originalValue)
            if (index < 0 && originalValue.trim().length > 0) {
                _displayOptions = _displayOptions.concat([originalValue.trim()])
                index = _displayOptions.length - 1
            }
            currentIndex = index
        }

        editing = true
        forceActiveFocus()
        return true
    }

    function commitCurrent() {
        if (!editing || actionMenu)
            return false

        const value = currentIndex >= 0 ? String(_displayOptions[currentIndex]) : originalValue
        editing = false
        commitRequested(value)
        return true
    }

    function acceptSelection(index) {
        if (!editing || index < 0 || index >= _displayOptions.length)
            return false

        currentIndex = index
        const value = String(_displayOptions[index])
        editing = false
        if (actionMenu) {
            currentIndex = -1
            displayText = originalValue
            actionSelected(value)
        } else {
            commitRequested(value)
        }
        return true
    }

    function cancelEdit() {
        if (!editing)
            return false

        editing = false
        if (popupOpen)
            popup.close()
        if (actionMenu) {
            currentIndex = -1
            displayText = _originalDisplayText
        } else {
            currentIndex = matchingIndex(originalValue)
            displayText = _originalDisplayText
        }
        cancelRequested()
        return true
    }

    function commitWhenClosed() {
        Qt.callLater(() => {
            if (editing && !popupOpen && !activeFocus)
                commitCurrent()
        })
    }

    function activateEditor() {
        beginEdit(originalValue)
    }

    onOptionsChanged: refreshOptions()
    onOptionsProviderChanged: refreshOptions()
    onActiveFocusChanged: if (!activeFocus) commitWhenClosed()
    onPopupOpenChanged: if (!popupOpen) commitWhenClosed()
    onActivated: index => acceptSelection(index)

    Component.onCompleted: refreshOptions()

    popup.width: Math.max(control.width, control.minimumEditorWidth)

    Keys.priority: Keys.BeforeItem
    Keys.onPressed: event => {
        if (event.key === Qt.Key_Escape && editing) {
            cancelEdit()
            event.accepted = true
        }
    }
}
