import QtQuick
import QtCore
import QtQuick.Layouts
import QtQuick.Controls as QQC
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import Watchers.Native 1.0 as Native

import "../../../common-ui" as UI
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
        const command = "exec bash " + root.shellQuote(scriptPath) +
            " refresh " + String(requestStartedAt)
        if (!Native.NativeShell.runDetachedShellCommand(command))
            console.warn("Could not start the home backup health check")
    }

    Component.onCompleted: root.refreshBackupHealth()

    function getIconType(modelName) {
        let lower = (modelName || "").toLowerCase();
        if (lower.indexOf("headset") !== -1 ||
            lower.indexOf("headphones") !== -1 ||
            lower.indexOf("headphone") !== -1 ||
            lower.indexOf("ear") !== -1 ||
            lower.indexOf("arctis") !== -1 ||
            lower.indexOf("hs") !== -1 ||
            lower.indexOf("xm5") !== -1 ||
            lower.indexOf("audio") !== -1) {
            return "headset";
        }
        if (lower.indexOf("mouse") !== -1 ||
            lower.indexOf("mice") !== -1 ||
            lower.indexOf("g502") !== -1 ||
            lower.indexOf("superlight") !== -1 ||
            lower.indexOf("mx ") !== -1 ||
            lower.indexOf("mous") !== -1 ||
            lower.indexOf("pointer") !== -1) {
            return "mouse";
        }
        return "battery";
    }

    function getSvgDataUri(iconType, fillColor) {
        let path = "";
        if (iconType === "headset") {
            path = "M12 2c-4.97 0-9 4.03-9 9v7c0 1.1.9 2 2 2h3v-8H5v-1c0-3.87 3.13-7 7-7s7 3.13 7 7v1h-3v8h3c1.1 0 2-.9 2-2v-7c0-4.97-4.03-9-9-9z";
        } else if (iconType === "mouse") {
            path = "M13 1.07V9h7c0-4.08-3.05-7.44-7-7.93z M4 15c0 4.42 3.58 8 8 8s8-3.58 8-8v-4H4v4z M11 1.07C7.05 1.56 4 4.92 4 9h7V1.07z";
        } else {
            path = "M4 6h14a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V8a2 2 0 0 1 2-2zm16 4h2v4h-2v-4z";
        }

        let svg = '<svg viewBox="0 0 24 24" xmlns="http://www.w3.org/2000/svg"><path d="' + path + '" fill="' + fillColor + '"/></svg>';
        return "data:image/svg+xml;utf8," + encodeURIComponent(svg);
    }

    function refreshNow() {
        monitor.request("RefreshDevices", [])
    }

    // The churn log is a normal watcher export read from the cache directory, so the
    // shared native consumer fans it out: no polling and no helper process.
    UI.WatcherDataSource {
        id: diskChurn
        source: "disk-churn"
        runtimeDirectory: root.churnDirectory
    }

    UI.WatcherDataSource {
        id: monitor
        source: "devices-alerts"

        onDataChanged: {
            if (!monitor.loaded)
                return;
            root.hasLoaded = true;
            try {
                let parsed = monitor.data;
                if (!parsed || !Array.isArray(parsed.alerts) || !Array.isArray(parsed.batteries))
                    throw new Error("Invalid Devices & Alerts response: expected alerts and batteries arrays");
                let nextAlerts = parsed.alerts;
                let nextBatteries = parsed.batteries;
                if (nextBatteries.some(d => !d || typeof d !== "object" || (d.model && typeof d.model !== "string")))
                    throw new Error("Invalid Devices & Alerts response: malformed battery entry");

                let hasLowBattery = nextBatteries.some(d => !!d.is_low);
                if (JSON.stringify(root.alerts) !== JSON.stringify(nextAlerts))
                    root.alerts = nextAlerts;
                if (JSON.stringify(root.batteries) !== JSON.stringify(nextBatteries))
                    root.batteries = nextBatteries;
                root.hasAlerts = (nextAlerts.length > 0 || hasLowBattery);
                root.loadError = "";
            } catch (e) {
                root.loadError = String(e);
            }
        }
    }

    // This plasmoid's startup check writes an event-driven export. A stale
    // result is confirmed by a one-hour timer.
    UI.WatcherDataSource {
        id: backupHealth
        source: "backup-health"
    }

    fullRepresentation: UI.Panel {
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
                    title: "Devices & Alerts"
                    iconSource: Qt.resolvedUrl("../images/bottleneck.svg")
                }

                Rectangle {
                    visible: root.hasVisibleAlerts || root.errorMessage.length > 0
                    width: UI.Theme.space8
                    height: UI.Theme.space8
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

                        delegate: UI.Card {
                            required property var modelData
                            readonly property int pct: modelData.percentage !== undefined ? Number(modelData.percentage) : 0
                            readonly property bool hasPct: modelData.percentage !== undefined
                            readonly property string mdl: modelData.model || "Unknown Device"
                            readonly property bool isLow: !!modelData.is_low
                            readonly property color accentInk: isLow ? UI.Theme.danger : UI.Theme.accent
                            readonly property color barFill: isLow ? UI.Theme.danger : (pct <= 30 ? UI.Theme.warning : UI.Theme.success)

                            Layout.fillWidth: true
                            radius: UI.Theme.radius
                            color: isLow ? UI.Theme.dangerSurface : UI.Theme.surface
                            border.color: isLow ? UI.Theme.danger : UI.Theme.border
                            implicitHeight: batteryLayout.implicitHeight + 2 * UI.Theme.space8

                            ColumnLayout {
                                id: batteryLayout
                                anchors.fill: parent
                                anchors.margins: UI.Theme.space8
                                spacing: UI.Theme.space4

                                RowLayout {
                                    Layout.fillWidth: true
                                    spacing: UI.Theme.space6

                                    Image {
                                        width: UI.Theme.space16
                                        height: UI.Theme.space16
                                        sourceSize.width: 32
                                        sourceSize.height: 32
                                        fillMode: Image.PreserveAspectFit
                                        source: root.getSvgDataUri(
                                            modelData.type || root.getIconType(mdl),
                                            isLow ? UI.Theme.danger.toString() : UI.Theme.accent.toString()
                                        )
                                    }

                                    Text {
                                        Layout.fillWidth: true
                                        text: mdl
                                        textFormat: Text.PlainText
                                        elide: Text.ElideRight
                                        color: isLow ? UI.Theme.danger : UI.Theme.text
                                        font.family: UI.Theme.fontFamily
                                        font.pixelSize: UI.Theme.smFontSize
                                        font.weight: Font.DemiBold
                                    }

                                    Text {
                                        text: hasPct ? (pct + "%") : "??%"
                                        textFormat: Text.PlainText
                                        color: accentInk
                                        font.family: UI.Theme.fontFamily
                                        font.pixelSize: UI.Theme.smFontSize
                                        font.weight: Font.DemiBold
                                    }
                                }

                                UI.MeterBar {
                                    Layout.fillWidth: true
                                    value: hasPct ? pct / 100 : 0
                                    fillColor: barFill
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
