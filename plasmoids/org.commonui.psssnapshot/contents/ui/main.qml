// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore

import CommonUi 1.0 as UI

PlasmoidItem {
    id: root

    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground

    property var rows: []
    property string searchText: ""
    property real swapTotalKib: 0
    property real swapUsedKib: 0
    property real ramTotalKib: 0
    property real ramUsedKib: 0
    readonly property var filteredRows: {
        const query = root.searchText.trim().toLowerCase()
        if (!query)
            return root.rows
        return root.rows.filter(row => root.displayName(row).toLowerCase().includes(query))
    }
    // A snapshot is being read; also used by the empty list's placeholder.
    readonly property bool busy: dataSource.manualBusy
    readonly property bool hasError: status.length > 0 || clipboardError.length > 0
    readonly property int swapPercent: root.swapTotalKib > 0
        ? Math.round(root.swapUsedKib * 100 / root.swapTotalKib) : 0
    readonly property color swapColor: root.swapPercent > 90 ? UI.Theme.danger
        : (root.swapPercent > 60 ? UI.Theme.warning : UI.Theme.accent)
    // Numeric column shared by the header and each row's memory values.
    readonly property int valueColumnWidth: UI.Theme.space48 + UI.Theme.space8
    property string status: ""
    property string clipboardError: ""
    readonly property string consumerId: "psssnapshot-" + Date.now() + "-" + Math.random().toString(36).slice(2)

    UI.WatcherDataSource {
        id: dataSource
        source: "psssnapshot"
        onDataChanged: root.applySnapshot(data)
        onErrorChanged: root.status = error
    }

    function applySnapshot(data) {
        if (!dataSource.loaded)
            return
        try {
            if (!data || !Array.isArray(data.rows)
                    || typeof data.swap_total !== "number" || !Number.isFinite(data.swap_total)
                    || typeof data.swap_used !== "number" || !Number.isFinite(data.swap_used))
                throw new Error("Invalid snapshot export: expected rows and swap totals")
            if ((data.ram_total !== undefined && (typeof data.ram_total !== "number" || !Number.isFinite(data.ram_total)))
                    || (data.ram_used !== undefined && (typeof data.ram_used !== "number" || !Number.isFinite(data.ram_used)))
                    || (data.ram_total !== undefined && data.ram_used === undefined)
                    || (data.ram_used !== undefined && data.ram_total === undefined))
                throw new Error("Invalid snapshot export: malformed RAM totals")
            if (data.rows.some(row => !row || typeof row.name !== "string"
                    || typeof row.application !== "string" || typeof row.executable !== "string"
                    || typeof row.path !== "string"
                    || typeof row.pss !== "number" || !Number.isFinite(row.pss)
                    || typeof row.uss !== "number" || !Number.isFinite(row.uss)
                    || typeof row.rss !== "number" || !Number.isFinite(row.rss)
                    || typeof row.swap !== "number" || !Number.isFinite(row.swap)))
                throw new Error("Invalid snapshot export: malformed process row")
            if (JSON.stringify(root.rows) !== JSON.stringify(data.rows))
                root.rows = data.rows
            if (root.swapTotalKib !== data.swap_total)
                root.swapTotalKib = data.swap_total
            if (root.swapUsedKib !== data.swap_used)
                root.swapUsedKib = data.swap_used
            const ramTotal = data.ram_total !== undefined ? data.ram_total : 0
            const ramUsed = data.ram_used !== undefined ? data.ram_used : 0
            if (root.ramTotalKib !== ramTotal)
                root.ramTotalKib = ramTotal
            if (root.ramUsedKib !== ramUsed)
                root.ramUsedKib = ramUsed
            root.status = dataSource.error
        } catch (e) {
            status = String(e)
        }
    }

    readonly property real totalPss: rows.reduce(function(sum, row) { return sum + row.pss }, 0)

    function displayName(row) {
        if (row.application && row.executable && row.application !== row.executable)
            return row.application + " (" + row.executable + ")"
        return row.name
    }

    function memory(kib) {
        return kib === 0 ? "0" : (kib / 1048576).toFixed(2)
    }

    function usedRamText() {
        return root.ramTotalKib > 0 ? (root.ramUsedKib / 1048576).toFixed(1) + " GB" : "—"
    }

    function copySnapshot() {
        if (!rows || rows.length === 0) return
        try {
            var lines = []
            for (var i = 0; i < rows.length; i++) {
                lines.push(root.displayName(rows[i]) + "\t"
                    + root.memory(rows[i].uss) + "\t"
                    + root.memory(rows[i].pss) + "\t"
                    + root.memory(rows[i].rss) + "\t"
                    + root.memory(rows[i].swap))
            }
            var text = lines.join("\n")
            dataSource.copyText(text)
            root.clipboardError = ""
        } catch (e) {
            root.clipboardError = String(e)
        }
    }

    property bool subscriptionActive: false
    property bool componentReady: false

    function syncSubscription() {
        if (!componentReady || expanded === subscriptionActive)
            return
        subscriptionActive = expanded
        if (subscriptionActive) {
            dataSource.subscribePss(root.consumerId)
        } else {
            dataSource.unsubscribePss(root.consumerId)
        }
    }

    Component.onCompleted: {
        componentReady = true
        syncSubscription()
    }

    Component.onDestruction: {
        if (subscriptionActive) {
            subscriptionActive = false
            dataSource.unsubscribePss(root.consumerId)
        }
    }

    onExpandedChanged: syncSubscription()

    Timer {
        interval: 15000
        running: root.expanded
        repeat: true
        onTriggered: dataSource.renewPss(root.consumerId)
    }

    // watchers.service starts after graphical-session.target, so a restored
    // applet can subscribe before the daemon owns org.dotfiles.Watchers. A
    // failed subscribe is retried instead of leaving its error in the card
    // until the widget is collapsed and expanded again.
    Timer {
        interval: 2000
        running: root.expanded && dataSource.actionError.length > 0
        repeat: true
        onTriggered: dataSource.subscribePss(root.consumerId)
    }

    compactRepresentation: MouseArea {
        id: compactMouse
        hoverEnabled: true
        cursorShape: Qt.PointingHandCursor
        onClicked: root.expanded = !root.expanded

        Rectangle {
            anchors.fill: parent
            anchors.margins: UI.Theme.space2
            radius: UI.Theme.smallRadius
            color: compactMouse.pressed ? UI.Theme.pressed
                : (root.expanded ? UI.Theme.selection
                : (compactMouse.containsMouse ? UI.Theme.elevated : "transparent"))
            border.width: root.expanded || compactMouse.containsMouse ? UI.Theme.borderWidth : 0
            border.color: root.expanded ? UI.Theme.accent : UI.Theme.border

            Image {
                anchors.centerIn: parent
                width: Math.min(parent.width - UI.Theme.space6, UI.Theme.controlHeight)
                height: Math.min(parent.height - UI.Theme.space6, UI.Theme.controlHeight)
                sourceSize.width: 44
                sourceSize.height: 44
                fillMode: Image.PreserveAspectFit
                source: UI.Theme.iconUrl("memory.svg")
            }
        }
    }

    fullRepresentation: UI.Panel {
        Layout.minimumWidth: 460
        Layout.minimumHeight: 280
        Layout.preferredWidth: 560
        Layout.preferredHeight: 500

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: UI.Theme.padding
            spacing: UI.Theme.spacing

            RowLayout {
                Layout.fillWidth: true
                spacing: UI.Theme.spacing

                UI.Header {
                    Layout.fillWidth: true
                    title: "RAM Snapshot"
                    iconSource: UI.Theme.iconUrl("memory.svg")
                }

                UI.Button {
                    id: snapshotBtn
                    text: "Snapshot"
                    icon.name: "edit-copy"
                    icon.source: UI.Theme.iconUrl("copy.svg")
                    variant: "accent"
                    enabled: root.rows.length > 0
                    onClicked: root.copySnapshot()
                }
            }

            UI.Card {
                Layout.fillWidth: true
                implicitHeight: UI.Theme.space48 + UI.Theme.space24
                radius: UI.Theme.radius

                RowLayout {
                    anchors.fill: parent
                    anchors.margins: UI.Theme.padding

                    ColumnLayout {
                        spacing: UI.Theme.space2
                        Layout.fillWidth: true

                        Text {
                            text: "ATTRIBUTABLE RAM"
                            color: UI.Theme.muted
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xxsFontSize
                            font.letterSpacing: 0.8
                        }
                        Text {
                            text: root.rows.length ? (Math.round(root.totalPss / 1048576) + " GB") : "—"
                            color: UI.Theme.accent
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xxlFontSize
                            font.weight: Font.DemiBold
                        }
                    }

                    ColumnLayout {
                        spacing: UI.Theme.space2
                        Layout.fillWidth: true

                        Text {
                            text: "USED RAM"
                            color: UI.Theme.muted
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xxsFontSize
                            font.letterSpacing: 0.8
                            Layout.alignment: Qt.AlignHCenter
                        }
                        Text {
                            text: root.usedRamText()
                            color: UI.Theme.accent
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xxlFontSize
                            font.weight: Font.DemiBold
                            Layout.alignment: Qt.AlignHCenter
                        }
                    }

                    ColumnLayout {
                        spacing: UI.Theme.space2
                        Layout.fillWidth: true

                        Text {
                            text: "SWAP"
                            color: UI.Theme.muted
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xxsFontSize
                            font.letterSpacing: 0.8
                            Layout.alignment: Qt.AlignRight
                        }
                        Text {
                            text: root.swapPercent + "%"
                            color: root.swapColor
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xxlFontSize
                            font.weight: Font.DemiBold
                            Layout.alignment: Qt.AlignRight
                        }
                    }
                }
            }

            UI.Card {
                Layout.fillWidth: true
                Layout.fillHeight: true
                radius: UI.Theme.radius

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: UI.Theme.borderWidth
                    spacing: 0

                    UI.SearchField {
                        id: filterField
                        Layout.fillWidth: true
                        Layout.margins: UI.Theme.space8
                        compact: true
                        placeholderText: qsTr("Filter by process name")
                        Accessible.name: qsTr("Filter processes by name")
                        text: root.searchText
                        onSearchQueued: (query) => root.searchText = query
                    }

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: UI.Theme.tableHeaderHeight
                        color: UI.Theme.tableHeaderBg

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: UI.Theme.tableCellInsetHorizontal
                            anchors.rightMargin: UI.Theme.space12 + list.scrollbarGutter

                            Text {
                                text: "APPLICATION"
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                                Layout.fillWidth: true
                            }
                            Text {
                                text: "USS"
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                                Layout.preferredWidth: root.valueColumnWidth
                                horizontalAlignment: Text.AlignRight
                            }
                            Text {
                                text: "PSS"
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                                Layout.preferredWidth: root.valueColumnWidth
                                horizontalAlignment: Text.AlignRight
                            }
                            Text {
                                text: "RSS"
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                                Layout.preferredWidth: root.valueColumnWidth
                                horizontalAlignment: Text.AlignRight
                            }
                            Text {
                                text: "SWAP"
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                                Layout.preferredWidth: root.valueColumnWidth
                                horizontalAlignment: Text.AlignRight
                            }
                        }

                        Rectangle {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            height: UI.Theme.borderWidth
                            color: UI.Theme.tableHeaderBorder
                        }
                    }

                    ListView {
                        id: list
                        readonly property real scrollbarGutter: listScroll.visible && listScroll.size < 1.0
                            ? listScroll.width : 0
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        model: root.filteredRows

                        QQC.ScrollBar.vertical: UI.ScrollBar {
                            id: listScroll
                        }

                        delegate: Rectangle {
                            required property var modelData
                            required property int index
                            width: list.width - list.scrollbarGutter
                            height: UI.Theme.listRowHeightMedium
                            color: index % 2 ? UI.Theme.tableRowAlternateBg : UI.Theme.surface

                            Rectangle {
                                anchors.fill: parent
                                visible: hover.hovered
                                color: UI.Theme.rowHover
                            }

                            HoverHandler { id: hover }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: UI.Theme.tableCellInsetHorizontal
                                anchors.rightMargin: UI.Theme.space12

                                Text {
                                    text: root.displayName(modelData)
                                    textFormat: Text.PlainText
                                    color: UI.Theme.text
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.fontSize
                                    elide: Text.ElideRight
                                    Layout.fillWidth: true
                                }
                                Text {
                                    text: root.memory(modelData.uss)
                                    color: UI.Theme.text
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smFontSize
                                    Layout.preferredWidth: root.valueColumnWidth
                                    horizontalAlignment: Text.AlignRight
                                }
                                Text {
                                    text: root.memory(modelData.pss)
                                    color: UI.Theme.accent
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smFontSize
                                    Layout.preferredWidth: root.valueColumnWidth
                                    horizontalAlignment: Text.AlignRight
                                }
                                Text {
                                    text: root.memory(modelData.rss)
                                    color: UI.Theme.text
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smFontSize
                                    Layout.preferredWidth: root.valueColumnWidth
                                    horizontalAlignment: Text.AlignRight
                                }
                                Text {
                                    text: root.memory(modelData.swap)
                                    color: UI.Theme.text
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smFontSize
                                    Layout.preferredWidth: root.valueColumnWidth
                                    horizontalAlignment: Text.AlignRight
                                }
                            }

                        }

                        Text {
                            anchors.centerIn: parent
                            visible: !root.filteredRows.length
                            text: root.busy ? "Reading process memory…"
                                : (root.rows.length
                                    ? "No processes match that name"
                                    : "No process data available")
                            color: UI.Theme.muted
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.fontSize
                        }
                    }
                }
            }

            UI.AlertCard {
                Layout.fillWidth: true
                visible: root.hasError
                messages: [root.status, root.clipboardError]
                    .filter(message => message.length > 0)
            }
        }
    }
}
