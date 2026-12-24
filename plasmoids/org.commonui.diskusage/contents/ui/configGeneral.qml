// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kcmutils as KCMUtils
import org.kde.kirigami as Kirigami
import CommonUi 1.0 as UI
import "DiskUsageUtils.js" as DiskUsageUtils

KCMUtils.SimpleKCM {
    id: page

    property string cfg_disabledDisks: "[]"
    property string cfg_disabledDisksDefault: "[]"
    property string cfg_knownDisks: "[]"
    property string cfg_knownDisksDefault: "[]"
    property string cfg_externalDisks: "[]"
    property string cfg_externalDisksDefault: "[]"

    property var disks: []
    property bool loading: true
    property string loadError: ""

    readonly property var disabledIds: DiskUsageUtils.parseIdList(cfg_disabledDisks)
    readonly property var knownDisks: DiskUsageUtils.parseKnownDisks(cfg_knownDisks)
    readonly property var externalIds: DiskUsageUtils.parseIdList(cfg_externalDisks)
    readonly property var configDisks: DiskUsageUtils.buildConfigDisks(knownDisks, disks, externalIds)

    function isDiskEnabled(diskId) {
        return disabledIds.indexOf(diskId) === -1
    }

    function setDiskEnabled(diskId, enabled) {
        cfg_disabledDisks = JSON.stringify(
            DiskUsageUtils.setIdInList(disabledIds, diskId, !enabled))
    }

    function isDiskMarkedExternal(diskId) {
        return externalIds.indexOf(diskId) !== -1
    }

    function setDiskExternal(diskId, external) {
        cfg_externalDisks = JSON.stringify(
            DiskUsageUtils.setIdInList(externalIds, diskId, external))
    }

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

    function refreshDisks() {
        if (dataSource.manualBusy)
            return
        loading = true
        loadError = ""
        dataSource.request("RefreshDiskUsage", [])
    }

    function syncData() {
        if (dataSource.error.length > 0) {
            page.loading = false
            page.loadError = dataSource.error
        }
        if (!dataSource.loaded)
            return
        const next = dataSource.data.disks
        if (!Array.isArray(next)) {
            page.loading = false
            page.loadError = "Invalid disk usage export: expected disks array"
            return
        }
        if (JSON.stringify(page.disks) !== JSON.stringify(next))
            page.disks = next
        const merged = DiskUsageUtils.mergeDiscoveredDisks(page.knownDisks, next)
        const nextKnown = JSON.stringify(merged)
        if (nextKnown !== (page.cfg_knownDisks || "[]"))
            page.cfg_knownDisks = nextKnown
        page.loading = false
        page.loadError = dataSource.error
    }

    Component.onCompleted: syncData()

    UI.WatcherDataSource {
        id: dataSource
        source: "diskusage"
        onDataChanged: page.syncData()
        onErrorChanged: {
            page.loading = false
            if (error.length > 0)
                page.loadError = error
        }
        onRequestFinished: (method, success, error) => {
            page.loading = false
            if (!success)
                page.loadError = error
        }
    }

    ColumnLayout {
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            spacing: Kirigami.Units.smallSpacing

            QQC2.Label {
                Layout.fillWidth: true
                text: i18n("Select the disks and mountpoints to display, and mark removable drives as external:")
                wrapMode: Text.WordWrap
            }

            QQC2.Button {
                text: i18n("Enable All")
                icon.name: "edit-select-all"
                enabled: page.disabledIds.length > 0
                onClicked: page.cfg_disabledDisks = "[]"
            }

            QQC2.Button {
                text: i18n("Refresh")
                icon.name: "view-refresh"
                enabled: !page.loading
                onClicked: page.refreshDisks()
            }
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: Kirigami.MessageType.Error
            visible: page.loadError.length > 0
            text: page.loadError
        }

        QQC2.BusyIndicator {
            Layout.alignment: Qt.AlignHCenter
            running: page.loading && page.configDisks.length === 0
            visible: running
        }

        QQC2.Label {
            Layout.alignment: Qt.AlignHCenter
            visible: !page.loading && page.loadError.length === 0 && page.configDisks.length === 0
            text: i18n("No disks found.")
            opacity: 0.7
        }

        Repeater {
            model: page.configDisks

            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 0

                RowLayout {
                    Layout.fillWidth: true
                    spacing: Kirigami.Units.smallSpacing

                    QQC2.CheckBox {
                        id: diskCheck
                        Layout.fillWidth: true
                        text: modelData.name
                        checked: page.isDiskEnabled(modelData.id)
                        onToggled: page.setDiskEnabled(modelData.id, checked)
                    }

                    QQC2.CheckBox {
                        id: externalCheck
                        readonly property bool autoOnly: modelData.autoExternal
                            && !page.isDiskMarkedExternal(modelData.id)
                        text: autoOnly ? i18n("External (auto)") : i18n("External")
                        checked: page.isDiskMarkedExternal(modelData.id) || modelData.autoExternal
                        enabled: !autoOnly
                        onToggled: page.setDiskExternal(modelData.id, checked)
                        QQC2.ToolTip.visible: hovered
                        QQC2.ToolTip.delay: 400
                        QQC2.ToolTip.text: autoOnly
                            ? i18n("Automatically detected as an external drive and excluded from SMART health checks.")
                            : i18n("Mark this drive as external so unplugging it does not raise SMART health errors.")
                    }
                }

                QQC2.Label {
                    Layout.fillWidth: true
                    Layout.leftMargin: diskCheck.indicator
                        ? (diskCheck.indicator.width + diskCheck.spacing)
                        : Kirigami.Units.gridUnit
                    text: {
                        let parts = []
                        if (modelData.device)
                            parts.push(modelData.device)
                        if (!modelData.connected)
                            parts.push(i18n("Disconnected"))
                        else if (!modelData.mounted)
                            parts.push(i18n("Unmounted"))
                        if (modelData.fstype && modelData.fstype !== modelData.device)
                            parts.push(modelData.fstype)
                        if (modelData.total > 0)
                            parts.push(page.formatBytes(modelData.total))
                        if (modelData.model && modelData.model !== modelData.fstype && modelData.model !== modelData.device)
                            parts.push(modelData.model)
                        return parts.join(" • ")
                    }
                    elide: Text.ElideRight
                    font: Kirigami.Theme.smallFont
                    opacity: 0.7
                }
            }
        }
    }
}
