import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts

// Reusable settings shell. Pages is an array of { title, content } entries,
// where content is a Component. Save handlers and the guard are synchronous;
// returning false leaves the dialog open for correction.
ChromeDialog {
    id: control

    property var pages: []
    property int currentIndex: 0
    property string saveText: qsTr("Save")
    property string cancelText: qsTr("Cancel")
    property var saveGuard: null
    property var saveHandlers: []
    property bool saveOnReject: false
    property string saveError: ""

    signal settingsSaved()
    signal saveRejected(string reason)

    width: 620
    height: 500
    closePolicy: QQC.Popup.NoAutoClose

    function titles() {
        return pages.map(function (page) {
            return page && page.title !== undefined ? String(page.title) : ""
        })
    }

    function runSave() {
        saveError = ""
        if (typeof saveGuard === "function") {
            const allowed = saveGuard()
            if (allowed === false) {
                saveError = qsTr("Please correct the highlighted settings.")
                saveRejected(saveError)
                return false
            }
        }
        for (let i = 0; i < saveHandlers.length; ++i) {
            if (typeof saveHandlers[i] !== "function")
                continue
            const result = saveHandlers[i]()
            if (result === false) {
                saveError = qsTr("Some settings could not be saved. Please try again.")
                saveRejected(saveError)
                return false
            }
        }
        return true
    }

    function saveNow() {
        if (!runSave())
            return false
        settingsSaved()
        accept()
        return true
    }

    function cancel() {
        if (saveOnReject && !runSave())
            return false
        reject()
        return true
    }

    contentItem: ColumnLayout {
        Keys.onEscapePressed: function(event) {
            event.accepted = true
            control.cancel()
        }
        spacing: Theme.space8

        TabBar {
            Layout.fillWidth: true
            tabs: control.titles()
            currentIndex: control.currentIndex
            onCurrentIndexChanged: control.currentIndex = currentIndex
            visible: control.pages.length > 1
        }

        StackLayout {
            id: pagesLayout
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: control.currentIndex

            Repeater {
                model: control.pages
                delegate: Loader {
                    required property var modelData
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    sourceComponent: modelData ? modelData.content : null
                }
            }
        }

        Label {
            Layout.fillWidth: true
            visible: control.saveError.length > 0
            text: control.saveError
            color: Theme.dangerHover
            wrapMode: Text.Wrap
        }
    }

    footer: RowLayout {
        spacing: Theme.space8

        Item { Layout.fillWidth: true }

        Button {
            text: control.cancelText
            compact: true
            variant: "flat"
            onClicked: control.cancel()
        }

        Button {
            text: control.saveText
            compact: true
            variant: "success"
            onClicked: control.saveNow()
        }
    }

    Component.onCompleted: {
        if (currentIndex < 0 || currentIndex >= pages.length)
            currentIndex = 0
    }
}
