import QtQuick
import QtTest

TestCase {
    id: testCase
    name: "TemplateCompleter"

    function createFixture() {
        const host = Qt.createQmlObject(
                    "import QtQuick\nimport CommonUi\n"
                    + "Item { width: 420; height: 180; "
                    + "TextField { objectName: 'target'; width: 240; height: 36 } "
                    + "TemplateCompleter { objectName: 'completer'; target: parent.children[0] } }",
                    testCase, "template-completer-fixture")
        verify(host !== null)

        const target = findChild(host, "target")
        const completer = findChild(host, "completer")
        verify(target !== null, "fixture did not create its target TextField")
        verify(completer !== null, "fixture did not create TemplateCompleter")
        completer.variables = [
            { name: "{watched}", description: "The most recently watched item" },
            { name: "latest", description: "The latest available item" },
            { name: "alpha" },
            { name: "language" },
            { name: "library" },
            { name: "location" }
        ]
        return { host: host, target: target, completer: completer }
    }

    function test_variablesNormalizeAndFilterCaseInsensitivelyBySubstring() {
        const fixture = createFixture()
        compare(fixture.completer.variableNames.join(","),
                "watched,latest,alpha,language,library,location")

        fixture.target.text = "before {Wat" + "chedSuffix} after"
        fixture.target.cursorPosition = "before {Wat".length
        fixture.completer.refresh()

        compare(fixture.completer.completionCount, 1)
        compare(fixture.completer.suggestions[0].name, "watched")
        compare(fixture.completer.suggestions[0].description, "The most recently watched item")
        fixture.host.destroy()
    }

    function test_acceptReplacesPartialTokenAndPreservesTextAfterCursor() {
        const fixture = createFixture()
        fixture.target.text = "before {watchedSuffix} after"
        fixture.target.cursorPosition = "before {wat".length
        fixture.completer.refresh()

        verify(fixture.completer.popupVisible)
        verify(fixture.completer.accept(0))
        compare(fixture.target.text, "before {watched} after")
        compare(fixture.target.cursorPosition, "before {watched}".length)
        verify(!fixture.completer.popupVisible)
        fixture.host.destroy()
    }

    function test_customDelimitersAreUsedForMatchingAndInsertion() {
        const fixture = createFixture()
        fixture.completer.prefixDelimiter = "<<"
        fixture.completer.suffixDelimiter = ">>"
        fixture.target.text = "before <<alphaSuffix>> after"
        fixture.target.cursorPosition = "before <<al".length
        fixture.completer.refresh()

        compare(fixture.completer.completionCount, 1)
        compare(fixture.completer.suggestions[0].token, "<<alpha>>")
        verify(fixture.completer.accept(0))
        compare(fixture.target.text, "before <<alpha>> after")
        fixture.host.destroy()
    }

    function test_ctrlSpaceOpensLimitedPopupAndEscapeDismissesIt() {
        const fixture = createFixture()
        fixture.target.forceActiveFocus()
        wait(0)
        keySequence("Ctrl+Space")
        tryCompare(fixture.completer, "popupVisible", true)
        compare(fixture.completer.completionCount, 6)
        compare(fixture.completer.visibleItemLimit, 3)

        keyClick(Qt.Key_Escape)
        tryCompare(fixture.completer, "popupVisible", false)
        compare(fixture.target.text, "")
        fixture.host.destroy()
    }

    function test_arrowNavigationAndTabCommitSelectedVariable() {
        const fixture = createFixture()
        fixture.target.forceActiveFocus()
        wait(0)
        keySequence("Ctrl+Space")
        tryCompare(fixture.completer, "popupVisible", true)
        compare(fixture.completer.currentIndex, 0)

        keyClick(Qt.Key_Down)
        compare(fixture.completer.currentIndex, 1)
        keyClick(Qt.Key_Tab)
        tryCompare(fixture.completer, "popupVisible", false)
        compare(fixture.target.text, "{latest}")
        compare(fixture.target.cursorPosition, "{latest}".length)
        fixture.host.destroy()
    }

    function test_typingOpeningDelimiterShowsSuggestionsAutomatically() {
        const fixture = createFixture()
        fixture.target.forceActiveFocus()
        wait(0)
        keyClick("{")
        tryCompare(fixture.completer, "popupVisible", true)
        compare(fixture.target.text, "{")
        fixture.completer.accept(0)
        verify(fixture.target.text.startsWith("{"))
        fixture.host.destroy()
    }
}
