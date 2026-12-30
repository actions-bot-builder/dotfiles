pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

import CommonUi 1.0 as UI
import "MytoolboxUtils.js" as Utils

Item {
    id: root

    property var news: []
    property var readNewsKeys: []
    readonly property int maxVisibleRows: Utils.RSS_MAX_VISIBLE_ROWS
    readonly property int rowHeight: Math.ceil(titleMetrics.height) + 2 * UI.Theme.space2

    property bool _ready: false
    property bool _layoutChanging: false
    property bool _visibleCheckPending: false
    property bool _scrollActive: false
    property bool _scrollChanged: false

    signal newsActivated(var item)
    signal newsViewed(var items)

    function noteLayoutChange() {
        root._layoutChanging = true
        Qt.callLater(function() {
            root._layoutChanging = false
        })
    }

    // ListView delegates live in content coordinates. Any delegate overlapping
    // the viewport after a scroll counts as visible to the user.
    function visibleNewsItems() {
        const items = []
        if (!newsList || newsList.count <= 0 || newsList.height <= 0
                || newsList.contentHeight <= 0)
            return items
        const top = newsList.contentY
        const bottom = top + newsList.height
        for (let index = 0; index < newsList.count; ++index) {
            const delegate = newsList.itemAtIndex(index)
            if (!delegate || delegate.height <= 0)
                continue
            const rowTop = delegate.y
            const rowBottom = rowTop + delegate.height
            if (rowBottom <= top || rowTop >= bottom)
                continue
            const item = delegate.modelData !== undefined
                ? delegate.modelData : root.news[index]
            if (item)
                items.push(item)
        }
        return items
    }

    function notifyViewedNewsAfterScroll() {
        if (root._visibleCheckPending)
            return
        root._visibleCheckPending = true
        Qt.callLater(function() {
            root._visibleCheckPending = false
            if (!root._ready)
                return
            const items = root.visibleNewsItems()
            if (items.length > 0)
                root.newsViewed(items)
        })
    }

    Component.onCompleted: root._ready = true
    onNewsChanged: {
        if (root._ready)
            root.noteLayoutChange()
    }

    implicitHeight: Math.min(newsList.contentHeight,
        maxVisibleRows * rowHeight + (maxVisibleRows - 1) * newsList.spacing)

    TextMetrics {
        id: titleMetrics
        font.family: UI.Theme.fontFamily
        font.pixelSize: UI.Theme.xsFontSize
        text: "M"
    }

    ListView {
        id: newsList
        objectName: "rssNewsList"
        anchors.fill: parent
        model: root.news
        spacing: UI.Theme.space4
        clip: true
        interactive: contentHeight > height
        boundsBehavior: Flickable.StopAtBounds
        keyNavigationEnabled: false

        onContentYChanged: {
            if (root._ready && root._scrollActive && !root._layoutChanging) {
                root._scrollChanged = true
                root.notifyViewedNewsAfterScroll()
            }
        }
        onCountChanged: {
            if (root._ready)
                root.noteLayoutChange()
        }
        onHeightChanged: {
            if (root._ready)
                root.noteLayoutChange()
        }
        onMovementStarted: {
            if (root._ready) {
                root._scrollActive = true
                root._scrollChanged = false
            }
        }
        onMovementEnded: {
            if (root._ready && root._scrollActive && root._scrollChanged)
                root.notifyViewedNewsAfterScroll()
            root._scrollActive = false
            root._scrollChanged = false
        }

        readonly property int scrollbarGutter: vbar.visible && vbar.size < 1.0
            ? vbar.width + UI.Theme.space4 : 0

        QQC.ScrollBar.vertical: UI.ScrollBar {
            id: vbar
        }

        delegate: UI.ListRow {
            id: newsRow
            required property var modelData
            required property int index
            objectName: "rssNewsRow-" + index
            width: newsList.width - newsList.scrollbarGutter
            implicitHeight: newsTitle.implicitHeight + 2 * UI.Theme.space2
            height: implicitHeight
            radius: UI.Theme.xsRadius
            onClicked: root.newsActivated(newsRow.modelData)

            Text {
                id: newsTitle
                objectName: "rssNewsTitle-" + newsRow.index
                anchors.fill: parent
                anchors.margins: UI.Theme.space2
                text: String(newsRow.modelData.title || "")
                textFormat: Text.PlainText
                elide: Text.ElideRight
                color: Utils.isRssNewsRead(newsRow.modelData, root.readNewsKeys)
                    ? UI.Theme.dimText
                    : newsRow.modelData.highlighted ? UI.Theme.warning : UI.Theme.text
                font.family: UI.Theme.fontFamily
                font.pixelSize: UI.Theme.xsFontSize
                font.weight: newsRow.modelData.highlighted ? Font.DemiBold : Font.Normal
                verticalAlignment: Text.AlignVCenter
            }
        }
    }
}
