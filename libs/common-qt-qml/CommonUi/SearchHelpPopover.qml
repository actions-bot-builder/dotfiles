pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts

// Read-only, selectable search syntax help. The HTML belongs to the caller;
// theme tokens are expanded to the same palette values used by CommonQt.
QQC.Popup {
    id: control

    property string html: ""
    property Item anchorItem: null
    property int preferredWidth: 560
    property int preferredHeight: 420
    property int edgeMargin: 8
    property int anchorGap: 4

    readonly property alias browser: browserText

    signal dismissed()

    implicitWidth: preferredWidth
    implicitHeight: preferredHeight
    width: Math.min(preferredWidth, Math.max(1, parent ? parent.width - 2 * edgeMargin : preferredWidth))
    height: Math.min(preferredHeight, Math.max(1, parent ? parent.height - 2 * edgeMargin : preferredHeight))
    parent: QQC.Overlay.overlay
    modal: false
    focus: true
    padding: 0
    leftPadding: Theme.space16 - Theme.space2
    rightPadding: Theme.space16 - Theme.space2
    topPadding: Theme.space12
    bottomPadding: Theme.space12
    closePolicy: QQC.Popup.CloseOnEscape | QQC.Popup.CloseOnPressOutside

    function setHtml(source) {
        html = source === undefined || source === null ? "" : String(source)
    }

    function themedHtml(source) {
        return Theme.resolveTokens(source)
    }

    /// Opens below `anchor`, flips above when needed and stays inside the
    /// current QQuickWindow overlay bounds.
    function showBelow(anchor) {
        if (!anchor || !parent)
            return

        anchorItem = anchor
        const host = parent
        const point = anchor.mapToItem(host, 0, anchor.height)
        const availableRight = Math.max(0, host.width - width)
        const minX = Math.min(edgeMargin, availableRight)
        const maxX = Math.max(minX, host.width - width - edgeMargin)
        const availableBottom = Math.max(0, host.height - height)
        const minY = Math.min(edgeMargin, availableBottom)
        const maxY = Math.max(minY, host.height - height - edgeMargin)
        const belowY = point.y + anchorGap
        const aboveY = point.y - anchorGap - height

        x = Math.round(Math.max(minX, Math.min(point.x, maxX)))
        y = Math.round(belowY + height <= host.height - edgeMargin
                       ? Math.max(minY, Math.min(belowY, maxY))
                       : Math.max(minY, Math.min(aboveY, maxY)))
        open()
    }

    onOpened: browserText.forceActiveFocus(Qt.PopupFocusReason)
    onClosed: dismissed()

    background: Rectangle {
        radius: Tokens.popoverRadius
        color: Theme.elevated
        border.width: Tokens.geometryBorderWidth
        border.color: Theme.border
    }

    contentItem: ColumnLayout {
        spacing: Theme.space8

        QQC.ScrollView {
            id: scrollView

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: availableWidth

            background: Item {}

            TextEdit {
                id: browserText

                objectName: "searchHelpBrowser"
                width: scrollView.availableWidth
                // Let the TextEdit report its full document size. The
                // ScrollView supplies the viewport height; feeding that
                // available height back into the document creates a layout
                // binding loop when the popup is resized.
                height: contentHeight
                text: control.themedHtml(control.html)
                textFormat: TextEdit.RichText
                readOnly: true
                selectByMouse: true
                persistentSelection: true
                cursorVisible: false
                wrapMode: TextEdit.Wrap
                color: Theme.text
                font.family: Theme.fontFamily
                font.pixelSize: Theme.fontSize
                font.weight: Theme.fontWeight
                Accessible.name: qsTr("Search syntax examples")
            }

            QQC.ScrollBar.vertical: QQC.ScrollBar { }
        }

        Text {
            renderType: Text.NativeRendering
            Layout.fillWidth: true
            text: qsTr("Select any example to copy it · Esc closes")
            color: Theme.muted
            font.family: Theme.fontFamily
            font.pixelSize: Theme.xsFontSize
            textFormat: Text.PlainText
        }
    }
}
