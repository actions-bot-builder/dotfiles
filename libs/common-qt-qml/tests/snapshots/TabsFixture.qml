import QtQuick
import CommonUi

// Mirrors StyleSnapshotTest::tabs() in
// `apps/libs/common-qt/tests/style_snapshot_test.cpp`: a three-tab bar with the
// middle tab selected over its page, then a closable pane-skin bar. Same 480px
// width as the C++ gallery, so the render can be put beside tabs.png.
Rectangle {
    id: fixture

    width: 480
    height: 146
    color: Theme.window

    Column {
        anchors.fill: parent
        anchors.margins: Theme.smallPadding
        spacing: Theme.smallPadding

        // The plain QTabBar skin: rounded chips, the selected one underlined.
        TabBar {
            width: parent.width
            variant: "document"
            tabs: ["Details", "Episodes", "Availability"]
            currentIndex: 1
        }

        Text {
            x: Theme.space12
            y: Theme.space4
            color: Theme.text
            font.family: Theme.fontFamily
            font.pixelSize: Theme.fontSize
            text: "Content of the Episodes tab."
        }

        // CommonUi::TabBar with close buttons. It carries the pane skin (open
        // at the bottom, @surface fills) but no pane below it, so nothing is
        // connected.
        TabBar {
            width: parent.width
            variant: "pane"
            closable: true
            tabs: ["Synthwave", "Couch Fantasy", "EU4"]
            currentIndex: 0
        }
    }
}
