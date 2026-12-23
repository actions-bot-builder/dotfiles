import QtQuick
import CommonUi

// The painted search highlight, which no control row covers: SearchHighlighter
// is a non-visual QtObject, so its contract is the rich text it produces. Every
// row is pinned to a literal query so the render is byte-stable, and the C++
// `Text::drawHighlightedText()` is the reference for the pills and the escaping.
Rectangle {
    id: fixture

    width: 560
    height: 240
    color: Theme.window

    SearchHighlighter {
        id: shared
        query: "quick brown"
    }

    SearchHighlighter {
        id: manual

        Component.onCompleted: setHighlightSet({
            terms: [{ text: "fox", caseSensitive: true }],
            fields: {
                title: [{ text: "", regex: new RegExp("qu+x", "i") }],
                notes: []
            }
        })
    }

    Column {
        x: Theme.padding
        y: Theme.padding
        width: parent.width - 2 * Theme.padding
        spacing: Theme.space8

        Label { text: "Query terms (title)" }

        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.RichText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            color: Theme.text
            text: shared.toRichText("The quick brown fox jumps over the lazy dog", "title")
        }

        Label { text: "Escaped source and a field without its own terms" }

        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.RichText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            color: Theme.text
            text: shared.toRichText("A quick <tag> & brown > fox", "notes")
        }

        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.RichText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            color: Theme.text
            text: shared.toRichText("A quick <tag> & brown > fox", "missing")
        }

        Label { text: "Regex term, case-sensitive term, empty field" }

        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.RichText
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            color: Theme.text
            text: manual.toRichText("A quux and a Fox but not a fox", "title")
        }

        Text {
            width: parent.width
            wrapMode: Text.Wrap
            textFormat: Text.RichText
            color: Theme.text
            text: manual.toRichText("An explicit empty field paints nothing: fox", "notes")
        }
    }
}
