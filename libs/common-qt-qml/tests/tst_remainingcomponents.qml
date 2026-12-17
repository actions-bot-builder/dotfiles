import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

// Behavioural coverage for the remaining components that were constructed only
// by the registration sweep in tst_commonui.qml.
TestCase {
    id: testCase
    name: "CommonUiRemainingComponents"
    when: windowShown

    property int actionRuns: 0

    Component {
        id: hostComponent
        Window {
            width: 640
            height: 480
            visible: true
        }
    }

    Component {
        id: masterDetailComponent
        MasterDetailView {
            model: [
                { title: "Alpha", subtitle: "One" },
                { title: "Beta", subtitle: "Two" },
                { title: "Gamma", subtitle: "Three" }
            ]
            Text { text: "detail pane" }
        }
    }

    Component {
        id: cardDelegateComponent
        CardDelegate {
            width: 320
            height: 56
            title: "Track"
            subtitle: "Artist"
            placeholderText: "cover"
            actions: [
                { text: "Play", onTriggered: function() { testCase.actionRuns += 1 } },
                { text: "Blocked", enabled: false }
            ]
        }
    }

    Component {
        id: baseCardComponent
        BaseCardDelegate {
            width: 320
            height: 48
            title: "Row"
            subtitle: "Value"
            badgeText: "3"
            Button { text: "Inline" }
        }
    }

    Component {
        id: hoverPopoverComponent
        HoverPopover {
            width: 120
            height: 40
            Text { text: "tip" }
        }
    }

    Component {
        id: persistentMenuComponent
        PersistentMenu {}
    }

    Component {
        id: mediaCardComponent
        MediaCard {
            title: "Example Novel C"
            metadata: "2021"
            score: 8.4
            Text { text: "Footer" }
        }
    }

    Component {
        id: mediaHeaderComponent
        MediaHeaderPanel {
            posterHeight: 100
            posterAspectRatio: 0.5
            scorePercent: 85
            synopsis: "Plot"
        }
    }

    Component {
        id: shortcutDialogComponent
        ShortcutHelpDialog {
            entries: [
                { sequence: "Ctrl+S", description: "Save" },
                { sequence: "Ctrl+Q" },
                null
            ]
        }
    }

    Component {
        id: actionColumnComponent
        TableActionColumn {
            actions: [
                { text: "Open", onTriggered: function() { testCase.actionRuns += 1 } },
                { text: "Delete", enabled: false }
            ]
        }
    }

    property var host

    function init() {
        actionRuns = 0
        host = hostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
    }

    function cleanup() {
        if (host) {
            host.destroy()
            host = null
        }
    }

    function descendants(item, out) {
        if (!item || item.children === undefined)
            return out
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            out.push(child)
            descendants(child, out)
        }
        return out
    }

    function itemWithText(root, text) {
        const items = descendants(root, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].text === text)
                return items[i]
        }
        return null
    }

    function buttonWithText(root, text) {
        const items = descendants(root, [])
        for (let i = 0; i < items.length; ++i) {
            if (items[i].text === text && items[i].variant !== undefined)
                return items[i]
        }
        return null
    }

    function test_masterDetailFiltersAndSelectsSourceRows() {
        const view = masterDetailComponent.createObject(host)
        compare(view.modelCount(), 3)
        compare(view.visibleRows.length, 3)
        compare(view.currentIndex, -1)

        const filters = []
        view.filterChanged.connect(function(query) { filters.push(query) })
        view.commitFilter("beta")
        compare(view.visibleRows.length, 1)
        compare(filters.length, 1)
        compare(filters[0], "beta")

        // Selecting by source index only works while the row passes the filter.
        compare(view.selectSourceIndex(0), false)
        compare(view.selectSourceIndex(1), true)
        compare(view.currentIndex, 1)
        compare(view.currentItem.title, "Beta")
        compare(view.rowSubtitle(view.currentItem), "Two")

        // A caller filter predicate replaces the built-in title/subtitle search.
        view.filterFunction = function(item) { return item.title === "Gamma" }
        compare(view.visibleRows.length, 1)
        compare(view.rowTitle(view.visibleRows[0].item), "Gamma")
    }

    function test_cardDelegateClicksAndTriggersItsOwnActions() {
        const card = cardDelegateComponent.createObject(host)
        compare(card.implicitHeight, card.rowHeight)

        const clicks = []
        const actions = []
        card.clicked.connect(function() { clicks.push(true) })
        card.actionTriggered.connect(function(index, action) { actions.push(index) })

        const play = buttonWithText(card, "Play")
        verify(play !== null)
        mouseClick(play)
        compare(actionRuns, 1)
        compare(actions.length, 1)
        compare(actions[0], 0)

        const blocked = buttonWithText(card, "Blocked")
        verify(blocked !== null)
        compare(blocked.enabled, false)

        mouseClick(card, 4, card.height / 2)
        compare(clicks.length, 1)
    }

    function test_baseCardDelegateHostsActionContentAndClicks() {
        const card = baseCardComponent.createObject(host)
        compare(card.implicitHeight, card.cardHeight)
        compare(card.title, "Row")
        verify(itemWithText(card, "Inline") !== null)
        verify(itemWithText(card, "3") !== null)

        const clicks = []
        card.clicked.connect(function() { clicks.push(true) })
        mouseClick(card, 4, card.height / 2)
        compare(clicks.length, 1)

        card.cardHeight = 40
        compare(card.implicitHeight, 40)
    }

    function test_hoverPopoverClampsAndHidesOnItsTimer() {
        const popover = hoverPopoverComponent.createObject(host)
        verify(popover.parent !== null)

        popover.showAt(10000, 10000)
        tryVerify(() => popover.visible)
        compare(popover.x, popover.parent.width - popover.width)
        compare(popover.y, popover.parent.height - popover.height)

        popover.hideAfter(1000)
        popover.cancelHide()
        wait(150)
        compare(popover.visible, true)

        popover.hideAfter(0)
        tryVerify(() => !popover.visible)
    }

    function test_persistentMenuKeepsCheckableEntriesOpen() {
        const menu = persistentMenuComponent.createObject(host)
        verify(menu.isEmpty())

        const toggles = []
        const checked = menu.addCheckableAction("Grid", false, function(value) {
            toggles.push(value)
        })
        verify(checked !== null)
        compare(checked.checkable, true)
        compare(checked.checked, false)

        menu.persistentCheckableEntries = false
        const closable = menu.addCheckableAction("Always", false, function() {})
        compare(closable.keepOpenAfterTrigger, false)
        menu.persistentCheckableEntries = true

        let plainRuns = 0
        const plain = menu.addAction("Close", function() { ++plainRuns })
        verify(plain !== null)

        menu.open()
        tryVerify(() => menu.visible)
        mouseClick(checked, checked.width / 2, checked.height / 2)
        tryVerify(() => toggles.length === 1)
        compare(toggles[0], true)
        // The checkable entry must not dismiss the menu.
        wait(0)
        compare(menu.visible, true)

        plain.triggered()
        tryVerify(() => plainRuns === 1)
        tryVerify(() => !menu.visible)
    }

    function test_mediaCardShowsScoreTitleAndExtraContent() {
        const card = mediaCardComponent.createObject(host)
        verify(itemWithText(card, "Example Novel C") !== null)
        verify(itemWithText(card, "2021") !== null)
        verify(itemWithText(card, "Footer") !== null)

        const items = descendants(card, [])
        let badge = null
        for (let i = 0; i < items.length; ++i) {
            if (items[i].score !== undefined && items[i].text !== undefined)
                badge = items[i]
        }
        verify(badge !== null)
        compare(badge.score, 8.4)
        compare(badge.visible, true)

        const unscored = mediaCardComponent.createObject(host, { score: 0 })
        const unscoredItems = descendants(unscored, [])
        for (let i = 0; i < unscoredItems.length; ++i) {
            if (unscoredItems[i].score !== undefined && unscoredItems[i].text !== undefined)
                compare(unscoredItems[i].visible, false)
        }
    }

    function test_mediaHeaderBoundsItsPosterAndMapsTheScore() {
        const header = mediaHeaderComponent.createObject(host)
        compare(header.boundedPosterWidth(), 200)

        header.posterMaximumWidth = 150
        compare(header.boundedPosterWidth(), 150)
        header.posterMaximumWidth = 0
        header.posterMinimumWidth = 220
        compare(header.boundedPosterWidth(), 220)
        header.posterMinimumWidth = 0
        header.posterFixedWidth = 123
        compare(header.computedPosterWidth, 123)

        const items = descendants(header, [])
        let badge = null
        for (let i = 0; i < items.length; ++i) {
            if (items[i].score !== undefined && items[i].text !== undefined)
                badge = items[i]
        }
        verify(badge !== null)
        compare(badge.score, 8.5)
        compare(badge.text, "85%")

        // The horizontal layout is poster-height bound, so measure the stacked
        // orientation where the synopsis really adds height.
        header.orientation = "vertical"
        const withSynopsis = header.implicitHeight
        header.synopsisVisible = false
        verify(header.implicitHeight < withSynopsis)
    }

    function test_shortcutDialogFiltersEntriesWithoutDescriptions() {
        const dialog = shortcutDialogComponent.createObject(host)
        dialog.open()
        tryVerify(() => dialog.visible)
        const items = descendants(dialog.contentItem, [])
        let view = null
        for (let i = 0; i < items.length; ++i) {
            if (items[i].count !== undefined && items[i].model !== undefined)
                view = items[i]
        }
        verify(view !== null)
        compare(view.count, 1)

        dialog.entries = [
            { sequence: "Ctrl+S", description: "Save" },
            { keys: "Ctrl+O", description: "Open" },
            { description: "Quit" }
        ]
        compare(view.count, 3)
        dialog.close()
    }

    function test_tableActionColumnClicksEnabledActionsOnly() {
        const column = actionColumnComponent.createObject(host)
        const actions = []
        column.actionTriggered.connect(function(index, action) { actions.push(index) })

        const open = buttonWithText(column, "Open")
        verify(open !== null)
        mouseClick(open)
        compare(actionRuns, 1)
        compare(actions.length, 1)
        compare(actions[0], 0)

        const remove = buttonWithText(column, "Delete")
        verify(remove !== null)
        compare(remove.enabled, false)
        mouseClick(remove)
        compare(actionRuns, 1)
        compare(actions.length, 1)
    }
}
