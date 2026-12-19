import QtQuick
import QtTest
import Watchers.Native 1.0 as Native
import "../CommonUi/DateUtils.js" as Dates
import "../CommonUi/PathUtils.js" as Paths
import "../CommonUi/TagNames.js" as Tags
import "../CommonUi/TreeUtils.js" as Trees

TestCase {
    id: testCase
    name: "CommonUiUtilityParity"

    TextMetrics {
        id: measurement
        elide: Text.ElideRight
    }

    function createTextUtils() {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/TextUtils.qml"))
        compare(component.status, Component.Ready, component.errorString())
        const helper = component.createObject(testCase)
        verify(helper !== null, "could not instantiate TextUtils")
        return helper
    }

    function test_dateUtilitiesUseUtcCalendarDaysAndPreserveUnknownValues() {
        compare(Dates.dayMonthYear("2024-03-05T23:30:00Z"), "05/03/2024")
        compare(Dates.dayMonthYear("TBA"), "TBA")
        compare(Dates.dayMonthYear("  "), "")

        const calendarDay = Dates.day(" 2024-02-29T00:00:00.250Z ")
        verify(Dates.isValid(calendarDay))
        compare(calendarDay.getUTCFullYear(), 2024)
        compare(calendarDay.getUTCMonth(), 1)
        compare(calendarDay.getUTCDate(), 29)
        verify(!Dates.isValid(Dates.day("2023-02-29")))
        verify(!Dates.isValid(Dates.instant("TBA")))
        verify(!Dates.isValid(Dates.instant("2024-02-31T12:00:00Z")))

        const timestamp = Dates.instant("2024-03-05T23:30:00.250Z")
        verify(Dates.isValid(timestamp))
        compare(timestamp.getTime(), Date.UTC(2024, 2, 5, 23, 30, 0, 250))
        compare(Dates.today().getUTCDate(), new Date().getUTCDate())
    }

    function test_pathUtilitiesPreserveTheExpansionStages() {
        compare(Paths.expandHome("~/a/$VAR", "/home/test"), "/home/test/a/$VAR")
        compare(Paths.expandHome("~other/a", "/home/test"), "~other/a")
        compare(Paths.expandHome("~"), Paths.defaultHomePath())
        compare(Paths.expandUserPath(" file:///tmp/a%20b ", "/home/test"), "/tmp/a b")
        compare(Paths.expandUserPath("  /tmp/a  ", "/home/test"), "/tmp/a")
        compare(Paths.expandUserPath("", "/home/test"), "")
        compare(Paths.cleanPath("/tmp/a/../b//"), "/tmp/b")
        compare(Paths.cleanPath("../../a/./b"), "../../a/b")
        compare(Paths.expand("~/media/$LIB/../show", { LIB: "library" }, "/home/test",
                             path => Paths.cleanPath(path)), "/home/test/media/show")
        compare(Paths.expand("/tmp/$UNSET/file", {}, "/home/test",
                             path => Paths.cleanPath(path)), "/tmp/file")
        const processHome = Native.NativeShell.environmentVariable("HOME")
        verify(processHome.length > 0)
        compare(Paths.expand("$HOME"), Paths.cleanCanonical(processHome))
        compare(Paths.expand("${HOME}"), Paths.cleanCanonical(processHome))
        compare(Paths.expand("/tmp", {}, "/home/test"), "/tmp")
        compare(Paths.toDisplay("/home/test/media", "/home/test"), "~/media")
        compare(Paths.toDisplay("/home/test2/media", "/home/test"), "/home/test2/media")
        compare(Paths.formatBytes(512), "512 B")
        compare(Paths.formatBytes(1536), "1.5 KB")
        compare(Paths.formatBytes(1073741824), "1.00 GB")
    }

    function test_tagNamesNormalizeAndStableSort() {
        compare(Tags.normalizeTags([" anime ", "ANIME", "", "  ", "Comédie"]),
                ["ANIME", "COMÉDIE"])
        compare(Tags.sortTagList(["beta", "Alpha", "ALPHA", "gamma"]),
                ["Alpha", "ALPHA", "beta", "gamma"])
        compare(Tags.sortTagList(["Straße", "STRASSE"]), ["STRASSE", "Straße"])
        compare(Tags.sortTagList(["ﬃ", "FFI"]), ["FFI", "ﬃ"])
    }

    function test_textHelpersMatchFormattingSearchAndTitleContracts() {
        const text = createTextUtils()
        compare(text.stripHtml("<b>Plain</b> &amp; simple"), "Plain & simple")
        compare(text.stripHtml("  no markup  "), "no markup")
        compare(text.stripHtml("<p>First</p><p>Second</p>"), "First\nSecond")
        compare(text.stripHtml("<p>Caf&eacute;</p>"), "Café")
        compare(text.compactCount(0), "0")
        compare(text.compactCount(13180), "13K")
        compare(text.compactCount(999500), "1M")
        compare(text.compactCount(-4), "0")
        compare(text.formatClockSeconds(65), "1:05")
        compare(text.formatClockSeconds(3600), "1:00:00")
        compare(text.formatClockSeconds(-3), "0:00")
        compare(text.alphanumericKey("The.Show (2024)!"), "theshow2024")
        compare(text.alphanumericKey("Straße ﬃ"), "straßeﬃ")
        compare(text.sanitizedWords("Re:Zero -Starting Life-"),
                ["re", "zero", "starting", "life"])
        verify(text.startsWithTitleWords("show name (2024)", ["show", "name"]))
        verify(!text.startsWithTitleWords("other show", ["show", "name"]))
        verify(text.nameMatchesTitle("Show Name (2024) [1080p]", "Show Name"))
        verify(text.nameMatchesTitle("Monogatari Series Second Season (2024)",
                                     "Monogatari Series Second Season"))
        verify(!text.nameMatchesTitle("Different", "Show Name"))

        const spans = text.findHighlightSpans("abcabc", ["abca", "bcab"])
        compare(spans.length, 1)
        compare(spans[0].start, 0)
        compare(spans[0].length, 5)
        const regexSpans = text.findHighlightSpans("Fix Foo foo FOOBAR", [
            { regex: /foo\w*/gi }
        ])
        compare(regexSpans.length, 3)
        compare(regexSpans[2].length, 6)
        text.destroy()
    }

    function test_textElisionUsesQtFontMetricsAndDoesNotSplitSurrogatePairs() {
        const text = createTextUtils()
        const font = Qt.font({ family: "Sans Serif", pixelSize: 16 })
        const expected = "string lo…"
        measurement.font = font
        measurement.text = expected
        compare(text.elideRight("string loooongstring", font, Math.ceil(measurement.advanceWidth)),
                expected)
        verify(text.elideRight("string loooongstring", font, 1).length === 0)
        compare(text.elideRight("wiv", font, 200), "wiv")

        measurement.text = "string …"
        const firstWordWidth = Math.ceil(measurement.advanceWidth)
        compare(text.elideRight("string loooongstring", font, firstWordWidth), "string…")

        measurement.font = Qt.font({ family: "Sans Serif", pointSize: 12 })
        measurement.text = "DJ Anemia;…"
        const graphemeWidth = Math.ceil(measurement.advanceWidth)
        compare(text.elideRight("DJ Anemia;DVRKLXGHT", measurement.font, graphemeWidth),
                "DJ Anemia;…")

        measurement.font = font
        measurement.text = "A😀…"
        const emojiWidth = Math.ceil(measurement.advanceWidth)
        const elided = text.elideRight("A😀BBBBBBBB", font, emojiWidth)
        compare(elided, "A😀…")
        text.destroy()
    }

    function test_treeUtilitiesCompressChainsAndCompileIgnorePatterns() {
        compare(Trees.buildAsciiTree([]), "No files selected")
        const tree = Trees.buildAsciiTree([
            ["/a/b/file.txt", false],
            ["/a/b/other", true]
        ])
        compare(tree, "`-- /a/b/\n    |-- file.txt\n    `-- other/")

        const patterns = Trees.buildIgnorePatterns(
            ["/root", "/root/sub"],
            ["/outside/foo", "/root/file.txt", "/root/sub/skip", "/root/.hidden"],
            path => path === "/outside/foo" || path === "/root/sub/skip")
        compare(patterns, ["**/foo/**/*", ".hidden", "file.txt", "skip/**/*"])
        compare(Trees.buildIgnorePatterns(["/root"], ["/root"], () => true),
                ["root/**/*"])
    }
}
