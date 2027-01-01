// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import Watchers.Native 1.0 as Native

import CommonUi 1.0 as UI
import "DiskUsageUtils.js" as DiskUsageUtils

PlasmoidItem {
    id: root

    Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground
    preferredRepresentation: fullRepresentation

    property var disks: []
    property var issues: []
    property bool busy: dataSource.manualBusy && dataSource.pendingMethod !== "MountDevice" && dataSource.pendingMethod !== "UnmountDevice"
    property bool manualRefresh: busy
    property string dataError: ""
    readonly property string refreshError: dataSource.error.length > 0 ? dataSource.error : dataError
    property string mountError: ""
    readonly property bool mountCommand: dataSource.manualBusy
        && (dataSource.pendingMethod === "MountDevice" || dataSource.pendingMethod === "UnmountDevice")

    UI.WatcherDataSource {
        id: dataSource
        source: "diskusage"

        onDataChanged: root.applySnapshot(data)
        onRequestFinished: (method, success, error) => {
            if (method === "MountDevice" || method === "UnmountDevice")
                root.mountError = success ? "" : error
        }
    }

    Component.onCompleted: root.applySnapshot(dataSource.data)

    function applySnapshot(data) {
        if (!dataSource.loaded)
            return
        try {
            if (!data || !Array.isArray(data.disks) || !Array.isArray(data.issues))
                throw new Error("Invalid disk usage export: expected disks and issues arrays")
            if (data.disks.some(d => !d || typeof d !== "object") || data.issues.some(issue => !issue || typeof issue !== "object"))
                throw new Error("Invalid disk usage export: malformed disk or issue entry")
            if (JSON.stringify(data.disks) !== JSON.stringify(root.disks))
                root.disks = data.disks
            root.syncKnownDisks(data.disks)
            if (JSON.stringify(data.issues) !== JSON.stringify(root.issues))
                root.issues = data.issues
            root.dataError = ""
        } catch (e) {
            root.dataError = String(e)
        }
    }

    function mountDisk(device) {
        if (mountCommand)
            return
        try {
            if (!/^\/dev\/[a-zA-Z0-9_.-]+$/.test(device))
                throw new Error("Invalid disk device: " + device)
            root.mountError = ""
            dataSource.mount(device)
        } catch (e) {
            mountError = String(e)
        }
    }

    function openDiskPath(path) {
        // A tab in the running Dolphin, falling back to the default handler.
        Native.NativeShell.openFolderInFileManager(path)
    }

    function syncKnownDisks(disks) {
        if (!Plasmoid || !Plasmoid.configuration)
            return
        try {
            // KConfig keys are dynamic, so the lint tool cannot enumerate
            // this one; it is declared in contents/config/main.xml.
            // qmllint disable missing-property
            const currentRaw = Plasmoid.configuration.knownDisks || "[]"
            const current = DiskUsageUtils.parseKnownDisks(currentRaw)
            const merged = DiskUsageUtils.mergeDiscoveredDisks(current, disks)
            const nextRaw = JSON.stringify(merged)
            if (nextRaw !== currentRaw)
                Plasmoid.configuration.knownDisks = nextRaw
            // qmllint enable missing-property
        } catch (e) {
        }
    }

    readonly property var disabledDiskIds: {
        try {
            // KConfig keys are dynamic, so the lint tool cannot enumerate
            // this one; it is declared in contents/config/main.xml.
            // qmllint disable missing-property
            const parsed = JSON.parse(Plasmoid.configuration.disabledDisks || "[]")
            // qmllint enable missing-property
            return Array.isArray(parsed) ? parsed : []
        } catch (e) {
            return []
        }
    }

    readonly property var visibleDisks: {
        const disabled = root.disabledDiskIds
        if (!disabled || disabled.length === 0)
            return root.disks
        return root.disks.filter(d => disabled.indexOf(d.id) === -1)
    }

    readonly property var visibleIssues: {
        const disabled = root.disabledDiskIds
        if (!disabled || disabled.length === 0)
            return root.issues
        return root.issues.filter(issue => !issue.id || disabled.indexOf(issue.id) === -1)
    }

    readonly property bool hasError: visibleIssues.length > 0 || refreshError.length > 0 || mountError.length > 0

    function formatBytes(bytes) {
        if (!bytes || bytes <= 0)
            return "0 B"
        const units = ["B", "KB", "MB", "GB", "TB", "PB"]
        let value = bytes
        let unit = 0

        while (value >= 1000 && unit < units.length - 1) {
            value /= 1000
            unit++
        }

        const decimals = unit >= 4 ? 1 : 0
        return value.toFixed(decimals) + " " + units[unit]
    }

    function formatUsage(usedBytes, totalBytes) {
        if (!(totalBytes > 0))
            return "Unavailable"
        const units = ["B", "KB", "MB", "GB", "TB", "PB"]
        let totalVal = Math.max(0, totalBytes)
        let usedVal = Math.max(0, usedBytes || 0)
        let unit = 0

        while (totalVal >= 1000 && unit < units.length - 1) {
            totalVal /= 1000
            usedVal /= 1000
            unit++
        }

        const decimals = unit >= 4 ? 1 : 0
        return usedVal.toFixed(decimals) + " / " + totalVal.toFixed(decimals) + " " + units[unit]
    }

    function formatTbw(tbw) {
        if (!tbw)
            return ""
        if (typeof tbw === "number")
            return formatBytes(tbw)
        return String(tbw)
            .replace(/TiB/g, "TB")
            .replace(/GiB/g, "GB")
            .replace(/MiB/g, "MB")
            .replace(/KiB/g, "KB")
    }

    function refresh(forceSmart) {
        dataSource.request(forceSmart ? "RefreshSmart" : "RefreshDiskUsage", [])
    }

    function usageColor(percent) {
        const tone = DiskUsageUtils.usageTone(percent)
        if (tone === "danger")
            return UI.Theme.danger
        if (tone === "warning")
            return UI.Theme.warning
        return UI.Theme.accent
    }

    function usageTextColor(percent) {
        return DiskUsageUtils.usageTone(percent) === "text"
            ? UI.Theme.text : root.usageColor(percent)
    }

    fullRepresentation: UI.Panel {
        showInsetShadow: false
        Layout.minimumWidth: 260
        Layout.minimumHeight: 110
        Layout.preferredWidth: 380
        Layout.preferredHeight: 220
        border.color: root.hasError ? UI.Theme.danger : UI.Theme.border

        ColumnLayout {
            anchors.fill: parent
            anchors.margins: UI.Theme.padding
            spacing: UI.Theme.spacing

            RowLayout {
                Layout.fillWidth: true
                spacing: UI.Theme.spacing

                UI.Header {
                    Layout.fillWidth: true
                    title: "Disk Usage"
                    iconSource: UI.Theme.iconUrl("disk.svg")
                }

                Rectangle {
                    visible: root.hasError
                    Layout.preferredWidth: UI.Theme.space8
                    Layout.preferredHeight: UI.Theme.space8
                    radius: UI.Theme.space4
                    color: UI.Theme.danger
                }

                UI.Button {
                    id: refreshButton
                    text: root.busy && root.manualRefresh ? "Refreshing…" : "Refresh"
                    icon.name: "view-refresh"
                    icon.source: UI.Theme.iconUrl("refresh.svg")
                    variant: "accent"
                    enabled: !(root.busy && root.manualRefresh)
                    onClicked: root.refresh(true)
                }
            }

            UI.AlertCard {
                Layout.fillWidth: true
                visible: root.visibleIssues.length > 0
                title: "Disk Error"
                bulleted: true
                messages: root.visibleIssues.map(issue => issue.disk
                    + (issue.reason ? (": " + issue.reason) : ""))
            }

            UI.AlertCard {
                Layout.fillWidth: true
                visible: root.refreshError.length > 0 || root.mountError.length > 0
                messages: [root.refreshError, root.mountError]
                    .filter(message => message.length > 0)
            }

            ListView {
                id: diskList

                Layout.fillWidth: true
                Layout.fillHeight: true

                model: root.visibleDisks
                spacing: UI.Theme.space6
                clip: true

                QQC.ScrollBar.vertical: UI.ScrollBar {
                    id: vbar
                }

                Text {
                    anchors.centerIn: parent
                    visible: root.disks.length > 0 && root.visibleDisks.length === 0
                    text: "All disks disabled in settings"
                    textFormat: Text.PlainText
                    color: UI.Theme.muted
                    font.family: UI.Theme.fontFamily
                    font.pixelSize: UI.Theme.smallFontSize
                }

                delegate: DiskUsageCard {
                    id: diskDelegate
                    required property var modelData
                    disk: modelData

                    width: diskList.width - (vbar.visible && vbar.size < 1.0 ? vbar.width + UI.Theme.space4 : 0)
                    height: Math.max(UI.Theme.space48 + UI.Theme.space16,
                                     delegateLayout.implicitHeight + 2 * UI.Theme.space8)
                    radius: UI.Theme.radius
                    onOpenRequested: path => root.openDiskPath(path)

                    ColumnLayout {
                        id: delegateLayout
                        x: diskDelegate.disk.failed
                            ? UI.Theme.space8 + UI.Theme.cardAccentStripeWidth
                            : UI.Theme.space8
                        y: UI.Theme.space8
                        width: Math.max(0, parent.width - x - UI.Theme.space8)
                        height: Math.max(0, parent.height - 2 * UI.Theme.space8)
                        spacing: UI.Theme.space4

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: delegateLayout.width

                            Text {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                text: diskDelegate.disk.name
                                textFormat: Text.PlainText
                                elide: Text.ElideRight
                                color: diskDelegate.disk.failed ? UI.Theme.danger : UI.Theme.text
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.fontSize
                                font.weight: Font.DemiBold
                            }

                            Text {
                                visible: diskDelegate.disk.mounted || diskDelegate.disk.failed
                                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                                horizontalAlignment: Text.AlignRight
                                text: diskDelegate.disk.failed ? "Error" : (diskDelegate.disk.percent + "%")
                                color: diskDelegate.disk.failed ? UI.Theme.danger
                                    : root.usageTextColor(diskDelegate.disk.percent)
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.fontSize
                                font.weight: Font.DemiBold
                            }
                        }

                        UI.MeterBar {
                            visible: diskDelegate.disk.mounted
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.preferredWidth: 0
                            Layout.maximumWidth: delegateLayout.width
                            value: diskDelegate.disk.percent / 100
                            fillColor: diskDelegate.disk.failed ? UI.Theme.danger
                                : root.usageColor(diskDelegate.disk.percent)
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            Layout.maximumWidth: delegateLayout.width
                            spacing: UI.Theme.space6

                            Text {
                                Layout.minimumWidth: 0
                                Layout.maximumWidth: implicitWidth
                                text: !diskDelegate.disk.mounted ? root.formatBytes(diskDelegate.disk.total)
                                    : diskDelegate.disk.total > 0
                                    ? root.formatUsage(diskDelegate.disk.used, diskDelegate.disk.total)
                                    : "Unavailable"
                                color: UI.Theme.muted
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                                elide: Text.ElideRight
                            }

                            Text {
                                visible: !!diskDelegate.disk.fstype
                                Layout.minimumWidth: 0
                                Layout.maximumWidth: implicitWidth
                                text: diskDelegate.disk.fstype || ""
                                color: UI.Theme.dimText
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                                elide: Text.ElideRight
                            }

                            Text {
                                visible: diskDelegate.disk.mounted && !!diskDelegate.disk.tbw
                                Layout.minimumWidth: 0
                                Layout.maximumWidth: implicitWidth
                                text: diskDelegate.disk.tbw ? ("TBW: " + root.formatTbw(diskDelegate.disk.tbw)) : ""
                                color: UI.Theme.dimText
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                                elide: Text.ElideRight
                            }

                            Item {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                            }

                            Text {
                                visible: !diskDelegate.disk.mounted
                                Layout.minimumWidth: 0
                                text: "UNMOUNTED"
                                color: UI.Theme.warning
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                            }

                            UI.Button {
                                visible: !diskDelegate.disk.mounted
                                text: "Mount"
                                icon.name: "media-mount"
                                compact: true
                                enabled: !root.mountCommand
                                onClicked: root.mountDisk(diskDelegate.disk.device)
                            }

                            Text {
                                visible: diskDelegate.disk.mounted || diskDelegate.disk.failed
                                Layout.minimumWidth: 0
                                Layout.maximumWidth: implicitWidth
                                Layout.alignment: Qt.AlignRight | Qt.AlignVCenter
                                horizontalAlignment: Text.AlignRight
                                text: diskDelegate.disk.failed ? (diskDelegate.disk.error || "Failed")
                                    : (root.formatBytes(diskDelegate.disk.available) + " free")
                                color: diskDelegate.disk.failed ? UI.Theme.danger : UI.Theme.accent
                                font.family: UI.Theme.fontFamily
                                font.pixelSize: UI.Theme.smallFontSize
                                elide: Text.ElideRight
                            }
                        }
                    }
                }
            }
        }
    }
}
