// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtCore
import QtQuick.Layouts
import QtQuick.Controls as QQC
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import Watchers.Native 1.0 as Native

import CommonUi 1.0 as UI
import "BottleneckUtils.js" as ChurnUtils

PlasmoidItem {
    id: root

    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground
    preferredRepresentation: fullRepresentation

    property var alerts: []
    property var batteries: []
    property bool hasAlerts: false
    property bool hasLoaded: false
    property string loadError: ""
    // The diskio watcher appends every SSD churn event to disk-churn.json in the
    // user cache directory; there is no toast.
    readonly property string churnDirectory: {
        let dir = StandardPaths.writableLocation(StandardPaths.GenericCacheLocation)
        if (!dir)
            dir = StandardPaths.writableLocation(StandardPaths.HomeLocation) + "/.cache"
        return dir
    }
    readonly property var churnEntries:
        ChurnUtils.churnEntriesFrom(diskChurn.loaded ? diskChurn.data : null)
    readonly property string errorMessage: monitor.error.length > 0 ? monitor.error : loadError
    property double backupHealthRefreshStartedAt: 0
    readonly property bool backupHealthRefreshComplete:
        backupHealthRefreshStartedAt > 0 && backupHealth.loaded &&
        Number(backupHealth.data.request_started_at_ms) >= backupHealthRefreshStartedAt
    readonly property bool backupHealthAlert:
        backupHealthRefreshComplete && backupHealth.data.alert === true
    readonly property bool hasVisibleAlerts: hasAlerts || backupHealthAlert
    readonly property string backupHealthMessage:
        typeof backupHealth.data.message === "string" && backupHealth.data.message.length > 0
            ? backupHealth.data.message
            : "The current host's home backup is at least 2 days old."
    property string installerRuntimeDirectory: ""
    readonly property int backupCheckIntervalMs: 60 * 60 * 1000
    readonly property int installerCheckIntervalMs: 15 * 60 * 1000
    readonly property bool installerAlert:
        installerHealth.loaded && ChurnUtils.installerAlertActive(installerHealth.data)
    readonly property var installerMessages:
        installerHealth.loaded ? ChurnUtils.installerAlertMessagesFrom(installerHealth.data) : []

    function shellQuote(value) {
        return "'" + String(value).replace(/'/g, "'\\''") + "'"
    }

    function refreshBackupHealth() {
        const requestStartedAt = Date.now()
        root.backupHealthRefreshStartedAt = requestStartedAt
        const scriptUrl = String(Qt.resolvedUrl("../../../../scripts/check-backup-health.sh"))
        if (!scriptUrl.startsWith("file://")) {
            console.warn("Could not resolve the home backup health checker")
            return
        }
        const scriptPath = decodeURIComponent(scriptUrl.replace(/^file:\/\//, ""))
        // The checker is optional in standalone checkouts; do not ask bash to
        // open a missing path, which floods the journal on every plasmashell start.
        const command = "if [ -f " + root.shellQuote(scriptPath) + " ]; then exec bash " +
            root.shellQuote(scriptPath) + " refresh " + String(requestStartedAt) + "; fi"
        if (!Native.NativeShell.runDetachedShellCommand(command))
            console.warn("Could not start the home backup health check")
    }

    function refreshInstallerHealth() {
        const requestStartedAt = Date.now()
        const scriptUrl = String(Qt.resolvedUrl("../scripts/check-installer-health.py"))
        if (!scriptUrl.startsWith("file://")) {
            console.warn("Could not resolve the CommonUI installer health checker")
            return
        }
        const scriptPath = decodeURIComponent(scriptUrl.replace(/^file:\/\//, ""))
        const command = "if [ -f " + root.shellQuote(scriptPath) + " ]; then exec python3 " +
            root.shellQuote(scriptPath) + " " + String(requestStartedAt) + "; fi"
        if (!Native.NativeShell.runDetachedShellCommand(command))
            console.warn("Could not start the CommonUI installer health check")
    }

    Component.onCompleted: {
        root.applyMonitorData()
        root.refreshBackupHealth()
        root.refreshInstallerHealth()
    }

    Timer {
        id: backupCheckTimer
        interval: root.backupCheckIntervalMs
        repeat: true
        running: true
        onTriggered: root.refreshBackupHealth()
    }

    Timer {
        id: installerCheckTimer
        interval: root.installerCheckIntervalMs
        repeat: true
        running: true
        onTriggered: root.refreshInstallerHealth()
    }

    function refreshNow() {
        monitor.request("RefreshDevices", [])
        root.refreshBackupHealth()
        root.refreshInstallerHealth()
    }

    function applyMonitorData() {
        if (!monitor.loaded)
            return
        root.hasLoaded = true
        try {
            let parsed = monitor.data
            if (!parsed || !Array.isArray(parsed.alerts) || !Array.isArray(parsed.batteries))
                throw new Error("Invalid Devices, Bottlenecks & Alerts response: expected alerts and batteries arrays")
            let nextAlerts = parsed.alerts
            let nextBatteries = parsed.batteries
            if (nextBatteries.some(d => !d || typeof d !== "object" || (d.model && typeof d.model !== "string")))
                throw new Error("Invalid Devices, Bottlenecks & Alerts response: malformed battery entry")

            if (JSON.stringify(root.alerts) !== JSON.stringify(nextAlerts))
                root.alerts = nextAlerts
            if (JSON.stringify(root.batteries) !== JSON.stringify(nextBatteries))
                root.batteries = nextBatteries
            root.hasAlerts = nextAlerts.length > 0
            root.loadError = ""
        } catch (e) {
            root.loadError = String(e)
        }
    }

    // The churn log is a normal watcher export read from the cache directory, so the
    // shared native consumer fans it out: no polling and no helper process.
    UI.WatcherDataSource {
        id: diskChurn
        runtimeDirectory: root.churnDirectory
        source: "disk-churn"
        // Older commonui-sdk packages do not expose these optional properties;
        // the shared helper assigns them only when present so mixed SDK/widget
        // versions still load.
        Component.onCompleted: ChurnUtils.configureDiskChurnSource(diskChurn)
    }

    UI.WatcherDataSource {
        id: monitor
        source: "devices-alerts"
        onDataChanged: root.applyMonitorData()
    }

    // This plasmoid's startup check writes an event-driven export. A stale
    // result is confirmed by a one-hour timer.
    UI.WatcherDataSource {
        id: backupHealth
        source: "backup-health"
    }

    UI.WatcherDataSource {
        id: installerHealth
        runtimeDirectory: root.installerRuntimeDirectory
        source: "installer-health"
    }

    fullRepresentation: UI.Panel {
        showInsetShadow: false
        Layout.minimumWidth: 200
        Layout.minimumHeight: 100
        Layout.preferredWidth: 300
        Layout.preferredHeight: 190
        border.color: root.hasVisibleAlerts || root.errorMessage.length > 0 ? UI.Theme.danger : UI.Theme.border

        // A tap on the panel background refreshes; it is not a link, so the
        // panel keeps the arrow cursor.
        // click-cursor: exempt
        TapHandler {
            onTapped: root.refreshNow()
        }

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: UI.Theme.padding
            spacing: UI.Theme.spacing

            RowLayout {
                Layout.fillWidth: true
                spacing: UI.Theme.spacing

                UI.Header {
                    Layout.fillWidth: true
                    title: "Devices, Bottlenecks & Alerts"
                    iconSource: Qt.resolvedUrl("../images/bottleneck.svg")
                }

                Rectangle {
                    visible: root.hasVisibleAlerts || root.errorMessage.length > 0
                    Layout.preferredWidth: UI.Theme.space8
                    Layout.preferredHeight: UI.Theme.space8
                    radius: UI.Theme.space4
                    color: UI.Theme.danger
                }
            }

            UI.AlertCard {
                Layout.fillWidth: true
                visible: root.errorMessage.length > 0
                messages: [root.errorMessage]
            }

            Flickable {
                id: scrollArea
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                contentWidth: width
                contentHeight: contentColumn.implicitHeight
                boundsBehavior: Flickable.StopAtBounds

                QQC.ScrollBar.vertical: UI.ScrollBar {
                    id: vbar
                }

                ColumnLayout {
                    id: contentColumn
                    width: scrollArea.width - (vbar.visible && vbar.size < 1.0
                        ? vbar.width + UI.Theme.space4 : 0)
                    spacing: UI.Theme.space6
                    UI.AlertCard {
                        Layout.fillWidth: true
                        visible: root.backupHealthAlert
                        title: "Home Backup Overdue"
                        messages: [root.backupHealthMessage]
                    }

                    UI.AlertCard {
                        objectName: "installerAlertCard"
                        Layout.fillWidth: true
                        visible: root.installerAlert
                        tone: "warning"
                        title: "CommonUI Installer"
                        bulleted: root.installerMessages.length > 1
                        messages: root.installerMessages
                    }

                    UI.AlertCard {
                        Layout.fillWidth: true
                        visible: root.alerts.length > 0
                        title: "Bottlenecks Detected"
                        bulleted: true
                        messages: root.alerts.map(String)
                    }

                    BottleneckChurnCard {
                        Layout.fillWidth: true
                        entries: root.churnEntries
                    }

                    Repeater {
                        model: root.batteries

                        delegate: BatteryCard {
                            required property var modelData
                            Layout.fillWidth: true
                            battery: modelData
                        }
                    }
                }
            }
        }
    }
}
