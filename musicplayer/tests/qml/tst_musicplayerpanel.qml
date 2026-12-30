import QtQuick
import QtQuick.Layouts
import QtQuick.Window
import QtTest

import "../../../plasmoids/common" as Shared

// The panel is the single layout behind both widgets. It has no Plasma
// dependency, so the plain qmltestrunner suite can instantiate it and check
// that its transport and playlist controls reach the bridge.
TestCase {
    id: testCase
    name: "MusicPlayerPanel"
    when: windowShown

    QtObject {
        id: mock

        property bool isPlayerActive: true
        property bool isPlaying: false
        property real positionMs: 1000
        property real durationMs: 3000
        property int repeatMode: 0
        property real loopAMs: -1
        property real loopBMs: -1
        property string title: "Song"
        property string artist: "Artist"
        property string album: "Album"
        property string artUrl: ""
        property string currentFilePath: "/tmp/song.mp3"
        property string playlistName: ""
        property string searchQuery: ""
        property int sortColumn: 7
        property int sortOrder: Qt.DescendingOrder
        property int currentPlayingRow: -1
        property var tracks: [
            { "t": "Song", "a": "Artist", "d": "0:03", "p": "/tmp/song.mp3", "r": 0 }
        ]
        property var playlists: ["Mix"]

        property int calls: 0
        property string lastCall: ""

        function record(name) {
            calls += 1
            lastCall = name
        }

        function formatTime(ms) {
            return "0:0" + Math.round(Number(ms) / 1000)
        }

        function openWindow() { record("openWindow") }
        function setRepeatMode(mode) {
            repeatMode = mode
            record("setRepeatMode:" + mode)
        }
        function prevTrack() { record("prevTrack") }
        function togglePlayPause() { record("togglePlayPause") }
        function nextTrack() { record("nextTrack") }
        function seekMs(ms) { record("seekMs") }
        function toggleLoopAt(ms) { record("toggleLoopAt") }
        function showLibrary() { record("showLibrary") }
        function selectPlaylist(name) { record("selectPlaylist:" + name) }
        function playTrackByPath(path) { record("playTrackByPath:" + path) }
        function requestArtwork(path) { record("requestArtwork:" + path) }
        function setLibrarySort(column, order) {
            record("setLibrarySort:" + column + ":" + order)
        }
        function setSearchQuery(query) {
            searchQuery = query
            record("setSearchQuery:" + query)
        }
    }

    Component {
        id: panelComponent

        Shared.MusicPlayerPanel { }
    }

    Component {
        id: windowComponent

        Window {
            width: 900
            height: 900
            visible: true
        }
    }

    property var host

    function init() {
        host = windowComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
    }

    function cleanup() {
        if (host) {
            host.destroy()
            host = null
        }
    }

    function makePanel(width, height) {
        return createTemporaryObject(panelComponent, host.contentItem,
                                     { player: mock,
                                       width: width || 780,
                                       height: height || 820 })
    }

    function test_transportControlsDriveTheBridge() {
        mock.lastCall = ""
        const previousRepeatMode = mock.repeatMode
        const panel = makePanel()
        verify(panel)

        const play = findChild(panel, "playPauseButton")
        const prev = findChild(panel, "prevButton")
        const next = findChild(panel, "nextButton")
        const repeat = findChild(panel, "repeatModeGroup")
        verify(play && prev && next && repeat)
        verify(findChild(panel, "settingsButton") === null)
        verify(findChild(panel, "trackTimeLabel") === null)
        const waveformTimestamp = findChild(panel, "waveformTimestampLabel")
        verify(waveformTimestamp !== null)
        compare(waveformTimestamp.visible, true)
        compare(waveformTimestamp.opacity, 0.35)
        compare(waveformTimestamp.text, "0:01")

        // The panel shows the same start icon the app shows while stopped.
        compare(play.icon.name, "media-playback-start")

        play.clicked()
        compare(mock.lastCall, "togglePlayPause")
        prev.clicked()
        compare(mock.lastCall, "prevTrack")
        next.clicked()
        compare(mock.lastCall, "nextTrack")
        const repeatButtons = repeat.buttons()
        repeat.updateButtons()
        compare(repeatButtons.map(button => button.text), ["Off", "1", "All"])
        repeatButtons[2].clicked()
        compare(mock.lastCall, "setRepeatMode:2")
        compare(repeat.checkedIndex, 2)
        compare(repeatButtons[2].checked, true)
        mock.repeatMode = 1
        compare(repeat.checkedIndex, 1)
        verify(repeatButtons[1].checked)
        repeatButtons[0].clicked()
        compare(mock.lastCall, "setRepeatMode:0")
        compare(repeat.checkedIndex, 0)
        mock.repeatMode = previousRepeatMode
    }

    function test_playIconFollowsPlaybackState() {
        const panel = makePanel()
        const play = findChild(panel, "playPauseButton")

        mock.isPlaying = true
        compare(play.icon.name, "media-playback-pause")
        mock.isPlaying = false
        compare(play.icon.name, "media-playback-start")
    }

    function test_albumArtLoadsWithoutInteraction() {
        const previousArtUrl = mock.artUrl
        mock.artUrl = Qt.resolvedUrl("../../resources/nocover.svg")
        const panel = makePanel()
        const image = findChild(panel, "musicPlayerPanelAlbumArt")
        verify(image)
        compare(String(image.source), String(mock.artUrl))
        tryCompare(image, "status", Image.Ready, 3000)
        verify(image.sourceSize.width >= panel.artworkSize)
        mock.artUrl = previousArtUrl
    }

    function test_emptyArtFallsBackToTheSharedDisc() {
        const previousArtUrl = mock.artUrl
        const previousActive = mock.isPlayerActive
        const fallback = Qt.resolvedUrl("../../../plasmoids/common/nocover.svg")
        mock.artUrl = ""
        mock.isPlayerActive = false
        const panel = makePanel()
        panel.noCoverSource = fallback
        const image = findChild(panel, "musicPlayerPanelAlbumArt")
        verify(image)
        compare(String(image.source), String(fallback))
        tryCompare(image, "status", Image.Ready, 3000)
        mock.artUrl = previousArtUrl
        mock.isPlayerActive = previousActive
    }

    function test_listsAndLibraryButtonUseTheBridge() {
        const panel = makePanel()
        const tracks = findChild(panel, "trackList")
        const playlists = findChild(panel, "playlistList")
        const allTracks = findChild(panel, "allTracksButton")
        verify(tracks && playlists && allTracks)

        compare(tracks.count, 1)
        compare(playlists.count, 1)

        allTracks.clicked()
        compare(mock.lastCall, "showLibrary")
    }

    function test_trackOrderAndSortIndicatorMirrorTheApp() {
        const previousTracks = mock.tracks
        const previousPlaylist = mock.playlistName
        const previousSortColumn = mock.sortColumn
        const previousSortOrder = mock.sortOrder
        const previousSearch = mock.searchQuery
        mock.playlistName = ""
        mock.sortColumn = 7
        mock.sortOrder = Qt.DescendingOrder
        mock.searchQuery = ""
        mock.tracks = [
            { "t": "Old", "a": "Artist", "d": "1:00", "p": "/tmp/old.mp3", "mt": 100, "ms": 60000 },
            { "t": "New", "a": "Artist", "d": "1:00", "p": "/tmp/new.mp3", "mt": 300, "ms": 60000 },
            { "t": "Middle", "a": "Artist", "d": "1:00", "p": "/tmp/middle.mp3", "mt": 200, "ms": 60000 }
        ]

        try {
            const panel = makePanel()
            compare(panel.sortColumn, 7)
            compare(panel.sortOrder, Qt.DescendingOrder)
            compare(panel.displayedSortColumn, 7)
            compare(panel.sortedRows.map(row => row.t), ["Old", "New", "Middle"])

            mock.lastCall = ""
            panel.toggleTrackSort(7)
            compare(mock.lastCall, "setLibrarySort:7:0")
            // Sorting is applied by the app and arrives with its new row order.
            mock.sortOrder = Qt.AscendingOrder
            mock.tracks = [
                { "t": "New", "a": "Artist", "d": "1:00", "p": "/tmp/new.mp3", "mt": 300, "ms": 60000 },
                { "t": "Middle", "a": "Artist", "d": "1:00", "p": "/tmp/middle.mp3", "mt": 200, "ms": 60000 },
                { "t": "Old", "a": "Artist", "d": "1:00", "p": "/tmp/old.mp3", "mt": 100, "ms": 60000 }
            ]
            compare(panel.sortedRows.map(row => row.t), ["New", "Middle", "Old"])

            mock.playlistName = "Mix"
            mock.tracks = [
                { "t": "Playlist Z", "a": "Artist", "d": "1:00", "p": "/tmp/z.mp3", "mt": 100, "ms": 60000 },
                { "t": "Playlist A", "a": "Artist", "d": "1:00", "p": "/tmp/a.mp3", "mt": 300, "ms": 60000 }
            ]
            compare(panel.sortedRows.map(row => row.t), ["Playlist Z", "Playlist A"])
            compare(panel.displayedSortColumn, -1)
            mock.lastCall = ""
            panel.toggleTrackSort(1)
            compare(mock.lastCall, "")
        } finally {
            mock.tracks = previousTracks
            mock.playlistName = previousPlaylist
            mock.sortColumn = previousSortColumn
            mock.sortOrder = previousSortOrder
            mock.searchQuery = previousSearch
        }
    }

    function test_trackRowPlaysOnlyOnDoubleClick() {
        const previousTracks = mock.tracks
        const previousSearch = mock.searchQuery
        mock.tracks = Array.from({ length: 30 }, (_, index) => ({
            "t": index === 15 ? "Song" : "Track " + index,
            "a": "Artist",
            "d": "0:03",
            "p": index === 15 ? "/tmp/song.mp3" : "/tmp/track-" + index + ".mp3",
            "r": index
        }))
        mock.searchQuery = ""
        const panel = makePanel()
        const tracks = findChild(panel, "trackList")
        verify(tracks)
        tryVerify(function() { return tracks.count === 30 && tracks.height > 0 })
        // Scroll to row 15 with real wheel input; the test must not seed the
        // panel's saved scroll position itself, or it would hide the reset.
        mouseWheel(tracks, tracks.width / 2, tracks.height / 2, 0, -120)
        mouseWheel(tracks, tracks.width / 2, tracks.height / 2, 0, -120)
        tryVerify(function() { return tracks.contentY > 0 }, 2000)
        tryVerify(function() { return tracks.itemAtIndex(15) !== null })
        tryVerify(function() { return !tracks.moving && !tracks.flicking }, 3000)
        const row = tracks.itemAtIndex(15)
        verify(row)
        mock.lastCall = ""

        mouseClick(row, row.width / 2, row.height / 2)
        compare(mock.lastCall, "")
        compare(panel.selectedTrackPath, "/tmp/song.mp3")

        mock.lastCall = ""
        mouseDoubleClickSequence(row, row.width / 2, row.height / 2)
        compare(mock.lastCall, "playTrackByPath:/tmp/song.mp3")

        // Playback can publish an updated row array (for example when artwork
        // arrives). Selection follows the clicked track, not row zero, and the
        // list keeps its scroll position across the model replacement.
        const previousContentY = tracks.contentY
        verify(previousContentY > 0)
        mock.tracks = mock.tracks.map((track, index) =>
            Object.assign({}, track, { "t": track.t + " updated" }))
        compare(panel.selectedTrackPath, "/tmp/song.mp3")
        tryCompare(tracks, "contentY", previousContentY, 2000)
        tryVerify(function() { return tracks.itemAtIndex(15) !== null })
        compare(tracks.itemAtIndex(15).selected, true)
        compare(tracks.itemAtIndex(0).selected, false)

        tracks.contentY = 0
        wait(50)
        mock.tracks = previousTracks
        mock.searchQuery = previousSearch
    }

    function test_trackListScrollSurvivesRowUpdates() {
        const previousTracks = mock.tracks
        const previousSearch = mock.searchQuery
        const previousPlaylist = mock.playlistName
        const previousPlaylists = mock.playlists
        const rows = Array.from({ length: 100 }, (_, index) => ({
            "t": "Track " + index,
            "a": "Artist",
            "d": "1:00",
            "p": "/tmp/scroll-" + index + ".mp3",
            "r": index
        }))
        mock.searchQuery = ""
        mock.playlistName = ""
        mock.playlists = Array.from({ length: 30 }, (_, index) => "Mix " + index)
        mock.tracks = rows
        try {
            const panel = makePanel()
            const tracks = findChild(panel, "trackList")
            const playlists = findChild(panel, "playlistList")
            const scrollBar = findChild(panel, "trackScrollBar")
            verify(tracks && playlists && scrollBar)
            tryVerify(function() { return tracks.count === 100 && tracks.height > 0 })
            tryVerify(function() { return playlists.count === 30 && playlists.height > 0 })
            verify(scrollBar.interactive)
            verify(scrollBar.size < 1.0)
            verify(scrollBar.minimumSize > 0)

            mouseWheel(playlists, playlists.width / 2, playlists.height / 2, 0, -120)
            tryVerify(function() { return playlists.contentY > 0 }, 2000)

            // Wheel/trackpad scrolling updates contentY continuously. A row
            // payload update arriving mid-scroll must not snap back to the top.
            mouseWheel(tracks, tracks.width / 2, tracks.height / 2, 0, -120)
            mouseWheel(tracks, tracks.width / 2, tracks.height / 2, 0, -120)
            tryVerify(function() { return tracks.contentY > 0 }, 2000)
            const beforeUpdate = tracks.contentY
            mock.tracks = rows.map((track, index) =>
                Object.assign({}, track, { "b": "Album " + index }))
            verify(tracks.contentY >= beforeUpdate - 1,
                   "track list jumped synchronously to " + tracks.contentY + " from " + beforeUpdate)
            wait(50)
            verify(tracks.contentY >= beforeUpdate - 1,
                   "track list jumped to " + tracks.contentY + " from " + beforeUpdate)

            // A scrollbar drag must stay active and keep its position across
            // track updates without breaking the drag or resetting to zero.
            tracks.contentY = 0
            wait(50)
            mousePress(scrollBar, scrollBar.width / 2, 10)
            mouseMove(scrollBar, scrollBar.width / 2, scrollBar.height / 2)
            verify(scrollBar.pressed)
            const draggedY = tracks.contentY
            verify(draggedY > 300)
            mock.tracks = mock.tracks.map((track, index) =>
                Object.assign({}, track, { "b": "Dragged Album " + index }))
            verify(scrollBar.pressed)
            compare(tracks.contentY, draggedY)
            mouseMove(scrollBar, scrollBar.width / 2, scrollBar.height * 0.75)
            verify(tracks.contentY > draggedY)
            mouseRelease(scrollBar, scrollBar.width / 2, scrollBar.height * 0.75)

            // Programmatic scroll and tail additions retain contentY synchronously.
            tracks.contentY = 420
            wait(50)
            compare(tracks.contentY, 420)
            const updatedRows = mock.tracks
            mock.tracks = updatedRows.map((track, index) =>
                Object.assign({}, track, { "b": "Second Album " + index }))
            compare(tracks.contentY, 420)
            mock.tracks = mock.tracks.concat([
                { "t": "Track 100", "a": "Artist", "d": "1:00", "p": "/tmp/scroll-100.mp3", "r": 100 }
            ])
            compare(tracks.count, 101)
            compare(tracks.contentY, 420)

            // Rapid row updates while scrolling must not reset the view.
            tracks.contentY = 0
            wait(50)
            mouseWheel(tracks, tracks.width / 2, tracks.height / 2, 0, -120)
            tryVerify(function() { return tracks.contentY > 0 }, 2000)
            let latest = mock.tracks
            for (let index = 0; index < 12; ++index) {
                latest = latest.map((track, rowIndex) =>
                    Object.assign({}, track, { "b": "Album " + index }))
                mock.tracks = latest
                wait(5)
            }
            wait(100)
            verify(tracks.contentY > 0,
                   "repeated row updates reset the track list scroll to the top")

            mock.playlistName = "Mix"
            compare(tracks.contentY, 0)
        } finally {
            mock.tracks = previousTracks
            mock.searchQuery = previousSearch
            mock.playlistName = previousPlaylist
            mock.playlists = previousPlaylists
        }
    }

    function test_playingAndSelectedRowsUseSeparateHighlights() {
        const previousTracks = mock.tracks
        const previousSearch = mock.searchQuery
        const previousPlayingRow = mock.currentPlayingRow
        const previousPlayingPath = mock.currentFilePath
        mock.searchQuery = ""
        mock.currentPlayingRow = 0
        mock.currentFilePath = "/tmp/playing.mp3"
        mock.tracks = [
            { "t": "Playing", "a": "Artist", "d": "0:03", "p": "/tmp/playing.mp3", "r": 0 },
            { "t": "Selected", "a": "Artist", "d": "0:03", "p": "/tmp/selected.mp3", "r": 1 }
        ]

        const panel = makePanel()
        const tracks = findChild(panel, "trackList")
        compare(tracks.count, 2)
        tryVerify(function() { return tracks.itemAtIndex(1) !== null })
        const playingRow = tracks.itemAtIndex(0)
        const selectedRow = tracks.itemAtIndex(1)
        const playingFill = findChild(playingRow, "trackRowPlayingFill_0")
        const selectedFill = findChild(selectedRow, "trackRowPlayingFill_1")
        verify(playingFill && selectedFill)

        // The playing track carries the rose fill but is not selected: the
        // selection stays on the row the user clicked.
        compare(playingRow.selected, false)
        compare(selectedRow.selected, false)
        verify(playingRow.playingHighlight)
        verify(!selectedRow.playingHighlight)

        panel.selectedTrackPath = "/tmp/selected.mp3"
        compare(playingRow.selected, false)
        compare(selectedRow.selected, true)
        verify(playingRow.playingHighlight)
        verify(!selectedRow.playingHighlight)

        // As in TrackCellDelegate, the blue selection wins when both states
        // land on the same row.
        panel.selectedTrackPath = "/tmp/playing.mp3"
        compare(playingRow.selected, true)
        verify(!playingRow.playingHighlight)

        mock.tracks = previousTracks
        mock.searchQuery = previousSearch
        mock.currentPlayingRow = previousPlayingRow
        mock.currentFilePath = previousPlayingPath
    }

    function test_playlistClickSelectsTheClickedPlaylist() {
        mock.lastCall = ""
        const panel = makePanel()
        const row = findChild(panel, "playlistRow_0")
        verify(row)
        mouseClick(row, row.width / 2, row.height / 2)
        compare(mock.lastCall, "selectPlaylist:Mix")
    }

    function test_trackRowsRenderTheSpotifyArtistLinks() {
        const previous = mock.tracks
        const previousSearch = mock.searchQuery
        mock.searchQuery = ""
        mock.tracks = [
            { "t": "Sample Track", "a": "Example Artist", "d": "4:33", "p": "/music/sample/track.flac", "r": 0,
              "l": [{ "n": "Example Artist", "u": "https://open.spotify.com/artist/1" }] }
        ]
        const panel = makePanel()
        const tracks = findChild(panel, "trackList")
        compare(tracks.count, 1)
        tryVerify(function() { return tracks.itemAtIndex(0) !== null })
        const row = tracks.itemAtIndex(0)

        // The panel renders one circle per linked artist, and the link data the
        // app sends under "l" is what feeds them.
        const circle = findChild(row, "artistLink_0_0")
        verify(circle)
        compare(circle.artistName, "Example Artist")
        compare(circle.artistUrl, "https://open.spotify.com/artist/1")

        // The thumbnail uses the shared circular avatar item instead of a
        // bespoke Canvas in the panel.
        const avatar = findChild(circle, "artistAvatar")
        verify(avatar !== null)
        verify(avatar.source !== undefined)

        mock.tracks = previous
        mock.searchQuery = previousSearch
    }

    function test_artistTextDoesNotGenerateSearchFilter() {
        const previousTracks = mock.tracks
        const previousSearch = mock.searchQuery
        mock.tracks = [
            { "t": "Sample Track", "a": "Example Artist", "d": "4:33", "p": "/music/sample/track.flac", "r": 0 }
        ]
        mock.searchQuery = ""
        const panel = makePanel()
        const tracks = findChild(panel, "trackList")
        tryVerify(function() { return tracks.itemAtIndex(0) !== null })
        const row = tracks.itemAtIndex(0)
        verify(row)
        // The same window and coordinate path must actually click the row, so
        // the artist click below is not a vacuous no-op.
        mouseClick(row, row.width / 2, row.height / 2)
        compare(panel.selectedTrackPath, "/music/sample/track.flac")

        const artist = findChild(panel, "artistName_0_0")
        verify(artist)

        mouseClick(artist, Qt.LeftButton)
        compare(mock.searchQuery, "")
        compare(panel.searchText, "")

        mock.tracks = previousTracks
        mock.searchQuery = previousSearch
    }

    function test_trackListUsesRowsFilteredByTheApp() {
        const previous = mock.tracks
        const previousSearch = mock.searchQuery
        mock.searchQuery = ""
        const rows = [
            { "t": "Canonical Song", "a": "Example Artist", "d": "5:37", "p": "/music/sample/canonical.flac", "r": 0 },
            { "t": "Alias Song", "a": "Тестовый Артист", "d": "4:00", "p": "/music/sample-alias/song.flac", "r": 1 }
        ]
        mock.tracks = rows
        const panel = makePanel()
        const tracks = findChild(panel, "trackList")
        compare(tracks.count, 2)

        // Alias filtering happens in the app's LibraryFilterProxy. Typing a
        // canonical artist query must not make QML drop the alias-named row
        // before the app publishes its filtered rows.
        panel.searchText = 'author:"Example Artist"'
        compare(tracks.count, 2)

        // Once the app publishes its filtered result, the panel follows it.
        mock.tracks = [rows[0]]
        compare(tracks.count, 1)
        tryVerify(function() { return tracks.itemAtIndex(0) !== null })
        compare(tracks.itemAtIndex(0).modelData.t, "Canonical Song")

        mock.tracks = previous
        mock.searchQuery = previousSearch
    }

    function test_searchFieldSendsItsQueryToTheRunningApp() {
        const previousSearch = mock.searchQuery
        const field = findChild(makePanel(), "trackSearchField")
        verify(field)

        field.searchQueued("author:miles")

        compare(mock.searchQuery, "author:miles")
        compare(mock.lastCall, "setSearchQuery:author:miles")
        mock.searchQuery = previousSearch
    }

    function test_panelCanResizeBelowTheFullLayout() {
        const panel = makePanel()

        // The desktop widget must not inherit a large hard floor from the
        // full-size layout.
        verify(panel.Layout.minimumWidth <= 240)
        verify(panel.Layout.minimumHeight <= 140)
        verify(panel.showAlbumArt)
        verify(panel.showPlaylistPane)
        verify(panel.showSearchField)
        verify(panel.showTrackSection)
        verify(panel.showArtistColumn)
        verify(panel.showLinksColumn)
        verify(panel.showDateColumn)
        compare(panel.artworkSize, 112)

        // A narrow, short panel drops the playlist sidebar and lower-priority
        // columns instead of refusing to shrink.
        panel.width = 300
        panel.height = 240
        verify(panel.compactWidth)
        verify(panel.compactHeight)
        verify(!panel.showPlaylistPane)
        verify(!panel.showArtistColumn)
        verify(!panel.showLinksColumn)
        verify(!panel.showDateColumn)
        verify(panel.showSearchField)
        verify(panel.showTrackSection)
        verify(panel.showAlbumArt)
        compare(panel.artworkSize, 64)

        // At the minimum size the transport controls remain available while
        // the track table and waveform fold away.
        panel.width = 220
        panel.height = 120
        verify(!panel.showAlbumArt)
        verify(!panel.showSearchField)
        verify(!panel.showTrackSection)
        verify(!panel.showWaveform)
        verify(findChild(panel, "playPauseButton") !== null)
        verify(findChild(panel, "repeatModeGroup") !== null)

        // Restoring the size brings the full layout back without reloading.
        panel.width = 780
        panel.height = 820
        verify(panel.showAlbumArt)
        verify(panel.showPlaylistPane)
        verify(panel.showSearchField)
        verify(panel.showTrackSection)
        verify(panel.showArtistColumn)
        verify(panel.showLinksColumn)
        verify(panel.showDateColumn)
        compare(panel.artworkSize, 112)
    }
}
