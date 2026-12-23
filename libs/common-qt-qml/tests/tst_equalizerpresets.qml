import QtQuick
import QtTest
import CommonUi
import Watchers.Native 1.0 as Native

// The C++ EqualizerPresets contract: the shipped list, validation, replacement
// and shadowing, and the persisted JSON shape. Each test writes its own file so
// the cases stay independent.
TestCase {
    id: testCase
    name: "EqualizerPresets"

    EqualizerPresets {
        id: presets
    }

    Native.NativeJsonStore {
        id: store
    }

    function pathFor(name) {
        return "/tmp/commonui-equalizer-presets-" + Date.now() + "-" + name
                + "/equalizer_presets.json"
    }

    function test_builtInsMatchTheCppList() {
        const builtIns = presets.builtIn()
        compare(builtIns.length, 17)
        compare(builtIns[0].name, "Default")
        compare(builtIns[0].gains.join(","), "0,0,0,0,0,0,0,0,0,0")
        compare(builtIns[12].name, "Rock")
        compare(builtIns[12].gains.join(","), "6,5,3,-1,-2,2,5,6,6,6")
        compare(builtIns[16].name, "Techno rock")
        compare(builtIns[16].gains.join(","), "5,4,0,-2,-2,0,3,5,4,5")
    }

    function test_malformedPresetsAreRejected() {
        presets.configFilePath = pathFor("malformed")
        verify(!presets.save({ name: "", gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
        verify(!presets.save({ name: "   ", gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
        verify(!presets.save({ name: "default", gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
        verify(!presets.save({ name: "Short", gains: [0, 0, 0] }))
        verify(!presets.save({ name: "NotFinite", gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, NaN] }))
        verify(!presets.save({ name: "BadPreamp", preampDb: NaN,
                                gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
        compare(presets.custom().length, 0)
    }

    function test_presetNumbersMustMatchTheTypedCppContract() {
        const gains = [0, 0, 0, 0, 0, 0, 0, 0, 0, 0]
        verify(!presets.save({ name: "NumericStrings", preampDb: "1", gains: gains }))
        verify(!presets.save({ name: "NumericGainStrings",
                               gains: ["1", 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
        presets.configFilePath = pathFor("typed")
        const written = store.writeObjectResult(presets.configFilePath, {
            presets: [
                { name: "StoredStringGain", preamp: 0,
                  gains: ["1", 0, 0, 0, 0, 0, 0, 0, 0, 0] },
                { name: "StoredStringPreamp", preamp: "1", gains: gains }
            ]
        })
        verify(written.ok)
        const stored = presets.custom()
        compare(stored.length, 1)
        compare(stored[0].name, "StoredStringPreamp")
        compare(stored[0].preampDb, 0)
    }

    function test_writeFailureIsReported() {
        presets.configFilePath = "/dev/null/equalizer_presets.json"
        verify(!presets.save({ name: "CannotWrite", gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] }))
    }

    function test_saveReplacesAndShadowsByName() {
        presets.configFilePath = pathFor("save")
        verify(presets.save({ name: "  My Bass  ", preampDb: -1,
                              gains: [6, 4, 2, 0, 0, 0, 0, 0, 0, 0] }))
        let saved = presets.custom()
        compare(saved.length, 1)
        compare(saved[0].name, "My Bass")
        compare(saved[0].preampDb, -1)
        compare(saved[0].gains[0], 6)
        verify(presets.contains("my bass"))

        // The same name in another case replaces instead of appending.
        verify(presets.save({ name: "my bass", gains: [1, 1, 1, 1, 1, 1, 1, 1, 1, 1] }))
        saved = presets.custom()
        compare(saved.length, 1)
        compare(saved[0].gains[0], 1)

        // A custom "Rock" shadows the built-in of the same name.
        verify(presets.save({ name: "Rock", gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 9] }))
        // 17 built-ins minus the shadowed Rock, plus My Bass and the custom Rock.
        const all = presets.all()
        compare(all.length, 18)
        const rocks = all.filter(preset => preset.name === "Rock")
        compare(rocks.length, 1)
        compare(rocks[0].gains[9], 9)
        verify(presets.contains("ROCK"))
    }

    function test_malformedStoredEntriesAreSkipped() {
        const path = pathFor("stored")
        presets.configFilePath = path
        const written = store.writeObjectResult(path, {
            presets: [
                { name: "Good", preamp: -2, gains: [1, 2, 3, 4, 5, 6, 7, 8, 9, 10] },
                { name: "", preamp: 0, gains: [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] },
                { name: "Short", preamp: 0, gains: [0, 0] },
                { name: "Text", preamp: 0, gains: ["a", 0, 0, 0, 0, 0, 0, 0, 0, 0] }
            ]
        })
        verify(written.ok)

        const custom = presets.custom()
        compare(custom.length, 1)
        compare(custom[0].name, "Good")
        compare(custom[0].preampDb, -2)
        compare(custom[0].gains.join(","), "1,2,3,4,5,6,7,8,9,10")
        // The built-ins are still all present next to the one custom preset.
        compare(presets.all().length, 18)
    }

    function test_exportDirRemembersTheChosenFolder() {
        // A unique app id keeps the cache state from a previous run out of this one.
        presets.appId = "commonui-equalizer-presets-test-" + Date.now()
        compare(presets.exportDir("/fallback"), "/fallback")
        verify(presets.setExportDir("/tmp/exports"))
        compare(presets.exportDir("/fallback"), "/tmp/exports")
        verify(presets.exportStatePath().endsWith("_download.json"))
    }
}
