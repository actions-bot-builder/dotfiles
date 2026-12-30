import QtQuick
import org.kde.plasma.plasma5support as P5Support
import org.kde.plasma.workspace.dbus as DBus
import "PlayerUtils.js" as PlayerUtils

// Shares playback state across both widgets while keeping each view local.
Item {
    id: bridge

    visible: false

    property bool isPlayerActive: false
    property string playbackState: "Stopped"
    readonly property bool isPlaying: playbackState === "Playing"
    property real positionMs: 0
    property real durationMs: 0
    property string title: ""
    property string artist: ""
    property string album: ""
    property string artUrl: ""
    property string currentFilePath: ""
    property string playlistName: ""
    property string playbackPlaylistName: ""
    property int volume: 100
    property int repeatMode: 0
    property bool shuffleEnabled: false
    property int currentPlayingRow: -1
    property int sortColumn: -1
    property int sortOrder: Qt.AscendingOrder
    property string searchQuery: ""
    property real loopAMs: -1
    property real loopBMs: -1

    property var tracks: []
    property var playlists: []
    property var artworkByPath: ({})
    property var _resolvedArtworkPaths: ({})
    property int artworkRevision: 0

    property bool bridgeEnabled: true
    /// Tests assign a recorder here so bridge behavior can be checked without
    /// spawning the user's installed musicplayer binary.
    property var commandRunner: null
    property bool launchPending: false
    property bool launchPendingWillPlay: false
    property bool launchPlayAfterStart: false

    property int trackRequestSerial: 0

    /// The local playback clock: `positionMs` advances by wall time from this
    /// anchor, so a late or throttled tick cannot make the seek bar fall behind
    /// the real position.
    property double clockAnchorWallMs: 0
    property double clockAnchorPosMs: 0
    /// Keep a click visible until the backend reports the resulting state.
    property double pendingUntil: 0

    signal playerStartRequested(bool startPlaying)
    signal artworkUpdated(string filePath, string artUrl)

    function clampPosition(ms) {
        const value = Math.max(0, Number(ms) || 0)
        const duration = Number(durationMs) || 0
        return duration > 0 ? Math.min(duration, value) : value
    }

    /// Makes `posMs` the truth and restarts the wall clock from it.
    function anchorClock(posMs) {
        positionMs = clampPosition(posMs)
        clockAnchorPosMs = positionMs
        clockAnchorWallMs = Date.now()
    }

    /// Where playback is now according to the wall clock, whether or not a
    /// timer tick has been delivered.
    function predictedPosition() {
        if (!isPlaying)
            return positionMs
        const elapsed = Date.now() - clockAnchorWallMs
        return elapsed > 0 ? clampPosition(clockAnchorPosMs + elapsed) : positionMs
    }

    function advanceClock() {
        if (!isPlaying)
            return
        positionMs = predictedPosition()
    }

    /// Keeps the local state authoritative for a moment after a command.
    function holdLocalState() {
        pendingUntil = Date.now() + 900
    }

    function applyStatus(s) {
        if (!s || !s.active) {
            launchPending = false
            launchPendingWillPlay = false
            launchPlayAfterStart = false
            launchTimeout.stop()
            isPlayerActive = false
            playbackState = "Stopped"
            title = ""
            artist = ""
            album = ""
            artUrl = ""
            currentFilePath = ""
            playbackPlaylistName = ""
            currentPlayingRow = -1
            playlistName = ""
            sortColumn = -1
            sortOrder = Qt.AscendingOrder
            searchQuery = ""
            durationMs = 0
            anchorClock(0)
            pendingUntil = 0
            loopAMs = -1
            loopBMs = -1
            if (tracks.length > 0)
                tracks = []
            if (playlists.length > 0)
                playlists = []
            if (Object.keys(artworkByPath).length > 0 || Object.keys(_resolvedArtworkPaths).length > 0) {
                artworkByPath = ({})
                _resolvedArtworkPaths = ({})
                artworkRevision += 1
            }
            return
        }
        const wasActive = isPlayerActive
        isPlayerActive = true
        durationMs = s.durationMs || 0

        const incomingState = s.playbackState || "Stopped"
        // Keep optimistic feedback until the command reply arrives.
        if (Date.now() >= pendingUntil) {
            const wasPlaying = isPlaying
            const predicted = wasPlaying ? predictedPosition() : positionMs
            playbackState = incomingState
            const incomingPos = Number(s.positionMs) || 0
            // Correct small drift without snapping the interpolated clock back.
            const keepSmooth = wasPlaying && incomingState === "Playing" &&
                               Math.abs(incomingPos - predicted) <= 1200
            if (!keepSmooth)
                anchorClock(incomingPos)
            loopAMs = s.loopAMs !== undefined ? Number(s.loopAMs) : -1
            loopBMs = s.loopBMs !== undefined ? Number(s.loopBMs) : -1
        }
        title = s.title || ""
        artist = s.artist || ""
        album = s.album || ""
        artUrl = s.artUrl || ""
        currentFilePath = s.filePath || ""
        playbackPlaylistName = s.playlistName || ""
        playlistName = s.viewPlaylistName !== undefined ? String(s.viewPlaylistName || "") : ""
        sortColumn = s.sortColumn !== undefined ? Number(s.sortColumn) : -1
        sortOrder = s.sortOrder !== undefined ? Number(s.sortOrder) : Qt.AscendingOrder
        searchQuery = String(s.searchQuery || "")
        launchPending = false
        launchPendingWillPlay = false
        launchPlayAfterStart = false
        launchTimeout.stop()
        volume = s.volume !== undefined ? s.volume : 100
        repeatMode = s.repeatMode !== undefined ? s.repeatMode : 0
        shuffleEnabled = !!s.shuffleEnabled
        currentPlayingRow = s.currentPlayingRow !== undefined ? s.currentPlayingRow : -1
        const nextPlaylists = Array.isArray(s.playlists) ? s.playlists.map(String) : []
        if (!sameStringList(playlists, nextPlaylists))
            playlists = nextPlaylists
        if (!wasActive)
            requestTracks(playlistName)
    }

    function sameStringList(left, right) {
        if (left.length !== right.length)
            return false
        for (let i = 0; i < left.length; ++i) {
            if (String(left[i]) !== String(right[i]))
                return false
        }
        return true
    }

    function playerMessage(service, path, iface, member, args) {
        return new DBus.dbusMessage({
            service: service,
            path: path,
            interface: iface,
            member: member,
            arguments: args || []
        })
    }

    function requestTracks(viewName) {
        if (!bridgeEnabled)
            return
        const serial = ++trackRequestSerial
        const reply = DBus.SessionBus.asyncCall(playerMessage(
            "org.dotfiles.musicplayer", "/org/dotfiles/musicplayer",
            "org.dotfiles.musicplayer", "plasmoidTracksJson", [String(viewName)]))
        reply.finished.connect(function() {
            if (serial !== bridge.trackRequestSerial || reply.isError)
                return
            const values = reply.values
            if (values.length > 0) {
                try {
                    bridge.applyTracks(JSON.parse(String(values[0])))
                } catch (e) {
                    bridge.applyTracks([])
                }
            }
        })
    }

    function requestStatus() {
        if (!bridgeEnabled)
            return
        const reply = DBus.SessionBus.asyncCall(playerMessage(
            "org.dotfiles.musicplayer", "/org/dotfiles/musicplayer",
            "org.dotfiles.musicplayer", "plasmoidStatusJson", []))
        reply.finished.connect(function() {
            if (reply.isError || reply.values.length === 0)
                return
            try {
                bridge.applyStatus(JSON.parse(String(reply.values[0])))
            } catch (e) {
                console.warn("Musicplayer status response was invalid:", e)
            }
        })
    }

    function artworkFor(filePath) {
        const path = String(filePath || "")
        return path.length > 0 ? (artworkByPath[path] || "") : ""
    }

    function hasResolvedArtwork(filePath) {
        const path = String(filePath || "")
        return path.length > 0 && _resolvedArtworkPaths[path] === true
    }

    function requestArtwork(filePath) {
        const path = String(filePath || "")
        if (!bridgeEnabled || path.length === 0 || hasResolvedArtwork(path))
            return
        const reply = DBus.SessionBus.asyncCall(playerMessage(
            "org.dotfiles.musicplayer", "/org/dotfiles/musicplayer",
            "org.dotfiles.musicplayer", "requestPlasmoidArtwork", [path]))
        reply.finished.connect(function() {
            if (reply.isError)
                console.warn("Musicplayer artwork request failed:", reply.error.message)
        })
    }

    function openSpotifyArtist(url) {
        const profileUrl = String(url || "").trim()
        if (!bridgeEnabled || profileUrl.length === 0)
            return
        callPlayer("openSpotifyArtist", [profileUrl])
    }

    function runCommand(cmd) {
        if (!cmd)
            return
        if (commandRunner) {
            commandRunner(String(cmd))
            return
        }
        if (bridgeEnabled)
            commandSource.connectSource(cmd)
    }

    function callPlayer(method, args, callback) {
        if (!bridgeEnabled)
            return null
        const reply = DBus.SessionBus.asyncCall(playerMessage(
            "org.dotfiles.musicplayer", "/org/dotfiles/musicplayer",
            "org.dotfiles.musicplayer", method, args))
        reply.finished.connect(function() {
            bridge.pendingUntil = 0
            if (reply.isError)
                console.warn("Musicplayer D-Bus call failed:", method, reply.error.message)
        })
        if (callback) {
            reply.finished.connect(function() {
                callback(!reply.isError, reply.values)
            })
        }
        return reply
    }

    function sameLinkArray(left, right) {
        const leftLen = left && typeof left.length === "number" ? left.length : 0
        const rightLen = right && typeof right.length === "number" ? right.length : 0
        if (leftLen !== rightLen)
            return false
        for (let i = 0; i < leftLen; ++i) {
            const a = left[i] || ({})
            const b = right[i] || ({})
            if (a.n !== b.n || a.u !== b.u || a.i !== b.i)
                return false
        }
        return true
    }

    function sameTrackRow(left, right) {
        if (left === right)
            return true
        if (!left || !right)
            return false
        const leftKeys = Object.keys(left)
        const rightKeys = Object.keys(right)
        for (let i = 0; i < leftKeys.length; ++i) {
            const key = leftKeys[i]
            if (key === "art")
                continue
            if (key === "l") {
                if (!sameLinkArray(left.l, right.l))
                    return false
            } else if (left[key] !== right[key]) {
                return false
            }
        }
        for (let i = 0; i < rightKeys.length; ++i) {
            const key = rightKeys[i]
            if (key === "art" || key === "l")
                continue
            if (!Object.prototype.hasOwnProperty.call(left, key) && right[key] !== undefined)
                return false
        }
        return sameLinkArray(left.l, right.l)
    }

    function sameTracksContent(left, right) {
        if (left.length !== right.length)
            return false
        for (let i = 0; i < left.length; ++i) {
            if (!sameTrackRow(left[i], right[i]))
                return false
        }
        return true
    }

    function syncArtworkFromRows(rows, targetRows) {
        let nextArt = null
        let nextResolved = null
        const updatedPaths = []
        for (let i = 0; i < rows.length; ++i) {
            const row = rows[i]
            const path = String((row && row.p) || "")
            if (path.length === 0)
                continue
            const rowArt = String((row && row.art) || "")
            if (rowArt.length > 0) {
                if (_resolvedArtworkPaths[path] !== true) {
                    if (!nextResolved)
                        nextResolved = Object.assign({}, _resolvedArtworkPaths)
                    nextResolved[path] = true
                }
                if ((artworkByPath[path] || "") !== rowArt) {
                    if (!nextArt)
                        nextArt = Object.assign({}, artworkByPath)
                    nextArt[path] = rowArt
                    updatedPaths.push([path, rowArt])
                }
                if (targetRows && i < targetRows.length && targetRows[i] && targetRows[i].art !== rowArt)
                    targetRows[i].art = rowArt
            } else if (targetRows && i < targetRows.length && targetRows[i] && !targetRows[i].art && artworkByPath[path]) {
                targetRows[i].art = artworkByPath[path]
            }
        }
        if (nextResolved)
            _resolvedArtworkPaths = nextResolved
        if (nextArt) {
            artworkByPath = nextArt
            artworkRevision += 1
            for (let i = 0; i < updatedPaths.length; ++i)
                artworkUpdated(updatedPaths[i][0], updatedPaths[i][1])
        }
    }

    function applyTracks(value) {
        const rows = Array.isArray(value) ? value : []
        // An empty result is the common "file missing" case; do not reset the
        // ListView model while it is already empty.
        if (rows.length === 0 && tracks.length === 0)
            return
        if (sameTracksContent(rows, tracks)) {
            syncArtworkFromRows(rows, tracks)
            return
        }
        syncArtworkFromRows(rows, rows)
        tracks = rows
    }

    function openWindow() {
        runCommand("musicplayer")
    }

    function startMinimized() {
        requestMinimizedStart(false)
    }

    function requestMinimizedStart(startPlaying) {
        if (launchPending) {
            if (startPlaying && !launchPendingWillPlay)
                launchPlayAfterStart = true
            return
        }
        launchPending = true
        launchPendingWillPlay = !!startPlaying
        launchPlayAfterStart = false
        launchTimeout.restart()
        playerStartRequested(!!startPlaying)
    }

    function selectPlaylist(name) {
        callPlayer("selectPlaylist", [String(name)], function(ok) {
            if (ok) {
                playlistName = String(name)
                requestTracks(playlistName)
            }
        })
    }

    function showLibrary() {
        callPlayer("onLibraryViewRequested", [], function(ok) {
            if (ok) {
                playlistName = ""
                requestTracks("")
            }
        })
    }

    function setLibrarySort(column, order) {
        if (playlistName.length > 0)
            return
        callPlayer("setPlasmoidLibrarySort", [Number(column), Number(order)])
    }

    function setSearchQuery(query) {
        const value = String(query || "")
        callPlayer("setPlasmoidSearchQuery", [value])
    }

    function playTrackByPath(filePath, rowIndex) {
        if (!filePath)
            return
        const index = Number(rowIndex)
        playbackState = "Playing"
        isPlayerActive = true
        anchorClock(0)
        holdLocalState()
        callPlayer("playTrackFromPlasmoid", [playlistName, index, String(filePath)])
    }

    function seekMs(posMs) {
        const safeMs = Math.round(Number(posMs) || 0)
        anchorClock(PlayerUtils.seekTarget(0, durationMs, safeMs))
        holdLocalState()
        callPlayer("seekMs", [safeMs])
    }

    /// The A -> B -> clear transition one marker click performs, in the order
    /// AudioEngine::toggleLoopAt applies it.
    function nextLoopState(posMs) {
        const safeMs = Math.max(0, Math.round(Number(posMs) || 0))
        if (loopAMs < 0)
            return { a: safeMs, b: -1 }
        if (loopBMs < 0)
            return safeMs > loopAMs ? { a: loopAMs, b: safeMs } : { a: safeMs, b: -1 }
        return { a: -1, b: -1 }
    }

    function toggleLoopAt(posMs) {
        const safeMs = Math.max(0, Math.round(Number(posMs) || 0))
        const next = nextLoopState(safeMs)
        loopAMs = next.a
        loopBMs = next.b
        holdLocalState()
        callPlayer("toggleLoopAt", [safeMs])
    }

    function seekRelative(deltaMs) {
        const delta = Math.round(Number(deltaMs) || 0)
        anchorClock(PlayerUtils.seekTarget(positionMs, durationMs, delta))
        holdLocalState()
        callPlayer("seekRelative", [delta])
    }

    /// Runs a player method on the app's own D-Bus object. MPRIS is only the
    /// fallback: its object is /org/mpris/MediaPlayer2 (not /Player), and the
    /// old /Player path silently failed, which is why play/stop felt dead.
    function runPlayerCommand(method, mprisMethod) {
        callPlayer(method, [], function(ok) {
            if (ok || !mprisMethod)
                return
            DBus.SessionBus.asyncCall(playerMessage(
                "org.mpris.MediaPlayer2.musicplayer", "/org/mpris/MediaPlayer2",
                "org.mpris.MediaPlayer2.Player", mprisMethod, []))
        })
    }

    /// Flip local state immediately while the asynchronous command completes.
    function togglePlayPause() {
        if (!isPlayerActive) {
            requestMinimizedStart(true)
            return
        }
        if (isPlaying) {
            advanceClock()
            playbackState = "Paused"
        } else {
            anchorClock(positionMs)
            playbackState = "Playing"
        }
        holdLocalState()
        runPlayerCommand("togglePlayPause", "PlayPause")
    }

    function stopPlayback() {
        playbackState = "Stopped"
        anchorClock(0)
        holdLocalState()
        runPlayerCommand("stopPlayback", "Stop")
    }

    function nextTrack() {
        anchorClock(0)
        holdLocalState()
        runPlayerCommand("onNextClicked", "Next")
    }

    function prevTrack() {
        anchorClock(0)
        holdLocalState()
        runPlayerCommand("onPrevClicked", "Previous")
    }

    function openSettings() {
        runPlayerCommand("openSettings")
    }

    function toggleShuffle() {
        callPlayer("toggleShuffle")
    }

    function toggleRepeat() {
        callPlayer("cycleRepeatMode")
    }

    function setRepeatMode(mode) {
        const value = Number(mode)
        if (!Number.isInteger(value) || value < 0 || value > 2)
            return
        repeatMode = value
        callPlayer("setRepeatMode", [value])
    }

    // SignalWatcher matches by interface and invokes a handler named after the
    // signal member; every watcher on this interface receives every signal and
    // warns when that signal has no handler. Keep all player signal handlers on
    // one watcher so status updates cannot flood the journal.
    DBus.SignalWatcher {
        objectName: "playerStatusSignalWatcher"
        enabled: bridge.bridgeEnabled
        service: "org.dotfiles.musicplayer"
        path: "/org/dotfiles/musicplayer"
        iface: "org.dotfiles.musicplayer"

        function dbusplasmoidStatusChanged(statusJson) {
            try {
                bridge.applyStatus(JSON.parse(String(statusJson)))
            } catch (e) {
                bridge.applyStatus(null)
            }
        }

        function dbusplasmoidTracksChanged(tracksJson) {
            try {
                bridge.applyTracks(JSON.parse(String(tracksJson)))
            } catch (e) {
                bridge.applyTracks([])
            }
        }

        function dbusplasmoidArtistLinksChanged() {
            bridge.requestTracks(bridge.playlistName)
        }

        function dbusplasmoidArtworkReady(filePath, artUrl) {
            const path = String(filePath || "")
            const url = String(artUrl || "")
            if (path.length === 0)
                return
            if (bridge._resolvedArtworkPaths[path] !== true) {
                const nextResolved = Object.assign({}, bridge._resolvedArtworkPaths)
                nextResolved[path] = true
                bridge._resolvedArtworkPaths = nextResolved
            }
            if ((bridge.artworkByPath[path] || "") !== url) {
                const nextArt = Object.assign({}, bridge.artworkByPath)
                nextArt[path] = url
                bridge.artworkByPath = nextArt
                bridge.artworkRevision += 1
                bridge.artworkUpdated(path, url)
            }
            if (!url)
                return
            for (let i = 0; i < bridge.tracks.length; ++i) {
                if (String(bridge.tracks[i].p || "") === path && bridge.tracks[i].art !== url)
                    bridge.tracks[i].art = url
            }
        }
    }

    DBus.SignalWatcher {
        objectName: "playerServiceSignalWatcher"
        enabled: bridge.bridgeEnabled
        service: "org.freedesktop.DBus"
        path: "/org/freedesktop/DBus"
        iface: "org.freedesktop.DBus"

        function dbusNameAcquired(name) {}
        function dbusNameLost(name) {}

        function dbusNameOwnerChanged(name, oldOwner, newOwner) {
            if (name === "org.dotfiles.musicplayer") {
                if (!String(newOwner))
                    bridge.applyStatus(null)
                else {
                    const playAfterStart = bridge.launchPlayAfterStart
                    bridge.launchPending = false
                    bridge.launchPendingWillPlay = false
                    bridge.launchPlayAfterStart = false
                    launchTimeout.stop()
                    if (playAfterStart)
                        bridge.callPlayer("startPlayback", [])
                    bridge.requestStatus()
                }
            } else if (name === "org.mpris.MediaPlayer2.musicplayer" && !String(newOwner)) {
                bridge.applyStatus(null)
            }
        }
    }

    onPlayerStartRequested: (startPlaying) => {
        const command = "musicplayer --minimized" + (startPlaying ? " --play" : "")
        runCommand(command)
    }

    Component.onCompleted: requestStatus()

    // Playback commands are one-shot sources; interval 0 runs each connected
    // command once, and only a user action connects one.
    P5Support.DataSource {
        id: commandSource
        objectName: "playerCommandSource"
        engine: "executable"

        onNewData: (sourceName, data) => {
            disconnectSource(sourceName)
        }
    }

    Timer {
        id: launchTimeout
        interval: 30000
        repeat: false
        onTriggered: {
            bridge.launchPending = false
            bridge.launchPendingWillPlay = false
            bridge.launchPlayAfterStart = false
        }
    }

    Timer {
        interval: 100
        running: bridge.isPlaying
        repeat: true
        onTriggered: bridge.advanceClock()
    }
}
