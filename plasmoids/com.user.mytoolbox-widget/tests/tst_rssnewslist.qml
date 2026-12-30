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
