import QtQuick
import QtTest
import CommonUi 1.0 as UI
import "../contents/ui" as MyToolbox

TestCase {
    name: "RssNewsList"
    property var rssList

    Component {
        id: listComponent
        MyToolbox.RssNewsList {}
    }

    function test_fiveVisibleRowsScrollToRemainingSyntheticItems() {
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
        verify(rssList.height < view.contentHeight)
        compare(Math.round(rssList.height),
                Math.round(5 * rssList.rowHeight + 4 * UI.Theme.space4))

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
}
