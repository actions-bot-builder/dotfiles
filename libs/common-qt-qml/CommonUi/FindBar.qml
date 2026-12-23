pragma ComponentBehavior: Bound

import QtQuick

// Floating, keyboard-driven search for CodeEditor. NativeHighlighter owns the
// document match ranges so the search wash composes with syntax formatting.
Item {
    id: control

    property var targetEditor: null
    property int debounceMs: 300
    property int currentIndex: -1
    property bool selectionPaletteCaptured: false
    property color savedSelectionColor: Theme.selection
    property color savedSelectedTextColor: Theme.text

    readonly property string searchText: searchEdit.text
    readonly property int matchCount: targetEditor && targetEditor.nativeHighlighter
                                     ? targetEditor.nativeHighlighter.searchMatches.length : 0
    readonly property bool searchLimited: targetEditor && targetEditor.nativeHighlighter
                                          ? targetEditor.nativeHighlighter.searchLimited : false
    readonly property int currentMatch: currentIndex
    readonly property bool searchFieldActiveFocus: searchEdit.activeFocus
    readonly property string counterText: searchText.length === 0 ? ""
                                               : searchLimited ? qsTr("File too large")
                                               : matchCount === 0 ? qsTr("No results")
                                                                  : (currentIndex + 1) + "/" + matchCount

    signal searchQueued(string query)

    implicitWidth: 390
    implicitHeight: 40
    width: implicitWidth
    height: implicitHeight
    visible: false
    objectName: "findBar"

    function selectQuery() {
        searchEdit.forceActiveFocus()
        searchEdit.selectAll()
    }

    function contrastInk(background) {
        return ColorUtils.contrastTextColor(background, Theme.text, Theme.textOnAccent)
    }

    function captureSelectionPalette() {
        if (!targetEditor || selectionPaletteCaptured)
            return
        savedSelectionColor = targetEditor.selectionColor
        savedSelectedTextColor = targetEditor.selectedTextColor
        targetEditor.findSelectionColor = Theme.accent
        targetEditor.findSelectedTextColor = contrastInk(Theme.accent)
        targetEditor.findSelectionPaletteActive = true
        selectionPaletteCaptured = true
    }

    function restoreSelectionPalette() {
        if (!targetEditor || !selectionPaletteCaptured)
            return
        targetEditor.findSelectionColor = savedSelectionColor
        targetEditor.findSelectedTextColor = savedSelectedTextColor
        targetEditor.findSelectionPaletteActive = false
        selectionPaletteCaptured = false
    }

    function startSearch() {
        captureSelectionPalette()
        control.visible = true
        selectQuery()
        runSearch(true)
    }

    function stopSearch() {
        debounceTimer.stop()
        restoreSelectionPalette()
        if (targetEditor && targetEditor.nativeHighlighter) {
            targetEditor.nativeHighlighter.searchText = ""
            targetEditor.nativeHighlighter.currentSearchMatch = -1
        }
        currentIndex = -1
        control.visible = false
    }

    function closeBar() {
        stopSearch()
        if (targetEditor)
            targetEditor.forceActiveFocus()
    }

    function runSearch(keepCurrentIndex) {
        if (!targetEditor || !targetEditor.nativeHighlighter)
            return

        const highlighter = targetEditor.nativeHighlighter
        highlighter.searchText = searchEdit.text
        const matches = highlighter.searchMatches
        if (matches.length === 0) {
            currentIndex = -1
            highlighter.currentSearchMatch = -1
            searchQueued(searchEdit.text)
            return
        }

        let index = 0
        if (keepCurrentIndex && currentIndex >= 0) {
            index = Math.min(currentIndex, matches.length - 1)
        } else {
            const position = targetEditor.cursorPosition
            for (let i = 0; i < matches.length; ++i) {
                if (matches[i].start >= position) {
                    index = i
                    break
                }
            }
        }
        selectMatch(index)
        searchQueued(searchEdit.text)
    }

    function selectMatch(index) {
        if (!targetEditor || !targetEditor.nativeHighlighter)
            return
        const matches = targetEditor.nativeHighlighter.searchMatches
        if (index < 0 || index >= matches.length)
            return

        currentIndex = index
        targetEditor.nativeHighlighter.currentSearchMatch = index
        const match = matches[index]
        targetEditor.selectRange(match.start, match.start + match.length)
    }

    function findNext() {
        if (matchCount === 0) {
            runSearch(false)
            return
        }
        selectMatch((currentIndex + 1) % matchCount)
    }

    function findPrevious() {
        if (matchCount === 0) {
            runSearch(false)
            return
        }
        selectMatch((currentIndex - 1 + matchCount) % matchCount)
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.cardRadius
        color: Theme.elevated
        border.width: Tokens.geometryBorderWidth
        border.color: Theme.border
    }

    Row {
        anchors.fill: parent
        anchors.leftMargin: Theme.space4
        anchors.rightMargin: Theme.space4
        spacing: Theme.space4

        TextField {
            id: searchEdit
            objectName: "searchEdit"

            width: 184
            height: parent.height
            compact: true
            clearButtonEnabled: true
            leadingIconName: "edit-find"
            placeholderText: qsTr("Find")
            Accessible.name: qsTr("Find in editor")
            onTextChanged: {
                if (control.visible)
                    debounceTimer.restart()
            }

            Keys.priority: Keys.BeforeItem
            Keys.onPressed: event => {
                if (event.key === Qt.Key_F && (event.modifiers & Qt.ControlModifier)) {
                    control.selectQuery()
                    event.accepted = true
                } else if (event.key === Qt.Key_Escape) {
                    control.closeBar()
                    event.accepted = true
                } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                    if (event.modifiers & Qt.ShiftModifier)
                        control.findPrevious()
                    else
                        control.findNext()
                    event.accepted = true
                }
            }
        }

        Text {
            renderType: Text.NativeRendering
            objectName: "findMatchCounter"
            width: 100
            height: parent.height
            text: control.counterText
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.xsFontSize
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
            Accessible.name: control.searchLimited
                             ? qsTr("Find is limited to files up to one million characters")
                             : control.counterText
        }

        Button {
            width: 28
            height: 28
            anchors.verticalCenter: parent.verticalCenter
            text: "▲"
            variant: "flat"
            compact: true
            focusPolicy: Qt.NoFocus
            Accessible.name: qsTr("Previous match")
            onClicked: control.findPrevious()
        }

        Button {
            width: 28
            height: 28
            anchors.verticalCenter: parent.verticalCenter
            text: "▼"
            variant: "flat"
            compact: true
            focusPolicy: Qt.NoFocus
            Accessible.name: qsTr("Next match")
            onClicked: control.findNext()
        }

        Button {
            width: 28
            height: 28
            anchors.verticalCenter: parent.verticalCenter
            text: "×"
            variant: "flat"
            compact: true
            focusPolicy: Qt.NoFocus
            Accessible.name: qsTr("Close find bar")
            onClicked: control.closeBar()
        }
    }

    Timer {
        id: debounceTimer

        interval: Math.max(0, control.debounceMs)
        repeat: false
        onTriggered: control.runSearch(false)
    }

    Connections {
        target: control.targetEditor

        function onTextChanged() {
            if (control.visible)
                debounceTimer.restart()
        }
    }
}
