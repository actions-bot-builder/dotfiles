pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Templates as T

// CC_ComboBox in `style_controls.cpp`: the combo field always sits on
// @combo-popup-surface, carries the editor underline, and ends in a stroked
// accent chevron. The dropdown is the popover card: @combo-popup-background
// with a 1px @border hairline and 6px corners, its rows filling the panel edge
// to edge.
T.ComboBox {
    id: control

    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize

    TextMetrics {
        id: labelMetrics
        font: control.font
        text: "Ag"
    }

    implicitWidth: 180
    implicitHeight: Math.ceil(labelMetrics.height) + 10
    leftPadding: Theme.contractInputPaddingHorizontalPx
    rightPadding: control.indicator.width + control.leftPadding + Theme.space4
    topPadding: Theme.space4
    bottomPadding: Theme.space4

    readonly property bool popupOpen: control.popup && control.popup.visible
    readonly property color fillColor: control.enabled ? Theme.comboPopup : Theme.elevated
    readonly property color underlineColor: {
        if (!control.enabled)
            return "transparent"
        return control.activeFocus || control.popupOpen ? Theme.accent : Theme.border
    }

    contentItem: Text {
        leftPadding: control.leftPadding
        rightPadding: control.rightPadding
        text: control.displayText
        font: control.font
        renderType: Text.NativeRendering
        color: control.enabled ? Theme.text : Theme.dimText
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }

    // Crisp vector chevron (2:1 aspect ratio, 90° angle) so it stays sharp at
    // every display scale without Canvas bitmap blur.
    indicator: Item {
        id: chevron

        readonly property color ink: control.enabled ? Theme.accentText : Theme.dimText
        readonly property real strokeWidth: 1.5
        readonly property real armLength: 5.0
        readonly property real tipX: width / 2
        readonly property real tipY: height / 2 + 1.75

        width: 10
        height: 6
        x: control.width - width - control.leftPadding
        y: control.topPadding + (control.availableHeight - height) / 2
        opacity: control.enabled ? 1 : 0.6

        Rectangle {
            x: chevron.tipX - (width - chevron.strokeWidth / 2)
            y: chevron.tipY - chevron.strokeWidth / 2
            width: chevron.armLength + chevron.strokeWidth
            height: chevron.strokeWidth
            radius: chevron.strokeWidth / 2
            color: chevron.ink
            antialiasing: true
            transform: Rotation {
                origin.x: chevron.armLength + chevron.strokeWidth / 2
                origin.y: chevron.strokeWidth / 2
                angle: 45
            }
        }

        Rectangle {
            x: chevron.tipX - chevron.strokeWidth / 2
            y: chevron.tipY - chevron.strokeWidth / 2
            width: chevron.armLength + chevron.strokeWidth
            height: chevron.strokeWidth
            radius: chevron.strokeWidth / 2
            color: chevron.ink
            antialiasing: true
            transform: Rotation {
                origin.x: chevron.strokeWidth / 2
                origin.y: chevron.strokeWidth / 2
                angle: -45
            }
        }
    }

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: Theme.radius
            color: control.fillColor
        }

        // The curved underline from drawEditorUnderline(): 1px at rest, 2px
        // while the field or its popup has focus.
        EditorUnderline {
            anchors.fill: parent
            color: control.underlineColor
            thickness: control.activeFocus || control.popupOpen ? Theme.contractInputUnderlineThicknessFocusedPx : Theme.contractInputUnderlineThicknessRestPx
            radius: Theme.contractInputUnderlineRadiusPx
            visible: control.enabled
        }
    }

    popup: QQC.Popup {
        y: control.height
        width: control.width
        padding: 3
        implicitHeight: Math.min(contentItem.implicitHeight + topPadding + bottomPadding, 260)

        background: Rectangle {
            radius: Tokens.popoverRadius
            color: Theme.comboPopupBackground
            border.width: Tokens.geometryBorderWidth
            border.color: Theme.border
        }

        contentItem: ListView {
            clip: true
            implicitHeight: contentHeight
            model: control.popup.visible ? control.delegateModel : null
            currentIndex: control.highlightedIndex
            boundsBehavior: Flickable.StopAtBounds
            QQC.ScrollBar.vertical: QQC.ScrollBar {}
        }
    }

    delegate: QQC.ItemDelegate {
        id: itemDelegate

        required property var modelData
        required property int index

        width: control.popup.width - 2 * control.popup.padding
        height: 26
        highlighted: control.highlightedIndex === index

        contentItem: Text {
            leftPadding: Theme.smallPadding
            rightPadding: Theme.smallPadding
            // `model` is the delegate's context object for a JS array model,
            // and reading it as text left every row blank; modelData is the
            // entry itself.
            text: String(itemDelegate.modelData)
            font: control.font
            renderType: Text.NativeRendering
            color: control.enabled ? Theme.text : Theme.dimText
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: Theme.xsRadius
            color: itemDelegate.highlighted ? Theme.selection : Theme.comboPopupBackground
        }
    }
}
