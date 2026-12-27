import QtQuick
import QtQuick.Templates as T

// PE_Frame for a QPlainTextEdit: the panel surface with the shared corner
// radius and no outline, rather than the editor well a single-line field uses.
T.TextArea {
    id: control

    readonly property bool placeholderVisible: control.text.length === 0
                                               && control.placeholderText.length > 0

    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize
    font.weight: Theme.fontWeight
    renderType: Text.NativeRendering
    wrapMode: TextEdit.Wrap

    implicitWidth: 200
    implicitHeight: contentHeight + topPadding + bottomPadding

    leftPadding: Theme.space8
    rightPadding: Theme.space8
    topPadding: Theme.tightSpacing
    bottomPadding: Theme.tightSpacing
    placeholderTextColor: Theme.dimText
    color: control.enabled ? Theme.text : Theme.dimText
    selectionColor: Theme.selection
    selectedTextColor: Theme.text

    background: Rectangle {
        radius: Theme.cardRadius
        color: Theme.surface
    }

    Text {
        anchors.fill: parent
        anchors.margins: Theme.space8
        visible: control.placeholderVisible
        text: control.placeholderText
        color: Theme.dimText
        font: control.font
        renderType: Text.NativeRendering
        wrapMode: Text.WordWrap
    }
}
