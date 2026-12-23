import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "SearchHighlighter"

    function create(source) {
        const object = Qt.createQmlObject(source, testCase, "tst_searchhighlighter")
        verify(object !== null, "did not instantiate: " + source)
        return object
    }

    function test_defaultParserKeepsQuotedPhrasesAndEscapedCharacters() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")
        const parsed = highlighter.parsePlainQuery('KONO "suba later" "')
        compare(parsed.terms.length, 2)
        compare(parsed.terms[0].text, "kono")
        compare(parsed.terms[1].text, "suba later")
        verify(highlighter.highlightSet().isEmpty())
        highlighter.setQuery("kono")
        verify(!highlighter.highlightSet().isEmpty())
        verify(highlighter.parsePlainQuery("").terms.length === 0)

        const escaped = highlighter.parsePlainQuery('name "say \\"hello\\""')
        compare(escaped.terms.length, 2)
        compare(escaped.terms[1].text, 'say "hello"')
        highlighter.destroy()
    }

    function test_customParserSupportsFieldOverridesAndEmptyFieldTerms() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")
        let changedCount = 0
        highlighter.termsChanged.connect(() => changedCount += 1)

        highlighter.setParser(function(query) {
            const plain = highlighter.parsePlainQuery(query).terms
            const noteTerm = query.indexOf("notes:") >= 0
                    ? [{ text: query.slice(query.indexOf("notes:") + 6), caseSensitive: true }]
                    : []
            return {
                terms: plain,
                fields: {
                    title: plain,
                    notes: noteTerm,
                    empty: []
                }
            }
        })
        highlighter.setQuery("kono notes:later")

        compare(changedCount, 2)
        compare(highlighter.terms().length, 2)
        compare(highlighter.termsForField("title").length, 2)
        compare(highlighter.termsForField("notes").length, 1)
        compare(highlighter.termsForField("unknown").length, 2)
        compare(highlighter.termsForField("empty").length, 0)
        compare(highlighter.matchingTerms("notes", "Example Series N later").length, 1)
        compare(highlighter.matchingTerms("notes", "Example Series N LATER").length, 0)

        highlighter.setQuery("kono notes:later")
        compare(changedCount, 2)
        highlighter.destroy()
    }

    function test_literalMatchesAreSubstringBasedAndRespectCaseSensitivity() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")
        const insensitive = highlighter.findHighlightSpans("Foo foo FOOBAR", [
            { text: "foo", caseSensitive: false }
        ])
        compare(insensitive.length, 3)
        compare(insensitive[0].start, 0)
        compare(insensitive[1].start, 4)
        compare(insensitive[2].start, 8)
        compare(insensitive[2].length, 3)

        const sensitive = highlighter.findHighlightSpans("Foo foo FOOBAR", [
            { text: "foo", caseSensitive: true }
        ])
        compare(sensitive.length, 1)
        compare(sensitive[0].start, 4)

        // CommonQt's HighlightTerm has no whole-word option: `foo` matches in `FOOBAR`.
        const embedded = highlighter.findHighlightSpans("foobar", [{ text: "foo" }])
        compare(embedded.length, 1)
        compare(embedded[0].length, 3)
        highlighter.destroy()
    }

    function test_regexTermsRespectTheirOwnFlagsAndMergeOverlaps() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")
        const regexTerm = { text: "", regex: new RegExp("foo\\w*", "i") }
        const regexMatches = highlighter.findHighlightSpans("Fix Foo foo FOOBAR", [regexTerm])
        compare(regexMatches.length, 3)
        compare(regexMatches[0].start, 4)
        compare(regexMatches[0].length, 3)
        compare(regexMatches[2].start, 12)
        compare(regexMatches[2].length, 6)

        const merged = highlighter.findHighlightSpans("abcabc", [
            { text: "abca", caseSensitive: true },
            { text: "bcab", caseSensitive: true }
        ])
        compare(merged.length, 1)
        compare(merged[0].start, 0)
        compare(merged[0].length, 5)

        const zeroWidth = highlighter.findHighlightSpans("abc", [
            { text: "", regex: new RegExp("^", "g") }
        ])
        compare(zeroWidth.length, 0)
        highlighter.destroy()
    }

    function test_attachedEditTracksTextAndCanDetach() {
        const host = create("import QtQuick\nimport CommonUi\nItem { "
                            + "TextField { id: edit; text: 'initial' } "
                            + "SearchHighlighter { id: highlighter } "
                            + "property alias edit: edit; property alias highlighter: highlighter }")
        host.highlighter.attach(host.edit)
        compare(host.highlighter.query, "initial")
        host.edit.text = "new terms"
        compare(host.highlighter.query, "new terms")

        host.highlighter.attach(null)
        host.edit.text = "detached"
        compare(host.highlighter.query, "new terms")
        compare(host.highlighter.attachedEdit, null)
        host.destroy()
    }

    function test_defaultParserUsesTheModelTokenizer() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")

        // The highlight must paint the terms the model filtered with, so the
        // default parser is ModelUtils.searchTokens(): it prefers the native
        // QString::toCaseFolded() helper over JavaScript lowercasing.
        const query = 'STRASSE "\u1e9e" \u03a3\u039f\u03a6\u039f\u03a3'
        const expected = ModelUtils.searchTokens(query)
        const parsed = highlighter.parsePlainQuery(query)

        compare(parsed.terms.length, expected.length)
        for (let i = 0; i < expected.length; ++i) {
            compare(parsed.terms[i].text, expected[i])
            compare(parsed.terms[i].caseSensitive, false)
        }
        // Folding happened: neither the capital sharp s nor the capitals survive.
        compare(parsed.terms[1].text, parsed.terms[1].text.toLowerCase())
        verify(parsed.terms[1].text !== "\u1e9e")
        verify(parsed.terms[2].text !== "\u03a3\u039f\u03a6\u039f\u03a3")

        highlighter.setQuery("STRASSE")
        compare(highlighter.terms()[0].text, expected[0])
        highlighter.destroy()
    }

    function test_spanDetectionMatchesTheSharedTextHelper() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")
        const terms = [
            { text: "foo", caseSensitive: false },
            { text: "BAR", caseSensitive: true },
            { text: "", regex: new RegExp("qu+x", "i") },
            { text: "", regexPattern: "\\d+", regexFlags: "g" }
        ]
        const text = "Foo BAR fooquux 42 baz"

        // 0-2 Foo, 4-6 BAR, 8-14 the adjacent foo+quux merge, 16-17 42.
        const spans = highlighter.findHighlightSpans(text, terms)
        compare(spans.length, 4)
        compare(spans[0].start, 0)
        compare(spans[0].length, 3)
        compare(spans[1].start, 4)
        compare(spans[1].length, 3)
        compare(spans[2].start, 8)
        compare(spans[2].length, 7)
        compare(spans[3].start, 16)
        compare(spans[3].length, 2)

        // An invalid pattern paints nothing instead of throwing.
        compare(highlighter.findHighlightSpans("abc", [{ text: "", regexPattern: "(" }]).length, 0)
        highlighter.destroy()
    }

    function test_richTextPaintsRegexTermsWithTheConfiguredColours() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")
        highlighter.setHighlightSet({
            terms: [],
            fields: { title: [{ text: "", regex: new RegExp("quo", "i") }] }
        })
        compare(highlighter.toRichText("Quote", "title"),
                '<span style="background-color:#ffeb3b;color:#000000">Quo</span>te')

        highlighter.highlightBackground = "#123456"
        highlighter.highlightTextColor = "#abcdef"
        compare(highlighter.toRichText("Quote", "title"),
                '<span style="background-color:#123456;color:#abcdef">Quo</span>te')
        highlighter.destroy()
    }

    function test_richTextEscapesInputAndPaintsOnlyMatchedSpans() {
        const highlighter = create("import CommonUi\nSearchHighlighter {}")
        highlighter.setHighlightSet({
            terms: [{ text: "foo", caseSensitive: true }],
            fields: { title: [{ text: "foo", caseSensitive: true }], notes: [] }
        })

        compare(highlighter.toRichText("<foo & bar>", "title"),
                '&lt;<span style="background-color:#ffeb3b;color:#000000">foo</span> &amp; bar&gt;')
        compare(highlighter.toRichText("<foo & bar>", "notes"), "&lt;foo &amp; bar&gt;")
        compare(highlighter.toRichText("<script> &", "missing"), "&lt;script&gt; &amp;")
        highlighter.destroy()
    }
}
