import QtQuick
import QtQuick.Layouts
import Watchers.Native

// Copyable report for a failed API request. `error` accepts an object with
// status/statusCode, endpoint, code/errorCode, message and response/body.
ChromeDialog {
    id: control

    property var error: ({})

    width: 620
    height: 460

    function value(primary, secondary) {
        const first = error && error[primary] !== undefined ? error[primary] : ""
        return String(first || (secondary && error ? error[secondary] : "") || "")
    }

    function responseText() {
        const response = error && error.response !== undefined ? error.response : error && error.body
        if (response === undefined || response === null)
            return ""
        if (typeof response === "string") {
            try { return JSON.stringify(JSON.parse(response), null, 2) }
            catch (e) { return response }
        }
        try { return JSON.stringify(response, null, 2) }
        catch (e) { return String(response) }
    }

    function copyReport() {
        const fields = [
            qsTr("Status: ") + value("status", "statusCode"),
            qsTr("Endpoint: ") + value("endpoint"),
            qsTr("Error code: ") + value("code", "errorCode"),
            qsTr("Message: ") + value("message"),
            qsTr("Response:") + "\n" + responseText()
        ]
        NativeClipboard.copyText(fields.join("\n"))
    }

    contentItem: ColumnLayout {
        spacing: Theme.space8

        GridLayout {
            Layout.fillWidth: true
            columns: 2
            columnSpacing: Theme.space12
            rowSpacing: Theme.space4

            Label { text: qsTr("HTTP status"); textStyle: "muted" }
            Label { Layout.fillWidth: true; text: control.value("status", "statusCode") }
            Label { text: qsTr("Endpoint"); textStyle: "muted" }
            Label { Layout.fillWidth: true; text: control.value("endpoint"); wrapMode: Text.Wrap }
            Label { text: qsTr("Error code"); textStyle: "muted" }
            Label { Layout.fillWidth: true; text: control.value("code", "errorCode") }
            Label { text: qsTr("Message"); textStyle: "muted" }
            Label { Layout.fillWidth: true; text: control.value("message"); wrapMode: Text.Wrap }
        }

        Label { text: qsTr("Response"); textStyle: "section" }

        TextArea {
            Layout.fillWidth: true
            Layout.fillHeight: true
            text: control.responseText()
            readOnly: true
            wrapMode: TextEdit.Wrap
            font.family: Theme.monoFontFamily
            Accessible.name: qsTr("Formatted API response")
        }

        RowLayout {
            Layout.fillWidth: true
            Button {
                text: qsTr("Copy Report")
                compact: true
                variant: "flat"
                onClicked: control.copyReport()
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
