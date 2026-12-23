pragma ComponentBehavior: Bound

import QtQuick
import Watchers.Native 1.0 as Native

PersistentMenu {
    id: control

    signal openWithDialogRequested(string path)

    Component {
        id: submenuComponent
        PersistentMenu {}
    }

    readonly property bool empty: count === 0

    function addCopyText(text, label) {
        const value = String(text || "")
        if (value.length === 0)
            return null
        return addAction(label || qsTr("Copy"), () => Native.NativeClipboard.copyText(value),
                         "Ctrl+C", true, "edit-copy")
    }

    function addCopyPath(path, label) {
        const value = String(path || "")
        if (value.length === 0)
            return null
        return addAction(label || qsTr("Copy Full Path"), () => {
            if (typeof Native.NativeShell.copyFilePaths === "function")
                Native.NativeShell.copyFilePaths([value])
            else
                Native.NativeClipboard.copyText(value)
        }, "Ctrl+Alt+C", true, "edit-copy")
    }

    function addCopyUrl(url, label) {
        const value = String(url || "")
        if (value.length === 0)
            return null
        return addAction(label || qsTr("Copy URL"), () => Native.NativeClipboard.copyText(value),
                         "", true, "edit-copy")
    }

    function addRevealInFileManager(path, label) {
        const value = String(path || "")
        if (value.length === 0)
            return null
        return addAction(label || qsTr("Reveal in File Manager"),
                         () => Native.NativeShell.revealInFileManager(value), "Space", true,
                         "system-file-manager")
    }

    function addOpenInBrowser(url, label, preferredBrowser) {
        const value = String(url || "")
        if (value.length === 0)
            return null
        return addAction(label || qsTr("Open in Browser"),
                         () => Native.NativeShell.openUrlInBrowser(value,
                                                                   String(preferredBrowser || "")),
                         "", true, "internet-web-browser")
    }

    function addOpenWithDialog(path, label) {
        const value = String(path || "")
        if (value.length === 0)
            return null
        return addAction(label || qsTr("Open With…"), () => {
            if (!Native.NativeShell.openWithDialog(value))
                control.openWithDialogRequested(value)
        }, "", true, "document-open")
    }

    function addSubmenu(title, persistent) {
        const submenu = submenuComponent.createObject(control, {
            "title": String(title || ""),
            "persistentCheckableEntries": persistent !== false
        })
        if (!submenu)
            return null
        control.addMenu(submenu)
        return submenu
    }

    function exec(position) {
        if (position && parent && typeof parent.mapFromGlobal === "function") {
            const local = parent.mapFromGlobal(position)
            popup(local.x, local.y)
        } else if (position) {
            popup(position.x, position.y)
        } else {
            open()
        }
        return null
    }

    function addSeparator() {
        return control.addSeparator()
    }

    function takeMenu() {
        return control
    }
}
