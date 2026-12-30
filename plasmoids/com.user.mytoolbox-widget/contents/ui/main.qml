import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC
import org.kde.kwindowsystem
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import Watchers.Native 1.0 as Native

import CommonUi 1.0 as UI
import "../../../common/twitch" as Twitch
import "MytoolboxUtils.js" as Utils

PlasmoidItem {
    id: root

    Native.NativeJsonStore {
        id: jsonStore
    }

    // Shared Twitch player opened from a live stream row; the WebEngine view
    // loads lazily when the video-only window is first shown.
    Twitch.PlayerWindow {
        id: twitchPlayerWindow
    }

    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground
    preferredRepresentation: fullRepresentation

    property bool loadedMain: false
    property bool toolboxOffline: false
    property string offlineDetail: ""
    property string parseError: ""
    property var failedServices: []
    property var remoteErrors: []
    property string dotfilesError: ""
    property string dotfilesStatus: ""
    property string dotfilesLastSync: ""
    property bool dotfilesPaused: false
    property var blockedRemotes: []
    property var remotes: []
    property var links: []
    property var twitchStreams: []
    property var rssNews: []
    property string rssSearchText: ""
    readonly property var filteredRssNews: Utils.filterRssNews(root.rssNews, root.rssSearchText)
    property var rssReadNewsKeys: []
    property var rssReadStateBaseline: ({})
    property bool rssReadStateReady: false
    property bool rssReadStateWritable: false
    property bool rssNewsSnapshotLoaded: false
    readonly property string rssReadStatePath:
        jsonStore.hostConfigPath("mytoolbox-widget", "rss-read.json")
    readonly property bool desktopPeekActive:
        Plasmoid.formFactor === PlasmaCore.Types.Planar && Boolean(KWindowSystem.showingDesktop)
    // The Twitch card opens expanded so the live list is visible without a
    // click; the header collapses it back to one row of streamer avatars.
    property bool twitchExpanded: true
    // Shared Links opens collapsed: the header (and its link count) until the
    // user asks for the table, which keeps the panel short by default.
    property bool linksExpanded: false
    property double nowMs: Date.now()
    property double unavailableSinceMs: 0
    property double graceNowMs: Date.now()
    readonly property bool waitingForDaemon: Utils.isWaitingForDaemon(
        root.unavailableSinceMs, root.graceNowMs)
    readonly property bool showOfflineError: root.toolboxOffline && !root.waitingForDaemon
    readonly property bool showParseError: root.parseError.length > 0 && !root.waitingForDaemon
    property bool l4d2Enabled: false
    property double l4d2LastCheckMs: 0
    readonly property string l4d2LastCheck: l4d2LastCheckMs > 0 ? new Date(l4d2LastCheckMs).toLocaleString() : ""
    property var l4d2Servers: []
    readonly property var visibleL4D2Servers: Utils.visibleL4D2Servers(root.l4d2Servers)
    property double l4d2Now: Date.now()

    readonly property string l4d2RelativeLastCheck: Utils.relativeTimestamp(l4d2LastCheckMs, l4d2Now)

    Timer {
        id: rssDesktopPeekTimer
        interval: Utils.RSS_DESKTOP_PEEK_DELAY_MS
        repeat: false
        onTriggered: {
            if (root.desktopPeekActive && root.rssReadStateReady)
                root.markTopRssNewsRead()
        }
    }

    // A flick can reveal many rows at once; coalesce the atomic read-state
    // writes until scrolling settles.
    Timer {
        id: rssReadSaveTimer
        interval: 250
        repeat: false
        onTriggered: root.saveRssReadState()
    }

    function resetRssDesktopPeekTimer() {
        if (root.desktopPeekActive && root.rssReadStateReady)
            rssDesktopPeekTimer.restart()
        else
            rssDesktopPeekTimer.stop()
    }

    onDesktopPeekActiveChanged: resetRssDesktopPeekTimer()
    onRssReadStateReadyChanged: resetRssDesktopPeekTimer()
    onRssNewsChanged: resetRssDesktopPeekTimer()

    function relativeTimestampDelay() {
        if (!l4d2LastCheckMs)
            return 60000;
        const ageMs = Math.max(0, l4d2Now - l4d2LastCheckMs);
        const seconds = Math.floor(ageMs / 1000);
        if (seconds < 5)
            return Math.max(100, 5000 - ageMs);
        if (seconds < 60)
            return Math.max(100, 1000 - (ageMs % 1000));
        if (seconds < 3600)
            return Math.max(1000, 60000 - (ageMs % 60000));
        if (seconds < 86400)
            return Math.max(1000, 3600000 - (ageMs % 3600000));
        return Math.max(1000, 86400000 - (ageMs % 86400000));
    }

    Timer {
        interval: 5000
        running: root.expanded
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            const now = Date.now()
            root.nowMs = now
            root.l4d2Now = now
        }
    }

    // Re-evaluate the startup grace window promptly so the waiting callout
    // turns into the normal offline/error callouts after 20 seconds. Once the
    // grace period expires the timer stops until a new unavailability streak.
    Timer {
        interval: 500
        running: root.waitingForDaemon
        repeat: true
        onTriggered: root.graceNowMs = Date.now()
    }

    function setUnavailable(unavailable) {
        const now = Date.now()
        root.graceNowMs = now
        const next = Utils.updateUnavailableSince(unavailable, root.unavailableSinceMs, now)
        if (root.unavailableSinceMs !== next)
            root.unavailableSinceMs = next
    }

    function linkExpiryColor(link) {
        const expiryMs = Utils.linkExpiryMs(link);
        if (!expiryMs)
            return UI.Theme.muted;
        return expiryMs <= root.nowMs ? UI.Theme.danger : UI.Theme.text;
    }

    function fileGlyphColor(status) {
        return { "A": UI.Theme.success, "D": UI.Theme.danger, "M": UI.Theme.warning }[Utils.fileStatusCode(status)];
    }

    function dotfilesStatusColor() {
        if (root.dotfilesStatus.indexOf("Error:") === 0)
            return UI.Theme.danger;
        if (root.dotfilesPaused)
            return UI.Theme.dimText;
        if (root.dotfilesStatus === "Syncing...")
            return UI.Theme.accent;
        if (root.dotfilesStatus === "Synced" || root.dotfilesStatus === "Watching")
            return UI.Theme.success;
        return UI.Theme.muted;
    }

    function remoteStatusColor(remote) {
        if (!remote || !remote.status)
            return UI.Theme.muted
        const st = remote.status
        if (st.is_critical_error || st.is_marker_error || st.max_delete_reached)
            return UI.Theme.danger
        if (st.is_syncing)
            return UI.Theme.accent
        if (st.is_paused)
            return UI.Theme.dimText
        const failureTone = Utils.remoteStatusTone(remote)
        if (failureTone === "danger")
            return UI.Theme.danger
        if (failureTone === "warning" || st.is_warning || st.has_lock_error || st.needs_resync
                || st.is_storage_alert || st.is_overdue || st.has_hash_warning)
            return UI.Theme.warning
        if (st.last_sync)
            return UI.Theme.success
        return UI.Theme.muted
    }

    function storageColor(st) {
        if (Utils.storageFraction(st) >= 0.95)
            return UI.Theme.danger
        const free = Utils.storageFreeBytes(st)
        if (free < 100 * 1000 * 1000)
            return UI.Theme.danger
        if (free < 500 * 1000 * 1000)
            return UI.Theme.warning
        return UI.Theme.accent
    }

    readonly property bool warningStatus: root.waitingForDaemon
        || root.toolboxOffline || !root.loadedMain
    readonly property bool hasCriticalAlerts: !root.waitingForDaemon && (failedServices.length > 0
        || remoteErrors.length > 0
        || dotfilesError.length > 0
        || blockedRemotes.length > 0
        || showOfflineError
        || showParseError
        || remotes.some(function(r) {
            const st = r && r.status;
            return st && (st.is_critical_error || st.is_marker_error || st.max_delete_reached);
        }))

    function refreshNow() {
        statusSource.refresh()
    }

    function playTwitchStream(stream) {
        const login = String((stream && stream.login) || "").trim()
        if (login.length === 0)
            return
        twitchPlayerWindow.openStream(login)
    }

    function loadRssReadState() {
        const loaded = jsonStore.loadConfig(root.rssReadStatePath, { read_news: [] })
        if (!loaded || !loaded.value || (!loaded.ok && loaded.exists)) {
            console.warn("MyToolbox RSS read state could not be loaded: "
                + (loaded && loaded.error ? loaded.error : "unknown storage error"))
            root.rssReadStateReady = true
            return
        }

        const value = loaded.value
        const readNews = Utils.asList(value.read_news)
        if (!value.read_news || typeof value.read_news === "string"
                || typeof value.read_news.length !== "number"
                || readNews.length !== value.read_news.length
                || readNews.some(function(key) {
                    return typeof key !== "string" || Utils.rssNewsUrl({ url: key }) !== key
                })) {
            console.warn("MyToolbox RSS read state has an invalid read_news list; preserving it")
            root.rssReadStateReady = true
            return
        }

        root.rssReadNewsKeys = readNews.slice(-Utils.RSS_MAX_ITEMS)
        root.rssReadStateBaseline = loaded.baseline || ({})
        root.rssReadStateWritable = !loaded.exists || Number(loaded.storedRevision) <= 1
        if (!root.rssReadStateWritable) {
            console.warn("MyToolbox RSS read state has a newer data revision; it will not be overwritten")
        }
        root.rssReadStateReady = true
    }

    function saveRssReadState() {
        if (!root.rssReadStateWritable)
            return
        rssReadSaveTimer.stop()
        const current = { read_news: root.rssReadNewsKeys.slice(-Utils.RSS_MAX_ITEMS) }
        const saved = jsonStore.saveConfig(
            root.rssReadStatePath, current, root.rssReadStateBaseline, 1)
        if (saved && saved.ok) {
            root.rssReadStateBaseline = current
        } else {
            console.warn("MyToolbox RSS read state could not be saved: "
                + (saved && saved.error ? saved.error : "unknown storage error"))
            root.rssReadStateWritable = false
        }
    }

    function markTopRssNewsRead() {
        if (!root.rssReadStateReady || root.rssNews.length === 0)
            return
        const next = Utils.mergeRssReadNewsKeys(root.rssReadNewsKeys, root.rssNews)
        if (JSON.stringify(next) === JSON.stringify(root.rssReadNewsKeys))
            return
        root.rssReadNewsKeys = next
        saveRssReadState()
    }

    function markViewedRssNewsRead(items) {
        if (!root.rssReadStateReady)
            return
        const next = Utils.mergeRssViewedNewsKeys(root.rssReadNewsKeys, items)
        if (JSON.stringify(next) === JSON.stringify(root.rssReadNewsKeys))
            return
        root.rssReadNewsKeys = next
        if (root.rssReadStateWritable)
            rssReadSaveTimer.restart()
    }

    function pruneRssReadState() {
        if (!root.rssNewsSnapshotLoaded || root.rssNews.length === 0)
            return
        const next = Utils.pruneRssReadNewsKeys(root.rssReadNewsKeys, root.rssNews)
        if (JSON.stringify(next) === JSON.stringify(root.rssReadNewsKeys))
            return
        root.rssReadNewsKeys = next
        saveRssReadState()
    }

    onExpandedChanged: {
        if (root.expanded) {
            statusSource.refresh()
            const now = Date.now()
            nowMs = now
            l4d2Now = now
        }
    }

    UI.WatcherDataSource {
        id: statusSource
        source: "mytoolbox"

        onDataChanged: root.applyStatus(data)
        onErrorChanged: root.applyStatus(data)
        onStaleChanged: root.applyStatus(data)
        onLoadedChanged: root.applyStatus(data)
    }

    // Apply the snapshot that was already loaded while this representation was
    // being created: a data change before the handler is connected would leave
    // the card on an old value (e.g. "Syncing...") until the next update.
    Component.onCompleted: {
        loadRssReadState()
        applyStatus(statusSource.data)
        resetRssDesktopPeekTimer()
    }

    // The data source watches the export, but a missed inotify event must not
    // freeze the panel on one snapshot, and a plasmoid's own `visible` stays
    // false while it is shown in a popup window. Re-read the small JSON file
    // and apply it unconditionally: a restart then catches up within seconds
    // instead of holding the snapshot taken while the watchers were starting.
    Timer {
        interval: 5000
        running: true
        repeat: true
        triggeredOnStart: true
        onTriggered: {
            statusSource.refresh()
            root.applyStatus(statusSource.data)
        }
    }

    function applyStatus(parsed) {
        if (!statusSource.loaded) {
            root.parseError = statusSource.error
            root.toolboxOffline = statusSource.stale || statusSource.error.length > 0
            root.setUnavailable(true)
            return
        }
        try {
            if (!parsed || !Array.isArray(parsed.remote_errors) || !Array.isArray(parsed.blocked)
                    || !Array.isArray(parsed.failed_services)
                    || (parsed.l4d2 !== undefined && !Array.isArray(parsed.l4d2))
                    || (parsed.l4d2_last_check !== undefined && typeof parsed.l4d2_last_check !== "string")
                    || (parsed.remotes !== undefined && !Array.isArray(parsed.remotes))
                    || (parsed.links !== undefined && !Array.isArray(parsed.links))
                    || (parsed.twitch_streams !== undefined && !Array.isArray(parsed.twitch_streams))
                    || (parsed.rss_news !== undefined && !Array.isArray(parsed.rss_news)))
                throw new Error("Invalid MyToolbox export: expected normalized status arrays and plugin fields")
            root.loadedMain = true
            root.parseError = statusSource.error
            root.toolboxOffline = statusSource.stale || statusSource.error.length > 0
            root.setUnavailable(root.toolboxOffline)
            root.offlineDetail = ""

            const nextRemoteErrors = parsed.remote_errors.map(String)
            const nextBlockedRemotes = parsed.blocked.map(String)
            const nextServers = Utils.normalizeL4D2Servers(
                Array.isArray(parsed.l4d2) ? parsed.l4d2 : [])
            const nextFailedServices = parsed.failed_services.slice()
                .sort(function(a, b) { return String(a.name).localeCompare(String(b.name)); })
                .map(function(service) { return String(service.name); })
            const nextRemotes = Array.isArray(parsed.remotes) ? parsed.remotes : []
            const nextLinks = Array.isArray(parsed.links) ? parsed.links : []
            const nextStreams = Array.isArray(parsed.twitch_streams) ? parsed.twitch_streams : []
            const nextNews = Utils.normalizeRssNews(parsed.rss_news)
            if (JSON.stringify(root.remoteErrors) !== JSON.stringify(nextRemoteErrors))
                root.remoteErrors = nextRemoteErrors
            if (root.dotfilesError !== String(parsed.dotfiles_error || ""))
                root.dotfilesError = String(parsed.dotfiles_error || "")
            if (root.dotfilesStatus !== String(parsed.dotfiles_status || ""))
                root.dotfilesStatus = String(parsed.dotfiles_status || "")
            if (root.dotfilesLastSync !== String(parsed.dotfiles_last_sync || ""))
                root.dotfilesLastSync = String(parsed.dotfiles_last_sync || "")
            if (root.dotfilesPaused !== !!parsed.dotfiles_paused)
                root.dotfilesPaused = !!parsed.dotfiles_paused
            if (JSON.stringify(root.blockedRemotes) !== JSON.stringify(nextBlockedRemotes))
                root.blockedRemotes = nextBlockedRemotes
            if (JSON.stringify(root.failedServices) !== JSON.stringify(nextFailedServices))
                root.failedServices = nextFailedServices
            if (JSON.stringify(root.remotes) !== JSON.stringify(nextRemotes))
                root.remotes = nextRemotes
            if (JSON.stringify(root.links) !== JSON.stringify(nextLinks))
                root.links = nextLinks
            if (JSON.stringify(root.twitchStreams) !== JSON.stringify(nextStreams))
                root.twitchStreams = nextStreams
            if (JSON.stringify(root.rssNews) !== JSON.stringify(nextNews))
                root.rssNews = nextNews
            root.rssNewsSnapshotLoaded = true
            root.pruneRssReadState()
            root.l4d2Enabled = Array.isArray(parsed.l4d2)
            root.l4d2LastCheckMs = Utils.parseTimestampMs(parsed.l4d2_last_check)
            if (JSON.stringify(root.l4d2Servers) !== JSON.stringify(nextServers))
                root.l4d2Servers = nextServers
        } catch (e) {
            root.parseError = "Data processing error: " + e.message
            root.setUnavailable(statusSource.stale || statusSource.error.length > 0)
        }
    }

    // One avatar for both accordion states: the collapsed row and the expanded
    // list. Collapsed, a click belongs to the row that expands the card; in the
    // expanded list the whole row opens the video player, so the avatar keeps
    // only its hover tooltip and never owns a separate click.
    component StreamAvatar: Item {
        id: avatar

        required property int index
        required property var modelData

        property int diameter: 25
        property bool interactive: false
        property string tooltipText: ""

        readonly property string avatarUrl: String(modelData.avatar_url || "")

        signal activated()

        implicitWidth: diameter
        implicitHeight: diameter

        width: diameter
        height: diameter

        UI.CircularAvatar {
            anchors.fill: parent
            source: avatar.avatarUrl
            borderWidth: 1
            borderColor: UI.Theme.accent
        }

        Text {
            anchors.centerIn: parent
            visible: avatar.avatarUrl.length === 0
            text: String(avatar.modelData.name || avatar.modelData.login || "").charAt(0)
            textFormat: Text.PlainText
            color: UI.Theme.muted
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.smallFontSize
            font.weight: Font.DemiBold
        }

        UI.ClickableArea {
            id: avatarArea
            anchors.fill: parent
            interactive: avatar.interactive
            onClicked: avatar.activated()
        }

        HoverHandler {
            id: avatarTooltipHover
        }

        UI.ToolTip {
            active: avatarTooltipHover.hovered && avatar.tooltipText.length > 0
            delay: 1000
            text: avatar.tooltipText
        }
    }

    fullRepresentation: UI.Panel {
        Layout.minimumWidth: 320
        Layout.minimumHeight: 240
        Layout.preferredWidth: 420
        Layout.preferredHeight: 900
        border.color: root.hasCriticalAlerts ? UI.Theme.danger
            : (root.warningStatus ? UI.Theme.warning : UI.Theme.border)

        // A tap on the panel background refreshes; it is not a link, so the
        // panel keeps the arrow cursor.
        // click-cursor: exempt
        TapHandler {
            onTapped: root.refreshNow()
        }

        // Use a ColumnLayout as the direct child of Panel to ensure content
        // packs from the top (like devices-bottlenecks-alerts). The Flickable inside
        // fills remaining height and provides scrolling.
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: UI.Theme.padding
            spacing: UI.Theme.spacing

            Flickable {
                id: panelScroll
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: panelColumn.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                QQC.ScrollBar.vertical: UI.ScrollBar {
                    id: panelBar
                }

                ColumnLayout {
                    id: panelColumn
                    width: panelScroll.width - (panelBar.visible && panelBar.size < 1.0
                        ? panelBar.width + UI.Theme.space4 : 0)
                    spacing: UI.Theme.spacing

                RowLayout {
                    Layout.fillWidth: true
                    spacing: UI.Theme.spacing

                    UI.Header {
                        Layout.fillWidth: true
                        title: "MyToolbox"
                        iconSource: Qt.resolvedUrl("../images/mytoolbox.svg")
                    }

                    Rectangle {
                        radius: UI.Theme.xsRadius
                        color: root.hasCriticalAlerts ? UI.Theme.dangerSurface
                            : (root.warningStatus ? UI.Theme.warningSurface : UI.Theme.successSurface)
                        border.width: UI.Theme.borderWidth
                        border.color: root.hasCriticalAlerts ? UI.Theme.danger
                            : (root.warningStatus ? UI.Theme.warning : UI.Theme.success)
                        implicitWidth: statusBadgeRow.implicitWidth + UI.Theme.space12
                        implicitHeight: UI.Theme.space16 + UI.Theme.space4

                        RowLayout {
                            id: statusBadgeRow
                            anchors.centerIn: parent
                            spacing: UI.Theme.space4

                            Rectangle {
                                implicitWidth: UI.Theme.space6
                                implicitHeight: UI.Theme.space6
                                radius: UI.Theme.space4
                                color: root.hasCriticalAlerts ? UI.Theme.danger
                                    : (root.warningStatus ? UI.Theme.warning : UI.Theme.success)
                            }

                            Text {
                                text: root.waitingForDaemon ? "Waiting"
                                    : (!root.loadedMain ? "Loading"
                                    : (root.hasCriticalAlerts ? "Attention"
                                    : (root.toolboxOffline ? "Offline" : "Online")))
                                textFormat: Text.PlainText
                                color: root.hasCriticalAlerts ? UI.Theme.danger
                                    : (root.warningStatus ? UI.Theme.warning : UI.Theme.success)
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                            }
                        }
                    }
                }

                // Alerts only appear while something is wrong, so the status
                // sections below keep their fixed Dotfiles → L4D2 → Twitch →
                // links → remotes order. They stay direct children of this
                // layout: an empty nested layout can keep its assigned height
                // after its last card hides, which leaves a blank gap above
                // the status cards.
                UI.AlertCard {
                    Layout.fillWidth: true
                    visible: root.waitingForDaemon
                    tone: "warning"
                    title: "Waiting for daemon to start up"
                }

                UI.AlertCard {
                    Layout.fillWidth: true
                    visible: !root.waitingForDaemon && root.failedServices.length > 0
                    title: "Failed Services"
                    bulleted: true
                    messages: root.failedServices.map(service => service + " failed")
                }

                UI.AlertCard {
                    Layout.fillWidth: true
                    visible: root.showOfflineError
                    title: "MyToolbox is not running..."
                    messages: root.offlineDetail.length > 0 ? [root.offlineDetail] : []
                }

                UI.AlertCard {
                    Layout.fillWidth: true
                    visible: root.showParseError
                    messages: [root.parseError]
                }

                UI.AlertCard {
                    Layout.fillWidth: true
                    visible: !root.waitingForDaemon && root.remoteErrors.length > 0
                    title: "Remote Errors"
                    bulleted: true
                    messages: root.remoteErrors
                }

                UI.AlertCard {
                    Layout.fillWidth: true
                    visible: !root.waitingForDaemon && root.dotfilesError.length > 0
                    title: "Dotfiles Sync Error"
                    messages: [root.dotfilesError]
                }

                UI.AlertCard {
                    Layout.fillWidth: true
                    visible: !root.waitingForDaemon && root.blockedRemotes.length > 0
                    title: "Blocked Remotes (>30m)"
                    bulleted: true
                    messages: root.blockedRemotes
                }

                UI.Card {
                    Layout.fillWidth: true
                    visible: root.dotfilesStatus.length > 0
                    radius: UI.Theme.radius
                    implicitHeight: dotfilesCol.implicitHeight + 2 * UI.Theme.space8

                    ColumnLayout {
                        id: dotfilesCol
                        anchors.fill: parent
                        anchors.margins: UI.Theme.space8
                        spacing: UI.Theme.space4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: UI.Theme.space6

                            Text {
                                Layout.fillWidth: true
                                text: "Dotfiles Sync"
                                textFormat: Text.PlainText
                                color: UI.Theme.accent
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                                font.weight: Font.DemiBold
                            }

                            Text {
                                visible: root.dotfilesLastSync.length > 0
                                text: root.dotfilesLastSync.length > 0
                                    ? Utils.relativeTimestamp(Utils.parseTimestampMs(root.dotfilesLastSync), root.nowMs)
                                    : ""
                                textFormat: Text.PlainText
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: root.dotfilesStatus.length > 0
                            text: root.dotfilesStatus
                            textFormat: Text.PlainText
                            color: root.dotfilesStatusColor()
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xsFontSize
                            font.weight: Font.DemiBold
                        }
                    }
                }

                UI.Card {
                    Layout.fillWidth: true
                    visible: root.l4d2Enabled
                    radius: UI.Theme.radius
                    implicitHeight: l4d2Col.implicitHeight + 2 * UI.Theme.space8

                    ColumnLayout {
                        id: l4d2Col
                        anchors.fill: parent
                        anchors.margins: UI.Theme.space8
                        spacing: UI.Theme.space4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: UI.Theme.space6

                            Text {
                                Layout.fillWidth: true
                                text: "L4D2 Servers"
                                textFormat: Text.PlainText
                                color: UI.Theme.accent
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                                font.weight: Font.DemiBold
                            }

                            Text {
                                visible: root.l4d2LastCheck.length > 0
                                text: root.l4d2RelativeLastCheck
                                textFormat: Text.PlainText
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: UI.Theme.space8

                            Text {
                                Layout.minimumWidth: UI.Theme.space48
                                Layout.preferredWidth: UI.Theme.space48
                                Layout.maximumWidth: UI.Theme.space48
                                text: "Players"
                                textFormat: Text.PlainText
                                horizontalAlignment: Text.AlignRight
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize - 1
                                font.weight: Font.DemiBold
                            }

                            Text {
                                Layout.minimumWidth: UI.Theme.space48 * 3
                                Layout.preferredWidth: UI.Theme.space48 * 3
                                Layout.maximumWidth: UI.Theme.space48 * 3
                                text: "Map"
                                textFormat: Text.PlainText
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize - 1
                                font.weight: Font.DemiBold
                            }

                            Text {
                                Layout.fillWidth: true
                                text: "Server"
                                textFormat: Text.PlainText
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize - 1
                                font.weight: Font.DemiBold
                            }
                        }

                        Repeater {
                            model: root.l4d2Enabled ? root.visibleL4D2Servers : null

                            delegate: RowLayout {
                                id: l4d2Row
                                required property var modelData
                                Layout.fillWidth: true
                                spacing: UI.Theme.space8

                                HoverHandler {
                                    cursorShape: Qt.PointingHandCursor
                                }

                                TapHandler {
                                    acceptedButtons: Qt.MiddleButton
                                    onTapped: {
                                        const command = Utils.l4d2ConnectCommand(l4d2Row.modelData)
                                        if (command.length > 0
                                                && !Native.NativeShell.runDetachedShellCommand(command))
                                            console.warn("Could not start Steam to connect to the server")
                                    }
                                }

                                Text {
                                    Layout.minimumWidth: UI.Theme.space48
                                    Layout.preferredWidth: UI.Theme.space48
                                    Layout.maximumWidth: UI.Theme.space48
                                    text: String(modelData.players)
                                    textFormat: Text.PlainText
                                    horizontalAlignment: Text.AlignRight
                                    color: modelData.highlight ? UI.Theme.text : UI.Theme.muted
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smallFontSize - 1
                                }

                                Text {
                                    Layout.minimumWidth: UI.Theme.space48 * 3
                                    Layout.preferredWidth: UI.Theme.space48 * 3
                                    Layout.maximumWidth: UI.Theme.space48 * 3
                                    text: modelData.map
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: modelData.highlight ? UI.Theme.text : UI.Theme.muted
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smallFontSize - 1
                                }

                                Text {
                                    Layout.fillWidth: true
                                    text: modelData.name
                                    textFormat: Text.PlainText
                                    elide: Text.ElideRight
                                    color: modelData.highlight ? UI.Theme.text : UI.Theme.muted
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smallFontSize - 1
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: root.visibleL4D2Servers.length === 0
                            text: "None"
                            textFormat: Text.PlainText
                            color: UI.Theme.muted
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.smallFontSize - 1
                            font.italic: true
                        }
                    }
                }

                // Hovering an avatar shows what is playing; clicking a stream
                // row opens the video-only Twitch player window.
                UI.Card {
                    Layout.fillWidth: true
                    visible: root.twitchStreams.length > 0
                    radius: UI.Theme.radius
                    implicitHeight: twitchCol.implicitHeight + 2 * UI.Theme.space8

                    ColumnLayout {
                        id: twitchCol
                        anchors.fill: parent
                        anchors.margins: UI.Theme.space8
                        spacing: UI.Theme.space6

                        // The accordion button: a click collapses the card
                        // again, whichever state it is in. ListRow supplies the
                        // hand cursor and the hover band.
                        UI.ListRow {
                            Layout.fillWidth: true
                            implicitHeight: twitchHeaderRow.implicitHeight + 2 * UI.Theme.space2
                            radius: UI.Theme.xsRadius
                            onClicked: root.twitchExpanded = !root.twitchExpanded

                            RowLayout {
                                id: twitchHeaderRow
                                anchors.fill: parent
                                anchors.margins: UI.Theme.space2
                                spacing: UI.Theme.space6

                                Text {
                                    Layout.fillWidth: true
                                    text: "Twitch Live"
                                    textFormat: Text.PlainText
                                    color: UI.Theme.accent
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smallFontSize
                                    font.weight: Font.DemiBold
                                }

                                Text {
                                    text: root.twitchExpanded ? "▴" : "▾"
                                    textFormat: Text.PlainText
                                    color: UI.Theme.muted
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.xxsFontSize
                                }
                            }
                        }

                        // Collapsed: every live streamer in one row, a small gap
                        // apart until they no longer fit and then overlapping --
                        // the first on top of the second, the second on top of
                        // the third. Clicking the row expands the card.
                        Item {
                            id: twitchAvatarRow
                            Layout.fillWidth: true
                            visible: !root.twitchExpanded
                            implicitHeight: twitchAvatarRow.avatarDiameter

                            readonly property int avatarDiameter: 25
                            readonly property real avatarStep: Utils.avatarRowStep(
                                root.twitchStreams.length, width, avatarDiameter, UI.Theme.space4)

                            Repeater {
                                model: root.twitchExpanded ? null : root.twitchStreams

                                delegate: StreamAvatar {
                                    diameter: twitchAvatarRow.avatarDiameter
                                    x: index * twitchAvatarRow.avatarStep
                                    z: root.twitchStreams.length - index
                                    tooltipText: String(modelData.title || "")
                                }
                            }

                            HoverHandler {
                                cursorShape: Qt.PointingHandCursor
                            }

                            TapHandler {
                                onTapped: root.twitchExpanded = true
                            }
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: root.twitchExpanded
                            spacing: UI.Theme.space6

                            Repeater {
                                model: root.twitchExpanded ? root.twitchStreams : null

                                // The whole row opens the video-only Twitch
                                // player; the avatar keeps only its tooltip.
                                delegate: UI.ListRow {
                                    id: streamRow
                                    required property int index
                                    required property var modelData
                                    objectName: "twitchStreamRow-" + index
                                    Layout.fillWidth: true
                                    implicitHeight: streamContent.implicitHeight
                                    radius: UI.Theme.xsRadius
                                    onClicked: root.playTwitchStream(streamRow.modelData)

                                    readonly property string login: String(modelData.login || "")
                                    readonly property string title: String(modelData.title || "")
                                    readonly property string category: String(modelData.category || "")

                                    RowLayout {
                                        id: streamContent
                                        anchors.fill: parent
                                        spacing: UI.Theme.space8

                                        StreamAvatar {
                                            Layout.alignment: Qt.AlignVCenter
                                            index: streamRow.index
                                            modelData: streamRow.modelData
                                            interactive: false
                                            tooltipText: streamRow.title
                                        }

                                        ColumnLayout {
                                            Layout.fillWidth: true
                                            Layout.minimumWidth: 0
                                            Layout.alignment: Qt.AlignVCenter
                                            spacing: UI.Theme.space2

                                            Text {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                text: streamRow.title
                                                textFormat: Text.PlainText
                                                wrapMode: Text.NoWrap
                                                elide: Text.ElideRight
                                                color: UI.Theme.text
                                                font.family: UI.Theme.fontFamily
                                                font.pixelSize: UI.Theme.smallFontSize
                                                verticalAlignment: Text.AlignVCenter
                                            }

                                            Text {
                                                Layout.fillWidth: true
                                                Layout.minimumWidth: 0
                                                visible: streamRow.category.length > 0
                                                text: streamRow.category
                                                textFormat: Text.PlainText
                                                wrapMode: Text.NoWrap
                                                elide: Text.ElideRight
                                                color: UI.Theme.muted
                                                font.family: UI.Theme.fontFamily
                                                font.pixelSize: UI.Theme.xxsFontSize
                                                verticalAlignment: Text.AlignVCenter
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                UI.Card {
                    Layout.fillWidth: true
                    radius: UI.Theme.radius
                    implicitHeight: linksCol.implicitHeight + 2 * UI.Theme.space8

                    ColumnLayout {
                        id: linksCol
                        anchors.fill: parent
                        anchors.margins: UI.Theme.space8
                        spacing: UI.Theme.space4

                        // The accordion button: a click shows or hides the
                        // table below. ListRow supplies the hand cursor and
                        // the hover band, as on the Twitch header.
                        UI.ListRow {
                            Layout.fillWidth: true
                            implicitHeight: linksHeaderRow.implicitHeight + 2 * UI.Theme.space2
                            radius: UI.Theme.xsRadius
                            onClicked: root.linksExpanded = !root.linksExpanded

                            RowLayout {
                                id: linksHeaderRow
                                anchors.fill: parent
                                anchors.margins: UI.Theme.space2
                                spacing: UI.Theme.space6

                                Text {
                                    Layout.fillWidth: true
                                    text: "Shared Links"
                                    textFormat: Text.PlainText
                                    color: UI.Theme.accent
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.smallFontSize
                                    font.weight: Font.DemiBold
                                }

                                Text {
                                    visible: root.links.length > 0
                                    text: root.links.length === 1 ? "1 link" : root.links.length + " links"
                                    textFormat: Text.PlainText
                                    color: UI.Theme.muted
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.xxsFontSize
                                }

                                Text {
                                    text: root.linksExpanded ? "▴" : "▾"
                                    textFormat: Text.PlainText
                                    color: UI.Theme.muted
                                    font.family: UI.Theme.fontFamily
                                    font.pixelSize: UI.Theme.xxsFontSize
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            visible: root.linksExpanded && root.links.length > 0
                            spacing: UI.Theme.space8

                            Text {
                                Layout.fillWidth: true
                                text: "Target"
                                textFormat: Text.PlainText
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                            }

                            Text {
                                Layout.preferredWidth: 84
                                text: "Remote"
                                textFormat: Text.PlainText
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                            }

                            Text {
                                Layout.preferredWidth: 108
                                text: "Expires"
                                textFormat: Text.PlainText
                                horizontalAlignment: Text.AlignRight
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xxsFontSize
                                font.weight: Font.DemiBold
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            visible: root.linksExpanded && root.links.length > 0
                            Layout.preferredHeight: UI.Theme.borderWidth
                            color: UI.Theme.borderSubtle
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            visible: root.linksExpanded && root.links.length > 0
                            spacing: 0

                            Repeater {
                                model: root.linksExpanded ? root.links : null

                                delegate: UI.ListRow {
                                    id: linkRow
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    implicitHeight: linkContent.implicitHeight
                                    radius: UI.Theme.xsRadius
                                    onClicked: {
                                        const url = Utils.linkUrl(linkRow.modelData)
                                        if (url.length > 0)
                                            Qt.openUrlExternally(url)
                                    }

                                    ColumnLayout {
                                        id: linkContent
                                        anchors.fill: parent
                                        spacing: 0

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: UI.Theme.space8

                                        Text {
                                            Layout.fillWidth: true
                                            text: Utils.linkTarget(linkRow.modelData)
                                            textFormat: Text.PlainText
                                            color: UI.Theme.text
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.xsFontSize
                                            elide: Text.ElideMiddle
                                        }

                                        Text {
                                            Layout.preferredWidth: 84
                                            text: String(linkRow.modelData.remote || "")
                                            textFormat: Text.PlainText
                                            color: UI.Theme.muted
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.xxsFontSize
                                            elide: Text.ElideRight
                                        }

                                        Text {
                                            Layout.preferredWidth: 108
                                            text: Utils.linkExpiryText(linkRow.modelData, root.nowMs)
                                            textFormat: Text.PlainText
                                            horizontalAlignment: Text.AlignRight
                                            color: root.linkExpiryColor(linkRow.modelData)
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.xxsFontSize
                                        }
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        visible: linkRow.index < root.links.length - 1
                                        Layout.preferredHeight: UI.Theme.borderWidth
                                        color: UI.Theme.borderSubtle
                                    }

                                    }
                                }
                            }
                        }

                        Text {
                            Layout.fillWidth: true
                            visible: root.linksExpanded && root.links.length === 0
                            text: "No shared links"
                            textFormat: Text.PlainText
                            color: UI.Theme.muted
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xsFontSize
                            font.italic: true
                        }
                    }
                }

                UI.Card {
                    Layout.fillWidth: true
                    radius: UI.Theme.radius
                    implicitHeight: remotesCol.implicitHeight + 2 * UI.Theme.space8

                    ColumnLayout {
                        id: remotesCol
                        anchors.fill: parent
                        anchors.margins: UI.Theme.space8
                        spacing: UI.Theme.space4

                        Text {
                            Layout.fillWidth: true
                            text: "Rclone Remotes"
                            textFormat: Text.PlainText
                            color: UI.Theme.accent
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.smallFontSize
                            font.weight: Font.DemiBold
                        }

                        ColumnLayout {
                            Layout.fillWidth: true
                            spacing: UI.Theme.space8

                            Repeater {
                                model: root.remotes

                                delegate: ColumnLayout {
                                    id: remoteRow
                                    required property var modelData
                                    required property int index
                                    Layout.fillWidth: true
                                    spacing: UI.Theme.space4

                                    readonly property var st: modelData ? modelData.status || {} : {}
                                    readonly property var conflicts: Utils.asList(st.duplicates)
                                    readonly property var files: filesExpanded ? Utils.latestFiles(modelData) : []
                                    readonly property color statusColor: root.remoteStatusColor(modelData)
                                    readonly property string statusTone: Utils.remoteStatusTone(modelData)
                                    readonly property color statusLabelColor: statusTone === "warning" ? UI.Theme.warning
                                        : statusTone === "danger" ? UI.Theme.danger : statusColor
                                    readonly property bool statusOpensLog: statusTone.length > 0
                                    readonly property double lastSyncMs: Utils.parseTimestampMs(st.last_sync)

                                    // Always start collapsed: the panel stays
                                    // short until a remote is opened.
                                    property bool filesExpanded: false

                                    // Both the remote card and its file rows open
                                    // the synced copy, so a click always has a
                                    // local target to show.
                                    function openLocal(path) {
                                        const url = Utils.localFileUrl(path)
                                        if (url.length > 0)
                                            Qt.openUrlExternally(url)
                                    }

                                    function selectInDolphin(path) {
                                        const command = Utils.dolphinSelectCommand(path)
                                        if (command.length > 0
                                                && !Native.NativeShell.runDetachedShellCommand(command))
                                            console.warn("Could not start Dolphin to select the file")
                                    }

                                    function followLiveLog() {
                                        const command = Utils.followLiveLogCommand(
                                            Utils.remoteLocalPath(modelData))
                                        if (command.length > 0
                                                && !Native.NativeShell.runDetachedShellCommand(command))
                                            console.warn("Could not start the live rclone log viewer")
                                    }

                                    Rectangle {
                                        Layout.fillWidth: true
                                        Layout.preferredHeight: UI.Theme.borderWidth
                                        color: UI.Theme.borderSubtle
                                        visible: remoteRow.index > 0
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: UI.Theme.space6

                                        Rectangle {
                                            implicitWidth: UI.Theme.space6
                                            implicitHeight: UI.Theme.space6
                                            radius: UI.Theme.space4
                                            color: remoteRow.statusColor
                                        }

                                        // The remote name opens the synced folder.
                                        // ClickableText inks it differently under
                                        // the pointer, so it never reads as the
                                        // accordion header below it.
                                        UI.ClickableText {
                                            Layout.fillWidth: true
                                            text: remoteRow.modelData.name || remoteRow.st.path_name || ""
                                            restColor: UI.Theme.text
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.smallFontSize
                                            font.weight: Font.DemiBold
                                            elide: Text.ElideRight
                                            onClicked: remoteRow.openLocal(Utils.remoteLocalPath(remoteRow.modelData))
                                        }

                                        UI.ClickableText {
                                            text: Utils.remoteStatusLabel(remoteRow.modelData)
                                            visible: text.trim().toLowerCase() !== "ok"
                                            interactive: remoteRow.statusOpensLog
                                            restColor: remoteRow.statusLabelColor
                                            hoverColor: remoteRow.statusLabelColor
                                            textFormat: Text.PlainText
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.xsFontSize
                                            font.weight: Font.DemiBold
                                            onClicked: remoteRow.followLiveLog()
                                        }

                                        Text {
                                            visible: text.length > 0
                                            text: Utils.relativeTimestamp(remoteRow.lastSyncMs, root.nowMs)
                                            textFormat: Text.PlainText
                                            color: UI.Theme.dimText
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.xxsFontSize
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        visible: Utils.hasStorageInfo(remoteRow.st)
                                        spacing: UI.Theme.space6

                                        UI.MeterBar {
                                            Layout.fillWidth: true
                                            barHeight: UI.Theme.space4
                                            value: Utils.storageFraction(remoteRow.st)
                                            fillColor: root.storageColor(remoteRow.st)
                                        }

                                        Text {
                                            text: Utils.storageText(remoteRow.st)
                                            textFormat: Text.PlainText
                                            color: root.storageColor(remoteRow.st)
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.xxsFontSize
                                        }
                                    }

                                    RowLayout {
                                        Layout.fillWidth: true
                                        visible: remoteRow.conflicts.length > 0
                                        spacing: UI.Theme.space4

                                        Text {
                                            text: "⚠ Conflicts: " + remoteRow.conflicts.length
                                            textFormat: Text.PlainText
                                            color: UI.Theme.warning
                                            font.family: UI.Theme.fontFamily
                                            font.pixelSize: UI.Theme.xsFontSize
                                            font.weight: Font.DemiBold
                                        }
                                    }

                                    // The accordion header is the only thing the
                                    // file history adds while collapsed; the
                                    // meter and quota above stay visible. It is a
                                    // shared ListRow, so the pointer gets the hand
                                    // cursor and the row lifts on hover, which is
                                    // what separates it from the remote name.
                                    UI.ListRow {
                                        Layout.fillWidth: true
                                        implicitHeight: filesHeader.implicitHeight + 2 * UI.Theme.space2
                                        radius: UI.Theme.xsRadius
                                        onClicked: remoteRow.filesExpanded = !remoteRow.filesExpanded

                                        RowLayout {
                                            id: filesHeader
                                            anchors.fill: parent
                                            anchors.margins: UI.Theme.space2
                                            spacing: UI.Theme.space4

                                            Text {
                                                Layout.fillWidth: true
                                                text: "Latest files"
                                                textFormat: Text.PlainText
                                                color: UI.Theme.muted
                                                font.family: UI.Theme.fontFamily
                                                font.pixelSize: UI.Theme.xxsFontSize
                                                font.weight: Font.DemiBold
                                            }

                                            Text {
                                                text: remoteRow.filesExpanded ? "▾" : "▸"
                                                textFormat: Text.PlainText
                                                color: UI.Theme.muted
                                                font.family: UI.Theme.fontFamily
                                                font.pixelSize: UI.Theme.xsFontSize
                                            }
                                        }
                                    }

                                    ColumnLayout {
                                        Layout.fillWidth: true
                                        visible: remoteRow.filesExpanded && remoteRow.files.length > 0
                                        spacing: UI.Theme.space6

                                        Repeater {
                                            model: remoteRow.files

                                            delegate: UI.ListRow {
                                                id: fileRow
                                                required property var modelData
                                                Layout.fillWidth: true
                                                implicitHeight: fileContent.implicitHeight + 2 * UI.Theme.space2
                                                radius: UI.Theme.xsRadius
                                                // Deleted entries have no local
                                                // file left, so they are inert.
                                                readonly property bool removed: Utils.isDeleted(modelData.status)
                                                interactive: !removed
                                                clickable: !removed
                                                opacity: removed ? 0.55 : 1
                                                onClicked: remoteRow.openLocal(
                                                    Utils.fileLocalPath(remoteRow.modelData, fileRow.modelData))

                                                HoverHandler {
                                                    enabled: !fileRow.removed
                                                    cursorShape: Qt.PointingHandCursor
                                                }

                                                TapHandler {
                                                    enabled: !fileRow.removed
                                                    acceptedButtons: Qt.MiddleButton
                                                    onTapped: remoteRow.selectInDolphin(
                                                        Utils.fileLocalPath(remoteRow.modelData, fileRow.modelData))
                                                }

                                                RowLayout {
                                                    id: fileContent
                                                    anchors.fill: parent
                                                    anchors.margins: UI.Theme.space2
                                                    spacing: UI.Theme.space6

                                                Text {
                                                    text: Utils.fileGlyph(modelData.status)
                                                    textFormat: Text.PlainText
                                                    color: root.fileGlyphColor(modelData.status)
                                                    font.family: UI.Theme.monoFontFamily
                                                    font.pixelSize: UI.Theme.xsFontSize
                                                    font.weight: Font.DemiBold
                                                }

                                                Text {
                                                    Layout.fillWidth: true
                                                    text: String(modelData.path || "")
                                                    textFormat: Text.PlainText
                                                    color: UI.Theme.text
                                                    font.family: UI.Theme.fontFamily
                                                    font.pixelSize: UI.Theme.xsFontSize
                                                    font.strikeout: fileRow.removed
                                                    elide: Text.ElideMiddle
                                                }

                                                Text {
                                                    text: Utils.relativeTimestamp(Utils.parseTimestampMs(modelData.modified_time), root.nowMs)
                                                    textFormat: Text.PlainText
                                                    color: UI.Theme.dimText
                                                    font.family: UI.Theme.fontFamily
                                                    font.pixelSize: UI.Theme.xxsFontSize
                                                }

                                                }
                                            }
                                        }
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        visible: remoteRow.filesExpanded && remoteRow.files.length === 0
                                        text: "No file history yet"
                                        textFormat: Text.PlainText
                                        color: UI.Theme.dimText
                                        font.family: UI.Theme.fontFamily
                                        font.pixelSize: UI.Theme.xsFontSize
                                        font.italic: true
                                    }
                                }
                            }

                            Text {
                                Layout.fillWidth: true
                                visible: root.remotes.length === 0
                                text: "No remotes reported yet"
                                textFormat: Text.PlainText
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.xsFontSize
                                font.italic: true
                            }
                        }
                    }
                }

                UI.Card {
                    Layout.fillWidth: true
                    visible: root.rssNews.length > 0
                    radius: UI.Theme.radius
                    implicitHeight: rssCol.implicitHeight + 2 * UI.Theme.space8

                    ColumnLayout {
                        id: rssCol
                        anchors.fill: parent
                        anchors.margins: UI.Theme.space8
                        spacing: UI.Theme.space4

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: UI.Theme.space6

                            Text {
                                Layout.fillWidth: true
                                text: "RSS News"
                                textFormat: Text.PlainText
                                color: UI.Theme.accent
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                                font.weight: Font.DemiBold
                            }

                        }

                        UI.SearchField {
                            id: rssFilterField
                            objectName: "rssFilterField"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            compact: true
                            font.pixelSize: UI.Theme.smFontSize
                            placeholderText: qsTr("Filter RSS news")
                            Accessible.name: qsTr("Filter RSS news")
                            text: root.rssSearchText
                            onSearchQueued: (query) => root.rssSearchText = query
                        }

                        RssNewsList {
                            Layout.fillWidth: true
                            visible: root.filteredRssNews.length > 0
                            news: root.filteredRssNews
                            readNewsKeys: root.rssReadNewsKeys
                            onNewsViewed: function(items) {
                                root.markViewedRssNewsRead(items)
                            }
                            onNewsActivated: function(item) {
                                const url = Utils.rssNewsUrl(item)
                                if (url.length > 0)
                                    Qt.openUrlExternally(url)
                            }
                        }

                        Text {
                            objectName: "rssFilterEmptyText"
                            Layout.fillWidth: true
                            visible: root.filteredRssNews.length === 0
                            text: "No RSS news match that filter"
                            textFormat: Text.PlainText
                            color: UI.Theme.muted
                            font.family: UI.Theme.fontFamily
                            font.pixelSize: UI.Theme.xsFontSize
                            font.italic: true
                        }
                    }
                }
            }
        }
    }
    }
}
