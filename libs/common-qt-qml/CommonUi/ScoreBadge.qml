import QtQuick

// The QML counterpart of CommonUi::ScoreBadge: the rating (0-10) selects the
// fill and the ink, the text stays caller-owned ("8.7 / 10", "IMDB: 8.7").
//
// The bands are the default score stops in
// `apps/libs/common-qt/src/ui/style/theme_store.cpp` (5 red, 7.5 orange,
// 8 high, 9 excellent, 10 exceptional) and `scoreColor()` returns the colour of
// the last stop at or below the score. Keep the two in step.
Rectangle {
    id: root

    property real score: 0
    property string text

    readonly property color fillColor: {
        // `ScoreBadge` is a QLabel: an unrated badge (score 0) stays on the
        // elevated surface instead of claiming a band.
        if (!(root.score > 0))
            return Theme.elevated
        if (root.score < Tokens.badgeScoreThresholdMid)
            return Theme.danger
        if (root.score < Tokens.badgeScoreThresholdHigh)
            return Theme.orange
        if (root.score < Tokens.badgeScoreThresholdExcellent)
            return Theme.scoreHigh
        if (root.score < Tokens.badgeScoreThresholdExceptional)
            return Theme.scoreExcellent
        return Theme.scoreExceptional
    }

    // The 9+ band is the only one with a configured ink; below it the theme
    // picks whichever text colour contrasts better, as scoreInkColor() does.
    readonly property color inkColor: root.score >= Tokens.badgeScoreThresholdExcellent
                                       ? Theme.scoreExcellentInk
                                       : ColorUtils.contrastTextColor(root.fillColor, Theme.text,
                                                                      Theme.textOnAccent)

    implicitWidth: label.implicitWidth + 2 * Tokens.badgeScorePaddingX
    implicitHeight: label.implicitHeight + 2 * Tokens.badgeScorePaddingY
    radius: Math.max(0, Theme.radius - 2)
    color: fillColor

    // drawInsetShadow() at the quieter panel strength (0.45): the badge is a
    // raised surface, so its shade sits inside the pill instead of under it.
    Item {
        anchors.fill: parent
        clip: true

        Rectangle {
            width: parent.width
            height: Math.min(5, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.09) }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }
        Rectangle {
            width: Math.min(5, parent.width / 2)
            y: 5
            height: Math.max(0, parent.height - 5)
            gradient: Gradient {
                GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, 0.04) }
                GradientStop { position: 1.0; color: "transparent" }
            }
        }
        Rectangle {
            width: Math.min(5, parent.width / 2)
            x: parent.width - width
            y: 5
            height: Math.max(0, parent.height - 5)
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.04) }
            }
        }
        Rectangle {
            width: parent.width
            y: parent.height - Math.min(10, parent.height / 2)
            height: Math.min(10, parent.height / 2)
            gradient: Gradient {
                GradientStop { position: 0.0; color: "transparent" }
                GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, 0.11) }
            }
        }
    }

    Text {
        renderType: Text.NativeRendering
        id: label
        anchors.centerIn: parent
        text: root.text
        textFormat: Text.PlainText
        color: root.inkColor
        // The C++ badge is a QLabel styled with FontScale::Xs and bold.
        font.family: Theme.fontFamily
        font.pixelSize: Theme.xsFontSize
        font.bold: true
    }
}
