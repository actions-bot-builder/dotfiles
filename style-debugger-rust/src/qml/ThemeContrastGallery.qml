import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import CommonUi

// The Theme && Contrast tab: the score ramp, tag-style hashing and the WCAG
// calculator from `tabs/theme_matrix_tab.cpp`, using the shared TagStyle port.
Rectangle {
    id: page

    // A page, not a bare scroll area: the ScrollView's own palette background
    // would paint a light rectangle around content shorter than the viewport.
    color: Theme.window

    // WCAG 2.1 relative luminance and contrast ratio, as in the C++ tab.
    function linearChannel(channel) {
        return channel <= 0.03928 ? channel / 12.92 : Math.pow((channel + 0.055) / 1.055, 2.4)
    }

    function luminance(color) {
        return 0.2126 * linearChannel(color.r) + 0.7152 * linearChannel(color.g)
                + 0.0722 * linearChannel(color.b)
    }

    function contrastRatio(a, b) {
        const high = Math.max(luminance(a), luminance(b))
        const low = Math.min(luminance(a), luminance(b))
        return (high + 0.05) / (low + 0.05)
    }

    property real score: 7.5
    property color sampleBackground: Theme.window
    property color sampleForeground: Theme.text

    readonly property real ratio: contrastRatio(sampleBackground, sampleForeground)
    readonly property bool passesAa: ratio >= 4.5
    readonly property bool passesAaa: ratio >= 7.0

    readonly property var sampleTags: [
        "ANIME", "MOVIE", "COMEDY", "THRILLER", "DRAMA", "SCI-FI", "URGENT", "CUSTOM"
    ]

    QQC.ScrollView {
        id: scroll

        anchors.fill: parent
        clip: true
        contentWidth: Math.max(content.implicitWidth + 2 * Theme.padding, page.width)
        contentHeight: content.implicitHeight + 2 * Theme.padding

        QQC.ScrollBar.vertical: ScrollBar {}

        Item {
            id: content

            x: Theme.padding
            y: Theme.padding
            width: page.width - 2 * Theme.padding
            implicitWidth: column.implicitWidth
            implicitHeight: column.implicitHeight

            ColumnLayout {
                id: column

                width: parent.width
                spacing: Theme.space12

                GroupBox {
                    title: qsTr("Score Color Ramp & Contrast Interpolation (0.0 – 10.0)")
                    Layout.fillWidth: true

                    RowLayout {
                        anchors.fill: parent
                        spacing: Theme.space8

                        Label {
                            text: qsTr("Adjust Rating:")
                            textStyle: "caption"
                        }

                        Slider {
                            Layout.fillWidth: true
                            from: 0
                            to: 100
                            value: 75
                            onValueChanged: page.score = value / 10
                        }

                        Label {
                            Layout.preferredWidth: 80
                            text: page.score.toFixed(1) + " / 10.0"
                            font.weight: Font.DemiBold
                        }

                        ScoreBadge {
                            score: page.score
                            text: " ★ " + page.score.toFixed(1) + " "
                        }
                    }
                }

                GroupBox {
                    title: qsTr("Tag Style Semantic Hashing && Dynamic Preview")
                    Layout.fillWidth: true

                    ColumnLayout {
                        anchors.fill: parent
                        spacing: Theme.space8

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space8

                            Label {
                                text: qsTr("Type Any Tag:")
                                textStyle: "caption"
                            }

                            TextField {
                                id: tagInput
                                Layout.fillWidth: true
                                placeholderText: qsTr("Type any tag to view its deterministic palette…")
                            }

                            Rectangle {
                                id: dynamicChip
                                readonly property string tagName: tagInput.text.trim().length > 0
                                                             ? tagInput.text.trim() : "SAMPLE"
                                readonly property var style: TagStyle.style(tagName)
                                Layout.preferredWidth: chipText.implicitWidth + 2 * Theme.space8
                                Layout.preferredHeight: chipText.implicitHeight + 2 * Theme.space4
                                radius: Theme.xsRadius
                                color: style.background
                                border.width: 1
                                border.color: style.border

                                Label {
                                    id: chipText
                                    anchors.centerIn: parent
                                    text: " " + dynamicChip.tagName.toUpperCase() + " "
                                    color: dynamicChip.style.text
                                    font.weight: Font.Bold
                                    font.pixelSize: Theme.xsFontSize
                                }
                            }
                        }

                        RowLayout {
                            Layout.fillWidth: true
                            spacing: Theme.space8

                            Repeater {
                                model: page.sampleTags

                                Rectangle {
                                    id: sampleChip
                                    required property string modelData
                                    readonly property var style: TagStyle.style(modelData)
                                    Layout.preferredWidth: sampleChipText.implicitWidth + 2 * Theme.space8
                                    Layout.preferredHeight: sampleChipText.implicitHeight + 2 * Theme.space4
                                    radius: Theme.xsRadius
                                    color: style.background
                                    border.width: 1
                                    border.color: style.border

                                    Label {
                                        id: sampleChipText
                                        anchors.centerIn: parent
                                        text: sampleChip.modelData
                                        color: sampleChip.style.text
                                        font.weight: Font.Bold
                                        font.pixelSize: Theme.xsFontSize
                                    }
                                }
                            }

                            Item { Layout.fillWidth: true }
                        }
                    }
                }

                GroupBox {
                    title: qsTr("WCAG 2.1 Contrast Ratio Calculator")
                    Layout.fillWidth: true

                    RowLayout {
                        anchors.fill: parent
                        spacing: Theme.space8

                        Button {
                            text: qsTr("Pick Background")
                            compact: true
                            onClicked: {
                                backgroundPicker.initialColor = page.sampleBackground
                                backgroundPicker.open()
                            }
                        }

                        Button {
                            text: qsTr("Pick Foreground")
                            compact: true
                            onClicked: {
                                foregroundPicker.initialColor = page.sampleForeground
                                foregroundPicker.open()
                            }
                        }

                        Rectangle {
                            Layout.fillWidth: true
                            Layout.minimumHeight: 56
                            radius: Theme.radius
                            color: page.sampleBackground

                            Label {
                                anchors.centerIn: parent
                                text: qsTr("WCAG Contrast Text")
                                font.pixelSize: Theme.titleFontSize
                                font.weight: Font.DemiBold
                                color: page.sampleForeground
                            }
                        }

                        Label {
                            text: qsTr("Ratio: %1:1").arg(page.ratio.toFixed(2))
                            font.weight: Font.Bold
                        }

                        Badge {
                            text: page.passesAa ? " AA PASS " : " AA FAIL "
                            variant: page.passesAa ? "success" : "danger"
                        }

                        Badge {
                            text: page.passesAaa ? " AAA PASS " : " AAA FAIL "
                            variant: page.passesAaa ? "success" : "danger"
                        }

                        Item { Layout.fillWidth: true }
                    }
                }

                Item { Layout.fillHeight: true }
            }
        }
    }

    ColorPickerPopup {
        id: backgroundPicker
        alphaEnabled: false
        onColorAccepted: (selectedColor) => page.sampleBackground = selectedColor
    }

    ColorPickerPopup {
        id: foregroundPicker
        alphaEnabled: false
        onColorAccepted: (selectedColor) => page.sampleForeground = selectedColor
    }
}
