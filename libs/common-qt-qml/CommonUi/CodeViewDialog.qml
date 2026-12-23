import QtQuick
import QtQuick.Layouts
import Watchers.Native 1.0 as Native

// Copyable code view matching CommonUi::CodeViewDialog. Keep the editor
// read-only and unwrapped while reusing CodeEditor for its gutter and syntax
// highlighter.
ChromeDialog {
    id: control

    property string codeText: ""
    property string syntaxLanguage: ""
    property var clipboard: Native.NativeClipboard

    readonly property alias codeEditor: editor
    readonly property alias copyButton: copyButtonImpl
    readonly property alias closeButton: closeButtonImpl

    signal copyCompleted(bool succeeded)

    modal: false
    width: 780
    height: 560

    function showText(text, language, title) {
        codeText = text === undefined || text === null ? "" : String(text)
        syntaxLanguage = language === undefined || language === null ? "" : String(language)
        heading = title === undefined || title === null ? qsTr("Code") : String(title)
        open()
    }

    function showJson(json, title) {
        showText(JSON.stringify(json, null, 2), "JSON",
                 title === undefined || title === null ? qsTr("Raw JSON") : String(title))
    }

    function copyCode() {
        let succeeded = false
        try {
            if (clipboard && typeof clipboard.copyText === "function")
                succeeded = clipboard.copyText(codeText)
        } catch (error) {
            succeeded = false
        }

        copyButtonImpl.showFeedback(succeeded ? qsTr("Copied!") : qsTr("Copy failed"))
        copyCompleted(succeeded)
        return succeeded
    }

    contentItem: ColumnLayout {
        spacing: Theme.space8

        CodeEditor {
            id: editor
            Layout.fillWidth: true
            Layout.fillHeight: true
            Accessible.name: control.heading
            text: control.codeText
            syntaxLanguage: control.syntaxLanguage
            readOnly: true
            wrapLines: false
        }
    }

    footer: RowLayout {
        spacing: Theme.space8

        Item { Layout.fillWidth: true }

        FeedbackButton {
            id: copyButtonImpl
            text: qsTr("Copy")
            feedbackText: qsTr("Copied!")
            Accessible.name: qsTr("Copy code to clipboard")
            onClicked: control.copyCode()
        }

        Button {
            id: closeButtonImpl
            text: qsTr("Close")
            variant: "flat"
            Accessible.name: qsTr("Close code dialog")
            onClicked: control.close()
        }
    }
}
