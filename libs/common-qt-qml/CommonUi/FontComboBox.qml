pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC

// The QFontComboBox counterpart: every installed family, each name drawn in its
// own font so the list previews the choice.
ComboBox {
    id: control

    /// The family the picker currently offers, ready for `font.family`.
    readonly property string currentFontFamily: control.currentText

    model: Qt.fontFamilies()
    // The selected name is shown in the font it names, like QFontComboBox.
    font.family: control.currentText.length > 0 ? control.currentText : Theme.fontFamily

    // T.ComboBox starts at -1 until it receives a selection. QFontComboBox
    // starts with the application font, so keep the closed editor legible and
    // default to the shared theme family when it is installed.
    Component.onCompleted: {
        if (control.count > 0 && control.currentIndex < 0) {
            const themed = control.find(Theme.fontFamily)
            control.currentIndex = themed >= 0 ? themed : 0
        }
    }

    delegate: QQC.ItemDelegate {
        id: fontDelegate

        required property var model
        required property int index

        width: control.width
        highlighted: control.highlightedIndex === index

        contentItem: Text {
            leftPadding: Theme.smallPadding
            rightPadding: Theme.smallPadding
            text: fontDelegate.model
            font.family: fontDelegate.model
            font.pixelSize: Theme.smFontSize
            color: fontDelegate.highlighted ? Theme.text : Theme.muted
            verticalAlignment: Text.AlignVCenter
            elide: Text.ElideRight
        }

        background: Rectangle {
            radius: Theme.xsRadius
            color: fontDelegate.highlighted ? Theme.selection : "transparent"
        }
    }
}
