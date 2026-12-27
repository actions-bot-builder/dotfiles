import QtQuick
import QtQuick.Dialogs
import Watchers.Native 1.0 as NativeBridge

Item {
    id: control

    property alias path: field.text
    property alias placeholderText: field.placeholderText
    property alias textField: field
    property string pickerMode: "directory" // directory | file
    property string validationKind: pickerMode === "directory" ? "directory" : "file"
    property string nameFilters: ""
    property string browseDialogTitle: ""
    property string fallbackDirectory: ""
    property string browseText: qsTr("Browse…")
    property bool validationEnabled: true
    property bool compact: false

    readonly property var validationResult: path.length > 0
        ? NativeBridge.NativeShell.validatePath(path, validationKind)
        : ({ inputPath: "", expandedPath: "", exists: false, isFile: false,
             isDirectory: false, valid: false, error: "" })
    readonly property bool valid: validationResult.valid
    readonly property string validationError: validationResult.error || ""

    signal accepted(string path)
    signal editingFinished(string path)
    signal browseRequested()

    implicitWidth: 320
    implicitHeight: field.implicitHeight

    function pathToUrl(pathValue) {
        const pathText = String(pathValue || "")
        if (pathText.length === 0)
            return ""
        if (pathText.startsWith("file://"))
            return pathText
        const absolute = pathText.startsWith("/") ? pathText : "/" + pathText
        return "file://" + absolute.split("/").map((part, index) => index === 0 ? "" : encodeURIComponent(part)).join("/")
    }

    function urlToPath(value) {
        let valueText = String(value || "")
        if (!valueText.startsWith("file://"))
            return valueText
        valueText = valueText.slice("file://".length)
        try {
            return decodeURIComponent(valueText)
        } catch (error) {
            return valueText
        }
    }

    function initialDirectory() {
        const expanded = validationResult.expandedPath || path
        if (validationResult.isDirectory)
            return expanded
        const separator = expanded.lastIndexOf("/")
        const parentPath = separator > 0 ? expanded.slice(0, separator) : ""
        if (parentPath.length > 0
                && NativeBridge.NativeShell.validatePath(parentPath, "directory").valid)
            return parentPath
        if (fallbackDirectory.length > 0
                && NativeBridge.NativeShell.validatePath(fallbackDirectory, "directory").valid)
            return fallbackDirectory
        return ""
    }

    Row {
        id: row

        anchors.fill: parent
        spacing: Tokens.space4

        TextField {
            id: field
            objectName: "pathInputField"

            width: Math.max(0, row.width - browseButton.implicitWidth - status.width - 2 * row.spacing)
            height: parent.height
            compact: control.compact
            placeholderText: control.pickerMode === "directory" ? qsTr("Folder path") : qsTr("File path")
            validation: control.validationEnabled && control.path.length > 0
                ? (control.valid ? "valid" : "error") : "none"
            Accessible.name: control.pickerMode === "directory" ? qsTr("Folder path") : qsTr("File path")

            onAccepted: control.accepted(text)
            onEditingFinished: control.editingFinished(text)
        }

        Text {
            renderType: Text.NativeRendering
            id: status

            width: visible ? Tokens.buttonIconSize : 0
            height: field.height
            visible: control.validationEnabled && control.path.length > 0
            text: control.valid ? "✓" : "!"
            color: control.valid ? Theme.successHover : Theme.dangerHover
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            font.weight: Font.DemiBold
            horizontalAlignment: Text.AlignHCenter
            verticalAlignment: Text.AlignVCenter
            Accessible.role: Accessible.Indicator
            Accessible.name: control.valid ? qsTr("Path exists") : control.validationError
        }

        Button {
            id: browseButton
            objectName: "pathInputBrowseButton"

            height: field.height
            compact: control.compact
            text: control.browseText
            icon.name: "folder-open"
            Accessible.name: control.pickerMode === "directory" ? qsTr("Browse for folder") : qsTr("Browse for file")
            onClicked: {
                control.browseRequested()
                const directoryUrl = control.pathToUrl(control.initialDirectory())
                if (control.pickerMode === "directory") {
                    folderDialog.currentFolder = directoryUrl || folderDialog.currentFolder
                    folderDialog.open()
                } else {
                    fileDialog.currentFolder = directoryUrl || fileDialog.currentFolder
                    fileDialog.open()
                }
            }
        }
    }

    PathCompleter {
        target: field
    }

    FolderDialog {
        id: folderDialog

        title: control.browseDialogTitle.length > 0 ? control.browseDialogTitle : qsTr("Choose a folder")
        onAccepted: control.path = control.urlToPath(selectedFolder)
    }

    FileDialog {
        id: fileDialog

        title: control.browseDialogTitle.length > 0 ? control.browseDialogTitle : qsTr("Choose a file")
        fileMode: FileDialog.OpenFile
        nameFilters: control.nameFilters.length > 0 ? control.nameFilters.split(";;") : []
        onAccepted: control.path = control.urlToPath(selectedFile)
    }
}
