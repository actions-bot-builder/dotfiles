import QtQuick
import CommonUi

// The control matrix the QML snapshot test photographs. Every item is pinned to
// an explicit size and value so the render is byte-stable between runs; the
// palette and metrics are the module's, so a regression in a painter shows up
// as a pixel difference against the committed baseline.
Rectangle {
    id: fixture

    width: 560
    height: 1120
    color: Theme.window

    Column {
        x: Theme.padding
        y: Theme.padding
        spacing: Theme.space8

        Row {
            spacing: Theme.space8

            Button { text: "Default" }
            Button { text: "Primary"; variant: "primary" }
            Button { text: "Danger"; variant: "danger" }
            Button { text: "Disabled"; enabled: false }
            Button { text: "Small"; compact: true }
        }

        Row {
            spacing: Theme.space8

            TextField { width: 150; text: "Editable text" }
            TextField { width: 150; text: "Invalid"; validation: "error" }
            TextField { width: 150; text: "Disabled"; enabled: false }
        }

        Row {
            spacing: Theme.space8

            ComboBox {
                width: 140
                model: ["Option 1", "Option 2"]
                currentIndex: 0
            }
            SpinBox { from: 0; to: 99; value: 42 }
            CheckBox { text: "Checked"; checked: true }
            CheckBox { text: "Unchecked" }
            RadioButton { text: "Radio"; checked: true }
        }

        Row {
            spacing: Theme.space8

            Slider { width: 180; from: 0; to: 100; value: 40 }
            ProgressBar { width: 180; value: 0.6 }
        }

        Row {
            spacing: Theme.space8

            ScoreBadge { score: 8.7; text: "IMDB: 8.7" }
            ScoreBadge { score: 9.4; text: "9.4" }
            Badge { text: "success"; variant: "success" }
            Badge { text: "danger"; variant: "danger" }
        }

        Row {
            spacing: Theme.space8

            MeterBar { width: 160; value: 0.35 }
            MeterBar { width: 160; value: 0.82; fillColor: Theme.warning }
            Dial { width: 44; height: 44; from: 0; to: 100; value: 65; notchesVisible: true }
        }

        GroupBox {
            width: 260
            title: "Group"

            TextField {
                anchors.fill: parent
                text: "Inside a group"
            }
        }

        Row {
            spacing: Theme.space8

            TabBar {
                tabs: ["Selected", "Other"]
            }
        }

        FooterPanel {
            width: 520
            leftDividerVisible: true

            Label { text: "3 media items untracked" }

            rightContent: Row {
                spacing: Theme.smallPadding
                Button { text: "Review"; compact: true; variant: "flat" }
                Button { text: "Skip"; compact: true; variant: "flat" }
            }
        }

        // The picker panel the tag/selection popups host, and the window chrome
        // an internal dialog is framed with.
        Row {
            spacing: Theme.space12

            SelectionPanel {
                width: 260
                height: 250
                items: ["Favorites", "Watch later", "Animation", "Drama"]
                selectedItems: ["Favorites", "Animation"]
                title: "Tags"
                searchPlaceholder: "Filter tags"
                showClearOption: true
            }

            ClientWindowChrome {
                width: 260
                height: 180
                title: "Issues"
            }
        }

        Row {
            spacing: Theme.space8

            Toast {
                width: 240
                title: "Saved"
                message: "Library refreshed"
                severity: "success"
                timeout: 0
            }
            Toast {
                width: 240
                title: "Failed"
                message: "Connection refused"
                severity: "error"
                timeout: 0
            }
        }

        // StandardListItemDelegate: the current row, a plain row with a pill,
        // and a row whose subtitle is the only second line.
        Column {
            width: 520
            spacing: 0

            ListItem {
                width: parent.width
                title: "Media library"
                subtitle: "~/Videos"
                tag: "128 items"
                selected: true
            }

            ListItem {
                width: parent.width
                title: "Catalog provider"
                subtitle: "External metadata"
                tag: "API"
            }

            ListItem {
                width: parent.width
                title: "Watched"
                rowHeight: Theme.listRowHeightDefault
            }
        }
    }
}
