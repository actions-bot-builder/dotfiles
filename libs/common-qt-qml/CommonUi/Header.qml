import QtQuick
import QtQuick.Layouts

RowLayout {
    id: root

    property string title
    property url iconSource

    spacing: Theme.spacing

    Image {
        source: root.iconSource
        Layout.preferredWidth: 20
        Layout.preferredHeight: 20
        sourceSize.width: 40
        sourceSize.height: 40
        fillMode: Image.PreserveAspectFit
        visible: source.toString().length > 0
    }

    Text {
        renderType: Text.NativeRendering
        text: Theme.formatDevTitle(root.title)
        textFormat: Text.PlainText
        color: Theme.text
        font.family: Theme.fontFamily
        font.pixelSize: Theme.titleFontSize
        font.weight: Font.DemiBold
        Layout.fillWidth: true
        elide: Text.ElideRight
    }
}
