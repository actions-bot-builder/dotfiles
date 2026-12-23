pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import CommonUi
import Watchers.Native 1.0 as Native

// Small per-application UI settings dialog. It mirrors UiSettingsDialog's
// save-on-accept policy: editing the percentage is local until Save is chosen;
// cancel, Escape, and window rejection never touch the stored value.
SettingsDialog {
    id: control

    property string appName: ""
    property string dialogTitle: qsTr("Interface")
    property int uiScalePercent: 75
    property var loadPercentProvider: null // (appName) -> integer percentage
    property var savePercentProvider: null // (appName, percent) -> bool
    property string storageError: ""

    readonly property var scaleSelector: _scaleSelector
    property var _scaleSelector: null
    property bool _initialized: false

    heading: dialogTitle
    saveText: qsTr("Save")
    cancelText: qsTr("Cancel")
    saveOnReject: false
    width: 460
    height: 300
    pages: [{ title: qsTr("UI"), content: uiSettingsPage }]
    saveHandlers: [function() { return control.saveCurrentPercent() }]

    function clampPercent(value) {
        const numeric = Number(value)
        if (!isFinite(numeric))
            return 100
        return Math.max(75, Math.min(300, Math.round(numeric)))
    }

    function setUiScalePercent(value) {
        uiScalePercent = clampPercent(value)
        if (_scaleSelector && _scaleSelector.percent !== uiScalePercent)
            _scaleSelector.setPercent(uiScalePercent)
        return uiScalePercent
    }

    function attachScaleSelector(selector) {
        _scaleSelector = selector
        if (_scaleSelector)
            _scaleSelector.setPercent(uiScalePercent)
    }

    function loadCurrentPercent() {
        if (appName.trim().length === 0) {
            storageError = qsTr("An application name is required to load UI settings.")
            uiScalePercent = 100
            return false
        }

        try {
            const loaded = typeof loadPercentProvider === "function"
                    ? loadPercentProvider(appName)
                    : Native.NativeSettings.loadUiScalePercent(appName)
            uiScalePercent = clampPercent(loaded)
            storageError = ""
            return true
        } catch (error) {
            storageError = String(error)
            uiScalePercent = 100
            return false
        }
    }

    function saveCurrentPercent() {
        if (appName.trim().length === 0) {
            storageError = qsTr("An application name is required to save UI settings.")
            return false
        }

        const value = clampPercent(uiScalePercent)
        try {
            const saved = typeof savePercentProvider === "function"
                    ? savePercentProvider(appName, value)
                    : Native.NativeSettings.saveUiScalePercent(appName, value)
            if (saved === false) {
                storageError = qsTr("Could not save UI scale settings.")
                return false
            }
            storageError = ""
            return true
        } catch (error) {
            storageError = String(error)
            return false
        }
    }

    onUiScalePercentChanged: {
        const bounded = clampPercent(uiScalePercent)
        if (bounded !== uiScalePercent) {
            uiScalePercent = bounded
            return
        }
        if (_scaleSelector && _scaleSelector.percent !== uiScalePercent)
            _scaleSelector.setPercent(uiScalePercent)
    }

    onAppNameChanged: {
        if (_initialized)
            loadCurrentPercent()
    }

    Component.onCompleted: {
        loadCurrentPercent()
        _initialized = true
    }

    Component {
        id: uiSettingsPage

        ColumnLayout {
            spacing: Theme.space8

            FormField {
                Layout.fillWidth: true
                label: qsTr("UI Scale:")
                hint: qsTr("Applies the next time the application starts.")

                Loader {
                    id: scaleSelectorLoader
                    objectName: "uiScaleSelectorLoader"
                    anchors.left: parent.left
                    anchors.right: parent.right
                    source: Qt.resolvedUrl("UiScaleSelector.qml")
                    onLoaded: control.attachScaleSelector(item)
                }

                Connections {
                    target: scaleSelectorLoader.item
                    enabled: scaleSelectorLoader.status === Loader.Ready
                    function onPercentSelected(percent) {
                        control.setUiScalePercent(percent)
                    }
                }
            }

            Item { Layout.fillHeight: true }
        }
    }
}
