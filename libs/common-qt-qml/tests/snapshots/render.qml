import QtQuick
import QtQuick.Controls as QQC
import CommonUi

// Renders one fixture at 1:1 and writes it to a file. `tests/snapshot_test.py`
// owns the comparison; this file only produces the pixels.
//
// The native renderer registers the bundled font with Qt before it creates the
// QML engine, then supplies these context properties for each fixture.
QQC.ApplicationWindow {
    id: window

    property string fixturePath: snapshotFixturePath
    property int fixtureWidth: snapshotFixtureWidth
    property int fixtureHeight: snapshotFixtureHeight
    property string target: snapshotTarget
    readonly property bool snapshotFontValid: Theme.fontFamily === "Atkinson Hyperlegible Next"

    width: fixtureWidth
    height: fixtureHeight
    visible: true
    color: Theme.window

    Component.onCompleted: {
        if (!snapshotFontValid) {
            console.error("snapshot font unavailable to Theme:", Theme.fontFamily)
            Qt.callLater(function () { Qt.exit(3) })
        }
    }

    // The gallery runs on the shared font; pin it here too so the render does
    // not depend on the desktop's default font.
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize

    Loader {
        id: loader

        anchors.fill: parent
        source: window.snapshotFontValid && window.fixturePath.length > 0
                ? "file://" + window.fixturePath : ""
        // Begin the settle delay only after the fixture's asynchronous load.
        onStatusChanged: {
            if (status === Loader.Ready)
                captureTimer.start()
            else if (status === Loader.Error)
                Qt.exit(2)
        }
    }

    Timer {
        id: captureTimer
        interval: 600
        running: false

        onTriggered: {
            loader.grabToImage(function (result) {
                const saved = result.saveToFile(window.target)
                console.log("saved:", saved, window.target)
                Qt.exit(saved ? 0 : 1)
            })
        }
    }
}
