import QtQuick
import QtTest
import "../../../plasmoids/common/PlayerUtils.js" as PlayerUtils

TestCase {
    name: "MusicPlayerPlasmoidUtils"

    function test_formatTimeRoundsDownAndClamps() {
        compare(PlayerUtils.formatTime(0), "0:00")
        compare(PlayerUtils.formatTime(-500), "0:00")
        compare(PlayerUtils.formatTime(999), "0:00")
        compare(PlayerUtils.formatTime(1000), "0:01")
        compare(PlayerUtils.formatTime(61000), "1:01")
        compare(PlayerUtils.formatTime(600000), "10:00")
        compare(PlayerUtils.formatTime(3600000), "60:00")
        compare(PlayerUtils.formatTime(NaN), "0:00")
        compare(PlayerUtils.formatTime(Infinity), "0:00")
        compare(PlayerUtils.formatTime(undefined), "0:00")
    }

    function test_authorSearchQueryQuotesNames() {
        compare(PlayerUtils.authorSearchQuery("Miles Davis"), 'author:"Miles Davis"')
        compare(PlayerUtils.authorSearchQuery('Say "Hi"'), 'author:"Say \\"Hi\\""')
    }

    function test_artistNamesSplitsCreditsAndDeduplicates() {
        compare(PlayerUtils.artistNames("Miles Davis; John Coltrane"),
                ["Miles Davis", "John Coltrane"])
        compare(PlayerUtils.artistNames("A，B; a"), ["A", "B"])
        compare(PlayerUtils.artistNames(""), [])
    }

    function test_seekTargetClampsToTheTrack() {
        compare(PlayerUtils.seekTarget(1000, 10000, 800), 1800)
        compare(PlayerUtils.seekTarget(1000, 10000, -5000), 0)
        compare(PlayerUtils.seekTarget(9500, 10000, 800), 10000)
        compare(PlayerUtils.seekTarget(0, 0, 800), 0)
        compare(PlayerUtils.seekTarget(-100, 10000, 800), 700)
    }

    function test_artworkFallsBackOnlyWhenInactiveOrEmpty() {
        compare(PlayerUtils.artworkSource("file:///cover.png", true, "disc.svg"),
                "file:///cover.png")
        compare(PlayerUtils.artworkSource("file:///cover.png", false, "disc.svg"),
                "disc.svg")
        compare(PlayerUtils.artworkSource("", true, "disc.svg"), "disc.svg")
        compare(PlayerUtils.artworkSource(undefined, true, "disc.svg"), "disc.svg")
    }

    function test_currentTrackUsesRowThenPath() {
        compare(PlayerUtils.isCurrentTrack({ r: 3, p: "/a.flac" }, 3, "/other.flac"), true)
        compare(PlayerUtils.isCurrentTrack({ r: 1, p: "/a.flac" }, -1, "/a.flac"), true)
        compare(PlayerUtils.isCurrentTrack({ r: 1, p: "/a.flac" }, 2, "/b.flac"), false)
        compare(PlayerUtils.isCurrentTrack(null, 1, "/a.flac"), false)
    }

    function test_artistLinksNormalizesTruncatesAndSkipsUnopenableLinks() {
        const track = {
            l: [
                { n: "Example Artist", u: "https://open.spotify.com/artist/1", i: "file:///thumb.jpg" },
                { n: "No URL" },
                { n: "Second", u: "https://open.spotify.com/artist/2" },
                { n: "Third", u: "https://open.spotify.com/artist/3" },
                { n: "Fourth", u: "https://open.spotify.com/artist/4" }
            ]
        }
        const links = PlayerUtils.artistLinks(track)

        // A link with no URL cannot be opened, and the panel shows three.
        compare(links.length, 3)
        compare(links[0].n, "Example Artist")
        compare(links[0].i, "file:///thumb.jpg")
        compare(links[1].n, "Second")
        compare(links[2].u, "https://open.spotify.com/artist/3")
        compare(PlayerUtils.artistLinks(track, 1).length, 1)
        compare(PlayerUtils.artistLinks(null).length, 0)
        compare(PlayerUtils.artistLinks({ l: [] }).length, 0)
        compare(PlayerUtils.artistLinks({ l: "not a list" }).length, 0)
    }

    function test_trackCountLabelIsPluralized() {
        compare(PlayerUtils.trackCountLabel(0), "0 tracks")
        compare(PlayerUtils.trackCountLabel(1), "1 track")
        compare(PlayerUtils.trackCountLabel(12), "12 tracks")
    }

    function test_trackCountLabelClampsInvalidCounts() {
        compare(PlayerUtils.trackCountLabel(-1), "0 tracks")
        compare(PlayerUtils.trackCountLabel(NaN), "0 tracks")
        compare(PlayerUtils.trackCountLabel(Infinity), "0 tracks")
        compare(PlayerUtils.trackCountLabel(undefined), "0 tracks")
        compare(PlayerUtils.trackCountLabel(2.9), "2 tracks")
        compare(PlayerUtils.trackCountLabel("3"), "3 tracks")
    }
}
