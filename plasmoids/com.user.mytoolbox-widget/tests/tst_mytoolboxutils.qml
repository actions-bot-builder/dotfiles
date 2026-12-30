import QtQuick
import QtTest
import "../contents/ui/MytoolboxUtils.js" as Utils

TestCase {
    name: "MyToolboxPlasmoidUtils"

    function test_startupGraceKeepsTheFirstUnavailableTimestamp() {
        compare(Utils.updateUnavailableSince(false, 5000, 9000), 0)
        compare(Utils.updateUnavailableSince(true, 0, 9000), 9000)
        compare(Utils.updateUnavailableSince(true, 5000, 9000), 5000)
        compare(Utils.updateUnavailableSince(true, undefined, 9000), 9000)
        compare(Utils.isWaitingForDaemon(0, 9000), false)
        compare(Utils.isWaitingForDaemon(9000, 9000), true)
        compare(Utils.remainingStartupGraceMs(9000, 28999), 1)
        compare(Utils.isWaitingForDaemon(9000, 28999), true)
        // Exactly twenty seconds of unavailability ends the grace period.
        compare(Utils.remainingStartupGraceMs(9000, 29000), 0)
        compare(Utils.isWaitingForDaemon(9000, 29000), false)
        compare(Utils.isWaitingForDaemon(9000, 35000), false)
        // Clock skew must not extend the grace window indefinitely.
        compare(Utils.isWaitingForDaemon(9000, 8000), true)
        compare(Utils.isWaitingForDaemon(undefined, 9000), false)
    }

    function test_relativeTimestampBuckets() {
        const now = 1_800_000_000_000
        compare(Utils.relativeTimestamp(0, now), "")
        compare(Utils.relativeTimestamp(undefined, now), "")
        compare(Utils.relativeTimestamp(now - 1000, now), "Just now")
        compare(Utils.relativeTimestamp(now - 42000, now), "42s ago")
        compare(Utils.relativeTimestamp(now - 5 * 60000, now), "5m ago")
        compare(Utils.relativeTimestamp(now - 3 * 3600000, now), "3h ago")
        compare(Utils.relativeTimestamp(now - 2 * 86400000, now), "2d ago")
        // Clock skew must not produce a negative age.
        compare(Utils.relativeTimestamp(now + 60000, now), "Just now")
        // Invalid current timestamps must not leak NaN into the label.
        compare(Utils.relativeTimestamp(now - 5000, NaN), "")
        compare(Utils.relativeTimestamp(now - 5000, undefined), "")
        compare(Utils.relativeTimestamp(now - 5000, Infinity), "")
    }

    function test_parseTimestampKeepsOnlyMilliseconds() {
        compare(Utils.parseTimestampMs(""), 0)
        compare(Utils.parseTimestampMs("not a date"), 0)
        compare(Utils.parseTimestampMs("2026-12-08T10:00:00Z"), Date.UTC(2026, 11, 8, 10, 0, 0))
        // Go emits nanosecond fractions that Date.parse cannot handle.
        compare(Utils.parseTimestampMs("2026-12-08T10:00:00.123456789Z"),
                Date.UTC(2026, 11, 8, 10, 0, 0) + 123)
    }

    function test_parseRcloneDurationAcceptsCompoundValues() {
        compare(Utils.parseRcloneDurationMs("1h30m"), 90 * 60000)
        compare(Utils.parseRcloneDurationMs("7d"), 7 * 86400000)
        compare(Utils.parseRcloneDurationMs("2w"), 2 * 604800000)
        compare(Utils.parseRcloneDurationMs("500ms"), 500)
        compare(Utils.parseRcloneDurationMs(""), 0)
        // Bare numbers and trailing text are not durations rclone accepts.
        compare(Utils.parseRcloneDurationMs("7"), 0)
        compare(Utils.parseRcloneDurationMs("7d later"), 0)
        compare(Utils.parseRcloneDurationMs("1.5h"), 5400000)
        compare(Utils.parseRcloneDurationMs("-1h"), 0)
        // Numeric overflow must not become an infinite expiry.
        compare(Utils.parseRcloneDurationMs("999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999999h"), 0)
    }

    function _expectedDateTime(ms) {
        const date = new Date(ms)
        const pad = value => value < 10 ? "0" + value : String(value)
        return date.getFullYear() + "-" + pad(date.getMonth() + 1) + "-" + pad(date.getDate())
            + " " + pad(date.getHours()) + ":" + pad(date.getMinutes())
    }

    function test_linkExpiryResolvesTheLifetimeAgainstCreation() {
        const created = Date.UTC(2026, 11, 1, 12, 0, 0)
        const link = {
            created_at: new Date(created).toISOString(),
            expire: "7d",
            url: "https://example.invalid/file"
        }
        compare(Utils.linkExpiryMs(link), created + 7 * 86400000)
        compare(Utils.linkExpiryText(link, created), Utils.formatDateTime(created + 7 * 86400000))
        compare(Utils.linkExpiryText(link, created), _expectedDateTime(created + 7 * 86400000))
        compare(Utils.linkExpiryText(link, created + 30 * 86400000).indexOf("expired "), 0)
        // No expire field stays explicit rather than pretending it never ends.
        compare(Utils.linkExpiryText({ created_at: "2026-12-01T12:00:00Z" }, created), "no expiry")
        compare(Utils.linkExpiryText(null, created), "no expiry")
        compare(Utils.linkExpiryMs({ created_at: "not-a-date", expire: "7d" }), 0)
        compare(Utils.linkExpiryMs({ created_at: new Date(created).toISOString(), expire: "bogus" }), 0)
    }

    function test_linkUrlAndTargetPreferTheProviderUrl() {
        const link = {
            target: "pcloud:sync/file.pdf",
            remote_path: "file.pdf",
            url: " https://example.invalid/file "
        }
        compare(Utils.linkTarget(link), "pcloud:sync/file.pdf")
        compare(Utils.linkUrl(link), "https://example.invalid/file")
        compare(Utils.linkUrl({}), "")
        compare(Utils.linkUrl(null), "")
        compare(Utils.linkTarget({ url: "https://example.invalid/only-url" }),
                "https://example.invalid/only-url")
    }

    function test_fileStatusAcceptsLettersAndBytes() {
        compare(Utils.fileStatusCode("A"), "A")
        compare(Utils.fileStatusCode(65), "A")
        compare(Utils.fileStatusCode("D"), "D")
        compare(Utils.fileStatusCode(68), "D")
        compare(Utils.fileStatusCode("M"), "M")
        compare(Utils.fileStatusCode(77), "M")
        compare(Utils.fileStatusCode(undefined), "M")
        compare(Utils.fileGlyph(65), "+")
        compare(Utils.fileGlyph(68), "-")
        compare(Utils.fileGlyph(77), "~")
    }

    function test_remoteStatusLabelStripsThePathPrefix() {
        compare(Utils.remoteStatusLabel(null), "Idle")
        compare(Utils.remoteStatusLabel({}), "Idle")
        compare(Utils.remoteStatusLabel({ name: "sync", status: {} }), "Idle")
        compare(Utils.remoteStatusLabel({
            name: "sync",
            status: { path_name: "sync", display_text: "sync: Failing 1/5" }
        }), "Failing 1/5")
        compare(Utils.remoteStatusLabel({
            name: "sync",
            status: { path_name: "sync", display_text: "sync:" }
        }), "Idle")
    }

    function test_remoteStatusToneMarksFailingAndFailedLabels() {
        const remoteWith = function(text) {
            return {
                name: "sync",
                status: { path_name: "sync", display_text: "sync: " + text }
            }
        }
        compare(Utils.remoteStatusFailure(remoteWith("FAILED ❌")), "failed")
        compare(Utils.remoteStatusTone(remoteWith("FAILED ❌")), "danger")
        compare(Utils.remoteStatusFailure(remoteWith("Failed to sync")), "failed")
        compare(Utils.remoteStatusTone(remoteWith("Failed to sync")), "danger")
        compare(Utils.remoteStatusFailure(remoteWith("Failing (1/5) ⚠️")), "failing")
        compare(Utils.remoteStatusTone(remoteWith("Failing (1/5) ⚠️")), "warning")
        compare(Utils.remoteStatusTone(remoteWith("Failing (3/5) ⚠️ (degraded)")), "warning")
        compare(Utils.remoteStatusTone(remoteWith("OK")), "")
        compare(Utils.remoteStatusTone(remoteWith("Syncing (2s)")), "")
        compare(Utils.remoteStatusTone(remoteWith("Paused")), "")
        compare(Utils.remoteStatusTone(remoteWith("AUTH ERROR ⚠️ (Reconnect needed)")), "")
        compare(Utils.remoteStatusTone(remoteWith("Syncing failed path")), "")
        compare(Utils.remoteStatusTone(null), "")
    }

    function test_followLiveLogCommandQuotesAbsoluteLocalPaths() {
        compare(Utils.followLiveLogCommand("/home/testuser/Sync"),
                "exec mytoolbox follow-log --local-path '/home/testuser/Sync'")
        compare(Utils.followLiveLogCommand("/home/testuser/a'b;$(touch nope)"),
                "exec mytoolbox follow-log --local-path '/home/testuser/a'\\''b;$(touch nope)'")
        compare(Utils.followLiveLogCommand("relative/sync"), "")
        compare(Utils.followLiveLogCommand("  "), "")
        compare(Utils.followLiveLogCommand(null), "")
    }

    function test_storageHelpersClampAndFormat() {
        compare(Utils.hasStorageInfo(null), false)
        compare(Utils.hasStorageInfo({ total_space: 0, used_space: 10 }), false)

        const st = { total_space: 1000, used_space: 900 }
        compare(Utils.hasStorageInfo(st), true)
        compare(Utils.storageFraction(st), 0.9)
        compare(Utils.storageFreeBytes(st), 100)
        compare(Utils.storageText(st), "900/1000 B")

        compare(Utils.storageFraction({ total_space: 100, used_space: 200 }), 1)
        compare(Utils.storageText({ total_space: 2048, used_space: 1024 }), "1.0/2.0 KiB")
        // An explicit free_space wins over deriving it from total - used.
        compare(Utils.storageFreeBytes({ total_space: 100, used_space: 10, free_space: 50 }), 50)
    }

    function test_latestFilesAcceptsArraysAndListLikes() {
        const files = [{ path: "a" }, { path: "b" }]
        compare(Utils.asList(files).length, 2)
        compare(Utils.latestFiles({ latest_files: files }).length, 2)
        // Repeater delegates hand nested lists over as list-like wrappers.
        const wrapped = { length: 2, 0: { path: "a" }, 1: { path: "b" } }
        compare(Array.isArray(wrapped), false)
        compare(Utils.asList(wrapped).length, 2)
        compare(Utils.asList(wrapped)[1].path, "b")
        compare(Utils.latestFiles({ latest_files: wrapped }).length, 2)
        compare(Utils.latestFiles({ latest_files: null }).length, 0)
        compare(Utils.latestFiles({ latest_files: "nope" }).length, 0)
        compare(Utils.latestFiles(null).length, 0)
    }

    function test_isDeletedRecognisesLetterAndCode() {
        compare(Utils.isDeleted("D"), true)
        compare(Utils.isDeleted(68), true)
        compare(Utils.isDeleted("M"), false)
        compare(Utils.isDeleted(65), false)
        compare(Utils.isDeleted(undefined), false)
    }

    function test_localFileUrlEncodesPercentAndSpaces() {
        compare(Utils.localFileUrl("/home/testuser/Music/a b.mp3"),
                "file:///home/testuser/Music/a%20b.mp3")
        compare(Utils.localFileUrl("home/x"), "file:///home/x")
        compare(Utils.localFileUrl("/a/b#c"), "file:///a/b%23c")
        compare(Utils.localFileUrl("  "), "")
        compare(Utils.localFileUrl(null), "")
    }

    function test_dolphinSelectCommandQuotesAbsolutePaths() {
        compare(Utils.dolphinSelectCommand("/home/testuser/Music/a b.mp3"),
                "exec dolphin --select '/home/testuser/Music/a b.mp3'")
        compare(Utils.dolphinSelectCommand("/home/testuser/a'b;$(touch nope)"),
                "exec dolphin --select '/home/testuser/a'\\''b;$(touch nope)'")
        compare(Utils.dolphinSelectCommand("relative/file.mp3"), "")
        compare(Utils.dolphinSelectCommand(""), "")
        compare(Utils.dolphinSelectCommand(null), "")
    }

    function test_fileLocalPathRootsListingPathsAtTheRemote() {
        const remote = { local_path: "/home/testuser/Music/" }
        compare(Utils.remoteLocalPath(remote), "/home/testuser/Music/")
        compare(Utils.fileLocalPath(remote, { path: "albums/one.mp3" }),
                "/home/testuser/Music/albums/one.mp3")
        compare(Utils.fileLocalPath(remote, { path: "/leading.mp3" }),
                "/home/testuser/Music/leading.mp3")
        compare(Utils.fileLocalPath(remote, null), "/home/testuser/Music")
        compare(Utils.fileLocalPath({ local_path: "" }, { path: "x" }), "x")
        compare(Utils.remoteLocalPath(null), "")
        // A remote rooted at / must keep its leading slash for children.
        compare(Utils.fileLocalPath({ local_path: "/" }, { path: "Music/a.mp3" }),
                "/Music/a.mp3")
        compare(Utils.fileLocalPath({ local_path: "/" }, { path: "/Music/a.mp3" }),
                "/Music/a.mp3")
        compare(Utils.fileLocalPath({ local_path: "/" }, null), "/")
    }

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
        // A malformed URL cannot break out of the iframe attributes.
        const escaped = Utils.twitchEmbedHtml(
            'https://player.twitch.tv/?channel=x&parent=localhost"><script>')
        verify(escaped.indexOf("<script>") < 0)
        verify(escaped.indexOf("&quot;&gt;&lt;script&gt;") >= 0)
    }

    function test_normalizeRssNewsSortsByRecencyAndCapsAtSixty() {
        const items = [
            { title: "Older", url: "https://example.com/older", source: "A",
              published: "2026-12-08T09:00:00Z" },
            { title: "  Newest  ", url: " https://example.com/newest ", source: " B ",
              published: "2026-12-08T12:00:00.123456789Z" },
            { title: "   ", url: "https://example.com/blank" },
            null,
            "not-an-object"
        ]
        const news = Utils.normalizeRssNews(items)
        compare(news.length, 2)
        compare(news[0].title, "Newest")
        compare(news[0].url, "https://example.com/newest")
        compare(news[0].source, "B")
        compare(news[0].highlighted, false)
        compare(news[1].title, "Older")
        const highlighted = Utils.normalizeRssNews([
            { title: "Synthetic alert marker", highlighted: true }
        ])
        compare(highlighted[0].highlighted, true)

        const many = []
        for (let i = 0; i < 75; ++i) {
            many.push({
                title: "Story " + i,
                url: "https://example.com/" + i,
                published: new Date(Date.UTC(2026, 11, 8, 12, i)).toISOString()
            })
        }
        const capped = Utils.normalizeRssNews(many)
        compare(capped.length, 60)
        compare(capped[0].title, "Story 74")
        compare(capped[59].title, "Story 15")
        compare(Utils.normalizeRssNews(null).length, 0)
        compare(Utils.normalizeRssNews(undefined).length, 0)

        // Equal timestamps tie-break by title; invalid dates sort last.
        const ties = Utils.normalizeRssNews([
            { title: "Zeta", url: "https://example.com/z", published: "2026-12-08T09:00:00Z" },
            { title: "No date", url: "https://example.com/no-date", published: "not a date" },
            { title: "Alpha", url: "https://example.com/a", published: "2026-12-08T09:00:00Z" },
            { title: "Beta", url: "https://example.com/b", published: "2026-12-08T09:00:00Z" }
        ])
        compare(ties.length, 4)
        compare(ties[0].title, "Alpha")
        compare(ties[1].title, "Beta")
        compare(ties[2].title, "Zeta")
        compare(ties[3].title, "No date")
        compare(ties[3].publishedMs, 0)
    }

    function test_rssNewsUrlOnlyAllowsHttpLinks() {
        compare(Utils.rssNewsUrl({ url: "https://example.com/a" }), "https://example.com/a")
        compare(Utils.rssNewsUrl({ url: " http://example.com/b " }), "http://example.com/b")
        compare(Utils.rssNewsUrl({ url: "HTTPS://example.com/c" }), "HTTPS://example.com/c")
        compare(Utils.rssNewsUrl({ url: "javascript:alert(1)" }), "")
        compare(Utils.rssNewsUrl({ url: "file:///tmp/x" }), "")
        compare(Utils.rssNewsUrl({ url: "ftp://example.com/x" }), "")
        compare(Utils.rssNewsUrl({ url: "//example.com/x" }), "")
        compare(Utils.rssNewsUrl(null), "")
    }

    function test_rssReadKeysMarkOnlyTheFirstSevenAndPruneExpiredNews() {
        compare(Utils.RSS_MAX_VISIBLE_ROWS, 7)
        compare(Utils.RSS_DESKTOP_PEEK_DELAY_MS, 5000)
        const news = []
        for (let index = 0; index < 9; ++index) {
            news.push({
                title: "Synthetic fixture entry " + index,
                url: "https://example.test/" + index
            })
        }
        const read = Utils.mergeRssReadNewsKeys([], news)
        compare(read.length, 7)
        compare(read[0], "https://example.test/0")
        compare(read[6], "https://example.test/6")
        compare(Utils.isRssNewsRead(news[6], read), true)
        compare(Utils.isRssNewsRead(news[7], read), false)

        const retained = Utils.pruneRssReadNewsKeys(read, news.slice(2))
        compare(retained.length, 5)
        compare(retained[0], "https://example.test/2")
        compare(retained[4], "https://example.test/6")
    }

    function test_rssViewedKeysMergeOnlyScrolledItemsAndPreserveExisting() {
        const viewed = [
            { url: "https://example.test/4" },
            { url: " https://example.test/5 " },
            { url: "javascript:alert(1)" },
            { url: "https://example.test/4" },
            { url: "https://example.test/6" }
        ]
        const read = Utils.mergeRssViewedNewsKeys(
            ["https://example.test/0", "https://example.test/4"], viewed)
        compare(read.length, 4)
        compare(read[0], "https://example.test/0")
        compare(read[1], "https://example.test/4")
        compare(read[2], "https://example.test/5")
        compare(read[3], "https://example.test/6")
        verify(Utils.isRssNewsRead({ url: "https://example.test/6" }, read))
        verify(!Utils.isRssNewsRead({ url: "https://example.test/3" }, read))

        const existing = []
        for (let index = 0; index < 60; ++index)
            existing.push("https://example.test/" + index)
        const capped = Utils.mergeRssViewedNewsKeys(existing,
            [{ url: "https://example.test/60" }])
        compare(capped.length, 60)
        compare(capped[0], "https://example.test/1")
        compare(capped[59], "https://example.test/60")

        compare(Utils.mergeRssViewedNewsKeys([], []).length, 0)
        compare(Utils.mergeRssViewedNewsKeys([], null).length, 0)
    }

    function test_filterRssNewsMatchesTitleAndSourceCaseInsensitively() {
        const items = [
            { title: "Kernel 6.14 Release", source: "LWN", url: "https://example.test/1" },
            { title: "Qt Quick Layout Tips", source: "Example Feed", url: "https://example.test/2" },
            null
        ]
        compare(Utils.filterRssNews(null, "kernel").length, 0)
        compare(Utils.filterRssNews(items, "").length, 3)
        compare(Utils.filterRssNews(items, "   ").length, 3)
        compare(Utils.filterRssNews(items, "KERNEL").length, 1)
        compare(Utils.filterRssNews(items, "kernel")[0].url, "https://example.test/1")
        compare(Utils.filterRssNews(items, "example feed").length, 1)
        compare(Utils.filterRssNews(items, "example feed")[0].url, "https://example.test/2")
        compare(Utils.filterRssNews(items, "missing").length, 0)

        const wrapped = {
            length: 2,
            0: items[0],
            1: items[1]
        }
        compare(Array.isArray(wrapped), false)
        compare(Utils.filterRssNews(wrapped, "layout").length, 1)
        compare(Utils.filterRssNews(wrapped, "layout")[0].url, "https://example.test/2")
    }

    function test_l4d2ServerEntriesKeepExporterOrderAndHighlight() {
        const servers = Utils.normalizeL4D2Servers([
            { name: "Custom A", map: "uf1_rooftops", players: 18.9, highlight: true },
            { name: "Custom B", map: "uf2_town", players: 12, highlight: true },
            { name: "Regular Z", map: "Dead Center (Hotel)", players: 7, highlight: false },
            { name: "Regular A", map: "Dark Carnival (Barns)", players: 5, highlight: false }
        ])
        compare(servers.length, 4)
        compare(servers[0].name, "Custom A")
        compare(servers[0].players, 18)
        compare(servers[0].highlight, true)
        compare(servers[1].name, "Custom B")
        compare(servers[2].name, "Regular Z")
        compare(servers[2].highlight, false)
        compare(servers[3].name, "Regular A")
    }

    function test_l4d2ServerEntriesDecodeLegacyWatcherObjects() {
        const servers = Utils.normalizeL4D2Servers([
            '{"name":"Custom","map":"uf1_map","players":8,"highlight":true}'
        ])
        compare(servers.length, 1)
        compare(servers[0].map, "uf1_map")
        compare(servers[0].players, 8)
        compare(servers[0].ip, "")
        compare(servers[0].port, 0)
        compare(servers[0].highlight, true)
    }

    function test_l4d2ServerEntriesKeepAddressAndHideQuietServers() {
        const servers = Utils.normalizeL4D2Servers([
            { name: "Active", map: "c1m1_hotel", players: 10, ip: " 192.0.2.10 ", port: 27015 },
            { name: "Quiet", map: "c1m2_streets", players: 9, ip: "192.0.2.11", port: 27015 },
            { name: "Bad port", map: "c1m3_mall", players: 12, ip: "192.0.2.12", port: 70000 }
        ])
        compare(servers[0].ip, "192.0.2.10")
        compare(servers[0].port, 27015)
        compare(servers[2].port, 0)

        const visible = Utils.visibleL4D2Servers(servers)
        compare(visible.length, 2)
        compare(visible[0].name, "Active")
        compare(visible[1].name, "Bad port")
        compare(Utils.visibleL4D2Servers(null).length, 0)
    }

    function test_l4d2ConnectCommandStartsSteamWithTheServerUrl() {
        compare(Utils.l4d2ConnectCommand({ ip: "164.132.201.202", port: 27017 }),
                "steam 'steam://connect/164.132.201.202:27017'")
        compare(Utils.l4d2ConnectCommand({ ip: "2001:db8::1", port: 27015 }),
                "steam 'steam://connect/[2001:db8::1]:27015'")
        compare(Utils.l4d2ConnectCommand({ ip: "192.0.2.10'$(touch nope)", port: 27015 }),
                "steam 'steam://connect/192.0.2.10'\\''$(touch nope):27015'")
        compare(Utils.l4d2ConnectCommand({ ip: "192.0.2.10", port: 0 }), "")
        compare(Utils.l4d2ConnectCommand({ ip: "", port: 27015 }), "")
        compare(Utils.l4d2ConnectCommand(null), "")
    }

    // The collapsed Twitch row: a small gap while the avatars fit, overlapping
    // positions once they no longer do, and never a negative offset.
    function test_avatarRowStepGapsUntilTheyNoLongerFit() {
        // 3 avatars of 25px with a 6px gap in 500px: room for the natural step.
        compare(Utils.avatarRowStep(3, 500, 25, 6), 31)
        // 10 avatars in 100px cannot keep the gap: (100 - 25) / 9 per slot.
        compare(Utils.avatarRowStep(10, 100, 25, 6), 75 / 9)
        // A widget narrower than one avatar stacks them instead of going negative.
        compare(Utils.avatarRowStep(4, 10, 25, 6), 0)
        // A single streamer needs no step, and bad input never produces NaN.
        compare(Utils.avatarRowStep(1, 500, 25, 6), 0)
        compare(Utils.avatarRowStep(0, 500, 25, 6), 0)
        compare(Utils.avatarRowStep(undefined, 500, 25, 6), 0)
        compare(Utils.avatarRowStep(3, NaN, 25, 6), 0)
        compare(Utils.avatarRowStep(3, 500, 0, 6), 0)
        // A missing gap still spaces them by their own diameter.
        compare(Utils.avatarRowStep(3, 500, 25, undefined), 25)
    }
}
