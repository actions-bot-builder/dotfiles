pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Window

import "TwitchUtils.js" as Utils

// Video-only Twitch playback window shared by Plasma widgets. Import this
// directory as a module, instantiate PlayerWindow, and call openStream(login).
// The WebEngine view loads lazily and unloads when the window closes so audio
// stops; only the embedded player fills the window.
Window {
    id: root

    property string login: ""
    property bool autoplay: true
    property bool muted: false

    readonly property string embedUrl: Utils.twitchEmbedUrl(root.login,
        root.muted ? { autoplay: root.autoplay, muted: true }
                   : { autoplay: root.autoplay })

    objectName: "twitchPlayerWindow"
    color: "#000000"
    visible: false
    width: 854
    height: 480
    minimumWidth: Utils.TWITCH_EMBED_MIN_WIDTH
    minimumHeight: Utils.TWITCH_EMBED_MIN_HEIGHT
    title: root.login.length > 0 ? qsTr("Twitch — %1").arg(root.login) : qsTr("Twitch")

    function openStream(login) {
        const next = String(login || "").trim()
        if (next.length === 0)
            return false
        root.login = next
        root.show()
        root.raise()
        root.requestActivate()
        return true
    }

    onClosing: root.login = ""

    Component {
        id: embedComponent

        EmbedView {
            login: root.login
            autoplay: root.autoplay
            muted: root.muted
        }
    }

    Loader {
        id: embedLoader
        objectName: "twitchEmbedLoader"
        anchors.fill: parent
        active: root.visible && root.login.length > 0
        sourceComponent: embedComponent

        onStatusChanged: {
            if (status === Loader.Error)
                console.warn("Twitch embed player could not be loaded")
        }
    }
}
