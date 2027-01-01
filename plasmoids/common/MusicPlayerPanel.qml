pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Effects
import QtQuick.Window
import QtQuick.Layouts
import QtQuick.Controls as QQC

import CommonUi 1.0 as UI
import "PlayerUtils.js" as PlayerUtils

// The one and only musicplayer panel. The desktop widget and the taskbar popup
// both instantiate this file, so there is a single layout to maintain and the
// two surfaces cannot drift apart.
//
// It mirrors the app window: album art on the left, then two rows on the right
// (transport group and song, then the seekable
// waveform), and below them the playlist pane beside the track table.
UI.Panel {
    id: root
    showInsetShadow: false
    border.color: "transparent"

    /// Sharing.PlayerBridge instance owned by the host plasmoid.
    required property var player
    property string noCoverSource: ""
    property string searchText: ""
    property var recentSearches: []
    property string selectedTrackPath: ""
    // Rows shown by the track ListView, already filtered and sorted by the app.
    property var trackRows: []
    property string _lastPlaylistName: ""
    property string _lastSearchQuery: ""
    readonly property int sortColumn: player ? Number(player.sortColumn) : -1
    readonly property int sortOrder: player ? Number(player.sortOrder) : Qt.AscendingOrder

    readonly property int panelPreferredWidth: 780
    readonly property int panelPreferredHeight: 820

    // The desktop widget is freely resizable. Collapse secondary sections as
    // the available area shrinks so the widget never needs a large hard floor.
    readonly property real effectiveWidth: width > 0 ? width : panelPreferredWidth
    readonly property real effectiveHeight: height > 0 ? height : panelPreferredHeight
    readonly property bool compactWidth: effectiveWidth < 620
    readonly property bool compactHeight: effectiveHeight < 420
    readonly property bool showTrackSection: effectiveHeight >= 200
    readonly property bool showPlaylistPane: !compactWidth && !compactHeight
    readonly property bool showSearchField: showTrackSection && effectiveHeight >= 220
    readonly property bool showWaveform: effectiveHeight >= 150
    readonly property bool showAlbumArt: effectiveWidth >= 300 && effectiveHeight >= 180
    readonly property bool showAbRepeatButton: effectiveWidth >= 520
    readonly property bool showArtistColumn: effectiveWidth >= 440
    readonly property bool showLinksColumn: effectiveWidth >= 520
    readonly property bool showDateColumn: effectiveWidth >= 360
    readonly property int artworkSize: {
        if (effectiveHeight < 300 || effectiveWidth < 360)
            return 64
        if (effectiveHeight < 420 || effectiveWidth < 480)
            return 80
        return 112
    }
    readonly property int topContentHeight: {
        if (showAlbumArt)
            return artworkSize
        if (showWaveform)
            return UI.Theme.controlHeight + UI.Theme.space6 + UI.Theme.space48
        return UI.Theme.controlHeight
    }
    readonly property var completionEntries: Array.from(recentSearches || [])
        .concat(PlayerUtils.searchSuggestions(player ? player.tracks : []))

    // The running C++ table sends rows already filtered (including artist
    // aliases and hidden folders) and in its displayed order. Rendering that
    // list directly keeps the plasmoid on the same filter logic as the app;
    // filtering again in QML would drop alias matches.
    readonly property var filteredRows: trackRows
    readonly property var sortedRows: filteredRows
    readonly property bool librarySelected: !player || player.playlistName.length === 0
    readonly property int displayedSortColumn: librarySelected ? sortColumn : -1
    readonly property int dateColumnWidth: Math.ceil(Math.max(
        dateIsoMetrics.width,
        dateRelativeMetrics.width,
        dateHeaderMetrics.width + (displayedSortColumn === 7 ? UI.Theme.space16 : 0)))

    readonly property string nowPlayingText: {
        if (!player || !player.isPlayerActive || player.title.length === 0)
            return qsTr("No Track Loaded")
        return player.artist.length > 0 ? player.artist + " — " + player.title : player.title
    }
    TextMetrics {
        id: dateIsoMetrics
        font.family: UI.Theme.fontFamily
        font.pixelSize: UI.Theme.xxsFontSize
        text: "2026-12-31"
    }

    TextMetrics {
        id: dateRelativeMetrics
        font.family: UI.Theme.fontFamily
        font.pixelSize: UI.Theme.xxsFontSize
        text: "Yesterday"
    }

    TextMetrics {
        id: dateHeaderMetrics
        font.family: UI.Theme.fontFamily
        font.pixelSize: UI.Theme.xxsFontSize
        font.weight: Font.DemiBold
        text: "DATE"
    }

    // Keep an incremental model so payload updates preserve the ListView's
    // current scroll position and any active scrollbar drag.
    ListModel {
        id: trackListModel
    }

    function syncTrackListModel(targetCount) {
        const currentCount = trackListModel.count
        if (targetCount <= 0) {
            trackListModel.clear()
            return
        }
        if (targetCount < currentCount) {
            trackListModel.remove(targetCount, currentCount - targetCount)
        } else if (targetCount > currentCount) {
            const batch = []
            for (let i = currentCount; i < targetCount; ++i)
                batch.push({ "_row": i })
            trackListModel.append(batch)
        }
    }

    function scrollListByWheel(list, wheel) {
        const pixelDelta = Number(wheel.pixelDelta.y) || 0
        const angleDelta = Number(wheel.angleDelta.y) || 0
        const delta = pixelDelta !== 0
            ? pixelDelta
            : angleDelta * UI.Theme.listRowHeightCompact * 3 / 120
        if (delta === 0)
            return
        list.contentY = Math.max(0, Math.min(list.contentHeight - list.height,
                                             list.contentY - delta))
        wheel.accepted = true
    }

    function syncTrackListRows() {
        const rows = root.player && root.player.tracks ? root.player.tracks : []
        if (rows === trackRows)
            return
        root.trackRows = rows
        root.syncTrackListModel(rows.length)
    }

    Connections {
        target: root.player
        ignoreUnknownSignals: true
        function onSearchQueryChanged() {
            const nextQuery = String(root.player.searchQuery || "")
            root.searchText = nextQuery
            if (nextQuery !== root._lastSearchQuery) {
                root._lastSearchQuery = nextQuery
                if (trackList) {
                    trackList.cancelFlick()
                    trackList.contentY = 0
                }
            }
        }
        function onPlaylistNameChanged() {
            const nextPlaylist = String(root.player.playlistName || "")
            if (nextPlaylist !== root._lastPlaylistName) {
                root._lastPlaylistName = nextPlaylist
                if (trackList) {
                    trackList.cancelFlick()
                    trackList.contentY = 0
                }
            }
        }
        function onTracksChanged() {
            root.syncTrackListRows()
        }
    }

    onPlayerChanged: {
        _lastPlaylistName = String(root.player ? (root.player.playlistName || "") : "")
        _lastSearchQuery = String(root.player ? (root.player.searchQuery || "") : "")
        syncTrackListRows()
    }

    Component.onCompleted: {
        if (root.player) {
            _lastPlaylistName = String(root.player.playlistName || "")
            _lastSearchQuery = String(root.player.searchQuery || "")
            searchText = _lastSearchQuery
        }
        root.syncTrackListRows()
    }

    function rememberSearch(query) {
        const value = String(query || "").trim()
        if (value.length === 0)
            return
        const folded = value.toLocaleLowerCase()
        const previous = Array.from(recentSearches || [])
        recentSearches = [value].concat(previous.filter(item =>
            String(item).toLocaleLowerCase() !== folded)).slice(0, 40)
    }

    function toggleTrackSort(column) {
        if (!librarySelected)
            return
        const nextOrder = sortColumn === column
            ? (sortOrder === Qt.AscendingOrder ? Qt.DescendingOrder : Qt.AscendingOrder)
            : Qt.AscendingOrder
        if (root.player && root.player.setLibrarySort)
            root.player.setLibrarySort(column, nextOrder)
    }

    color: UI.Theme.window
    radius: UI.Theme.radius
    border.width: UI.Theme.borderWidth
    border.color: UI.Theme.border

    implicitWidth: panelPreferredWidth
    implicitHeight: panelPreferredHeight
    Layout.minimumWidth: 220
    Layout.minimumHeight: 120
    Layout.preferredWidth: panelPreferredWidth
    Layout.preferredHeight: panelPreferredHeight

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: UI.Theme.padding
        spacing: UI.Theme.spacing

        // Album art, then the transport rows to its right.
        RowLayout {
            objectName: "musicPlayerPanelTopRow"
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: 0
            Layout.preferredHeight: root.topContentHeight
            spacing: UI.Theme.space12

            Rectangle {
                objectName: "musicPlayerPanelArtwork"
                visible: root.showAlbumArt
                Layout.preferredWidth: root.artworkSize
                Layout.preferredHeight: root.artworkSize
                radius: UI.Theme.smallRadius
                color: UI.Theme.elevated
                border.width: 2
                border.color: UI.Theme.border
                clip: true

                Rectangle {
                    anchors.fill: parent
                    anchors.margins: 2
                    radius: Math.max(0, UI.Theme.smallRadius - 2)
                    color: "transparent"
                    clip: true

                    Image {
                        id: coverImage
                        objectName: "musicPlayerPanelAlbumArt"
                        anchors.fill: parent
                        source: PlayerUtils.artworkSource(root.player ? root.player.artUrl : "",
                                                          root.player ? root.player.isPlayerActive : false,
                                                          root.noCoverSource)
                        fillMode: Image.PreserveAspectCrop
                        sourceSize.width: Math.max(1, Math.round(root.artworkSize * Screen.devicePixelRatio))
                        sourceSize.height: Math.max(1, Math.round(root.artworkSize * Screen.devicePixelRatio))
                        asynchronous: false
                        visible: status === Image.Ready
                    }

                    UI.Label {
                        anchors.centerIn: parent
                        visible: !coverImage.visible
                        text: "♫"
                        font.pixelSize: UI.Theme.titleFontSize
                        color: root.player && root.player.isPlaying ? UI.Theme.accent : UI.Theme.dimText
                    }
                }

                MouseArea {
                    anchors.fill: parent
                    cursorShape: Qt.PointingHandCursor
                    onClicked: if (root.player) root.player.openWindow()
                    Accessible.name: qsTr("Show Music Player Window")
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: 0
                Layout.preferredHeight: root.topContentHeight
                Layout.maximumHeight: root.topContentHeight
                spacing: UI.Theme.space6

                RowLayout {
                    Layout.fillWidth: true
                    Layout.minimumWidth: 0
                    spacing: UI.Theme.space8

                    // The app's connected transport group: prev, play/pause,
                    // next share their inner corners and read as one control.
                    RowLayout {
                        spacing: 0

                        UI.Button {
                            objectName: "prevButton"
                            segmentPosition: 1
                            compact: true
                            Layout.preferredWidth: 34
                            icon.name: "media-skip-backward"
                            onClicked: if (root.player) root.player.prevTrack()
                            Accessible.name: qsTr("Previous Track")
                        }

                        UI.Button {
                            objectName: "playPauseButton"
                            segmentPosition: 2
                            compact: true
                            Layout.preferredWidth: 42
                            variant: root.player && root.player.isPlaying ? "danger" : "success"
                            icon.name: root.player && root.player.isPlaying
                                ? "media-playback-pause" : "media-playback-start"
                            onClicked: if (root.player) root.player.togglePlayPause()
                            Accessible.name: root.player && root.player.isPlaying ? qsTr("Pause") : qsTr("Play")
                        }

                        UI.Button {
                            objectName: "nextButton"
                            segmentPosition: 3
                            compact: true
                            Layout.preferredWidth: 34
                            icon.name: "media-skip-forward"
                            onClicked: if (root.player) root.player.nextTrack()
                            Accessible.name: qsTr("Next Track")
                        }
                    }

                    UI.SegmentedButtonGroup {
                        id: repeatModeGroup
                        objectName: "repeatModeGroup"
                        Layout.minimumWidth: 0
                        checkedIndex: root.player ? root.player.repeatMode : 0
                        onButtonClicked: function(index) {
                            checkedIndex = index
                            if (root.player)
                                root.player.setRepeatMode(index)
                        }

                        Connections {
                            target: root.player
                            function onRepeatModeChanged() {
                                repeatModeGroup.checkedIndex = root.player.repeatMode
                            }
                        }

                        UI.Button {
                            text: qsTr("Off")
                            Accessible.name: qsTr("Repeat Off")
                        }

                        UI.Button {
                            text: "1"
                            Accessible.name: qsTr("Repeat One")
                        }

                        UI.Button {
                            text: qsTr("All")
                            Accessible.name: qsTr("Repeat All")
                        }
                    }

                    UI.Label {
                        objectName: "nowPlayingLabel"
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0
                        Layout.leftMargin: root.compactWidth ? 0 : UI.Theme.space4
                        text: root.nowPlayingText
                        font.pixelSize: UI.Theme.mdFontSize
                        font.weight: Font.DemiBold
                        elide: Text.ElideRight
                    }

                    UI.Button {
                        objectName: "abRepeatButton"
                        visible: root.showAbRepeatButton
                        compact: true
                        Layout.preferredWidth: 46
                        text: root.player && root.player.loopAMs >= 0 && root.player.loopBMs < 0
                            ? qsTr("A-") : qsTr("A-B")
                        variant: root.player && root.player.loopAMs >= 0
                            ? (root.player.loopBMs > root.player.loopAMs ? "success" : "accent")
                            : "default"
                        enabled: root.player && root.player.isPlayerActive && root.player.durationMs > 0
                        onClicked: if (root.player) root.player.toggleLoopAt(root.player.positionMs)
                        Accessible.name: root.player && root.player.loopAMs >= 0
                            ? qsTr("A-B Loop Active") : qsTr("Set A-B Loop")
                    }

                }

                UI.WaveformBar {
                    visible: root.showWaveform
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    Layout.minimumWidth: 0
                    Layout.minimumHeight: 0
                    audioFile: root.player ? root.player.currentFilePath : ""
                    durationMs: root.player ? root.player.durationMs : 0
                    positionMs: root.player ? root.player.positionMs : 0
                    loopAMs: root.player ? root.player.loopAMs : -1
                    loopBMs: root.player ? root.player.loopBMs : -1
                    rangeSelectionEnabled: false
                    externalPosition: true
                    timestampVisible: true
                    onSeekRequested: (ms) => {
                        if (!root.player)
                            return
                        root.player.seekMs(ms)
                    }
                    onLoopPointRequested: (ms) => {
                        if (root.player)
                            root.player.toggleLoopAt(ms)
                    }
                }
            }
        }

        UI.SearchField {
            id: trackSearchField
            objectName: "trackSearchField"
            visible: root.showSearchField
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            compact: true
            placeholderText: qsTr("Filter tracks...")
            Accessible.name: qsTr("Filter tracks")
            Accessible.description: qsTr(
                "Use title:, author:, album:, date: or path:. Press Control+Space for suggestions.")
            grammarPrefixes: ["title:", "author:", "artist:", "album:", "date:", "path:"]
            text: root.searchText
            onSearchQueued: (query) => {
                root.searchText = query
                if (query !== root._lastSearchQuery) {
                    root._lastSearchQuery = query
                    if (trackList) {
                        trackList.cancelFlick()
                        trackList.contentY = 0
                    }
                }
                if (root.player && root.player.setSearchQuery)
                    root.player.setSearchQuery(query)
            }
            onAccepted: {
                root.rememberSearch(text)
                flushSearch()
            }

            UI.HistoryCompleter {
                target: trackSearchField
                entries: root.completionEntries
                onActivated: (query) => root.rememberSearch(query)
            }
        }

        // Playlist pane beside the track table, as in the app's splitter.
        RowLayout {
            objectName: "musicPlayerPanelTracksRow"
            visible: root.showTrackSection
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.minimumWidth: 0
            Layout.minimumHeight: 0
            spacing: UI.Theme.spacing

            UI.Card {
                id: playlistCard
                objectName: "musicPlayerPanelPlaylistCard"
                visible: root.showPlaylistPane
                Layout.preferredWidth: 190
                Layout.fillHeight: true

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: UI.Theme.space8
                    spacing: UI.Theme.space4

                    UI.Button {
                        objectName: "allTracksButton"
                        Layout.fillWidth: true
                        text: qsTr("All Tracks")
                        compact: true
                        variant: root.librarySelected ? "accent" : "default"
                        onClicked: if (root.player) root.player.showLibrary()
                        Accessible.name: qsTr("Show All Tracks")
                    }

                    UI.Label {
                        Layout.fillWidth: true
                        Layout.topMargin: UI.Theme.space4
                        textStyle: "caption"
                        text: qsTr("PLAYLISTS")
                        font.pixelSize: UI.Theme.xxsFontSize
                        font.weight: Font.DemiBold
                        color: UI.Theme.muted
                    }

                    ListView {
                        id: playlistList
                        objectName: "playlistList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        interactive: true
                        model: root.player ? root.player.playlists : []

                        HoverHandler {
                            id: playlistListHover
                        }

                        QQC.ScrollBar.vertical: UI.ScrollBar {
                            id: playlistScroll
                            interactive: true
                            areaHovered: playlistListHover.hovered
                            minimumSize: playlistList.height > 0
                                ? Math.min(0.5, UI.Tokens.scrollbarHandleMinLength / playlistList.height)
                                : 0
                        }

                        WheelHandler {
                            onWheel: (wheel) => root.scrollListByWheel(playlistList, wheel)
                        }

                        // The shared row supplies the selection and hover fills,
                        // so this list cannot drift from the other lists.
                        delegate: UI.ListRow {
                            id: playlistRow
                            required property var modelData
                            required property int index

                            readonly property bool isCurrent:
                                String(modelData) === (root.player ? root.player.playlistName : "")

                            objectName: "playlistRow_" + index

                            width: playlistList.width - (playlistScroll.visible && playlistScroll.size < 1.0
                                                         ? playlistScroll.width : 0)
                            height: UI.Theme.listRowHeightCompact - 4
                            radius: UI.Theme.xsRadius
                            selected: isCurrent
                            onClicked: if (root.player) root.player.selectPlaylist(String(modelData))

                            UI.Label {
                                anchors.fill: parent
                                anchors.leftMargin: UI.Theme.space6
                                anchors.rightMargin: UI.Theme.space6
                                verticalAlignment: Text.AlignVCenter
                                text: String(playlistRow.modelData)
                                elide: Text.ElideRight
                                font.pixelSize: UI.Theme.smFontSize
                                color: playlistRow.isCurrent ? UI.Theme.accentText : UI.Theme.text
                            }
                        }
                    }

                    UI.Label {
                        Layout.fillWidth: true
                        visible: !root.player || root.player.playlists.length === 0
                        text: root.player && root.player.isPlayerActive
                            ? qsTr("No playlists") : qsTr("Player offline")
                        color: UI.Theme.muted
                        font.pixelSize: UI.Theme.xsFontSize
                        horizontalAlignment: Text.AlignHCenter
                    }
                }
            }

            UI.Card {
                id: trackTableCard
                objectName: "musicPlayerPanelTrackTableCard"
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.minimumWidth: 0
                Layout.minimumHeight: 0

                ColumnLayout {
                    anchors.fill: parent
                    anchors.margins: UI.Theme.borderWidth
                    spacing: 0

                    // The shared header strip sizes itself from the header font
                    // like the C++ table header, so it cannot grow extra padding.
                    UI.TableHeader {
                        Layout.fillWidth: true
                        Layout.minimumWidth: 0

                        RowLayout {
                            anchors.fill: parent
                            anchors.leftMargin: UI.Theme.tableCellInsetHorizontal
                            anchors.rightMargin: UI.Theme.space12
                            spacing: UI.Theme.space6

                            Item {
                                Layout.preferredWidth: 23
                                Layout.minimumWidth: 23
                                Layout.maximumWidth: 23
                                Layout.fillHeight: true

                                UI.Label {
                                    anchors.fill: parent
                                    textStyle: "caption"
                                    text: "ART"
                                    font.pixelSize: UI.Theme.xxsFontSize
                                    font.weight: Font.DemiBold
                                    horizontalAlignment: Text.AlignHCenter
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                            Item {
                                objectName: "trackHeader_title"
                                Layout.preferredWidth: 220
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                Layout.fillHeight: true
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Sort by title")

                                UI.Label {
                                    anchors.fill: parent
                                    anchors.rightMargin: root.displayedSortColumn === 1
                                        ? UI.Theme.space16 : 0
                                    textStyle: "caption"
                                    text: "TITLE"
                                    font.pixelSize: UI.Theme.xxsFontSize
                                    font.weight: Font.DemiBold
                                    verticalAlignment: Text.AlignVCenter
                                }
                                UI.Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: root.displayedSortColumn === 1
                                    text: root.sortOrder === Qt.AscendingOrder ? "▴" : "▾"
                                    color: UI.Theme.accent
                                    font.pixelSize: UI.Theme.xsFontSize
                                }
                                UI.ClickableArea {
                                    anchors.fill: parent
                                    onClicked: root.toggleTrackSort(1)
                                }
                            }
                            Item {
                                objectName: "trackHeader_artist"
                                visible: root.showArtistColumn
                                Layout.preferredWidth: 100
                                Layout.minimumWidth: 64
                                Layout.maximumWidth: 160
                                Layout.fillWidth: true
                                Layout.fillHeight: true
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Sort by artist")

                                UI.Label {
                                    anchors.fill: parent
                                    anchors.rightMargin: root.displayedSortColumn === 2
                                        ? UI.Theme.space16 : 0
                                    textStyle: "caption"
                                    text: "ARTIST"
                                    font.pixelSize: UI.Theme.xxsFontSize
                                    font.weight: Font.DemiBold
                                    verticalAlignment: Text.AlignVCenter
                                }
                                UI.Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: root.displayedSortColumn === 2
                                    text: root.sortOrder === Qt.AscendingOrder ? "▴" : "▾"
                                    color: UI.Theme.accent
                                    font.pixelSize: UI.Theme.xsFontSize
                                }
                                UI.ClickableArea {
                                    anchors.fill: parent
                                    onClicked: root.toggleTrackSort(2)
                                }
                            }
                            Item {
                                objectName: "trackHeader_links"
                                visible: root.showLinksColumn
                                Layout.preferredWidth: 70
                                Layout.fillHeight: true

                                UI.Label {
                                    anchors.fill: parent
                                    textStyle: "caption"
                                    text: "LINKS"
                                    font.pixelSize: UI.Theme.xxsFontSize
                                    font.weight: Font.DemiBold
                                    verticalAlignment: Text.AlignVCenter
                                }
                            }
                            Item {
                                objectName: "trackHeader_date"
                                visible: root.showDateColumn
                                Layout.preferredWidth: root.dateColumnWidth
                                Layout.minimumWidth: root.dateColumnWidth
                                Layout.maximumWidth: root.dateColumnWidth
                                Layout.fillHeight: true
                                Accessible.role: Accessible.Button
                                Accessible.name: qsTr("Sort by date")

                                UI.Label {
                                    anchors.fill: parent
                                    anchors.rightMargin: root.displayedSortColumn === 7
                                        ? UI.Theme.space16 : 0
                                    textStyle: "caption"
                                    text: "DATE"
                                    font.pixelSize: UI.Theme.xxsFontSize
                                    font.weight: Font.DemiBold
                                    verticalAlignment: Text.AlignVCenter
                                }
                                UI.Label {
                                    anchors.right: parent.right
                                    anchors.verticalCenter: parent.verticalCenter
                                    visible: root.displayedSortColumn === 7
                                    text: root.sortOrder === Qt.AscendingOrder ? "▴" : "▾"
                                    color: UI.Theme.accent
                                    font.pixelSize: UI.Theme.xsFontSize
                                }
                                UI.ClickableArea {
                                    anchors.fill: parent
                                    onClicked: root.toggleTrackSort(7)
                                }
                            }
                        }
                    }

                    ListView {
                        id: trackList
                        objectName: "trackList"
                        Layout.fillWidth: true
                        Layout.fillHeight: true
                        Layout.minimumWidth: 0
                        Layout.minimumHeight: 0
                        clip: true
                        boundsBehavior: Flickable.StopAtBounds
                        interactive: true
                        model: trackListModel
                        currentIndex: -1

                        HoverHandler {
                            id: trackListHover
                        }

                        WheelHandler {
                            onWheel: (wheel) => root.scrollListByWheel(trackList, wheel)
                        }

                        QQC.ScrollBar.vertical: UI.ScrollBar {
                            id: trackScroll
                            objectName: "trackScrollBar"
                            interactive: true
                            areaHovered: trackListHover.hovered
                            minimumSize: trackList.height > 0
                                ? Math.min(0.5, UI.Tokens.scrollbarHandleMinLength / trackList.height)
                                : 0
                        }

                        footer: UI.Label {
                            width: trackList.width
                            height: visible ? implicitHeight : 0
                            visible: !root.filteredRows.length
                            text: root.player && root.player.isPlayerActive
                                ? (root.player.tracks.length
                                   ? qsTr("No tracks match filter")
                                   : qsTr("No tracks in playlist"))
                                : qsTr("Music Player is offline")
                            color: UI.Theme.muted
                            horizontalAlignment: Text.AlignHCenter
                            topPadding: UI.Theme.space12
                        }

                        delegate: UI.ListRow {
                            id: trackRow
                            required property int index

                            readonly property var modelData:
                                (index >= 0 && index < root.sortedRows.length)
                                ? root.sortedRows[index] : ({})
                            readonly property string trackPath: String(trackRow.modelData.p || "")
                            readonly property string resolvedArtUrl: {
                                const rowArt = String(trackRow.modelData.art || "")
                                if (rowArt.length > 0)
                                    return rowArt
                                if (root.player && root.player.artworkFor) {
                                    const rev = root.player.artworkRevision
                                    const cached = root.player.artworkFor(trackRow.trackPath, rev)
                                    if (cached.length > 0)
                                        return cached
                                }
                                return trackRow.isCurrentTrack && root.player
                                       ? String(root.player.artUrl || "") : ""
                            }
                            property string _requestedArtPath: ""

                            function requestRowArtwork() {
                                if (!root.player || trackPath.length === 0
                                        || trackPath === _requestedArtPath)
                                    return
                                _requestedArtPath = trackPath
                                if (!trackRow.modelData.art
                                        && !(root.player.hasResolvedArtwork
                                             && root.player.hasResolvedArtwork(trackPath))) {
                                    root.player.requestArtwork(trackPath)
                                }
                            }

                            readonly property bool isCurrentTrack:
                                PlayerUtils.isCurrentTrack(trackRow.modelData,
                                                           root.player ? root.player.currentPlayingRow : -1,
                                                           root.player ? root.player.currentFilePath : "")
                            readonly property bool playingHighlight: isCurrentTrack && !selected

                            width: trackList.width - (trackScroll.visible && trackScroll.size < 1.0
                                                      ? trackScroll.width : 0)
                            height: UI.Theme.listRowHeightCompact
                            baseColor: UI.Theme.surface
                            alternate: index % 2 === 1
                            // Selection is the row the user clicked: blue. The
                            // playing track keeps its rose tint below and only
                            // yields to the blue selection when both apply,
                            // matching the app's TrackCellDelegate.
                            // Keep selection identity across array-model
                            // refreshes; ListView.currentIndex resets to row 0
                            // and scrolls there when the track payload changes.
                            selected: root.selectedTrackPath.length > 0
                                      && String(trackRow.modelData.p || "") === root.selectedTrackPath
                            clickable: false

                            Rectangle {
                                objectName: "trackRowPlayingFill_" + trackRow.index
                                anchors.fill: parent
                                color: Qt.rgba(UI.Theme.rose.r, UI.Theme.rose.g,
                                               UI.Theme.rose.b, 100 / 255)
                                visible: trackRow.playingHighlight
                            }

                            // The row owns the pointer cursor and the hover fill;
                            // a separate MouseArea would reset the cursor to the
                            // arrow over the whole row.
                            MouseArea {
                                id: trackRowMouseArea
                                objectName: "trackRowMouseArea_" + trackRow.index
                                anchors.fill: parent
                                z: 1
                                acceptedButtons: Qt.LeftButton
                                cursorShape: Qt.PointingHandCursor

                                function playTrack() {
                                    if (root.player)
                                        root.player.playTrackByPath(trackRow.modelData.p,
                                                                    trackRow.modelData.r)
                                }

                                onClicked: root.selectedTrackPath = String(trackRow.modelData.p || "")
                                onDoubleClicked: playTrack()
                            }

                            onTrackPathChanged: requestRowArtwork()
                            Component.onCompleted: requestRowArtwork()

                            Connections {
                                target: root
                                function onPlayerChanged() {
                                    trackRow._requestedArtPath = ""
                                    trackRow.requestRowArtwork()
                                }
                            }

                            RowLayout {
                                anchors.fill: parent
                                anchors.leftMargin: UI.Theme.tableCellInsetHorizontal
                                anchors.rightMargin: UI.Theme.space12
                                spacing: UI.Theme.space6

                                Rectangle {
                                    id: artFrame
                                    Layout.preferredWidth: 23
                                    Layout.minimumWidth: 23
                                    Layout.maximumWidth: 23
                                    Layout.preferredHeight: 23
                                    radius: UI.Theme.xsRadius
                                    color: UI.Theme.elevated
                                    border.width: UI.Theme.borderWidth
                                    border.color: UI.Theme.border

                                    // A Rectangle's clip is rectangular, so the
                                    // cover is masked to the rounded frame the
                                    // way the app's painted thumbnail is.
                                    Image {
                                        id: rowImage
                                        anchors.fill: parent
                                        anchors.margins: artFrame.border.width
                                        source: PlayerUtils.artworkSource(
                                                    trackRow.resolvedArtUrl,
                                                    true, root.noCoverSource)
                                        fillMode: Image.PreserveAspectCrop
                                        sourceSize.width: Math.max(1, Math.round(23 * Screen.devicePixelRatio))
                                        sourceSize.height: Math.max(1, Math.round(23 * Screen.devicePixelRatio))
                                        asynchronous: true
                                        visible: status === Image.Ready
                                        layer.enabled: visible
                                        layer.effect: MultiEffect {
                                            maskEnabled: true
                                            maskSource: rowArtMask
                                        }
                                    }

                                    Rectangle {
                                        id: rowArtMask
                                        anchors.fill: parent
                                        anchors.margins: artFrame.border.width
                                        radius: Math.max(0, artFrame.radius - artFrame.border.width)
                                        antialiasing: true
                                        visible: false
                                        layer.enabled: true
                                    }

                                    UI.Label {
                                        anchors.centerIn: parent
                                        visible: !rowImage.visible
                                        text: trackRow.isCurrentTrack ? "▶" : "♫"
                                        font.pixelSize: 10
                                        color: trackRow.isCurrentTrack
                                            ? UI.Theme.accent : UI.Theme.dimText
                                    }
                                }

                                UI.Label {
                                    text: trackRow.modelData.t || ""
                                    color: trackRow.isCurrentTrack ? UI.Theme.accentText : UI.Theme.text
                                    font.pixelSize: UI.Theme.smallFontSize
                                    font.weight: trackRow.isCurrentTrack ? Font.DemiBold : Font.Normal
                                    elide: Text.ElideRight
                                    Layout.preferredWidth: 220
                                    Layout.fillWidth: true
                                    Layout.minimumWidth: 0
                                }

                                Row {
                                    id: artistText
                                    objectName: "artistText_" + trackRow.index
                                    visible: root.showArtistColumn
                                    Layout.preferredWidth: 100
                                    Layout.minimumWidth: 64
                                    Layout.maximumWidth: 160
                                    Layout.fillWidth: true
                                    Layout.alignment: Qt.AlignVCenter
                                    clip: true

                                    Repeater {
                                        model: PlayerUtils.artistNames(trackRow.modelData.a)

                                        delegate: UI.Label {
                                            id: artistNameLabel
                                            required property string modelData
                                            required property int index
                                            objectName: "artistName_" + trackRow.index + "_" + index
                                            readonly property string displayName:
                                                (index > 0 ? "; " : "") + modelData

                                            text: displayName
                                            color: trackRow.isCurrentTrack
                                                ? UI.Theme.accentText : UI.Theme.muted
                                            font.pixelSize: UI.Theme.xsFontSize
                                            elide: Text.ElideRight
                                            width: Math.min(implicitWidth,
                                                            Math.max(0, artistText.width - x))
                                            Accessible.name: modelData
                                        }
                                    }
                                }

                                Row {
                                    objectName: "artistLinks_" + trackRow.index
                                    visible: root.showLinksColumn
                                    z: 2
                                    Layout.preferredWidth: 70
                                    Layout.minimumWidth: 70
                                    Layout.maximumWidth: 70
                                    Layout.preferredHeight: 20
                                    Layout.minimumHeight: 20
                                    Layout.maximumHeight: 20
                                    Layout.alignment: Qt.AlignVCenter
                                    spacing: 2
                                    clip: true

                                    Repeater {
                                        // The link list arrives as a sequence,
                                        // not a JS Array, so it is normalized
                                        // before it can drive a model.
                                        model: PlayerUtils.artistLinks(trackRow.modelData)

                                        delegate: Rectangle {
                                            id: artistLinkCircle
                                            required property var modelData
                                            required property int index
                                            readonly property string artistName: String(modelData.n || "")
                                            readonly property string artistUrl: String(modelData.u || "")

                                            objectName: "artistLink_" + trackRow.index + "_" + index
                                            width: 20
                                            height: 20
                                            radius: width / 2
                                            color: UI.Theme.elevated
                                            border.width: UI.Theme.borderWidth
                                            border.color: UI.Theme.border
                                            clip: true
                                            Accessible.role: Accessible.Button
                                            Accessible.name: qsTr("Open %1 on Spotify").arg(artistName)

                                            // Canvas paints through the raster
                                            // engine so the clipped circle stays
                                            // smooth at any size, unlike a
                                            // MultiEffect mask.
                                            UI.CircularAvatar {
                                                objectName: "artistAvatar"
                                                anchors.fill: parent
                                                source: String(artistLinkCircle.modelData.i || "")
                                            }

                                            UI.Label {
                                                anchors.fill: parent
                                                // Painted under the avatar: the canvas
                                                // covers it when the thumbnail is
                                                // available and leaves it visible when
                                                // there is none.
                                                z: -1
                                                text: artistLinkCircle.artistName.slice(0, 1).toLocaleUpperCase()
                                                font.pixelSize: 10
                                                font.weight: Font.DemiBold
                                                color: UI.Theme.muted
                                                horizontalAlignment: Text.AlignHCenter
                                                verticalAlignment: Text.AlignVCenter
                                            }

                                            MouseArea {
                                                id: artistLinkMouse
                                                anchors.fill: parent
                                                acceptedButtons: Qt.LeftButton | Qt.MiddleButton
                                                hoverEnabled: true
                                                cursorShape: Qt.PointingHandCursor
                                                onClicked: {
                                                    if (root.player)
                                                        root.player.openSpotifyArtist(artistLinkCircle.artistUrl)
                                                }
                                                QQC.ToolTip.visible: containsMouse
                                                QQC.ToolTip.text: qsTr("Open %1 on Spotify")
                                                                  .arg(artistLinkCircle.artistName)
                                            }
                                        }
                                    }
                                }

                                UI.Label {
                                    objectName: "trackDate_" + trackRow.index
                                    visible: root.showDateColumn
                                    text: trackRow.modelData.dt || ""
                                    color: trackRow.isCurrentTrack ? UI.Theme.accentText : UI.Theme.muted
                                    font.pixelSize: UI.Theme.xxsFontSize
                                    elide: Text.ElideRight
                                    Layout.preferredWidth: root.dateColumnWidth
                                    Layout.minimumWidth: root.dateColumnWidth
                                    Layout.maximumWidth: root.dateColumnWidth
                                }
                            }

                        }
                    }

                }
            }
        }
    }
}
