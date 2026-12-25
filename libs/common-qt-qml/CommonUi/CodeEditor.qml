// Watchers.Native and KSyntaxHighlighting qmltypes are provided by the native
// plugin build; standalone qmllint cannot resolve its C++ base/property metadata.
// qmllint disable import unresolved-type missing-type
import QtQuick
import Watchers.Native 1.0 as Native

// CodeTextEdit from common-qt: the panel surface, the monospace face, line-number
// gutter and the shared KSyntaxHighlighting adapter for Qt Quick's document.
//
// The gutter and the text are both children of the Flickable, so they scroll
// together: tracking an editor's own scroll offset would desync the numbers the
// moment the caret moved off-screen.
Flickable {
    id: control

    property alias text: edit.text
    property alias readOnly: edit.readOnly
    property alias cursorPosition: edit.cursorPosition
    property alias selectionStart: edit.selectionStart
    property alias selectionEnd: edit.selectionEnd
    property alias lineCount: edit.lineCount
    property alias canUndo: edit.canUndo
    property alias canRedo: edit.canRedo
    property alias font: edit.font
    property color selectionColor: Theme.selection
    property color selectedTextColor: Theme.text
    property color findSelectionColor: control.selectionColor
    property color findSelectedTextColor: control.selectedTextColor
    property bool findSelectionPaletteActive: false
    readonly property alias nativeHighlighter: syntaxHighlighter
    readonly property bool editorActiveFocus: edit.activeFocus
    property string syntaxLanguage: ""
    property string filePath: ""
    readonly property string activeSyntaxLanguage: syntaxHighlighter.activeDefinition

    readonly property var syntaxPalette: ({
        successText: Theme.successHover,
        errorText: Theme.dangerHover,
        violet: Theme.violet,
        accent: Theme.accent,
        orange: Theme.orange,
        info: Theme.info,
        warning: Theme.warning,
        selection: Theme.selection,
        secondaryText: Theme.muted,
        primaryText: Theme.text
    })

    property bool lineNumbersVisible: true
    property int gutterWidth: 44
    property bool wrapLines: false

    FontMetrics {
        id: codeFontMetrics
        font.family: Theme.monoFontFamily
        font.pixelSize: Theme.codeFontSize
    }

    readonly property string lineNumbers: {
        const lines = control.lineCount
        let text = ""
        for (let line = 1; line <= lines; ++line)
            text += line + (line < lines ? "\n" : "")
        return text
    }

    function undo() { edit.undo() }
    function redo() { edit.redo() }
    function forceActiveFocus() { edit.forceActiveFocus() }
    function selectRange(start, end) {
        edit.select(start, end)
        ensureCursorVisible()
    }

    implicitWidth: 420
    implicitHeight: 240

    clip: true
    boundsBehavior: Flickable.StopAtBounds
    contentWidth: width
    contentHeight: Math.max(edit.contentHeight + 2 * Theme.smallPadding, height)
    flickableDirection: Flickable.VerticalFlick

    ScrollBar.vertical: ScrollBar {}

    onWidthChanged: contentWidth = width

    // PE_Frame for the editor's scroll area: the panel surface with the shared
    // corner radius and no outline.
    Rectangle {
        width: control.width
        height: Math.max(control.height, control.contentHeight)
        radius: Theme.cardRadius
        color: Theme.surface
        border.width: 1
        border.color: Theme.borderSubtle
        z: -1
    }

    // QPlainTextEdit's line-number area: the alternate surface, separated from
    // the text by the same hairline the table header uses. Its height follows
    // the content so it stays a full-height column while scrolling.
    Rectangle {
        id: gutter

        visible: control.lineNumbersVisible
        width: control.gutterWidth
        height: Math.max(control.height, control.contentHeight)
        color: Theme.alternate

        Rectangle {
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: 1
            color: Theme.borderSubtle
        }

        Text {
            renderType: Text.NativeRendering
            x: Theme.space4
            y: Theme.smallPadding
            width: parent.width - 2 * Theme.space4
            text: control.lineNumbers
            textFormat: Text.PlainText
            horizontalAlignment: Text.AlignRight
            color: Theme.dimText
            font.family: control.font.family
            font.pixelSize: control.font.pixelSize
            lineHeight: control.font.pixelSize * 1.25
            lineHeightMode: Text.FixedHeight
        }
    }

    TextEdit {
        id: edit
        objectName: "codeEditorTextEdit"

        x: control.lineNumbersVisible ? control.gutterWidth + Theme.smallPadding
                                      : Theme.smallPadding
        y: Theme.smallPadding
        width: control.width - x - Theme.smallPadding
        height: Math.max(contentHeight, control.height - 2 * Theme.smallPadding)

        font.family: Theme.monoFontFamily
        font.pixelSize: Theme.codeFontSize
        // A tab is three spaces wide, matching the three-space markers a code
        // editor draws instead of eight-character default stops.
        tabStopDistance: codeFontMetrics.advanceWidth(" ") * 3
        color: control.enabled ? Theme.text : Theme.dimText
        selectionColor: control.findSelectionPaletteActive
                        ? control.findSelectionColor : control.selectionColor
        selectedTextColor: control.findSelectionPaletteActive
                           ? control.findSelectedTextColor : control.selectedTextColor
        wrapMode: control.wrapLines ? TextEdit.Wrap : TextEdit.NoWrap
        textFormat: TextEdit.PlainText
        selectByMouse: true
        persistentSelection: true
        activeFocusOnPress: true

        Keys.priority: Keys.BeforeItem
        Keys.onPressed: event => {
            if (event.key === Qt.Key_F && (event.modifiers & Qt.ControlModifier)) {
                if (findBar.visible)
                    findBar.selectQuery()
                else
                    findBar.startSearch()
                event.accepted = true
            }
        }

        // A TextEdit inside a Flickable does not scroll itself: keep the caret
        // in view, as QPlainTextEdit does.
        onCursorPositionChanged: control.ensureCursorVisible()
        onCursorRectangleChanged: control.ensureCursorVisible()
    }

    Native.NativeHighlighter {
        id: syntaxHighlighter
        objectName: "commonUiSyntaxHighlighter"

        textDocument: edit ? edit.textDocument : null
        definition: control.syntaxLanguage
        filePath: control.filePath
        palette: control.syntaxPalette
    }

    FindBar {
        id: findBar

        anchors.top: parent.top
        anchors.topMargin: control.contentY + Theme.space8
        anchors.right: parent.right
        anchors.rightMargin: Theme.space8
        z: 10
        targetEditor: control
    }

    function ensureCursorVisible() {
        const top = edit.cursorRectangle.y
        const bottom = top + edit.cursorRectangle.height
        if (top < contentY)
            contentY = Math.max(0, top - Theme.smallPadding)
        else if (bottom > contentY + height)
            contentY = bottom - height + Theme.smallPadding
    }
}
