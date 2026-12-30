import QtQuick
import QtTest

import "../TwitchUtils.js" as Utils

TestCase {
    name: "TwitchPlasmoidUtils"

    function test_twitchUrlOnlyBuildsForALogin() {
        compare(Utils.twitchUrl("some_streamer"), "https://www.twitch.tv/some_streamer")
        compare(Utils.twitchUrl("  "), "")
        compare(Utils.twitchUrl(null), "")
    }

    function test_twitchEmbedUrlsUseRequiredParentAndDocsEndpoints() {
        compare(Utils.TWITCH_EMBED_MIN_WIDTH, 400)
        compare(Utils.TWITCH_EMBED_MIN_HEIGHT, 300)
        compare(Utils.twitchEmbedUrl("some_streamer"),
                "https://player.twitch.tv/?channel=some_streamer&parent=localhost")
        compare(Utils.twitchEmbedUrl("  "), "")
        compare(Utils.twitchEmbedUrl(null), "")
        compare(Utils.twitchEmbedUrl("a b"),
                "https://player.twitch.tv/?channel=a%20b&parent=localhost")
        compare(Utils.twitchEmbedUrl("some_streamer", {
            autoplay: true, muted: true, time: "1h2m3s", parent: "example.test"
        }), "https://player.twitch.tv/?channel=some_streamer&parent=example.test"
            + "&autoplay=true&muted=true&time=1h2m3s")
        compare(Utils.twitchEmbedUrl("some_streamer", { autoplay: false }),
                "https://player.twitch.tv/?channel=some_streamer&parent=localhost&autoplay=false")
        compare(Utils.twitchEmbedUrl("some_streamer", { parent: "  " }),
                "https://player.twitch.tv/?channel=some_streamer&parent=localhost")
    }

    function test_twitchVideoAndClipEmbedUrlsFollowTheDocs() {
        compare(Utils.twitchVideoEmbedUrl("40464143"),
                "https://player.twitch.tv/?video=v40464143&parent=localhost")
        compare(Utils.twitchVideoEmbedUrl("v40464143"),
                "https://player.twitch.tv/?video=v40464143&parent=localhost")
        compare(Utils.twitchVideoEmbedUrl("40464143", { autoplay: false, time: "0h1m0s" }),
                "https://player.twitch.tv/?video=v40464143&parent=localhost&autoplay=false&time=0h1m0s")
        compare(Utils.twitchVideoEmbedUrl(""), "")
        compare(Utils.twitchVideoEmbedUrl("not-a-video"), "")
        compare(Utils.twitchClipEmbedUrl("IncredulousAbstemiousFennelImGlitch"),
                "https://clips.twitch.tv/embed?clip=IncredulousAbstemiousFennelImGlitch&parent=localhost")
        compare(Utils.twitchClipEmbedUrl("slug", { parent: "example.test", autoplay: true }),
                "https://clips.twitch.tv/embed?clip=slug&parent=example.test&autoplay=true")
        compare(Utils.twitchClipEmbedUrl("  "), "")
    }

    function test_twitchEmbedHtmlEscapesUrlAndFillsThePlayerWindow() {
        const url = Utils.twitchEmbedUrl("some_streamer", { autoplay: true })
        const html = Utils.twitchEmbedHtml(url)
        compare(Utils.twitchEmbedHtml(""), "")
        verify(html.indexOf('<iframe src="https://player.twitch.tv/?channel=some_streamer'
                + '&amp;parent=localhost&amp;autoplay=true"') >= 0)
        verify(html.indexOf('width="100%"') >= 0)
        verify(html.indexOf('height="100%"') >= 0)
        verify(html.indexOf("allowfullscreen") >= 0)
        verify(html.indexOf("min-width:400px") >= 0)
        verify(html.indexOf("min-height:300px") >= 0)
        // The player page contains only the video iframe, never Twitch chat.
        compare((html.match(/<iframe/g) || []).length, 1)
        verify(html.toLowerCase().indexOf("chat") < 0)
        compare(Utils.TWITCH_EMBED_BASE_URL, "https://localhost/")
        compare(Utils.TWITCH_EMBED_PARENT, "localhost")
        // A malformed URL cannot break out of the iframe attributes.
        const escaped = Utils.twitchEmbedHtml(
            'https://player.twitch.tv/?channel=x&parent=localhost"><script>')
        verify(escaped.indexOf("<script>") < 0)
        verify(escaped.indexOf("&quot;&gt;&lt;script&gt;") >= 0)
    }
}
