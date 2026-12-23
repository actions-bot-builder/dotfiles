pragma Singleton
import QtQuick

// InAppToast::postStacked() lives here rather than on Toast: a QML file is
// either a visual component or a singleton, and posting needs to be callable on
// the type itself (`ToastStack.post(root, ...)`), which instances cannot do.
//
// One stack per window: the first post creates it, later posts reuse it, and
// dismissing the last toast removes it again so the window is not left with an
// invisible overlay swallowing clicks.
QtObject {
    /// One entry per host window: { host, stack }. A QObject cannot grow a new
    /// property at runtime, so the singleton keeps the association here.
    property var stacks: []

    function entryFor(host) {
        for (let i = 0; i < stacks.length; ++i) {
            if (stacks[i].host === host)
                return stacks[i]
        }
        return null
    }

    /// Dismisses one toast and retires its stack with the last one. The count is
    /// kept here because Item.destroy() is deferred: the Column still lists the
    /// toast that is on its way out.
    function dismiss(toast) {
        const entry = entryFor(toast.stack ? toast.stack.parent : null)
        toast.destroy()
        if (!entry) {
            if (toast.stack)
                toast.stack.destroy()
            return
        }
        entry.count -= 1
        if (entry.count > 0)
            return
        const index = stacks.indexOf(entry)
        if (index >= 0)
            stacks.splice(index, 1)
        entry.stack.destroy()
    }

    function post(parent, title, message, severity, timeout) {
        let entry = entryFor(parent)
        if (!entry) {
            entry = { host: parent, stack: stackComponent.createObject(parent), count: 0 }
            stacks.push(entry)
        }
        const stack = entry.stack
        entry.count += 1
        const toast = toastComponent.createObject(stack.children[0], {
            title: title,
            message: message,
            severity: severity,
            timeout: timeout !== undefined ? timeout : Theme.contractToastDefaultDurationMs,
            stack: stack
        })
        stack.visible = true
        return toast
    }

    function postUndo(parent, title, message, undoAction, timeoutMs) {
        let entry = entryFor(parent)
        if (!entry) {
            entry = { host: parent, stack: stackComponent.createObject(parent), count: 0 }
            stacks.push(entry)
        }
        const stack = entry.stack
        entry.count += 1
        const toast = undoToastComponent.createObject(stack.children[0], {
            title: title,
            message: message || "",
            undoAction: undoAction,
            timeoutMs: timeoutMs !== undefined ? timeoutMs : Theme.contractToastDefaultDurationMs,
            stack: stack
        })
        stack.visible = true
        return toast
    }

    // Bottom right, newest at the bottom: the Column lays new toasts under the
    // existing ones and grows upward from the window edge.
    property Component stackComponent: Component {
        Item {
            anchors.right: parent.right
            anchors.bottom: parent.bottom
            anchors.margins: Theme.contractToastMarginPx
            width: Math.min(Theme.contractToastMaxWidthPx,
                            Math.max(1, parent.width - 2 * anchors.margins))
            height: toastColumn.height
            z: 1000

            Column {
                id: toastColumn
                x: 0
                y: 0
                width: parent.width
                spacing: Theme.contractToastStackSpacingPx
            }
        }
    }

    property Component toastComponent: Component {
        Toast {
            anchors.right: parent.right
            width: Math.min(implicitWidth, parent.width)
        }
    }

    property Component undoToastComponent: Component {
        UndoToast {
            anchors.right: parent.right
            width: Math.min(implicitWidth, parent.width)
        }
    }
}
