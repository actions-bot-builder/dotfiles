import QtQuick
import QtQuick.Layouts
import CommonUi
import style_debugger_rust
import org.kde.kirigami as Kirigami

// The second tab of `apps/style-debugger`: the C++ tab's splitter rebuilt from
// the shared module, with delegate-accurate list rows, card rows, base cards,
// tree chrome and editable table cells.
Item {
    id: gallery

    readonly property var listItems: [
        {
            title: "Media library",
            subtitle: "~/Videos",
            trailing: "128 items",
            pinned: false,
            error: false,
            dashed: false,
            secondLine: true,
            swatch: null
        },
        {
            title: "Catalog provider",
            subtitle: "External metadata",
            trailing: "API",
            pinned: true,
            error: false,
            dashed: false,
            secondLine: true,
            swatch: null
        },
        {
            title: "The Last Garden",
            subtitle: "Poster not found",
            trailing: "ERROR",
            pinned: false,
            error: true,
            dashed: false,
            secondLine: true,
            swatch: null
        },
        {
            title: "Theme accent",
            subtitle: "Blue palette token",
            trailing: Theme.accent.toString(),
            pinned: false,
            error: false,
            dashed: false,
            secondLine: false,
            swatch: Theme.success
        },
        {
            title: "Recently added",
            subtitle: "3 of 8 selected",
            trailing: "GROUP",
            pinned: false,
            error: false,
            dashed: true,
            secondLine: true,
            swatch: null
        },
        {
            title: "Pinned titles",
            subtitle: "Always shown first",
            trailing: "PINNED",
            pinned: true,
            error: false,
            dashed: false,
            secondLine: false,
            swatch: null
        }
    ]

    readonly property var cards: [
        { title: "Media Card Entry 1" },
        { title: "Media Card Entry 2" },
        { title: "Media Card Entry 3" },
        { title: "Media Card Entry 4" },
        { title: "Media Card Entry 5" },
        { title: "Media Card Entry 6" }
    ]

    readonly property var baseCards: [
        { title: "BaseCard Model Item #1", meta: "BaseCard subtitle • Season 1",
          chip: "ACTIVE", tone: "success", stripe: Theme.success, pinned: true },
        { title: "BaseCard Model Item #2", meta: "BaseCard subtitle • Season 2",
          chip: "PENDING", tone: "danger", stripe: Theme.warning, pinned: false },
        { title: "BaseCard Model Item #3", meta: "BaseCard subtitle • Season 3",
          chip: "ACTIVE", tone: "success", stripe: Theme.success, pinned: false }
    ]

    readonly property var folders: [
        { name: "Media library", count: "28 items", type: "Folder",
          indent: 0, expander: true, folder: true, checked: false },
        { name: "Shows", count: "21 items", type: "Folder",
          indent: 1, expander: true, folder: true, checked: false },
        { name: "The Last Garden", count: "24 episodes", type: "Show",
          indent: 2, expander: false, folder: false, checked: true },
        { name: "Movies", count: "7 items", type: "Folder",
          indent: 1, expander: false, folder: false, checked: false }
    ]

    readonly property var tableRows: [
        { id: "tt01", title: "Example Series A", rating: "8.7", status: "Running" },
        { id: "tt02", title: "Example Movie: Part Two", rating: "8.6", status: "Ended" },
        { id: "tt03", title: "Example Series F", rating: "9.1", status: "Completed" },
        { id: "tt04", title: "Boring Film", rating: "4.8", status: "Archived" }
    ]

    property string filter: ""
    property int currentItem: -1
    property int currentCard: -1
    property int currentFolder: -1

    readonly property var visibleItems: {
        if (filter.length === 0)
            return listItems
        const needle = filter.toLowerCase()
        return listItems.filter(item => item.title.toLowerCase().indexOf(needle) !== -1)
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.smallPadding
        spacing: Theme.space6

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.space6

            TextField {
                Layout.fillWidth: true
                placeholderText: qsTr("Filter items…")
                onTextChanged: {
                    gallery.filter = text
                    if (gallery.currentItem >= gallery.visibleItems.length)
                        gallery.currentItem = -1
                }
            }

            Button {
                text: qsTr("Switch view")
                compact: true
                onClicked: Backend.announce(qsTr("Switched view mode"))
            }

            Button {
                text: qsTr("Copy selection")
                compact: true
                enabled: gallery.currentItem >= 0
                onClicked: Backend.announce(qsTr("Copied selected list row to clipboard"))
            }
        }

        SplitterView {
            Layout.fillWidth: true
            Layout.fillHeight: true
            splitRatios: [400 / 1320, 820 / 1320]
            minimumPaneSize: 120

            // --- List items ---------------------------------------------------
            Item {
                id: firstPane

                ColumnLayout {
                    anchors.fill: parent
                    anchors.rightMargin: 4
                    spacing: 0

                    Label {
                        text: qsTr("List items")
                        Layout.bottomMargin: Theme.space4
                    }

                    ListView {
                        id: list

                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: gallery.visibleItems
                        spacing: 0
                        boundsBehavior: Flickable.StopAtBounds

                        ScrollBar.vertical: ScrollBar {}

                        delegate: Item {
                            id: listRow

                            property var rowData: modelData
                            property int rowIndex: index
                            readonly property bool selected: rowIndex === gallery.currentItem
                            readonly property color rowSwatch: rowData.swatch

                            width: list.width
                            height: rowData.secondLine ? 54 : 44

                            Rectangle {
                                id: listCard

                                x: 2
                                y: 1
                                width: parent.width - 4
                                height: parent.height - 2
                                radius: 4
                                color: listRow.selected ? Theme.selection
                                       : (listHover.hovered ? Theme.elevated : Theme.surface)

                                Rectangle {
                                    visible: listRow.rowData.pinned
                                    x: 0
                                    y: 3
                                    width: 3
                                    height: parent.height - 6
                                    radius: 1.5
                                    color: Theme.warning
                                }
                            }

                            Item {
                                id: artwork

                                x: listCard.x + 8
                                y: listCard.y + (listCard.height - 36) / 2
                                width: listRow.rowData.swatch !== null ? 22 : 56
                                height: listRow.rowData.swatch !== null ? 22 : 36

                                Rectangle {
                                    anchors.fill: parent
                                    visible: listRow.rowData.swatch !== null
                                    radius: 3
                                    color: listRow.rowData.swatch
                                }

                                Rectangle {
                                    anchors.fill: parent
                                    visible: listRow.rowData.swatch === null
                                    radius: 3
                                    color: Theme.elevated

                                    Text {
                                        renderType: Text.NativeRendering
                                        anchors.centerIn: parent
                                        text: "NO THUMB"
                                        color: listRow.rowData.error ? Theme.warning : Theme.muted
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 9
                                        font.weight: Font.Normal
                                    }
                                }
                            }

                            Kirigami.Icon {
                                visible: listRow.rowData.pinned
                                x: listCard.x + listCard.width - 8 - 14
                                y: listCard.y + (listCard.height - 14) / 2
                                width: 14
                                height: 14
                                source: "pin"
                                color: Theme.warning
                            }

                            Text {
                                id: trailingText

                                anchors.right: parent.right
                                anchors.rightMargin: 8
                                anchors.verticalCenter: parent.verticalCenter
                                text: listRow.rowData.trailing
                                color: Theme.muted
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.xsFontSize
                            }

                            readonly property real contentLeft: listCard.x + 8
                                                   + (listRow.rowData.swatch !== null ? 22 : 56) + 8
                            readonly property real contentRight: listCard.x + listCard.width - 8
                                                   - (listRow.rowData.pinned ? 20 : 0)
                                                   - (listRow.rowData.trailing.length > 0
                                                      ? trailingText.implicitWidth + 8 : 0)

                            Text {
                                id: itemTitle

                                x: listRow.contentLeft
                                y: listRow.rowData.secondLine ? listCard.y
                                                              : listCard.y + (listCard.height - height) / 2
                                width: Math.min(implicitWidth,
                                                Math.max(0, listRow.contentRight - listRow.contentLeft))
                                height: listRow.rowData.secondLine ? listCard.height / 2 : implicitHeight
                                text: listRow.rowData.title
                                color: listRow.rowData.error ? Theme.errorText : Theme.text
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSize
                                font.weight: Font.DemiBold
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            Text {
                                x: listRow.rowData.secondLine
                                   ? listRow.contentLeft
                                   : itemTitle.x + itemTitle.width + 8
                                y: listRow.rowData.secondLine
                                   ? listCard.y + listCard.height / 2
                                   : listCard.y + (listCard.height - height) / 2
                                width: listRow.rowData.secondLine
                                       ? Math.max(0, listRow.contentRight - listRow.contentLeft)
                                       : Math.max(0, listRow.contentRight - x)
                                height: listRow.rowData.secondLine ? listCard.height / 2 : implicitHeight
                                visible: width > 0
                                text: listRow.rowData.subtitle
                                color: Theme.accent
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.xsFontSize
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            HoverHandler { id: listHover }
                            TapHandler {
                                onTapped: gallery.currentItem = listRow.rowIndex
                            }
                        }

                        Label {
                            anchors.centerIn: parent
                            visible: list.count === 0
                            text: qsTr("No matching items")
                            textStyle: "caption"
                        }
                    }
                }
            }

            // --- Interactive cards --------------------------------------------
            Item {
                id: secondPane

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 4
                    anchors.rightMargin: 4
                    spacing: Theme.space6

                    Label {
                        text: qsTr("InteractiveCardDelegate && BaseCardDelegate:")
                        Layout.fillWidth: true
                        elide: Text.ElideRight
                    }

                    ListView {
                        id: cardList

                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.preferredHeight: 1
                        clip: true
                        model: gallery.cards
                        spacing: 0
                        boundsBehavior: Flickable.StopAtBounds

                        ScrollBar.vertical: ScrollBar {}

                        delegate: Item {
                            id: entry

                            property var rowData: modelData
                            property int rowIndex: index
                            readonly property bool selected: rowIndex === gallery.currentCard

                            width: cardList.width
                            height: 52

                            Rectangle {
                                id: entryCard

                                x: 4
                                y: 2
                                width: parent.width - 8
                                height: parent.height - 4
                                radius: 4
                                color: entry.selected ? Theme.selection
                                       : (entryHover.hovered ? Theme.elevated : Theme.surface)
                                border.width: 1
                                border.color: entry.selected ? Theme.accent
                                                             : Theme.border
                            }

                            Rectangle {
                                x: entryCard.x
                                y: entryCard.y + 2
                                width: 4
                                height: entryCard.height - 4
                                radius: 2
                                color: entry.rowIndex % 2 === 0 ? Theme.success : Theme.accent
                            }

                            Rectangle {
                                id: cardThumb

                                x: entryCard.x + 8
                                y: entryCard.y + 8
                                width: 50
                                height: 36
                                radius: 3
                                color: Theme.surface
                                border.width: 1
                                border.color: Theme.border

                                Text {
                                    renderType: Text.NativeRendering
                                    anchors.centerIn: parent
                                    text: "MEDIA"
                                    color: Theme.muted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 9
                                }
                            }

                            Text {
                                renderType: Text.NativeRendering
                                x: cardThumb.x + cardThumb.width + 8
                                y: entryCard.y + 6
                                width: Math.max(20, entryCard.x + entryCard.width - 130 - x)
                                height: 20
                                text: entry.rowData.title
                                color: Theme.text
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSize
                                font.weight: Font.Bold
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            Text {
                                renderType: Text.NativeRendering
                                x: cardThumb.x + cardThumb.width + 8
                                y: entryCard.y + 26
                                width: Math.max(20, entryCard.x + entryCard.width - 130 - x)
                                height: 18
                                text: qsTr("Card Row %1  •  Interactive Area").arg(entry.rowIndex)
                                color: Theme.accent
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.xsFontSize
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            readonly property real actionY: entryCard.y + (entryCard.height - 24) / 2
                            readonly property real cardActionRight: entryCard.x + entryCard.width

                            Rectangle {
                                x: entry.cardActionRight - 56
                                y: entry.actionY
                                width: 52
                                height: 24
                                radius: 3
                                color: Theme.focused
                                border.width: 1
                                border.color: Theme.border

                                Kirigami.Icon {
                                    anchors.centerIn: parent
                                    width: 16
                                    height: 16
                                    source: "media-playback-start"
                                    color: Theme.text
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: Backend.announce(
                                        qsTr("Card action 'Play' fired on row %1").arg(entry.rowIndex))
                                }
                            }

                            Rectangle {
                                x: entry.cardActionRight - 88
                                y: entry.actionY
                                width: 28
                                height: 24
                                radius: 3
                                color: Theme.focused
                                border.width: 1
                                border.color: Theme.border

                                Kirigami.Icon {
                                    anchors.centerIn: parent
                                    width: 16
                                    height: 16
                                    source: "pin"
                                    color: Theme.text
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: Backend.announce(
                                        qsTr("Card action 'Pin' fired on row %1").arg(entry.rowIndex))
                                }
                            }

                            Rectangle {
                                x: entry.cardActionRight - 120
                                y: entry.actionY
                                width: 28
                                height: 24
                                radius: 3
                                color: Theme.focused
                                border.width: 1
                                border.color: Theme.border

                                Kirigami.Icon {
                                    anchors.centerIn: parent
                                    width: 16
                                    height: 16
                                    source: "edit-delete"
                                    color: Theme.text
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: Backend.announce(
                                        qsTr("Card action 'Delete' fired on row %1").arg(entry.rowIndex))
                                }
                            }

                            HoverHandler { id: entryHover }
                            TapHandler {
                                onTapped: gallery.currentCard = entry.rowIndex
                            }
                        }
                    }

                    ListView {
                        id: baseList

                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.preferredHeight: 1
                        clip: true
                        model: gallery.baseCards
                        spacing: 0
                        boundsBehavior: Flickable.StopAtBounds

                        ScrollBar.vertical: ScrollBar {}

                        delegate: Item {
                            id: baseCard

                            property var rowData: modelData
                            property int rowIndex: index

                            width: baseList.width
                            height: 48

                            Rectangle {
                                id: baseCardSurface

                                x: 2
                                y: 1
                                width: parent.width - 4
                                height: parent.height - 2
                                radius: 4
                                color: baseHover.hovered ? Theme.elevated : Theme.surface
                            }

                            Rectangle {
                                x: baseCardSurface.x
                                y: baseCardSurface.y + 2
                                width: 4
                                height: baseCardSurface.height - 4
                                radius: 2
                                color: baseCard.rowData.stripe
                            }

                            Rectangle {
                                id: baseThumb

                                x: baseCardSurface.x + 8
                                y: baseCardSurface.y + (baseCardSurface.height - 44) / 2
                                width: 36
                                height: 44
                                radius: 2
                                color: Theme.window

                                Text {
                                    renderType: Text.NativeRendering
                                    anchors.centerIn: parent
                                    text: "CARD"
                                    color: Theme.muted
                                    font.family: Theme.fontFamily
                                    font.pixelSize: 9
                                }
                            }

                            Kirigami.Icon {
                                visible: baseCard.rowData.pinned
                                x: baseCardSurface.x + baseCardSurface.width - 8 - 14
                                y: baseCardSurface.y + (baseCardSurface.height - 14) / 2
                                width: 14
                                height: 14
                                source: "pin"
                                color: Theme.text
                            }

                            Rectangle {
                                id: baseAction

                                x: baseCardSurface.x + baseCardSurface.width - 58
                                y: baseCardSurface.y + (baseCardSurface.height - 22) / 2
                                width: 50
                                height: 22
                                radius: 4
                                color: Theme.focused

                                Text {
                                    renderType: Text.NativeRendering
                                    anchors.centerIn: parent
                                    text: qsTr("Open")
                                    color: Theme.text
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.xsFontSize
                                    font.weight: Font.Bold
                                }
                                MouseArea {
                                    anchors.fill: parent
                                    cursorShape: Qt.PointingHandCursor
                                    onClicked: Backend.announce(
                                        qsTr("Card action 'Open' fired on row %1").arg(baseCard.rowIndex))
                                }
                            }

                            readonly property real contentLeft: baseThumb.x + baseThumb.width + 8
                            readonly property real contentRight: baseAction.x - 6
                            readonly property real contentWidth: Math.max(0, contentRight - contentLeft)

                            TextMetrics {
                                id: baseSubtitleMetrics
                                font: baseSubtitle.font
                                text: baseCard.rowData.meta
                            }

                            TextMetrics {
                                id: baseBadgeMetrics
                                font: baseBadgeLabel.font
                                text: baseCard.rowData.chip
                            }

                            readonly property real badgeWidth: baseBadgeMetrics.advanceWidth + 8
                            readonly property real subtitleWidth:
                                Math.min(baseSubtitleMetrics.advanceWidth + 4,
                                         Math.max(0, contentWidth - badgeWidth - 6))

                            Text {
                                renderType: Text.NativeRendering
                                x: baseCard.contentLeft
                                y: baseCardSurface.y
                                width: baseCard.contentWidth
                                height: baseCardSurface.height / 2
                                text: baseCard.rowData.title
                                color: Theme.text
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.fontSize
                                font.weight: Font.Bold
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            Text {
                                id: baseSubtitle
                                renderType: Text.NativeRendering
                                x: baseCard.contentLeft
                                y: baseCardSurface.y + baseCardSurface.height / 2
                                width: baseCard.subtitleWidth
                                height: baseCardSurface.height / 2
                                text: baseCard.rowData.meta
                                color: Theme.accent
                                font.family: Theme.fontFamily
                                font.pixelSize: Theme.xsFontSize
                                verticalAlignment: Text.AlignVCenter
                                elide: Text.ElideRight
                            }

                            Rectangle {
                                x: baseCard.contentLeft + baseCard.subtitleWidth + 6
                                y: baseCardSurface.y + baseCardSurface.height / 2
                                   + (baseCardSurface.height / 2 - 16) / 2
                                width: Math.min(baseCard.badgeWidth,
                                                Math.max(0, baseCard.contentRight - x))
                                height: 16
                                radius: 3
                                color: baseCard.rowData.tone === "danger"
                                       ? Theme.danger : Theme.success

                                Text {
                                    id: baseBadgeLabel
                                    renderType: Text.NativeRendering
                                    anchors.centerIn: parent
                                    text: baseCard.rowData.chip
                                    color: Theme.text
                                    font.family: Theme.fontFamily
                                    font.pixelSize: Theme.xsFontSize
                                    font.weight: Font.Bold
                                }
                            }

                            HoverHandler { id: baseHover }
                        }
                    }
                }
            }

            // --- Folders and the editable table -------------------------------
            Item {
                id: thirdPane

                ColumnLayout {
                    anchors.fill: parent
                    anchors.leftMargin: 4
                    spacing: Theme.space6

                    Label {
                        text: qsTr("Folders and items")
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Theme.controlHeight - 4
                        color: Theme.elevated

                        RowLayout {
                            anchors.fill: parent
                            spacing: 0

                            Label {
                                Layout.fillWidth: true
                                Layout.leftMargin: Theme.smallPadding
                                text: qsTr("Name")
                                textStyle: "caption"
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.preferredWidth: 84
                                text: qsTr("Count")
                                textStyle: "caption"
                                font.weight: Font.DemiBold
                            }
                            Label {
                                Layout.preferredWidth: 70
                                text: qsTr("Type")
                                textStyle: "caption"
                                font.weight: Font.DemiBold
                            }
                            Item { Layout.preferredWidth: 12 }
                        }
                    }

                    ListView {
                        id: folderList

                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.preferredHeight: 1
                        clip: true
                        model: gallery.folders
                        spacing: 0
                        boundsBehavior: Flickable.StopAtBounds

                        delegate: Rectangle {
                            id: folderRow

                            property var rowData: modelData
                            property int rowIndex: index

                            width: folderList.width
                            height: 26
                            color: rowIndex === gallery.currentFolder ? Theme.selection
                                  : (folderHover.hovered ? Theme.rowHover : "transparent")

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: 4 + folderRow.rowData.indent * 16
                                anchors.rightMargin: Theme.smallPadding
                                spacing: Theme.space6

                                Item {
                                    Layout.preferredWidth: 12
                                    Layout.preferredHeight: 12

                                    Canvas {
                                        anchors.fill: parent
                                        visible: folderRow.rowData.expander

                                        onPaint: {
                                            const ctx = getContext("2d")
                                            ctx.reset()
                                            ctx.strokeStyle = Theme.dimText
                                            ctx.lineWidth = 1.4
                                            ctx.lineCap = "round"
                                            ctx.lineJoin = "round"
                                            ctx.beginPath()
                                            ctx.moveTo(2, 4)
                                            ctx.lineTo(6, 8)
                                            ctx.lineTo(10, 4)
                                            ctx.stroke()
                                        }
                                    }
                                }

                                Kirigami.Icon {
                                    visible: folderRow.rowData.folder
                                    Layout.preferredWidth: 16
                                    Layout.preferredHeight: 16
                                    source: "folder"
                                    color: Theme.muted
                                }

                                Rectangle {
                                    visible: folderRow.rowData.checked
                                    Layout.preferredWidth: 12
                                    Layout.preferredHeight: 12
                                    radius: 2
                                    color: Theme.accent
                                    border.width: 1
                                    border.color: Theme.accent

                                    Text {
                                        anchors.centerIn: parent
                                        text: "✓"
                                        color: Theme.textOnAccent
                                        font.family: Theme.fontFamily
                                        font.pixelSize: 9
                                        font.weight: Font.Bold
                                    }
                                }

                                Label {
                                    Layout.fillWidth: true
                                    text: folderRow.rowData.name
                                    elide: Text.ElideRight
                                }
                                Label {
                                    text: folderRow.rowData.count
                                    textStyle: "caption"
                                }
                                Label {
                                    Layout.preferredWidth: 64
                                    text: folderRow.rowData.type
                                    textStyle: "caption"
                                    horizontalAlignment: Text.AlignRight
                                }
                            }

                            HoverHandler { id: folderHover }

                            TapHandler {
                                onTapped: gallery.currentFolder = folderRow.rowIndex
                            }
                        }
                    }

                    Label {
                        text: qsTr("Editable table cells:")
                    }

                    Table {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.preferredHeight: 1
                        columns: [
                            { title: qsTr("ID"), role: "id", width: 120 },
                            { title: qsTr("Title"), role: "title", editable: true },
                            { title: qsTr("Rating"), role: "rating", width: 81,
                              align: Text.AlignHCenter, editable: true },
                            { title: qsTr("Status"), role: "status", width: 96, editable: true,
                              options: ["Running", "Ended", "Completed", "Archived"] }
                        ]
                        rows: gallery.tableRows
                        onRowClicked: function (index) {
                            Backend.announce(qsTr("Selected %1").arg(gallery.tableRows[index].title))
                        }
                        onCellEdited: function (row, role, value) {
                            Backend.announce(qsTr("Edited %1 of row %2 to %3").arg(role).arg(row + 1).arg(value))
                        }
                    }
                }
            }
        }
    }
}
