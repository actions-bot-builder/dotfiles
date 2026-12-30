import QtQuick
import QtTest

import ".." as Twitch
import "../TwitchUtils.js" as Utils

TestCase {
    id: testCase
    name: "TwitchPlayerWindow"
    when: windowShown

    Component {
        id: playerComponent
        Twitch.PlayerWindow {}
    }

    function test_windowMeetsEmbedMinimumSizeAndBuildsTheLiveUrl() {
        const player = createTemporaryObject(playerComponent, testCase, {
            login: "some_streamer"
        })
        verify(player !== null)
        verify(player.minimumWidth >= 400)
        verify(player.minimumHeight >= 300)
        verify(player.width >= 400)
        verify(player.height >= 300)
        compare(player.visible, false)
        compare(player.embedUrl,
                Utils.twitchEmbedUrl("some_streamer", { autoplay: true }))
        verify(player.embedUrl.indexOf("channel=some_streamer") > 0)
        verify(player.embedUrl.indexOf("parent=localhost") > 0)
        compare(player.title, "Twitch — some_streamer")
    }

    function test_openStreamRejectsBlankLogins() {
        const player = createTemporaryObject(playerComponent, testCase)
        verify(player !== null)
        compare(player.openStream("   "), false)
        compare(player.login, "")
        compare(player.visible, false)
    }

    function test_embedLoaderStaysInactiveUntilTheWindowIsShown() {
        const player = createTemporaryObject(playerComponent, testCase, {
            login: "some_streamer"
        })
        verify(player !== null)
        const loader = findChild(player, "twitchEmbedLoader")
        verify(loader !== null)
        compare(player.visible, false)
        compare(loader.active, false)
        compare(loader.status, Loader.Null)
    }
}
