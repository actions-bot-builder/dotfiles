import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import CommonUi
import style_debugger_rust

// The sixth tab of `apps/style-debugger`: the C++ dialogs, popovers, menus,
// footer panels and in-app toasts, rebuilt from the shared module.
//
// Qt Quick has no window-modal QDialog here, so a "dialog" is a QQC.Dialog
// carrying the same panel surface, title and footer buttons; the menus are
// QQC.Menu with the themed popover chrome. The toasts are CommonUi.Toast, the
// same tinted card the C++ InAppToast paints.
Item {
    id: page

    readonly property alias previewControl: previewDialog
    readonly property alias uiSettingsControl: uiSettingsDialog
    readonly property url previewImageSource: "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='640' height='480'%3E%3Crect width='640' height='480' fill='%232d3541'/%3E%3Ctext x='320' y='225' text-anchor='middle' fill='%2389b4fa' font-family='sans-serif' font-size='32' font-weight='bold'%3EPreview%3C/text%3E%3Ctext x='320' y='270' text-anchor='middle' fill='%23cdd6f4' font-family='sans-serif' font-size='18'%3EClick or press Esc to close%3C/text%3E%3C/svg%3E"
    property string uiSettingsAppName: "style-debugger-rust"
    property var uiSettingsLoadPercentProvider: null
    property var uiSettingsSavePercentProvider: null

    Component.onCompleted: Qt.callLater(page.postToastStack)

    function postToastStack() {
        ToastStack.post(scroll, qsTr("Changes saved"), qsTr("Your changes were saved."),
                        "success", 9000)
        ToastStack.post(scroll, qsTr("[Warning] Network error addIgnored"),
                        qsTr("Connection refused"), "warning", 8000)
        ToastStack.post(scroll, qsTr("[Error] Network error refreshItemMetadata"),
                        qsTr("Metadata refresh failed"), "error", 8000)
    }

    QQC.ScrollView {
        id: scroll
        anchors.fill: parent
        clip: true
        contentWidth: column.implicitWidth
        contentHeight: column.implicitHeight

        QQC.ScrollBar.vertical: ScrollBar {}

        ColumnLayout {
        id: column

        x: Theme.padding
        y: Theme.padding
        width: scroll.availableWidth - 2 * Theme.padding
        spacing: Theme.space12

        Label {
            text: qsTr("Dialogs and toasts")
            textStyle: "sectionWide"
        }

        // --- Dialog and popover triggers -----------------------------------
        GridLayout {
            Layout.fillWidth: true
            columns: 3
            columnSpacing: Theme.space8
            rowSpacing: Theme.space8

            Button {
                text: qsTr("Issues")
                Layout.fillWidth: true
                onClicked: issuesDialog.open()
            }
            Button {
                text: qsTr("Error details")
                Layout.fillWidth: true
                onClicked: errorDialog.open()
            }
            Button {
                text: qsTr("Preview")
                Layout.fillWidth: true
                objectName: "dialogsToastsPreviewTrigger"
                onClicked: previewDialog.showPreview(page.previewImageSource)
            }
            Button {
                text: qsTr("Hover popover")
                Layout.fillWidth: true
                onClicked: popover.visible ? popover.close() : popover.open()
            }
            // The pickers open against the trigger, the way the widget popup
            // is placed at the widget that owns it - not centred in the window.
            Button {
                id: tagTrigger
                text: qsTr("Tag picker")
                Layout.fillWidth: true
                onClicked: tagPicker.openAt(tagTrigger.x, tagTrigger.y + tagTrigger.height)
            }
            Button {
                id: selectionTrigger
                text: qsTr("Selection picker")
                Layout.fillWidth: true
                onClicked: selectionPicker.openAt(column.width - 220,
                                                 selectionTrigger.y + selectionTrigger.height)
            }
            Button {
                text: qsTr("Notification")
                Layout.fillWidth: true
                onClicked: Backend.announce(qsTr("Notification sent"))
            }
            Button {
                text: qsTr("Themes")
                Layout.fillWidth: true
                onClicked: themesDialog.open()
            }
        }

        // --- Context menu area ---------------------------------------------
        Rectangle {
            Layout.fillWidth: true
            Layout.minimumHeight: 48
            Layout.preferredHeight: Theme.controlHeight
            color: Theme.surface
            border.width: 1
            border.color: Theme.borderSubtle

            Label {
                anchors.left: parent.left
                anchors.leftMargin: Theme.space8
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Right-click for file actions")
                textStyle: "caption"
            }

            TapHandler {
                acceptedButtons: Qt.RightButton
                onSingleTapped: (eventPoint, button) => fileMenu.popup()
            }

            QQC.Menu {
                id: fileMenu
                y: parent.height
                QQC.MenuItem { text: qsTr("Open") }
                QQC.MenuItem { text: qsTr("Open containing folder") }
                QQC.MenuSeparator {}
                QQC.MenuItem { text: qsTr("Copy path") }
            }
        }

        // --- Footer panels --------------------------------------------------
        Label {
            text: qsTr("Footer")
            textStyle: "section"
        }

        FooterPanel {
            Layout.fillWidth: true

            rightContent: Row {
                spacing: Theme.smallPadding

                Button {
                    text: qsTr("2 media items untracked")
                    compact: true
                    variant: "flat"
                    font.pixelSize: Theme.xxsFontSize
                    onClicked: issuesDialog.open()
                }
                Rectangle {
                    width: 1
                    height: parent.height - 6
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.borderSubtle
                }
                Button {
                    text: ""
                    icon.name: "dialog-warning"
                    compact: true
                    variant: "flat"
                    implicitWidth: Theme.controlHeight
                    implicitHeight: Theme.controlHeight
                    Accessible.name: qsTr("Issues")
                    onClicked: issuesDialog.open()
                }
            }
        }

        FooterPanel {
            Layout.fillWidth: true

            Label {
                text: qsTr("Connection refused")
                textStyle: "caption"
                color: Theme.warning
            }

            rightContent: Row {
                spacing: Theme.smallPadding

                Button {
                    text: qsTr("Review")
                    compact: true
                    variant: "flat"
                    font.pixelSize: Theme.xxsFontSize
                    onClicked: issuesDialog.open()
                }
                Rectangle {
                    width: 1
                    height: parent.height - 6
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.borderSubtle
                }
                Button {
                    text: ""
                    icon.name: "dialog-warning"
                    compact: true
                    variant: "flat"
                    implicitWidth: Theme.controlHeight
                    implicitHeight: Theme.controlHeight
                    Accessible.name: qsTr("Issues")
                    onClicked: issuesDialog.open()
                }
            }
        }

        FooterPanel {
            Layout.fillWidth: true

            Label {
                text: qsTr("Metadata refresh failed")
                textStyle: "caption"
                color: Theme.errorText
            }

            rightContent: Row {
                spacing: Theme.smallPadding

                Button {
                    text: qsTr("Review")
                    compact: true
                    variant: "flat"
                    font.pixelSize: Theme.xxsFontSize
                    onClicked: issuesDialog.open()
                }
                Rectangle {
                    width: 1
                    height: parent.height - 6
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.borderSubtle
                }
                Button {
                    text: ""
                    icon.name: "dialog-error"
                    compact: true
                    variant: "flat"
                    implicitWidth: Theme.controlHeight
                    implicitHeight: Theme.controlHeight
                    Accessible.name: qsTr("Issues")
                    onClicked: issuesDialog.open()
                }
            }
        }

        FooterPanel {
            Layout.fillWidth: true

            Label { text: qsTr("Media"); textStyle: "muted" }
            Rectangle {
                width: 1
                height: parent.height - 6
                anchors.verticalCenter: parent.verticalCenter
                color: Theme.borderSubtle
            }
            Label { text: qsTr("Library"); textStyle: "muted" }

            rightContent: Row {
                spacing: Theme.smallPadding
                height: parent.height

                Button {
                    text: qsTr("Issues")
                    compact: true
                    variant: "flat"
                    font.pixelSize: Theme.xxsFontSize
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: issuesDialog.open()
                }
                Rectangle {
                    width: 1
                    height: parent.height - 6
                    anchors.verticalCenter: parent.verticalCenter
                    color: Theme.borderSubtle
                }
                Button {
                    text: qsTr("Themes")
                    compact: true
                    variant: "flat"
                    font.pixelSize: Theme.xxsFontSize
                    anchors.verticalCenter: parent.verticalCenter
                    onClicked: themesDialog.open()
                }
            }
        }

        // --- In-app toasts --------------------------------------------------
        Label {
            text: qsTr("In-app toasts")
            textStyle: "section"
        }

        RowLayout {
            spacing: Theme.space8

            Button {
                text: qsTr("Warning")
                onClicked: ToastStack.post(scroll, qsTr("[Warning] Network error addIgnored"),
                                      qsTr("Connection refused"), "warning", 8000)
            }
            Button {
                text: qsTr("Error")
                onClicked: ToastStack.post(scroll, qsTr("[Error] Network error refreshItemMetadata"),
                                      qsTr("Metadata refresh failed"), "error", 8000)
            }
            Button {
                text: qsTr("Stack three")
                onClicked: page.postToastStack()
            }
            Item { Layout.fillWidth: true }
        }

        Item { Layout.preferredHeight: Theme.space24 }
        }
    }

    // Kept as the gallery test's named trigger for the UI settings dialog;
    // the visible C++ gallery has eight trigger buttons.
    Button {
        objectName: "dialogsToastsUiSettingsTrigger"
        visible: false
        width: 0
        height: 0
        onClicked: uiSettingsDialog.open()
    }

    // --- The dialogs themselves ---------------------------------------------
    ChromeDialog {
        id: issuesDialog

        heading: qsTr("Issues")
        width: 480
        height: 320

        contentItem: ColumnLayout {
            spacing: Theme.smallPadding

            Label {
                text: qsTr("No issues recorded")
                textStyle: "muted"
            }
            Label {
                Layout.fillWidth: true
                text: qsTr("Issues the pages report land here, the same log the C++ IssuesDialog shows.")
                textStyle: "caption"
                wrapMode: Text.WordWrap
            }
            Item { Layout.fillHeight: true }
        }

        footer: RowLayout {
            spacing: Theme.space8
            Item { Layout.fillWidth: true }
            Button { text: qsTr("Close"); onClicked: issuesDialog.close() }
        }
    }

    ChromeDialog {
        id: errorDialog

        heading: qsTr("Error details")
        width: 520
        height: 340

        contentItem: ColumnLayout {
            spacing: Theme.smallPadding

            Label { text: qsTr("HTTP 422 · POST /api/items") }
            Label { text: qsTr("VALIDATION_ERROR"); textStyle: "danger" }
            Label {
                Layout.fillWidth: true
                text: qsTr("Field 'title' must be non-empty UTF-8 string")
                wrapMode: Text.WordWrap
            }
            TextArea {
                Layout.fillWidth: true
                Layout.fillHeight: true
                readOnly: true
                text: qsTr("{\"error\":\"Unprocessable Entity\",\"field\":\"title\"}")
            }
        }

        footer: RowLayout {
            spacing: Theme.space8
            Item { Layout.fillWidth: true }
            Button { text: qsTr("Close"); onClicked: errorDialog.close() }
        }
    }

    PreviewDialog {
        id: previewDialog
        objectName: "dialogsToastsPreviewDialog"
        imageSource: page.previewImageSource
        onPreviewClosed: (reason) => Backend.announce(qsTr("Preview closed"))
    }

    UiSettingsDialog {
        id: uiSettingsDialog
        objectName: "dialogsToastsUiSettingsDialog"
        appName: page.uiSettingsAppName
        dialogTitle: qsTr("Interface")
        loadPercentProvider: page.uiSettingsLoadPercentProvider
        savePercentProvider: page.uiSettingsSavePercentProvider
        onSettingsSaved: Backend.announce(qsTr("UI settings saved"))
    }

    ChromeDialog {
        id: themesDialog

        heading: qsTr("Themes")
        width: 360
        height: 180

        contentItem: ColumnLayout {
            spacing: Theme.smallPadding

            Label {
                Layout.fillWidth: true
                text: qsTr("Use Theme Editor to adjust colors, text size, and spacing.")
                wrapMode: Text.WordWrap
            }
            Item { Layout.fillHeight: true }
        }

        footer: RowLayout {
            spacing: Theme.space8
            Item { Layout.fillWidth: true }
            Button { text: qsTr("Close"); onClicked: themesDialog.close() }
        }
    }

    // The tag and selection pickers are CommonUi.SelectionPopup: the panel the
    // C++ SelectionPopupBox paints (8px inset, section heading, compact search,
    // 24px rows) placed at the trigger instead of centred.
    property var tagSelection: ["Favorites", "Watch later"]

    SelectionPopup {
        id: tagPicker

        items: ["Favorites", "Watch later", "Animation", "Drama", "Classic", "Family"]
        selectedItems: page.tagSelection
        heading: qsTr("Tags")
        searchPlaceholder: qsTr("Filter tags")
        showClearOption: true

        onItemToggled: (item, selected) => {
            const next = page.tagSelection.filter(entry => entry !== item)
            if (selected)
                next.push(item)
            page.tagSelection = next
            Backend.announce(qsTr("Tags selected: %1").arg(page.tagSelection.join(", ")))
        }
        onClearRequested: {
            page.tagSelection = []
            close()
        }
    }

    SelectionPopup {
        id: selectionPicker

        items: ["Small", "Medium", "Large"]
        selectedItems: ["Medium"]
        heading: qsTr("Size")
        singleSelection: true

        onItemToggled: (item, selected) => Backend.announce(qsTr("Size: %1").arg(item))
    }

    // HoverPopover: a popover card anchored to a point, dismissed on a timer.
    QQC.Popup {
        id: popover

        x: parent ? parent.width / 2 : 0
        y: parent ? parent.height / 3 : 0
        width: 240
        padding: Theme.space12
        modal: false

        background: Rectangle {
            color: Theme.surface
            border.width: 1
            border.color: Theme.border
            radius: Theme.cardRadius
        }

        contentItem: Label {
            textFormat: Text.RichText
            text: qsTr("<b>Details</b><br/>More information appears here.")
        }

        Timer {
            interval: 2000
            running: popover.visible
            onTriggered: popover.close()
        }
    }

}
