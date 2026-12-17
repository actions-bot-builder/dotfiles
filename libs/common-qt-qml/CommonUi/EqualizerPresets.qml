import QtQuick
import Watchers.Native 1.0 as Native

// QML counterpart of CommonUi::EqualizerPresets: the built-in presets plus the
// user's `equalizer_presets.json`, validated the same way. `configFilePath` is
// injectable so a host (or a test) can point the store at its own file.
QtObject {
    id: control

    property string appId: defaultAppId()
    property string configFilePath: store.configPath(appId, "equalizer_presets.json")
    // QtObject has no default property, so the store is a typed property.
    property Native.NativeJsonStore store: Native.NativeJsonStore {}

    function defaultAppId() {
        const name = String(Qt.application.name || "").trim()
        return name.length > 0 ? name : "commonui"
    }

    function normalizedName(name) {
        return ModelUtils.caseFold(String(name === undefined || name === null ? "" : name).trim())
    }

    // The presets every install ships, in menu order. "Default" is the flat one.
    function builtIn() {
        return [
            { name: "Default", preampDb: 0, gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] },
            { name: "Classic", preampDb: 0, gains: [0, 0, 0, 0, 0, 0, -2, -2, -2, -4] },
            { name: "Dance", preampDb: 0, gains: [5, 7, 6, 0, 0, -5, -5, 0, 5, 5] },
            { name: "Club", preampDb: 0, gains: [0, 0, 8, 5, 5, 5, 3, 0, 0, 0] },
            { name: "Full bass", preampDb: 0, gains: [10, 10, 10, 6, 4, 0, -2, -4, -6, -8] },
            { name: "Full bass treble", preampDb: 0, gains: [6, 6, 6, 3, 0, -3, -3, 0, 4, 6] },
            { name: "Full treble", preampDb: 0, gains: [-8, -7, -6, -3, 0, 3, 6, 8, 9, 10] },
            { name: "Laptop speakers", preampDb: 0, gains: [4, 4, 4, 2, 0, -2, -2, -1, 2, 4] },
            { name: "Large hall", preampDb: 0, gains: [6, 6, 4, 2, -2, -2, -2, 2, 4, 4] },
            { name: "Live", preampDb: 0, gains: [-2, 0, 2, 3, 3, 3, 2, 1, 1, 1] },
            { name: "Party Pop", preampDb: 0, gains: [4, 5, 5, 3, 0, -2, -2, -1, 2, 3] },
            { name: "Reggae", preampDb: 0, gains: [0, 0, 4, 4, 0, 0, -4, -4, 0, 0] },
            { name: "Rock", preampDb: 0, gains: [6, 5, 3, -1, -2, 2, 5, 6, 6, 6] },
            { name: "Ska", preampDb: 0, gains: [-3, -4, -4, -2, 2, 3, 5, 5, 5, 3] },
            { name: "Soft", preampDb: 0, gains: [2, 1, 0, -1, 0, 2, 4, 5, 5, 5] },
            { name: "Soft rock", preampDb: 0, gains: [2, 2, 1, 0, -1, 0, 3, 4, 4, 4] },
            { name: "Techno rock", preampDb: 0, gains: [5, 4, 0, -2, -2, 0, 3, 5, 4, 5] }
        ]
    }

    // One stored preset, or null when it is malformed.
    function readPreset(object) {
        if (!object || typeof object !== "object")
            return null
        const name = String(object.name === undefined ? "" : object.name).trim()
        const preampDb = typeof object.preamp === "number" ? object.preamp : 0
        const gains = []
        const source = object.gains || []
        for (let i = 0; i < source.length; ++i) {
            const value = source[i]
            if (typeof value !== "number" || !isFinite(value))
                return null
            gains.push(value)
        }
        if (name.length === 0 || gains.length !== AudioEffects.bands.length || !isFinite(preampDb))
            return null
        return { name: name, preampDb: preampDb, gains: gains }
    }

    // Presets saved by the user, in save order. Malformed entries are skipped.
    function custom() {
        const root = store.readObject(configFilePath)
        const presets = []
        const entries = root && root.presets ? root.presets : []
        for (let i = 0; i < entries.length; ++i) {
            const preset = readPreset(entries[i])
            if (preset)
                presets.push(preset)
        }
        return presets
    }

    // Built-ins followed by the user's presets; a custom preset shadows a
    // built-in of the same name.
    function all() {
        const customs = custom()
        const presets = []
        const builtIns = builtIn()
        for (let i = 0; i < builtIns.length; ++i) {
            let shadowed = false
            for (let j = 0; j < customs.length; ++j) {
                if (normalizedName(customs[j].name) === normalizedName(builtIns[i].name)) {
                    shadowed = true
                    break
                }
            }
            if (!shadowed)
                presets.push(builtIns[i])
        }
        for (let i = 0; i < customs.length; ++i)
            presets.push(customs[i])
        return presets
    }

    function contains(name) {
        const wanted = normalizedName(name)
        if (wanted.length === 0)
            return false
        const presets = all()
        for (let i = 0; i < presets.length; ++i) {
            if (normalizedName(presets[i].name) === wanted)
                return true
        }
        return false
    }

    // Stores `preset` under its name, replacing a custom preset of that name.
    // False when the preset is malformed or the file cannot be written.
    function save(preset) {
        if (!preset)
            return false
        const name = String(preset.name === undefined ? "" : preset.name).trim()
        const preampDb = preset.preampDb === undefined ? 0 : preset.preampDb
        const source = preset.gains || []
        if (name.length === 0 || normalizedName(name) === "default"
                || typeof preampDb !== "number"
                || source.length !== AudioEffects.bands.length || !isFinite(preampDb))
            return false
        const gains = []
        for (let i = 0; i < source.length; ++i) {
            const value = source[i]
            if (typeof value !== "number" || !isFinite(value))
                return false
            gains.push(value)
        }

        const presets = custom()
        let replaced = false
        for (let i = 0; i < presets.length; ++i) {
            if (normalizedName(presets[i].name) === normalizedName(name)) {
                presets[i] = { name: name, preampDb: preampDb, gains: gains }
                replaced = true
                break
            }
        }
        if (!replaced)
            presets.push({ name: name, preampDb: preampDb, gains: gains })

        const entries = []
        for (let i = 0; i < presets.length; ++i) {
            entries.push({ name: presets[i].name, preamp: presets[i].preampDb,
                           gains: presets[i].gains })
        }
        const result = store.writeObjectResult(configFilePath, { presets: entries })
        return !!(result && result.ok)
    }

    // The cache file behind exportDir(), for diagnostics and tests.
    function exportStatePath() {
        return store.cacheDir(appId) + "/" + store.hostName() + "_download.json"
    }

    // Folder the last download was saved to. The C++ default is the Music
    // location; a QML host passes its own fallback because Qt Quick has no
    // StandardPaths equivalent.
    function exportDir(fallbackDir) {
        const stored = String(store.readObject(exportStatePath()).export_dir || "")
        return stored.length > 0 ? stored : String(fallbackDir || "")
    }

    function setExportDir(dir) {
        if (!dir)
            return false
        const result = store.writeObjectResult(exportStatePath(), { export_dir: String(dir) })
        return !!(result && result.ok)
    }
}
