import QtQuick
import Watchers.Native 1.0

QtObject {
    id: root

    property string source: ""
    property string runtimeDirectory: ""
    // Cache exports (such as disk-churn.json) live in the user's cache
    // directory rather than the private watchers runtime directory and have
    // no status heartbeat.
    property bool requireHeartbeat: true
    property bool allowSharedDirectory: false
    // QVariantList values from a C++ QVariantMap arrive in QML as list-like
    // wrappers, not JavaScript Arrays. The plasmoid consumers use Array.isArray
    // and array methods, so round-trip the already parsed JSON once at the
    // change boundary to expose ordinary JavaScript objects and arrays.
    readonly property var data: JSON.parse(JSON.stringify(backend.data))
    readonly property bool loaded: backend.loaded
    readonly property bool available: backend.available
    readonly property bool stale: backend.stale
    readonly property string error: actionError.length > 0 ? actionError : backend.error
    readonly property int generation: backend.generation
    readonly property double updatedAt: backend.updatedAt
    property bool manualBusy: false
    property string actionError: ""
    property string pendingToken: ""
    property string pendingMethod: ""
    property int serial: 0

    signal requestFinished(string method, bool success, string error)

    function request(method, argumentsList) {
        if (root.manualBusy)
            return ""
        root.actionError = ""
        root.manualBusy = true
        root.pendingMethod = method
        root.pendingToken = root.source + "-" + Date.now() + "-" + (++root.serial)
        backend.request(method, argumentsList || [], root.pendingToken)
        timeout.start()
        return root.pendingToken
    }

    function refresh() {
        backend.refresh()
    }

    function mount(device) {
        return request("MountDevice", [device])
    }

    function unmount(device) {
        return request("UnmountDevice", [device])
    }

    function subscribePss(consumerId) {
        // Keep a previous failure visible until this retry completes; consumers
        // use actionError to keep retrying while the watchers service starts.
        backend.request("SubscribePss", [consumerId], root.source + "-subscribe-" + consumerId)
    }

    function renewPss(consumerId) {
        backend.renewSubscription(consumerId)
    }

    function unsubscribePss(consumerId) {
        backend.unsubscribePss(consumerId)
    }

    function copyText(text) {
        backend.copyText(text)
    }

    property WatcherData backend: WatcherData {
        runtimeDirectory: root.runtimeDirectory
        requireHeartbeat: root.requireHeartbeat
        allowSharedDirectory: root.allowSharedDirectory
        source: root.source
    }

    property Timer timeout: Timer {
        interval: root.pendingMethod === "RefreshSmart" ? 90000
            : (root.pendingMethod === "MountDevice" || root.pendingMethod === "UnmountDevice" ? 30000 : 20000)
        repeat: false
        onTriggered: {
            if (!root.manualBusy)
                return
            const method = root.pendingMethod
            root.manualBusy = false
            root.pendingToken = ""
            root.pendingMethod = ""
            root.actionError = "Watcher request timed out"
            root.requestFinished(method, false, root.actionError)
        }
    }

    property Connections completion: Connections {
        target: root.backend
        function onRequestCompleted(token, success, error) {
            if (token.indexOf(root.source + "-subscribe-") === 0) {
                root.actionError = success ? "" : error
                return
            }
            if (token !== root.pendingToken)
                return
            root.timeout.stop()
            const method = root.pendingMethod
            root.manualBusy = false
            root.pendingToken = ""
            root.pendingMethod = ""
            root.actionError = success ? "" : error
            root.requestFinished(method, success, error)
        }
    }
}
