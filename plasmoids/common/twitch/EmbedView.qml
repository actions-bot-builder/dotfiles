import QtQuick
import QtWebEngine

import "TwitchUtils.js" as Utils

// Internal video-only Twitch player page. PlayerWindow enforces the minimum
// 400x300 embed size and unloads this view when closed so playback stops.
WebEngineView {
    id: root

    property string login: ""
    property bool autoplay: true
    property bool muted: false

    readonly property string embedUrl: Utils.twitchEmbedUrl(root.login,
        root.muted ? { autoplay: root.autoplay, muted: true }
                   : { autoplay: root.autoplay })
    readonly property string embedHtml: Utils.twitchEmbedHtml(root.embedUrl)

    objectName: "twitchEmbedView"
    backgroundColor: "#000000"

    function loadEmbed() {
        if (root.embedUrl.length === 0) {
            root.url = "about:blank"
            return
        }
        root.loadHtml(root.embedHtml, Utils.TWITCH_EMBED_BASE_URL)
    }

    onEmbedUrlChanged: loadEmbed()
    Component.onCompleted: loadEmbed()
}
