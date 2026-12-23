import QtQuick

// Poster and synopsis arranged horizontally or vertically. A score uses the
// C++ media header's 0..100 scale and is converted to ScoreBadge's 0..10.
Item {
    id: control

    property string orientation: "horizontal" // horizontal | vertical
    property url posterSource: ""
    property string posterPlaceholder: qsTr("[No artwork]")
    property real posterAspectRatio: 0.72
    property int posterHeight: 266
    property int posterMinimumWidth: 0
    property int posterMaximumWidth: 0
    property int posterFixedWidth: 0
    property int scorePercent: 0
    property string synopsis: ""
    property bool synopsisVisible: true
    signal posterClicked()

    readonly property bool vertical: orientation === "vertical"
    readonly property int computedPosterWidth: posterFixedWidth > 0 ? posterFixedWidth : boundedPosterWidth()

    implicitWidth: vertical ? computedPosterWidth
                            : computedPosterWidth + Theme.space12 + synopsisLabel.implicitWidth
    implicitHeight: vertical ? posterImage.height + (synopsisVisible ? Theme.space12 + synopsisLabel.implicitHeight : 0)
                              : Math.max(posterImage.height, synopsisVisible ? synopsisLabel.implicitHeight : 0)

    function boundedPosterWidth() {
        let width = posterHeight / Math.max(0.1, posterAspectRatio)
        if (posterMaximumWidth > 0)
            width = Math.min(width, posterMaximumWidth)
        if (posterMinimumWidth > 0)
            width = Math.max(width, posterMinimumWidth)
        return Math.round(width)
    }

    Image {
        id: posterImage
        x: 0
        y: 0
        width: control.vertical ? control.width : control.computedPosterWidth
        height: control.vertical ? width / Math.max(0.1, control.posterAspectRatio) : control.posterHeight
        source: control.posterSource
        fillMode: Image.PreserveAspectFit
        asynchronous: true
        cache: true
        sourceSize.width: Math.max(1, width * Screen.devicePixelRatio)
        sourceSize.height: Math.max(1, height * Screen.devicePixelRatio)

        Rectangle {
            anchors.fill: parent
            visible: posterImage.status !== Image.Ready
            color: Theme.elevated
            border.width: Tokens.geometryBorderWidth
            border.color: Theme.artworkBorder
            radius: Theme.xsRadius

            Label {
                anchors.centerIn: parent
                text: control.posterPlaceholder
                color: Theme.dimText
                wrapMode: Text.Wrap
            }
        }

        MouseArea {
            anchors.fill: parent
            enabled: control.posterSource.toString().length > 0
            cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
            onClicked: control.posterClicked()
        }
    }

    ScoreBadge {
        x: posterImage.x + posterImage.width - width - Theme.space6
        y: posterImage.y + Theme.space6
        visible: control.scorePercent > 0
        score: control.scorePercent / 10
        text: control.scorePercent + "%"
    }

    Label {
        id: synopsisLabel
        x: control.vertical ? 0 : posterImage.width + Theme.space12
        y: control.vertical ? posterImage.height + Theme.space12 : 0
        width: control.vertical ? control.width : Math.max(0, control.width - x)
        height: control.vertical ? implicitHeight : posterImage.height
        visible: control.synopsisVisible
        text: control.synopsis
        wrapMode: Text.Wrap
        verticalAlignment: Text.AlignTop
        Accessible.name: qsTr("Synopsis")
    }
}
