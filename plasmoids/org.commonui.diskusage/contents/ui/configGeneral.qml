import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import org.kde.kcmutils as KCMUtils
import org.kde.kirigami as Kirigami
import "../../../common-ui" as UI

KCMUtils.SimpleKCM {
    id: page

    property string cfg_disabledDisks: "[]"
    property string cfg_disabledDisksDefault: "[]"

    property var disks: []
    property bool loading: true
    property string loadError: ""

    readonly property var disabledIds: {
        try {
            const parsed = JSON.parse(cfg_disabledDisks || "[]")
            return Array.isArray(parsed) ? parsed : []
        } catch (e) {
            return []
        }
    }

    function isDiskEnabled(diskId) {
        return disabledIds.indexOf(diskId) === -1
    }

    function setDiskEnabled(diskId, enabled) {
        const next = disabledIds.slice()
        const idx = next.indexOf(diskId)
        if (enabled && idx !== -1) {
            next.splice(idx, 1)
            cfg_disabledDisks = JSON.stringify(next)
        } else if (!enabled && idx === -1) {
            next.push(diskId)
            cfg_disabledDisks = JSON.stringify(next)
        }
    }

    function formatBytes(bytes) {
        const units = ["B", "KiB", "MiB", "GiB", "TiB"]
        let value = bytes
        let unit = 0
        while (value >= 1024 && unit < units.length - 1) {
            value /= 1024
            unit++
        }
        return value.toFixed(unit > 0 ? 1 : 0) + " " + units[unit]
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
                text: i18n("Select the disks and mountpoints to display:")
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
            running: page.loading && page.disks.length === 0
            visible: running
        }

        QQC2.Label {
            Layout.alignment: Qt.AlignHCenter
            visible: !page.loading && page.loadError.length === 0 && page.disks.length === 0
            text: i18n("No disks found.")
            opacity: 0.7
        }

        Repeater {
            model: page.disks

            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 0

                QQC2.CheckBox {
                    id: diskCheck
                    Layout.fillWidth: true
                    text: modelData.name
                    checked: page.isDiskEnabled(modelData.id)
                    onToggled: page.setDiskEnabled(modelData.id, checked)
                }

                QQC2.Label {
                    Layout.fillWidth: true
                    Layout.leftMargin: diskCheck.indicator
                        ? (diskCheck.indicator.width + diskCheck.spacing)
                        : Kirigami.Units.gridUnit
                    text: {
                        let parts = [modelData.device]
                        if (!modelData.mounted)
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
