// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import CommonUi 1.0 as UI

Item {
    id: footer

    property string lastReloadedText: main.lastReloadedText
    property string creditLabel: main.currentPlace.creditLabel
    property string creditUrl: main.currentPlace.creditLink
    property bool trayMode: false
    signal reloadRequested()

    implicitHeight: Math.max(lastReloadedTextComponent.contentHeight, reloadTextComponent.contentHeight)
    height: implicitHeight

    MouseArea {
        id: reloadArea
        anchors.left: parent.left
        anchors.bottom: parent.bottom
        width: Math.max(lastReloadedTextComponent.contentWidth, reloadTextComponent.contentWidth)
        height: footer.implicitHeight
        cursorShape: Qt.PointingHandCursor
        onClicked: footer.reloadRequested()

        Text {
            id: lastReloadedTextComponent
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            verticalAlignment: footer.trayMode ? Text.AlignTop : Text.AlignBottom
            color: UI.Theme.muted
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.smallFontSize
            text: footer.lastReloadedText
        }

        Text {
            id: reloadTextComponent
            anchors.left: parent.left
            anchors.bottom: parent.bottom
            verticalAlignment: footer.trayMode ? Text.AlignTop : Text.AlignBottom
            color: UI.Theme.accent
            font.family: UI.Theme.fontFamily
            font.pixelSize: UI.Theme.smallFontSize
            font.weight: Font.DemiBold
            text: '\u21bb ' + i18n("Reload")
            visible: false
        }
    }

    Text {
        id: creditText
        anchors.right: parent.right
        anchors.bottom: parent.bottom
        verticalAlignment: Text.AlignBottom
        color: creditMouse.containsMouse ? UI.Theme.accent : UI.Theme.muted
        font.family: UI.Theme.fontFamily
        font.pixelSize: UI.Theme.smallFontSize
        font.underline: creditMouse.containsMouse
        text: footer.creditLabel

        MouseArea {
            id: creditMouse
            cursorShape: Qt.PointingHandCursor
            anchors.fill: parent
            onClicked: Qt.openUrlExternally(footer.creditUrl)
        }
    }
}
