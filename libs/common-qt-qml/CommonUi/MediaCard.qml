import QtQuick
import QtQuick.Layouts

// Shared poster card. Artwork is kept at a caller-selected aspect ratio; the
// score, title and metadata remain readable when the image is unavailable.
Item {
    id: control

    default property alias extraContent: extraContent.data
    property url posterSource: ""
    property string posterPlaceholder: qsTr("No artwork")
    property color posterPlaceholderColor: Theme.elevated
    property real posterAspectRatio: 266 / 188
    property real posterWidth: 188
    property real posterHeight: 266
    property int titleAlignment: Text.AlignLeft
    property int metadataAlignment: Text.AlignLeft
    property real score: 0
    property string scoreText: ""
    property string title: ""
    property string metadata: ""
    property color accentColor: "transparent"

    implicitWidth: 266
    implicitHeight: cardColumn.implicitHeight

    Rectangle {
        anchors.fill: parent
        radius: Tokens.cardRadius
        color: Theme.elevated

        Rectangle {
            visible: control.accentColor.a > 0
            anchors.left: parent.left
            anchors.top: parent.top
            anchors.bottom: parent.bottom
            width: Tokens.cardAccentStripeWidth
            radius: parent.radius
            color: control.accentColor
        }
    }

    ColumnLayout {
        id: cardColumn
        anchors.fill: parent
        anchors.leftMargin: Theme.space8
        anchors.rightMargin: Theme.space8
        anchors.topMargin: Theme.space8
        anchors.bottomMargin: Tokens.space10
        spacing: Theme.space8

        Item {
            Layout.alignment: Qt.AlignHCenter
            Layout.preferredWidth: control.posterWidth
            Layout.preferredHeight: control.posterHeight
            clip: true

            Rectangle {
                anchors.fill: parent
                color: control.posterPlaceholderColor
                radius: control.posterPlaceholder.length > 0 ? Theme.smallRadius : 0

                Text {
                    renderType: Text.NativeRendering
                    anchors.centerIn: parent
                    visible: poster.status !== Image.Ready && control.posterPlaceholder.length > 0
                    text: control.posterPlaceholder
                    color: Theme.dimText
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.xsFontSize
                }
            }

            Image {
                id: poster
                anchors.fill: parent
                source: control.posterSource
                fillMode: Image.PreserveAspectCrop
                asynchronous: true
                cache: true
                sourceSize.width: Math.max(1, width * Screen.devicePixelRatio)
                sourceSize.height: Math.max(1, height * Screen.devicePixelRatio)
            }

            ScoreBadge {
                anchors.top: parent.top
                anchors.right: parent.right
                anchors.margins: Theme.space6
                visible: control.score > 0
                score: control.score
                text: control.scoreText.length > 0 ? control.scoreText : control.score.toFixed(1)
            }
        }

        Label {
            Layout.fillWidth: true
            visible: control.title.length > 0
            text: control.title
            horizontalAlignment: control.titleAlignment
            color: Theme.text
            font.pixelSize: Theme.smFontSize
            font.weight: Font.DemiBold
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }

        Label {
            Layout.fillWidth: true
            visible: control.metadata.length > 0
            text: control.metadata
            horizontalAlignment: control.metadataAlignment
            color: Theme.muted
            font.pixelSize: Theme.smFontSize
            font.italic: true
            wrapMode: Text.Wrap
            maximumLineCount: 2
            elide: Text.ElideRight
        }

        Item {
            id: extraContent
            Layout.fillWidth: true
            implicitWidth: childrenRect.width
            implicitHeight: childrenRect.height
        }
    }
}
