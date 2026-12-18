import QtQuick
import "../../../common-ui" as UI
import "DiskUsageUtils.js" as DiskUsageUtils

UI.Card {
    id: root

    required property var disk
    default property alias content: contentHost.data
    signal openRequested(string path)

    readonly property string mountPath: DiskUsageUtils.firstMountPath(disk)

    color: disk.failed ? UI.Theme.dangerSurface
        : (hover.hovered ? UI.Theme.elevated : UI.Theme.surface)
    border.color: disk.failed ? UI.Theme.danger
        : (hover.hovered ? UI.Theme.borderHover : UI.Theme.border)
    accentColor: disk.failed ? UI.Theme.danger : "transparent"

    // A HoverHandler/TapHandler pair rather than a MouseArea: a MouseArea paints
    // its own cursor (the arrow) over the card, which hid the pointing hand the
    // HoverHandler asked for.
    HoverHandler {
        id: hover
        objectName: "diskUsageCardHoverHandler"
        cursorShape: root.mountPath.length > 0
            ? Qt.PointingHandCursor : Qt.ArrowCursor
    }

    TapHandler {
        objectName: "diskUsageCardTap"
        enabled: root.mountPath.length > 0
        acceptedButtons: Qt.LeftButton
        onTapped: root.openRequested(root.mountPath)
    }

    Item {
        id: contentHost
        anchors.fill: parent
    }
}
