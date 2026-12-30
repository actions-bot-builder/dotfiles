import QtQuick
import QtTest
import "../../../plasmoids/common" as Shared

TestCase {
    name: "MusicPlayerPlasmoidBridge"
    when: windowShown

    property var launchedCommands: []

    Shared.PlayerBridge {
        id: bridge
        bridgeEnabled: false
    }

    // A disabled bridge with the production command path, to prove that tests
    // cannot launch the user's installed player or touch a live instance.
    Shared.PlayerBridge {
        id: disabledBridge
        bridgeEnabled: false
    }

    SignalSpy {
        id: startupSpy
        target: bridge
        signalName: "playerStartRequested"
    }

    SignalSpy {
        id: tracksChangedSpy
        target: bridge
        signalName: "tracksChanged"
    }

    SignalSpy {
        id: artworkUpdatedSpy
        target: bridge
        signalName: "artworkUpdated"
    }

    function initTestCase() {
        bridge.commandRunner = function(cmd) {
            launchedCommands.push(String(cmd))
        }
    }

    function test_dbusStatusSignalHandlerMakesPlayerOnline() {
        const watcher = findChild(bridge, "playerStatusSignalWatcher")
        verify(watcher)

        watcher.dbusplasmoidStatusChanged(JSON.stringify({
            active: true,
            playbackState: "Playing",
            title: "Track",
            artist: "Artist",
            playlists: ["Favorites"]
        }))

        compare(bridge.isPlayerActive, true)
        compare(bridge.title, "Track")
        compare(bridge.playlists.length, 1)
        compare(bridge.playlists[0], "Favorites")
    }

    function test_singlePlayerSignalWatcherHandlesAllSignals() {
        const watcher = findChild(bridge, "playerStatusSignalWatcher")
        verify(watcher)
        verify(typeof watcher.dbusplasmoidStatusChanged === "function")
        verify(typeof watcher.dbusplasmoidTracksChanged === "function")
        verify(typeof watcher.dbusplasmoidArtistLinksChanged === "function")
        verify(typeof watcher.dbusplasmoidArtworkReady === "function")
        compare(findChild(bridge, "playerTracksSignalWatcher"), null)
        compare(findChild(bridge, "playerArtistLinksSignalWatcher"), null)

        watcher.dbusplasmoidTracksChanged(JSON.stringify([
            { r: 0, t: "Signal Track", a: "Artist", d: "1:00", p: "/music/signal.flac" }
        ]))
        compare(bridge.tracks.length, 1)
        compare(bridge.tracks[0].t, "Signal Track")

        const tracksRef = bridge.tracks
        tracksChangedSpy.clear()
        artworkUpdatedSpy.clear()

        watcher.dbusplasmoidArtworkReady("/music/signal.flac", "file:///cover.jpg")
        compare(bridge.tracks[0].art, "file:///cover.jpg")
        compare(bridge.artworkFor("/music/signal.flac"), "file:///cover.jpg")
        verify(bridge.hasResolvedArtwork("/music/signal.flac"))
        verify(bridge.tracks === tracksRef)
        compare(tracksChangedSpy.count, 0)
        compare(artworkUpdatedSpy.count, 1)

        watcher.dbusplasmoidArtworkReady("/music/noart.flac", "")
        verify(bridge.hasResolvedArtwork("/music/noart.flac"))
        compare(bridge.artworkFor("/music/noart.flac"), "")
        compare(tracksChangedSpy.count, 0)
    }

    function test_tracksPayloadDifferingOnlyInArtUpdatesWithoutResetting() {
        bridge.applyTracks([
            { r: 0, t: "One", a: "A", d: "1:00", p: "/music/one.flac" }
        ])
        const tracksRef = bridge.tracks
        tracksChangedSpy.clear()

        bridge.applyTracks([
            { r: 0, t: "One", a: "A", d: "1:00", p: "/music/one.flac", art: "file:///one.png" }
        ])
        compare(tracksChangedSpy.count, 0)
        verify(bridge.tracks === tracksRef)
        compare(bridge.tracks[0].art, "file:///one.png")
        compare(bridge.artworkFor("/music/one.flac"), "file:///one.png")
    }

    function test_dbusOwnerChangeClearsPlayerWhenServiceStops() {
        const watcher = findChild(bridge, "playerServiceSignalWatcher")
        verify(watcher)
        bridge.applyStatus({ active: true, title: "Track", playlists: ["Favorites"] })

        watcher.dbusNameOwnerChanged("org.mpris.MediaPlayer2.musicplayer", ":1.12", "")

        compare(bridge.isPlayerActive, false)
        compare(bridge.title, "")
    }

    function test_statusMessageUpdatesAllPlayerFields() {
        bridge.applyStatus({
            active: true,
            playbackState: "Playing",
            positionMs: 12000,
            durationMs: 180000,
            title: "Track",
            artist: "Artist",
            album: "Album",
            filePath: "/music/track.flac",
            playlistName: "Favorites",
            viewPlaylistName: "Recent",
            sortColumn: 7,
            sortOrder: Qt.DescendingOrder,
            searchQuery: "title:Track",
            volume: 70,
            repeatMode: 2,
            shuffleEnabled: true,
            playlists: ["Favorites", "Recent"]
        })

        compare(bridge.isPlayerActive, true)
        compare(bridge.isPlaying, true)
        compare(bridge.title, "Track")
        compare(bridge.artist, "Artist")
        compare(bridge.currentFilePath, "/music/track.flac")
        compare(bridge.playbackPlaylistName, "Favorites")
        compare(bridge.playlistName, "Recent")
        compare(bridge.sortColumn, 7)
        compare(bridge.sortOrder, Qt.DescendingOrder)
        compare(bridge.searchQuery, "title:Track")
        compare(bridge.durationMs, 180000)
        compare(bridge.repeatMode, 2)
        compare(bridge.playlists.length, 2)
    }

    function test_tracksMessageReplacesTheTable() {
        bridge.applyTracks([
            { r: 0, t: "One", a: "A", d: "1:00", p: "/music/one.flac" },
            { r: 1, t: "Two", a: "B", d: "2:00", p: "/music/two.flac" }
        ])

        compare(bridge.tracks.length, 2)
        compare(bridge.tracks[1].t, "Two")
    }

    function test_unchangedTracksPayloadDoesNotReplaceTheTable() {
        bridge.applyTracks([
            { r: 0, t: "One", a: "A", d: "1:00", p: "/music/one.flac" },
            { r: 1, t: "Two", a: "B", d: "2:00", p: "/music/two.flac" }
        ])
        const tracks = bridge.tracks

        bridge.applyTracks([
            { r: 0, t: "One", a: "A", d: "1:00", p: "/music/one.flac" },
            { r: 1, t: "Two", a: "B", d: "2:00", p: "/music/two.flac" }
        ])

        verify(bridge.tracks === tracks)
    }

    function test_unchangedPlaylistsDoNotReplaceTheModel() {
        bridge.applyStatus({ active: true, playlists: ["Favorites", "Recent"] })
        const playlists = bridge.playlists

        bridge.applyStatus({ active: true, playlists: ["Favorites", "Recent"] })
        verify(bridge.playlists === playlists)

        bridge.applyStatus({ active: true, playlists: ["Favorites"] })
        verify(bridge.playlists !== playlists)
        compare(bridge.playlists.length, 1)
    }

    // The seek bar runs on a wall-clock anchor, so a late tick still lands on
    // the position the player is actually at.
    function test_positionFollowsWallTimeWhilePlaying() {
        bridge.applyStatus({ active: true, playbackState: "Playing", positionMs: 1000,
                             durationMs: 180000 })
        const start = bridge.positionMs
        wait(250)
        verify(bridge.positionMs > start)
        verify(bridge.positionMs < start + 1500)
    }

    function test_pausedStatusPinsThePosition() {
        bridge.applyStatus({ active: true, playbackState: "Paused", positionMs: 5000,
                             durationMs: 180000 })
        compare(bridge.positionMs, 5000)
        wait(150)
        compare(bridge.positionMs, 5000)
    }

    // A status update can lag the local clock; it must not snap the bar back.
    function test_smallStatusDriftKeepsTheSmoothClock() {
        bridge.applyStatus({ active: true, playbackState: "Playing", positionMs: 60000,
                             durationMs: 180000 })
        const before = bridge.positionMs
        bridge.applyStatus({ active: true, playbackState: "Playing", positionMs: 59700,
                             durationMs: 180000 })
        verify(bridge.positionMs >= before)
    }

    function test_largePositionDriftResyncs() {
        bridge.applyStatus({ active: true, playbackState: "Playing", positionMs: 20000,
                             durationMs: 180000 })
        verify(Math.abs(bridge.positionMs - 20000) < 500)
    }

    // A status update during a command can still describe its previous state.
    function test_commandHoldIgnoresStaleStatus() {
        bridge.applyStatus({ active: true, playbackState: "Playing", positionMs: 1000,
                             durationMs: 180000 })
        bridge.holdLocalState()
        bridge.applyStatus({ active: true, playbackState: "Paused", positionMs: 1200,
                             durationMs: 180000 })
        compare(bridge.playbackState, "Playing")
        compare(bridge.positionMs, 1000)
    }

    // The A-B button applies the engine's A -> B -> clear order locally, so the
    // marker lands on the click instead of a poll later.
    function test_aBMarkerClicksFollowTheEngineOrder() {
        bridge.applyStatus({ active: true, playbackState: "Paused", positionMs: 0,
                             durationMs: 180000, loopAMs: -1, loopBMs: -1 })

        compare(bridge.nextLoopState(1000).a, 1000)
        compare(bridge.nextLoopState(1000).b, -1)

        bridge.loopAMs = 1000
        compare(bridge.nextLoopState(2000).b, 2000)
        // A click before A moves A instead of creating an inverted loop.
        compare(bridge.nextLoopState(500).a, 500)

        bridge.loopAMs = 1000
        bridge.loopBMs = 2000
        compare(bridge.nextLoopState(1500).a, -1)
        compare(bridge.nextLoopState(1500).b, -1)
    }

    function test_inactiveStatusClearsTheWidget() {
        bridge.applyStatus({ active: false })

        compare(bridge.isPlayerActive, false)
        compare(bridge.title, "")
        compare(bridge.tracks.length, 0)
        compare(bridge.playlists.length, 0)
        compare(bridge.positionMs, 0)
    }

    function test_offlinePlayRequestsMinimizedPlayerStartup() {
        bridge.applyStatus(null)
        startupSpy.clear()
        launchedCommands = []

        bridge.togglePlayPause()

        compare(startupSpy.count, 1)
        compare(startupSpy.signalArguments[0][0], true)
        compare(launchedCommands.length, 1)
        compare(launchedCommands[0], "musicplayer --minimized --play")
        verify(bridge.launchPending)

        // A second widget click while the process is starting does not spawn
        // another copy or trigger the single-instance window activation path.
        bridge.togglePlayPause()
        compare(startupSpy.count, 1)
        compare(launchedCommands.length, 1)
    }

    function test_disabledBridgeNeverExecutesLaunchCommands() {
        disabledBridge.applyStatus(null)
        disabledBridge.togglePlayPause()

        const source = findChild(disabledBridge, "playerCommandSource")
        verify(source)
        compare(source.connectedSources.length, 0)
    }

    function test_staleLaunchPlayAfterStartDoesNotAutoPlayOnRestart() {
        const watcher = findChild(bridge, "playerServiceSignalWatcher")
        verify(watcher)
        bridge.applyStatus(null)
        startupSpy.clear()
        launchedCommands = []

        // First click starts minimized; second click queues play while launch is pending.
        bridge.startMinimized()
        bridge.togglePlayPause()
        verify(bridge.launchPending)
        verify(bridge.launchPlayAfterStart)
        compare(launchedCommands.length, 1)
        compare(launchedCommands[0], "musicplayer --minimized")

        // Status arriving directly clears the deferred play flag so a later restart
        // cannot unexpectedly start playback.
        bridge.applyStatus({ active: true, playbackState: "Paused", title: "Track" })
        compare(bridge.launchPending, false)
        compare(bridge.launchPendingWillPlay, false)
        compare(bridge.launchPlayAfterStart, false)

        watcher.dbusNameOwnerChanged("org.dotfiles.musicplayer", ":1.1", "")
        compare(bridge.isPlayerActive, false)
        watcher.dbusNameOwnerChanged("org.dotfiles.musicplayer", "", ":1.2")
        compare(bridge.launchPlayAfterStart, false)
        compare(bridge.playbackState, "Stopped")
    }
}
