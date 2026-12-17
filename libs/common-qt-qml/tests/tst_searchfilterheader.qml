import QtQuick
import QtQuick.Window
import QtTest
import "../CommonUi"

TestCase {
    id: testCase
    name: "CommonUiSearchFilterHeader"

    function instantiate(component) {
        const object = component.createObject(testCase)
        verify(object !== null, "did not instantiate SearchFilterHeader host")
        return object
    }

    function findNamedChild(item, name) {
        if (!item || item.children === undefined)
            return null
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            if (child.objectName === name)
                return child
            const nested = findNamedChild(child, name)
            if (nested !== null)
                return nested
        }
        return null
    }

    function test_searchPlaceholderAndDebounceInterval() {
        const host = instantiate(searchHostComponent)
        const header = host.header
        const queries = []
        header.searchQueued.connect(query => queries.push(query))

        compare(header.searchEdit.placeholderText, "Filter entries")
        compare(header.filterDebounceInterval, 35)
        header.searchEdit.text = "needle"
        compare(queries.length, 0)
        wait(70)
        compare(queries.length, 1)
        compare(queries[0], "needle")
        host.destroy()
    }

    function test_filterOptionsPreserveDefaultsTooltipsAndToggleState() {
        const host = instantiate(optionHostComponent)
        const header = host.header
        wait(30)

        compare(header.optionCheckboxes.count, 2)
        const shows = header.optionCheckboxes.itemAt(0)
        const movies = header.optionCheckboxes.itemAt(1)
        verify(shows !== null)
        verify(movies !== null)
        verify(shows.checked)
        verify(!movies.checked)
        compare(shows.optionToolTip, "Include shows")
        compare(movies.optionToolTip, "Include movies")
        compare(shows.ToolTip.text, "Include shows")
        compare(movies.ToolTip.text, "Include movies")

        let changedIndex = -1
        let changedText = ""
        let changedValue = false
        header.optionToggled.connect((index, text, checked) => {
            changedIndex = index
            changedText = text
            changedValue = checked
        })
        mouseClick(movies, movies.width / 2, movies.height / 2)
        verify(movies.checked)
        compare(header.filterOptions[1].checked, true)
        compare(changedIndex, 1)
        compare(changedText, "Movies")
        verify(changedValue)
        host.destroy()
    }

    function test_statusTextAndCallerSearchRowContent() {
        const host = instantiate(contentHostComponent)
        const header = host.header
        wait(30)

        compare(header.statusLabel.text, "3 of 128 entries")
        const action = findNamedChild(header, "callerSearchAction")
        verify(action !== null, "caller-provided search widget was not created")
        compare(action.parent, header.searchRowLayout)
        verify(action.visible)

        const addedAction = Qt.createQmlObject("import CommonUi\nButton { text: 'Recent' }",
                                               host.contentItem,
                                               "search-filter-header-added-action")
        verify(header.addSearchWidget(addedAction))
        host.destroy()
    }

    Component {
        id: searchHostComponent

        Window {
            width: 440
            height: 100
            visible: true

            SearchFilterHeader {
                id: header

                anchors.fill: parent
                searchPlaceholder: "Filter entries"
                filterDebounceInterval: 35
            }

            property alias header: header
        }
    }

    Component {
        id: optionHostComponent

        Window {
            width: 520
            height: 120
            visible: true

            SearchFilterHeader {
                id: header

                anchors.fill: parent

                Component.onCompleted: {
                    addOptionCheckbox("Shows", undefined, "Include shows")
                    addOptionCheckbox("Movies", false, "Include movies")
                }
            }

            property alias header: header
        }
    }

    Component {
        id: contentHostComponent

        Window {
            width: 520
            height: 120
            visible: true

            SearchFilterHeader {
                id: header

                anchors.fill: parent
                statusText: "3 of 128 entries"

                Button {
                    objectName: "callerSearchAction"
                    text: "Advanced"
                }
            }

            property alias header: header
        }
    }
}
