import QtQuick
import QtQuick.Window
import QtTest
import CommonUi 1.0 as UI
import "../contents/ui/BottleneckUtils.js" as BottleneckUtils

TestCase {
    id: testCase
    name: "InstallerAlert"
    when: windowShown

    Window {
        id: hostWindow
        width: 360
        height: 240
        visible: true
    }

    Component {
        id: warningCalloutComponent
        UI.AlertCard {
            width: 300
            tone: "warning"
            title: "CommonUI Installer"
        }
    }

    function test_parsesInstallerAlertPayload() {
        compare(BottleneckUtils.installerAlertActive(null), false)
        compare(BottleneckUtils.installerAlertActive({ alert: false }), false)
        compare(BottleneckUtils.installerAlertMessagesFrom({ alert: false, messages: ["ignored"] }).length, 0)

        compare(BottleneckUtils.installerAlertActive({ alert: true }), true)
        compare(
            BottleneckUtils.installerAlertMessagesFrom({ alert: true, messages: [] }),
            ["CommonUI installer reported an error."]
        )
        compare(
            BottleneckUtils.installerAlertMessagesFrom({
                alert: true,
                messages: ["daemon is not running", "", "  GitHub returned HTTP 502  "]
            }),
            ["daemon is not running", "GitHub returned HTTP 502"]
        )
    }

    function test_warningCalloutUsesWarningTokensWithoutChangingPanelBorder() {
        const card = createTemporaryObject(warningCalloutComponent, hostWindow.contentItem, {
            messages: ["daemon is not running"]
        })
        verify(card)
        compare(card.warningTone, true)
        compare(card.color.toString(), UI.Theme.warningSurface.toString())
        compare(card.border.color.toString(), UI.Theme.warningBorder.toString())
        compare(card.accentColor.toString(), UI.Theme.warning.toString())
    }
}
