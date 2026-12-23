pragma Singleton

import QtQuick

// The Rust singleton the galleries call, stubbed for snapshot rendering: the
// pages only write status text through it, and no Rust object exists inside the
// `qml` runtime the snapshots use.
QtObject {
    property string statusText: ""
    property bool statusIsError: false

    function announce(message) {
        statusText = message
        statusIsError = false
    }

    function reportError(message) {
        statusText = message
        statusIsError = true
    }
}
