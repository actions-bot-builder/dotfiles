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

    signal newsActivated(var item)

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
