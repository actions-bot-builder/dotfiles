pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// A Menu whose checkable leaves remain open after toggling, matching
// CommonUi::PersistentMenu for multi-toggle actions such as column visibility.
QQC.Menu {
    id: control

    property bool persistentCheckableEntries: true

    Component {
        id: itemComponent

        QQC.MenuItem {
            property var actionHandler
            property var menuOwner
            property string iconName: ""
            property bool keepOpenAfterTrigger: false
            property bool wasVisibleWhenPressed: false

            icon.name: iconName

            onDownChanged: {
                if (down)
                    wasVisibleWhenPressed = menuOwner.visible
            }

            onTriggered: {
                if (typeof actionHandler === "function") {
                    if (checkable)
                        actionHandler(checked)
                    else
                        actionHandler()
                }

                if (keepOpenAfterTrigger && wasVisibleWhenPressed)
                    Qt.callLater(() => menuOwner.open())
                else if (!keepOpenAfterTrigger)
                    menuOwner.close()
            }
        }
    }

    Component {
        id: separatorComponent
        QQC.MenuSeparator {}
    }

    function createEntry(properties) {
        const item = itemComponent.createObject(control.contentItem, properties)
        if (!item)
            return null
        control.addItem(item)
        return item
    }

    function addCheckableAction(text, checked, handler, shortcut, iconName) {
        const properties = {
            "text": String(text || ""),
            "checkable": true,
            "checked": !!checked,
            "iconName": String(iconName || ""),
            "actionHandler": handler,
            "menuOwner": control,
            "keepOpenAfterTrigger": control.persistentCheckableEntries
        }
        if (shortcut)
            properties["shortcut"] = shortcut
        return createEntry(properties)
    }

    function addAction(text, handler, shortcut, enabled, iconName) {
        const properties = {
            "text": String(text || ""),
            "enabled": enabled !== false,
            "iconName": String(iconName || ""),
            "actionHandler": handler,
            "menuOwner": control
        }
        if (shortcut)
            properties["shortcut"] = shortcut
        return createEntry(properties)
    }

    function addSeparator() {
        const separator = separatorComponent.createObject(control.contentItem)
        if (separator)
            control.addItem(separator)
        return control
    }

    function isEmpty() {
        return count === 0
    }
}
