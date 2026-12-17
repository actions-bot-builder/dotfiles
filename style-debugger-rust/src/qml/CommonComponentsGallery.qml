pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import CommonUi
import org.kde.kirigami as Kirigami
import style_debugger_rust as App

// Interactive counterpart of `CommonComponentsTab`: a master/detail browser
// beside a scrollable set of shared helpers and small workflow examples.
Item {
    id: page

    property string note: ""
    property string pathText: ""
    property var searchItems: [
        "The Last Garden", "Summer Roads", "Quiet City", "Blue Horizon", "The Long Weekend"
    ]
    readonly property var visibleSearchItems: {
        const query = searchInput.text.trim().toLocaleLowerCase()
        return query.length === 0 ? searchItems
                                  : searchItems.filter(item => item.toLocaleLowerCase().indexOf(query) >= 0)
    }

    AutoSaveBuffer {
        id: autoSaveBuffer
        debounceInterval: 1500
        commitHandler: function(key, value) {
            autosaveLabel.text = qsTr("Saved")
            App.Backend.announce(qsTr("Note saved"))
            return true
        }
    }

    StatusController {
        id: statusState
        defaultText: qsTr("Ready")
    }

    SplitterView {
        id: pageSplit

        anchors.fill: parent
        anchors.margins: Theme.smallPadding
        splitRatio: 0.47
        minimumPaneSize: 220

        Item {
            id: masterPane

            MasterDetailView {
                id: masterDetail

                objectName: "commonComponentsMasterDetail"
                anchors.fill: parent
                searchPlaceholder: qsTr("Search records…")
                debounceMs: 120
                statusFormat: ""
                model: page.records
                initialCurrentIndex: -1

                Component.onCompleted: {
                    splitter.splitRatio = 0.46
                    listView.delegate = compactRecordDelegate
                }

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: Theme.space8
                    spacing: Theme.space8

                    Label {
                        Layout.fillWidth: true
                        text: masterDetail.currentItem
                              ? masterDetail.currentItem.title : qsTr("Select a record")
                        color: Theme.accent
                        font.pixelSize: Theme.mdFontSize
                        font.weight: Font.Bold
                        wrapMode: Text.Wrap
                    }

                    TextArea {
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        readOnly: true
                        wrapMode: TextEdit.Wrap
                        text: masterDetail.currentItem
                              ? masterDetail.currentItem.description : ""
                        Accessible.name: qsTr("Selected record details")
                    }
                }
            }
        }

        QQC.ScrollView {
            id: examplesScroll

            clip: true
            contentWidth: examplesColumn.implicitWidth
            contentHeight: examplesColumn.implicitHeight

            ScrollBar.vertical: ScrollBar { policy: QQC.ScrollBar.AlwaysOn }

            ColumnLayout {
                id: examplesColumn

                x: Theme.smallPadding
                y: Theme.smallPadding
                width: examplesScroll.availableWidth - 2 * Theme.smallPadding
                spacing: Theme.space12

                GroupBox {
                    title: qsTr("Suggested tags")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true

                        TagChipEditor {
                            Layout.fillWidth: true
                            tags: [qsTr("Favorites"), qsTr("Watch later"), qsTr("Animation")]
                            suggestions: [qsTr("Favorites"), qsTr("Watch later"), qsTr("Animation"),
                                          qsTr("Drama"), qsTr("Classic"), qsTr("Family")]
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Custom tags")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true

                        TagChipEditor {
                            Layout.fillWidth: true
                            tags: [qsTr("Recently added"), qsTr("Award winner")]
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Read-only tags")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true

                        TagChipEditor {
                            Layout.fillWidth: true
                            editable: false
                            tags: [qsTr("Classics"), qsTr("Award winners"), qsTr("Staff picks")]
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Notes")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true
                        spacing: Theme.space4

                        Label {
                            text: qsTr("Notes")
                            textStyle: "section"
                        }

                        Label {
                            Layout.fillWidth: true
                            text: qsTr("Drag the dotted grip handle below to expand or shrink")
                            textStyle: "caption"
                            font.italic: true
                            wrapMode: Text.Wrap
                        }

                        ResizableTextArea {
                            Layout.fillWidth: true
                            preferredHeight: 100
                            text: "~/Videos/Example Show\n~/Videos/Example Movie\n~/Downloads/Media"
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Path")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true

                        TextField {
                            id: pathField
                            Layout.fillWidth: true
                            placeholderText: qsTr("Type path (e.g. ~/ or /tmp/) and press Tab to autocomplete…")
                            text: page.pathText
                            onTextEdited: page.pathText = text
                        }
                    }

                    PathCompleter {
                        target: pathField
                    }
                }

                GroupBox {
                    title: qsTr("Auto save")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true
                        spacing: Theme.space4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space4

                            TextField {
                                Layout.fillWidth: true
                                placeholderText: qsTr("Write a note")
                                onTextChanged: {
                                    autoSaveBuffer.stage("demo-key", text)
                                    autosaveLabel.text = qsTr("Saving…")
                                }
                            }

                            Button {
                                text: qsTr("Save now")
                                compact: true
                                onClicked: autoSaveBuffer.flushNow()
                            }
                        }

                        Label {
                            id: autosaveLabel
                            Layout.fillWidth: true
                            text: qsTr("Ready")
                            textStyle: "caption"
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Status")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true
                        spacing: Theme.space6

                        Label {
                            Layout.fillWidth: true
                            text: statusState.statusText
                            color: statusState.statusColor
                            font.pixelSize: Theme.xsFontSize
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space6

                            Button {
                                text: qsTr("Success")
                                Layout.fillWidth: true
                                onClicked: statusState.showSuccess(qsTr("Changes saved."), 2000)
                            }
                            Button {
                                text: qsTr("Warning")
                                Layout.fillWidth: true
                                onClicked: statusState.showWarning(qsTr("Some artwork is missing."), 2000)
                            }
                            Button {
                                text: qsTr("Error")
                                Layout.fillWidth: true
                                onClicked: statusState.showError(qsTr("Connection refused."), 2000)
                            }
                            Button {
                                text: qsTr("Neutral")
                                Layout.fillWidth: true
                                onClicked: statusState.showNeutral(qsTr("No changes to save."), 2000)
                            }
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Search")
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.space8

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true
                        spacing: Theme.space4

                        SearchField {
                            id: searchInput
                            objectName: "commonComponentsSearch"
                            Layout.fillWidth: true
                            placeholderText: qsTr("Filter records")
                            debounceMs: 0
                            Keys.onPressed: event => searchController.handleSearchKey(event)
                        }

                        ListView {
                            id: searchList
                            objectName: "commonComponentsSearchList"
                            Layout.fillWidth: true
                            Layout.preferredHeight: 150
                            clip: true
                            model: page.visibleSearchItems
                            currentIndex: -1
                            boundsBehavior: Flickable.StopAtBounds
                            Keys.onPressed: event => searchController.handleListKey(event)

                            delegate: ListItem {
                                id: searchRow
                                required property string modelData
                                required property int index
                                width: searchList.width
                                title: modelData
                                rowHeight: Theme.listRowHeightCompact
                                selected: index === searchList.currentIndex

                                TapHandler {
                                    onTapped: searchList.currentIndex = searchRow.index
                                }
                            }
                        }

                        SearchListController {
                            id: searchController
                            searchField: searchInput
                            listView: searchList
                            onActivated: (index) => App.Backend.announce(qsTr("Selected row %1").arg(index))
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Inset panels")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.left: parent.left
                        anchors.right: parent.right
                        Layout.fillWidth: true
                        spacing: Theme.space8

                        InsetPanel {
                            Layout.fillWidth: true

                            Kirigami.Icon {
                                source: "dialog-information"
                                color: Theme.info
                                implicitWidth: 16
                                implicitHeight: 16
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Label {
                                Layout.fillWidth: true
                                text: qsTr("Media index is up to date")
                                textStyle: "caption"
                            }
                            Button {
                                text: qsTr("Details")
                                icon.name: "view-list-details"
                                compact: true
                                variant: "flat"
                            }
                        }

                        InsetPanel {
                            Layout.fillWidth: true

                            Kirigami.Icon {
                                source: "folder-open"
                                color: Theme.muted
                                implicitWidth: 16
                                implicitHeight: 16
                                Layout.alignment: Qt.AlignVCenter
                            }
                            Label {
                                text: qsTr("Media folder")
                                textStyle: "caption"
                                font.weight: Font.Bold
                            }
                            Rectangle {
                                Layout.minimumWidth: 1
                                Layout.maximumWidth: 1
                                Layout.fillHeight: true
                                color: Theme.borderSubtle
                            }
                            Label {
                                Layout.fillWidth: true
                                text: "~/Videos"
                                textStyle: "caption"
                            }
                            Button {
                                text: qsTr("Browse")
                                icon.name: "folder-open"
                                compact: true
                                variant: "flat"
                            }
                        }

                        InsetPanel {
                            Layout.fillWidth: true

                            Button {
                                text: qsTr("Refresh")
                                icon.name: "view-refresh"
                                compact: true
                                variant: "flat"
                            }
                            Rectangle {
                                Layout.minimumWidth: 1
                                Layout.maximumWidth: 1
                                Layout.fillHeight: true
                                color: Theme.borderSubtle
                            }
                            Button {
                                text: qsTr("Rebuild index")
                                icon.name: "view-refresh"
                                compact: true
                                variant: "flat"
                            }
                            Rectangle {
                                Layout.minimumWidth: 1
                                Layout.maximumWidth: 1
                                Layout.fillHeight: true
                                color: Theme.borderSubtle
                            }
                            Button {
                                text: qsTr("Settings")
                                icon.name: "configure"
                                compact: true
                                variant: "flat"
                            }
                        }
                    }
                }

                Item { Layout.fillHeight: true; implicitHeight: Theme.space12 }
            }
        }
    }

    readonly property var records: {
        const rows = []
        for (let index = 1; index <= 24; ++index) {
            rows.push({
                title: qsTr("Document Record #%1").arg(index),
                description: qsTr("Details for record #%1.\n\nThis record is ready for review.").arg(index)
            })
        }
        return rows
    }

    Component {
        id: compactRecordDelegate

        Item {
            id: recordRow
            required property int index
            required property var modelData
            width: masterDetail.listView.width
            height: Tokens.geometryControlHeightPx

            ListItem {
                anchors.fill: parent
                title: recordRow.modelData.item.title
                subtitle: recordRow.modelData.item.subtitle || ""
                selected: recordRow.index === masterDetail.listView.currentIndex
                alternate: recordRow.index % 2 === 1
                rowHeight: Tokens.geometryControlHeightPx
            }

            TapHandler {
                onTapped: masterDetail.listView.currentIndex = recordRow.index
            }
        }
    }
}
