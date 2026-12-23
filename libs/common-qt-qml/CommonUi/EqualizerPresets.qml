import QtQuick
import Watchers.Native 1.0 as Native

// Persistence, validation and the built-in list live in CommonQt. This small
// object retains the QML property and method names used by existing panels.
QtObject {
    id: control

    property Native.NativeMediaUtilities mediaUtilities: Native.NativeMediaUtilities {}
    property string appId: defaultAppId()
    property string configFilePath: mediaUtilities.equalizerPresetConfigPath(appId)

    function defaultAppId() {
        const name = String(Qt.application.name || "").trim()
        return name.length > 0 ? name : mediaUtilities.defaultEqualizerPresetAppId()
    }
    function builtIn() { return mediaUtilities.equalizerPresetsBuiltIn() }
    function custom() { return mediaUtilities.equalizerPresetsCustomFromFile(configFilePath) }
    function all() { return mediaUtilities.equalizerPresetsAllFromFile(configFilePath) }
    function contains(name) {
        return mediaUtilities.equalizerPresetsContainsInFile(String(name || ""), configFilePath)
    }
    function save(preset) {
        return !!preset && mediaUtilities.equalizerPresetsSaveToFile(preset, configFilePath)
    }
    function exportStatePath() {
        return mediaUtilities.equalizerExportStatePath(appId)
    }
    function exportDir(fallbackDir) {
        return mediaUtilities.equalizerExportDir(appId, String(fallbackDir || ""))
    }
    function setExportDir(dir) {
        return mediaUtilities.setEqualizerExportDir(String(dir || ""), appId)
    }
}
