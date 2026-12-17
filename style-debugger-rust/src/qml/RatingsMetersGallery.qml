import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import CommonUi

// The third tab of `apps/style-debugger`: CommonUi::ScoreBadge, MeterBar and
// MediaCard, rebuilt from the shared module. The score bands come from the
// same theme stops the C++ badge uses (see `ScoreBadge.qml`).
QQC.ScrollView {
    id: scroll

    clip: true
    contentWidth: column.implicitWidth
    contentHeight: column.implicitHeight

    QQC.ScrollBar.vertical: ScrollBar {}

    ColumnLayout {
        id: column

        // The C++ tab's contents margins, so the groups land on the reference's
        // pixels rather than 12px up and to the left.
        x: Theme.smallPadding
        y: Theme.smallPadding
        width: scroll.availableWidth - 2 * Theme.smallPadding
        spacing: Theme.smallPadding

        GroupBox {
            title: qsTr("Score badges")
            Layout.fillWidth: true
            Layout.preferredHeight: 72

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 7
                anchors.rightMargin: 7
                anchors.topMargin: 2
                spacing: Theme.space8

                ScoreBadge { score: 2.4; text: "2.4" }
                ScoreBadge { score: 6.8; text: "6.8" }
                ScoreBadge { score: 8.2; text: "8.2" }
                ScoreBadge { score: 9.4; text: "9.4" }
                ScoreBadge { score: 10.0; text: "10" }
                ScoreBadge { score: 8.7; text: qsTr("IMDB: 8.7") }
                Item { Layout.fillWidth: true }
            }
        }

        GroupBox {
            title: qsTr("Formatted scores")
            Layout.fillWidth: true
            Layout.preferredHeight: 72

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 7
                anchors.rightMargin: 7
                anchors.topMargin: 2
                spacing: Theme.space8

                ScoreBadge { score: 8.7; text: qsTr("IMDB: 8.7 (1M)") }
                ScoreBadge { score: 8.2; text: qsTr("ANILIST: 8.2 S2 (4K)") }
                ScoreBadge { score: 7.4; text: qsTr("ANILIST: 7.4 S? (1K)") }
                // A zero score is the unrated badge, not the lowest band.
                ScoreBadge { score: 0.0; text: qsTr("IMDB: Loading…") }
                Item { Layout.fillWidth: true }
            }
        }

        GroupBox {
            title: qsTr("Meters")
            Layout.fillWidth: true
            Layout.preferredHeight: 169

            ColumnLayout {
                anchors.fill: parent
                anchors.leftMargin: 7
                anchors.rightMargin: 7
                anchors.topMargin: 9
                spacing: 3

                Repeater {
                    model: [
                        { value: 0, caption: "0%" },
                        { value: 35, caption: "35%" },
                        { value: 100, caption: "100%" },
                        { value: 82, caption: qsTr("Disk 82%"), color: Theme.warning }
                    ]

                    MeterBar {
                        id: meterRow
                        required property var modelData
                        Layout.fillWidth: true
                        value: modelData.value / 100
                        caption: modelData.caption
                        fillColor: modelData.color !== undefined ? modelData.color : Theme.meter
                    }
                }
            }
        }

        GroupBox {
            title: qsTr("Media cards")
            Layout.fillWidth: true
            Layout.preferredHeight: 385

            RowLayout {
                anchors.fill: parent
                anchors.leftMargin: 7
                anchors.rightMargin: 7
                anchors.topMargin: 11
                spacing: 6

                Repeater {
                    model: [
                        { title: qsTr("Example Movie A"), subtitle: qsTr("Movie · 2020") },
                        { title: qsTr("Example Series A"), subtitle: qsTr("TV · Season 2") }
                    ]

                    MediaCard {
                        id: mediaCard
                        required property var modelData
                        Layout.preferredWidth: 204
                        Layout.preferredHeight: 330
                        Layout.alignment: Qt.AlignTop
                        posterPlaceholder: ""
                        posterPlaceholderColor: Theme.accent
                        title: modelData.title
                        metadata: modelData.subtitle
                        titleAlignment: Text.AlignHCenter
                        metadataAlignment: Text.AlignHCenter
                    }
                }

                Item { Layout.fillWidth: true }
            }
        }

        Item { Layout.fillHeight: true }
    }
}
