import QtQuick
import QtTest
import CommonUi 1.0 as UI
import "../contents/ui" as MyToolbox
import "../contents/ui/MytoolboxUtils.js" as Utils

TestCase {
    name: "RssNewsList"
    property var rssList

    Component {
        id: listComponent
        MyToolbox.RssNewsList {}
    }

    Component {
        id: signalSpyComponent
        SignalSpy {}
    }

    function test_sevenVisibleRowsScrollToRemainingSyntheticItems() {
        const news = []
        for (let index = 0; index < 9; ++index) {
            news.push({
                title: "Synthetic fixture entry " + index,
                url: "https://example.test/" + index,
                highlighted: index === 8
            })
        }

        rssList = listComponent.createObject(this, { width: 360, news: news })
        verify(rssList !== null)
        rssList.height = rssList.implicitHeight
        wait(0)

        const view = findChild(rssList, "rssNewsList")
        verify(view !== null)
        compare(view.count, 9)
        compare(rssList.maxVisibleRows, 7)
        verify(rssList.height < view.contentHeight)
        const firstRow = findChild(rssList, "rssNewsRow-0")
        const firstTitle = findChild(rssList, "rssNewsTitle-0")
        verify(firstRow !== null)
        verify(firstTitle !== null)
        compare(firstRow.height,
                firstTitle.implicitHeight + 2 * UI.Theme.space2)
        verify(firstRow.height < UI.Theme.listRowHeightCompact)
        compare(Math.round(rssList.height),
                Math.round(7 * rssList.rowHeight + 6 * UI.Theme.space4))

        view.positionViewAtIndex(8, ListView.Contain)
        wait(0)
        verify(view.contentY > 0)
        const lastTitle = findChild(rssList, "rssNewsTitle-8")
        verify(lastTitle !== null)
        compare(lastTitle.text, "Synthetic fixture entry 8")
        compare(lastTitle.color, UI.Theme.warning)

        rssList.destroy()
        rssList = null
    }

    function test_scrollingMarksVisibleRowsReadWithoutTouchingOffscreenItems() {
        const news = []
        for (let index = 0; index < 12; ++index) {
            news.push({
                title: "Synthetic scroll fixture " + index,
                url: "https://example.test/scroll-" + index
            })
        }

        rssList = listComponent.createObject(this, { width: 360, news: news })
        verify(rssList !== null)
        const spy = createTemporaryObject(signalSpyComponent, this, {
            target: rssList,
            signalName: "newsViewed"
        })
        verify(spy !== null && spy.valid)
        rssList.height = rssList.implicitHeight
        wait(0)
        // Merely rendering the list must not mark anything read before the
        // sustained desktop-peek timer or an actual scroll occurs.
        compare(spy.count, 0)

        rssList.newsViewed.connect(function(items) {
            rssList.readNewsKeys = Utils.mergeRssViewedNewsKeys(rssList.readNewsKeys, items)
        })

        const view = findChild(rssList, "rssNewsList")
        verify(view !== null)
        view.positionViewAtIndex(11, ListView.Contain)
        wait(0)
        compare(spy.count, 0)
        view.positionViewAtIndex(0, ListView.Beginning)
        wait(0)

        view.flick(0, -4000)
        tryVerify(function() {
            return view.contentY + view.height >= view.contentHeight - 1
        }, 1000)
        tryVerify(function() { return !view.moving }, 1000)
        verify(spy.count > 0)

        const viewed = spy.signalArguments[spy.count - 1][0]
        verify(viewed.length > 0)
        verify(viewed.length <= rssList.maxVisibleRows)
        verify(viewed.some(function(item) {
            return item.url === "https://example.test/scroll-11"
        }))
        verify(!viewed.some(function(item) {
            return item.url === "https://example.test/scroll-0"
        }))
        tryVerify(function() {
            return Utils.isRssNewsRead(news[11], rssList.readNewsKeys)
        }, 1000)
        const lastTitle = findChild(rssList, "rssNewsTitle-11")
        verify(lastTitle !== null)
        compare(lastTitle.color, UI.Theme.dimText)

        // Scrolling back up also records the rows that become visible there.
        const previousCount = spy.count
        view.flick(0, 4000)
        tryVerify(function() { return view.contentY <= 0 }, 1000)
        tryVerify(function() { return !view.moving }, 1000)
        verify(spy.count > previousCount)
        const topViewed = spy.signalArguments[spy.count - 1][0]
        verify(topViewed.some(function(item) {
            return item.url === "https://example.test/scroll-0"
        }))

        rssList.destroy()
        rssList = null
    }

    function test_readNewsUseDimThemeColorEvenWhenHighlighted() {
        const url = "https://example.test/already-read"
        rssList = listComponent.createObject(this, {
            width: 360,
            news: [{ title: "Synthetic read entry", url: url, highlighted: true }],
            readNewsKeys: [url]
        })
        verify(rssList !== null)
        rssList.height = rssList.implicitHeight
        wait(0)

        const title = findChild(rssList, "rssNewsTitle-0")
        const row = findChild(rssList, "rssNewsRow-0")
        verify(title !== null)
        verify(row !== null)
        compare(rssList.readNewsKeys[0], url)
        compare(row.modelData.url, url)
        verify(Utils.isRssNewsRead(row.modelData, rssList.readNewsKeys))
        compare(title.color, UI.Theme.dimText)

        rssList.destroy()
        rssList = null
    }
}
