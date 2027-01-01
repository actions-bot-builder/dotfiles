import QtQuick
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "InsetPanel"

    function create(source) {
        const object = Qt.createQmlObject("import CommonUi\n" + source,
                                          testCase, "tst_insetpanel")
        verify(object !== null, "did not instantiate: " + source)
        return object
    }

    function test_denseRowUsesSharedMarginsSpacingAndHeight() {
        const panel = create("InsetPanel { width: 240; height: implicitHeight; "
                             + "Label { objectName: 'valueLabel'; text: 'Volume' } }")
        compare(panel.horizontalInset, Tokens.cardFooterPaddingX)
        compare(panel.verticalInset, Tokens.cardFooterPaddingY)
        compare(panel.contentSpacing, Tokens.cardFooterSpacing)
        compare(panel.contentLayout.spacing, Tokens.cardFooterSpacing)
        compare(panel.contentLayout.anchors.leftMargin, Tokens.cardFooterPaddingX)
        compare(panel.contentLayout.anchors.rightMargin, Tokens.cardFooterPaddingX)
        compare(panel.contentLayout.anchors.topMargin, Tokens.cardFooterPaddingY)
        compare(panel.contentLayout.anchors.bottomMargin, Tokens.cardFooterPaddingY)
        compare(panel.implicitHeight,
                Math.max(Theme.controlHeight, Theme.fontSize + 2 * Tokens.cardFooterPaddingY))
        compare(panel.height, panel.implicitHeight)
        verify(panel.implicitWidth > 2 * Tokens.cardFooterPaddingX)

        const background = findChild(panel, "insetPanelBackground")
        verify(background !== null)
        compare(background.color.toString(), Theme.surface.toString())
        compare(panel.contentLayout.children.length, 1)
        panel.destroy()
    }

    function test_addDividerAppendsAOnePixelThemedRuleWithContentHeight() {
        const panel = create("InsetPanel { width: 260; height: implicitHeight; "
                             + "Label { objectName: 'first'; text: 'Left' } }")
        const divider = panel.addDivider()
        verify(divider !== null)
        compare(divider.parent, panel.contentLayout)
        wait(0)
        tryCompare(divider, "width", Tokens.geometryBorderWidth)
        compare(panel.contentLayout.children.length, 2)

        compare(Math.round(divider.height),
                panel.height - panel.contentLayout.anchors.topMargin
                - panel.contentLayout.anchors.bottomMargin)
        compare(Math.round(divider.color.a * 100), 60)
        panel.destroy()
    }

    function test_panelInsetShadowCanBeDisabled() {
        const panel = create("Panel { width: 240; height: 120 }")
        compare(panel.showInsetShadow, true)
        panel.destroy()

        const flatPanel = create("Panel { width: 240; height: 120; showInsetShadow: false }")
        compare(flatPanel.showInsetShadow, false)
        flatPanel.destroy()
    }
}
