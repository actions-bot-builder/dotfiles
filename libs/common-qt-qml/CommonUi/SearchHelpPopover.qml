pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import "ThemeAliases.js" as ThemeAliases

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
        let output = String(source || "")
        const aliases = Object.keys(ThemeAliases.aliases)
        aliases.sort((left, right) => right.length - left.length)
        for (let index = 0; index < aliases.length; ++index) {
            const alias = aliases[index]
            const expression = new RegExp(alias + "(?![a-z0-9-])", "g")
            output = output.replace(expression, ThemeAliases.canonicalToken(alias))
        }
        const colors = [
            ["@window", Theme.window],
            ["@scrollbar-track", Theme.scrollbarTrack],
            ["@surface", Theme.surface],
            ["@combo-popup-surface", Theme.comboPopup],
            ["@combo-popup-background", Theme.comboPopupBackground],
            ["@alternate-row", Theme.alternate],
            ["@input-surface", Theme.inputSurface],
            ["@input-idle-surface", Theme.inputIdle],
            ["@input-hover-surface", Theme.inputHover],
            ["@button-surface", Theme.button],
            ["@elevated", Theme.elevated],
            ["@raised", Theme.raised],
            ["@pressed", Theme.pressed],
            ["@focused", Theme.focused],
            ["@selection-hover", Theme.selectionHover],
            ["@selection-toggled-hover", Theme.selectionToggledHover],
            ["@selection-inactive", Theme.selectionInactive],
            ["@disk-usage", Theme.diskUsage],
            ["@row-hover", Theme.rowHover],
            ["@selection", Theme.selection],
            ["@border-subtle", Theme.borderSubtle],
            ["@border-hover", Theme.borderHover],
            ["@border", Theme.border],
            ["@table-header-separator", Theme.tableHeaderSeparator],
            ["@pane-tab-border", Theme.paneTabBorder],
            ["@artwork-border", Theme.artworkBorder],
            ["@accent-hover", Theme.accentHover],
            ["@accent-text", Theme.accentText],
            ["@accent", Theme.accent],
            ["@text", Theme.text],
            ["@muted", Theme.muted],
            ["@dim", Theme.dimText],
            ["@on-accent", Theme.textOnAccent],
            ["@success-hover", Theme.successHover],
            ["@success-deep-hover", Theme.successDeepHover],
            ["@success-deep", Theme.successDeep],
            ["@success", Theme.success],
            ["@danger-hover", Theme.dangerHover],
            ["@danger", Theme.danger],
            ["@warning-hover", Theme.warningHover],
            ["@warning-border", Theme.warningBorder],
            ["@warning", Theme.warning],
            ["@orange", Theme.orange],
            ["@cyan", Theme.info],
            ["@teal", Theme.teal],
            ["@violet-deep", Theme.violetDeep],
            ["@violet", Theme.violet],
            ["@rose", Theme.rose],
            ["@score-high", Theme.scoreHigh],
            ["@score-excellent", Theme.scoreExcellent],
            ["@score-exceptional", Theme.scoreExceptional],
            ["@score-excellent-ink", Theme.scoreExcellentInk],
            ["@error-text", Theme.errorText],
            ["@error-surface", Theme.dangerSurface],
        ]
        const metrics = [
            ["@tag-tint-amount", "0.30"],
            ["@radius-lg", String(Theme.radius + 1) + "px"],
            ["@radius-sm", String(Math.max(0, Theme.radius - 1)) + "px"],
            ["@radius-xs", String(Math.max(0, Theme.radius - 2)) + "px"],
            ["@radius", String(Theme.radius) + "px"],
            ["@control-height", String(Math.max(16, Theme.controlHeight)) + "px"],
            ["@control-content-height", String(Math.max(8, Theme.controlHeight - 4)) + "px"],
            ["@font-2xs", String(Math.max(9, Theme.fontSize - 3)) + "px"],
            ["@font-xs", String(Math.max(9, Theme.fontSize - 2)) + "px"],
            ["@font-sm", String(Math.max(9, Theme.fontSize - 1)) + "px"],
            ["@font-base", String(Theme.fontSize) + "px"],
            ["@font-md", String(Theme.fontSize + 1) + "px"],
            ["@font-lg", String(Theme.fontSize + 3) + "px"],
            ["@font-xl", String(Theme.fontSize + 7) + "px"],
            ["@font-2xl", String(Theme.fontSize + 11) + "px"],
            ["@space-2", String(Tokens.space2) + "px"],
            ["@space-4", String(Tokens.space4) + "px"],
            ["@space-8", String(Tokens.space8) + "px"],
            ["@space-12", String(Tokens.space12) + "px"],
            ["@space-16", String(Tokens.space16) + "px"],
            ["@space-24", String(Tokens.space24) + "px"],
            ["@space-32", String(Tokens.space32) + "px"],
            ["@space-48", String(Tokens.space48) + "px"]
        ]

        const allTokens = colors.concat(metrics)
        allTokens.sort((left, right) => right[0].length - left[0].length)
        for (let index = 0; index < allTokens.length; ++index) {
            const token = allTokens[index]
            output = output.split(token[0]).join(String(token[1]))
        }
        return output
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
