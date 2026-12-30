import QtQuick
import QtTest

import "../contents/ui" as MyToolbox
import "../contents/ui/MytoolboxUtils.js" as Utils

TestCase {
    id: testCase
    name: "TwitchPlayerWindow"
    when: windowShown

    Component {
        id: playerComponent
        MyToolbox.TwitchPlayerWindow {}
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
}
