pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import Watchers.Native

// Shows an application-owned list of diagnostic issues. Each entry may carry
// severity, title/summary and details fields.
ChromeDialog {
    id: control

    property var issues: []
    property int selectedIndex: issues.length > 0 ? 0 : -1
    readonly property var selectedIssue: selectedIndex >= 0 && selectedIndex < issues.length
                                        ? issues[selectedIndex] : null

    width: 720
    height: 480

    function issueTitle(issue) {
        return issue ? String(issue.title || issue.summary || issue.message || qsTr("Issue")) : ""
    }

    function copyAll() {
        const report = issues.map(function (issue) {
            return "[" + String(issue.severity || "warning").toUpperCase() + "] "
                    + issueTitle(issue) + "\n" + String(issue.details || issue.message || "")
        }).join("\n\n")
        NativeClipboard.copyText(report)
    }

    contentItem: ColumnLayout {
        spacing: Theme.space8

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: Theme.space8

            ListView {
                id: issueList
                Layout.preferredWidth: 250
                Layout.fillHeight: true
                clip: true
                model: control.issues
                currentIndex: control.selectedIndex
                spacing: Theme.space2

                delegate: Button {
                    required property var modelData
                    required property int index
                    width: issueList.width
                    compact: true
                    variant: index === control.selectedIndex ? "accent" : "flat"
                    text: control.issueTitle(modelData)
                    icon.name: modelData.severity === "error" ? "dialog-error"
                              : modelData.severity === "warning" ? "dialog-warning" : "dialog-information"
                    Accessible.name: String(modelData.severity || "warning") + ": " + text
                    onClicked: control.selectedIndex = index
                }

                QQC.ScrollBar.vertical: ScrollBar { }
            }

            Rectangle {
                Layout.fillHeight: true
                Layout.preferredWidth: Tokens.geometryBorderWidth
                color: Theme.borderSubtle
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                spacing: Theme.space8

                Label {
                    Layout.fillWidth: true
                    text: control.selectedIssue ? control.issueTitle(control.selectedIssue) : qsTr("No issues")
                    textStyle: "section"
                    wrapMode: Text.Wrap
                }

                Label {
                    Layout.fillWidth: true
                    visible: !!control.selectedIssue
                    text: control.selectedIssue ? String(control.selectedIssue.severity || "warning").toUpperCase() : ""
                    textStyle: "muted"
                }

                TextArea {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    readOnly: true
                    wrapMode: TextEdit.Wrap
                    text: control.selectedIssue
                          ? String(control.selectedIssue.details || control.selectedIssue.message || "") : ""
                    Accessible.name: qsTr("Issue details")
                }
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Button {
                text: qsTr("Copy All")
                compact: true
                variant: "flat"
                enabled: control.issues.length > 0
                onClicked: control.copyAll()
            }
            Item { Layout.fillWidth: true }
            Button {
                text: qsTr("Close")
                compact: true
                variant: "primary"
                onClicked: control.reject()
            }
        }
    }
}
