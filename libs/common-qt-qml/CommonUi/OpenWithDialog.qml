pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Watchers.Native 1.0 as Native

// Shared Quick counterpart to the QWidget Open With chooser. The native
// service discovers MIME-compatible desktop entries and launches the chosen
// desktop application; a host can replace either function for its own policy.
ChromeDialog {
    id: control

    property string filePath: ""
    property var applications: []
    property bool launchOnSelection: true
    property alias applicationsView: applicationList
    property var applicationProvider: function(path) {
        return Native.NativeShell.openWithApplications(path)
    }
    property var applicationLauncher: function(path, desktopId) {
        return Native.NativeShell.openWithApplication(path, desktopId)
    }

    readonly property var visibleApplications: {
        const query = searchField.text.trim().toLocaleLowerCase()
        if (query.length === 0)
            return applications
        return applications.filter(function(application) {
            return String(application.name || "").toLocaleLowerCase().includes(query)
                    || String(application.desktopId || "").toLocaleLowerCase().includes(query)
        })
    }

    signal applicationChosen(var application)
    signal launchFailed(string desktopId)
    signal cancelled()

    heading: qsTr("Open With")
    width: 460
    height: Math.min(520, contentColumn.implicitHeight + Tokens.windowTitlebarHeight
                     + Theme.space32)

    function openForPath(path) {
        filePath = String(path || "")
        searchField.text = ""
        const found = applicationProvider(filePath)
        applications = Array.isArray(found) ? found.slice(0) : []
        open()
        return true
    }

    function chooseApplication(desktopId) {
        const id = String(desktopId || "")
        const application = applications.find(function(entry) {
            return String(entry.desktopId || "") === id
        })
        if (!application)
            return false
        if (launchOnSelection && !applicationLauncher(filePath, id)) {
            launchFailed(id)
            return false
        }
        applicationChosen(application)
        accept()
        return true
    }

    onRejected: cancelled()

    contentItem: ColumnLayout {
        id: contentColumn
        spacing: Theme.space8

        Label {
            Layout.fillWidth: true
            text: control.filePath
            textStyle: "muted"
            elide: Text.ElideMiddle
            Accessible.name: qsTr("File to open: %1").arg(control.filePath)
        }

        TextField {
            id: searchField
            Layout.fillWidth: true
            placeholderText: qsTr("Filter applications…")
            clearButtonEnabled: true
            Accessible.name: qsTr("Filter applications")
        }

        ListView {
            id: applicationList
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(260, Math.max(72, contentHeight))
            clip: true
            model: control.visibleApplications
            boundsBehavior: Flickable.StopAtBounds
            ScrollBar.vertical: ScrollBar { }

            delegate: Button {
                id: applicationButton
                objectName: "openWithApplicationButton"
                required property var modelData
                width: applicationList.width
                height: Tokens.geometryControlHeightPx + Theme.space8
                text: String(modelData.name || modelData.desktopId || qsTr("Application"))
                icon.name: String(modelData.icon || "application-x-executable")
                compact: true
                variant: "flat"
                Accessible.name: text
                onClicked: control.chooseApplication(String(modelData.desktopId || ""))
            }
        }

        Label {
            Layout.fillWidth: true
            visible: control.visibleApplications.length === 0
            text: searchField.text.length > 0
                  ? qsTr("No matching applications")
                  : qsTr("No compatible applications found")
            textStyle: "muted"
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            Layout.preferredHeight: 48
        }
    }

    footer: RowLayout {
        Button {
            Layout.alignment: Qt.AlignRight
            text: qsTr("Cancel")
            compact: true
            variant: "flat"
            onClicked: control.reject()
        }
    }
}
