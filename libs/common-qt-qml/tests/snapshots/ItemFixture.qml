import QtQuick
import CommonUi

// One shared control per canvas, at the size the C++ reference suite published
// in `tests/snapshots/style-debugger/items/items.txt`.
//
// `item_snapshot_test.py` renders this fixture once per item id and compares it
// with the matching C++ reference image, so a painter that drifts shows up as a
// per-item number instead of disappearing inside a whole-page budget. The id
// is supplied as a context property by the native snapshot renderer.
Rectangle {
    id: root

    property string item: ""

    readonly property string itemId: snapshotItemId.length > 0 ? snapshotItemId : item

    color: Theme.window

    // The offscreen pointer sits over the canvas' top-left corner, so the first
    // control is "hovered" before anyone points at it. The references are
    // painted at rest; this overlay takes the hover before a control sees it.
    MouseArea {
        anchors.fill: parent
        hoverEnabled: true
        acceptedButtons: Qt.NoButton
        z: 100
    }

    // --- Buttons -----------------------------------------------------------
    Button {
        visible: root.itemId === "button/default"
        anchors.fill: parent
        text: "Default"
    }
    Button {
        visible: root.itemId === "button/primary"
        anchors.fill: parent
        text: "Primary"
        variant: "primary"
    }
    Button {
        visible: root.itemId === "button/accent"
        anchors.fill: parent
        text: "Accent"
        variant: "accent"
    }
    Button {
        visible: root.itemId === "button/success"
        anchors.fill: parent
        text: "Success"
        variant: "success"
    }
    Button {
        visible: root.itemId === "button/danger"
        anchors.fill: parent
        text: "Danger"
        variant: "danger"
    }
    Button {
        visible: root.itemId === "button/muted"
        anchors.fill: parent
        text: "Muted"
        variant: "muted"
    }
    Button {
        visible: root.itemId === "button/flat"
        anchors.fill: parent
        text: "Flat"
        variant: "flat"
    }
    Button {
        visible: root.itemId === "button/checked"
        anchors.fill: parent
        text: "Pinned"
        checkable: true
        checked: true
    }
    Button {
        visible: root.itemId === "button/changed"
        anchors.fill: parent
        text: "Changed"
        compact: true
        changesPending: true
    }
    Button {
        visible: root.itemId === "button/disabled"
        anchors.fill: parent
        text: "Disabled"
        enabled: false
    }
    Button {
        visible: root.itemId === "button/compact"
        anchors.fill: parent
        text: "Compact"
        compact: true
    }
    ConfirmButton {
        visible: root.itemId === "confirm-button/rest"
        anchors.fill: parent
        text: "Delete"
        compact: true
        timeoutMs: 0
    }
    ConfirmButton {
        visible: root.itemId === "confirm-button/confirming"
        anchors.fill: parent
        text: "Delete"
        compact: true
        promptText: "Confirm delete?"
        timeoutMs: 0
        Component.onCompleted: handleClick()
    }

    // --- Text inputs -------------------------------------------------------
    TextField {
        visible: root.itemId === "text-field/filled"
        anchors.fill: parent
        text: "A fresh episode"
    }
    TextField {
        visible: root.itemId === "text-field/placeholder"
        anchors.fill: parent
        placeholderText: "Search titles…"
    }
    TextField {
        visible: root.itemId === "text-field/error"
        anchors.fill: parent
        text: "not a path"
        validation: "error"
    }
    TextField {
        visible: root.itemId === "text-field/disabled"
        anchors.fill: parent
        text: "Disabled"
        enabled: false
    }
    TextField {
        visible: root.itemId === "text-field/compact"
        anchors.fill: parent
        text: "compact"
        compact: true
    }
    SearchField {
        visible: root.itemId === "search-field/rest"
        anchors.fill: parent
        placeholderText: "Search titles…"
        grammarPrefixes: ["tag:", "year:"]
    }
    SearchField {
        visible: root.itemId === "search-field/filled"
        anchors.fill: parent
        text: "tag:comfort expanse"
        grammarPrefixes: ["tag:", "year:"]
    }
    SearchField {
        visible: root.itemId === "search-field/compact"
        anchors.fill: parent
        compact: true
        placeholderText: "Filter processes"
    }
    SearchFilterHeader {
        visible: root.itemId === "search-filter-header/basic"
        anchors.fill: parent
        searchPlaceholder: "Filter entries"
        filterDebounceInterval: 120
        statusText: "3 of 128 entries"
        Component.onCompleted: {
            addOptionCheckbox("Shows", true)
            addOptionCheckbox("Movies", false)
        }
    }

    // --- Choice controls ---------------------------------------------------
    CheckBox {
        visible: root.itemId === "checkbox/unchecked"
        anchors.fill: parent
        text: "Unchecked"
    }
    CheckBox {
        visible: root.itemId === "checkbox/checked"
        anchors.fill: parent
        text: "Checked"
        checked: true
    }
    CheckBox {
        visible: root.itemId === "checkbox/partial"
        anchors.fill: parent
        text: "Partial"
        tristate: true
        checkState: Qt.PartiallyChecked
    }
    CheckBox {
        visible: root.itemId === "checkbox/disabled"
        anchors.fill: parent
        text: "Disabled"
        checked: true
        enabled: false
    }
    RadioButton {
        visible: root.itemId === "radio/unchecked"
        anchors.fill: parent
        text: "Option A"
    }
    RadioButton {
        visible: root.itemId === "radio/checked"
        anchors.fill: parent
        text: "Option B"
        checked: true
    }

    // --- Popups and values -------------------------------------------------
    ComboBox {
        visible: root.itemId === "combo/rest"
        anchors.fill: parent
        model: ["All shows", "Still airing"]
        currentIndex: 1
    }
    ComboBox {
        visible: root.itemId === "combo/disabled"
        anchors.fill: parent
        model: ["Disabled"]
        enabled: false
    }
    SpinBox {
        visible: root.itemId === "spin-box/rest"
        anchors.fill: parent
        from: 0
        to: 100
        value: 42
    }
    SpinBox {
        visible: root.itemId === "spin-box/decimal"
        anchors.fill: parent
        from: -10
        to: 10
        value: 1.25
        stepSize: 0.25
        decimals: 2
    }
    TimeEdit {
        visible: root.itemId === "time-edit/rest"
        anchors.fill: parent
        time: new Date(2000, 0, 1, 15, 41)
        displayFormat: "HH:mm"
    }
    ScrollBar {
        visible: root.itemId === "scrollbar/vertical"
        anchors.fill: parent
        orientation: Qt.Vertical
        policy: ScrollBar.AlwaysOn
        size: 0.22
        position: 0.30
    }
    Slider {
        visible: root.itemId === "slider/horizontal"
        anchors.fill: parent
        from: 0
        to: 100
        value: 40
    }
    MeterBar {
        visible: root.itemId === "meter/bar"
        anchors.fill: parent
        value: 0.68
    }
    LcdNumber {
        visible: root.itemId === "lcd-number/rest"
        anchors.fill: parent
        value: 65
        segmentStyle: "flat"
    }
    SplitterView {
        visible: root.itemId === "splitter/horizontal-handle"
        anchors.fill: parent
        orientation: Qt.Horizontal
        splitRatio: 0.5

        Rectangle { color: "transparent" }
        Rectangle { color: "transparent" }
    }
    SplitterView {
        visible: root.itemId === "splitter/vertical-handle"
        anchors.fill: parent
        orientation: Qt.Vertical
        splitRatio: 0.5

        Rectangle { color: "transparent" }
        Rectangle { color: "transparent" }
    }
    TagChipEditor {
        visible: root.itemId === "tag-chip/comfort"
        anchors.fill: parent
        editable: false
        tags: ["comfort"]
    }
    TagChipEditor {
        visible: root.itemId === "tag-chip/active"
        anchors.fill: parent
        editable: true
        tags: ["active", "comfort"]
        inputWidth: 110
    }
    WaveformBar {
        visible: root.itemId === "waveform/bar-slice"
        anchors.fill: parent
        durationMs: 1000
        positionMs: 430
        loopAMs: 240
        loopBMs: 760
    }
    ScoreBadge {
        visible: root.itemId === "score-badge/high"
        anchors.fill: parent
        score: 8.7
        text: "8.7"
    }

    // --- Surfaces ----------------------------------------------------------
    TagBadge {
        visible: root.itemId === "badge/tag"
        anchors.fill: parent
        text: "comfort"
        // GetTagStyle("comfort"): the tag palette is data, so the item passes
        // the two colours the C++ tag table supplies.
        fillColor: "#554d68"
        inkColor: "#c4b6f3"
    }
    ErrorToast {
        visible: root.itemId === "toast/error"
        anchors.fill: parent
        error: ({ message: "The service is not responding." })
        timeoutMs: 0
    }
    FooterPanel {
        visible: root.itemId === "footer/panel"
        anchors.fill: parent
        leftDividerVisible: true

        Label {
            text: "Media"
            textStyle: "muted"
        }

        rightContent: Button {
            width: 60
            height: 24
            text: "Review"
            compact: true
            variant: "flat"
        }
    }
    InsetPanel {
        id: insetPanel
        visible: root.itemId === "inset-panel/status-divider"
        anchors.fill: parent

        Label { text: "3 peers" }

        Component.onCompleted: addDivider()
    }
    TabBar {
        visible: root.itemId === "tab-bar/pane"
        anchors.fill: parent
        tabs: ["Details", "Episodes", "Availability"]
        currentIndex: 1
    }
    GroupBox {
        visible: root.itemId === "group-box/frame"
        anchors.fill: parent
        title: "Group"
        // The C++ fixture's margins: the field sits under the title band, not
        // stretched over the rest of the group.
        topPadding: 12
        leftPadding: 12
        rightPadding: 12
        bottomPadding: 12

        TextField {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.top: parent.top
            anchors.topMargin: 12
            height: 26
            text: "Inside a group"
        }
    }
    CommandLinkButton {
        visible: root.itemId === "command-link/rest"
        anchors.fill: parent
        text: "Command Link Button"
        description: "Action description text below title"
    }
    KeySequenceEdit {
        visible: root.itemId === "key-sequence-edit/rest"
        anchors.fill: parent
        keySequence: "Ctrl+Shift+X"
    }
}
