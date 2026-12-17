import QtQuick
import QtQuick.Window
import QtTest
import CommonUi as UI
// Every tab page has to construct and lay out. The snapshot test photographs
// them against the C++ references; this one is the fast gate that catches a page
// that stops loading (a typo in a type name, a missing import) before a render.
TestCase {
    id: testCase
    name: "StyleDebuggerGalleries"
    when: windowShown

    readonly property var pages: [
        { name: "StandardWidgetsGallery", component: "StandardWidgetsGallery" },
        { name: "ViewsDelegatesGallery", component: "ViewsDelegatesGallery" },
        { name: "CommonComponentsGallery", component: "CommonComponentsGallery" },
        { name: "ComponentMatrixGallery", component: "ComponentMatrixGallery" },
        { name: "DialogsToastsGallery", component: "DialogsToastsGallery" },
        { name: "RatingsMetersGallery", component: "RatingsMetersGallery" },
        { name: "ThemeContrastGallery", component: "ThemeContrastGallery" },
        { name: "EditorSyntaxGallery", component: "EditorSyntaxGallery" }
    ]

    Component {
        id: galleryHostComponent

        Window {
            width: 1200
            height: 1000
            visible: true
        }
    }

    function findNamedChild(item, name) {
        if (!item || item.children === undefined)
            return null
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            if (child.objectName === name)
                return child
            const nested = findNamedChild(child, name)
            if (nested !== null)
                return nested
        }
        return null
    }

    function findColorItem(item, color) {
        if (!item || item.children === undefined)
            return null
        for (let i = 0; i < item.children.length; ++i) {
            const child = item.children[i]
            if (child.color !== undefined && Qt.colorEqual(child.color, color))
                return child
            const nested = findColorItem(child, color)
            if (nested !== null)
                return nested
        }
        return null
    }

    function test_everyTabConstructsAndFillsItsCanvas() {
        for (let i = 0; i < pages.length; ++i) {
            const page = Qt.createComponent("../src/qml/" + pages[i].component + ".qml")
            compare(page.status, Component.Ready,
                    pages[i].name + ": " + page.errorString())
            const properties = {
                width: 1200,
                height: 1000
            }
            if (pages[i].component === "DialogsToastsGallery") {
                properties.uiSettingsAppName = "gallery-construction-test"
                properties.uiSettingsLoadPercentProvider = function() { return 100 }
                properties.uiSettingsSavePercentProvider = function() { return true }
            }
            const item = page.createObject(testCase, properties)
            verify(item !== null, pages[i].name + " did not instantiate")
            verify(item.implicitHeight > 0 || item.height > 0,
                   pages[i].name + " laid out to nothing")
            verify(item.children.length > 0, pages[i].name + " has no content")
            item.destroy()
        }
    }

    function test_standardGalleryUsesSharedToolCalendarAndDialogControls() {
        const page = Qt.createComponent("../src/qml/StandardWidgetsGallery.qml")
        compare(page.status, Component.Ready, page.errorString())
        const gallery = page.createObject(testCase, { width: 1200, height: 1000 })
        verify(gallery !== null)

        const toolButton = findNamedChild(gallery, "standardToolButton")
        const autoRaise = findNamedChild(gallery, "standardAutoRaiseToolButton")
        const menuButton = findNamedChild(gallery, "standardMenuToolButton")
        const calendar = findNamedChild(gallery, "standardCalendar")
        const buttonBox = findNamedChild(gallery, "dialogButtonBoxFlow")
        verify(toolButton !== null)
        verify(autoRaise !== null)
        verify(menuButton !== null)
        verify(calendar !== null)
        verify(buttonBox !== null)
        verify(autoRaise.autoRaise)
        compare(menuButton.popupMode, 3)
        compare(calendar.selectedDate.getFullYear(), 2025)
        compare(calendar.selectedDate.getMonth(), 10)
        compare(calendar.selectedDate.getDate(), 19)
        compare(calendar.showWeekNumbers, false)
        gallery.destroy()
    }

    function test_componentMatrixIncludesEveryCxxCatalogRow() {
        const component = Qt.createComponent("../src/qml/ComponentMatrixGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const page = component.createObject(testCase, { width: 1200, height: 1000 })
        verify(page !== null)
        compare(page.catalogGroups.length, 10)
        compare(page.configurationCount, 76)
        compare(page.componentCount, 61)
        compare(page.rowsUsingGenericPreview.length, 0,
                "every catalog entry needs a CommonUi sample or an intentional composite")
        page.destroy()
    }

    function test_componentMatrixFullSnapshotCanvasShowsAllCatalogRowsWithoutScrolling() {
        const component = Qt.createComponent("../src/qml/ComponentMatrixGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const page = component.createObject(testCase, { width: 1200, height: 8500 })
        verify(page !== null)
        wait(50)

        const scroll = findNamedChild(page, "componentMatrixCatalogScroll")
        verify(scroll !== null)
        compare(page.configurationCount, 76)
        verify(page.catalogContentHeight > 3000,
               "the full-matrix capture must include the complete component catalog")
        verify(page.catalogContentHeight <= scroll.height,
               "catalog height " + page.catalogContentHeight + " exceeds canvas " + scroll.height)
        page.destroy()
    }

    function test_componentMatrixGrammarSearchPreviewHighlightsItsPrefix() {
        const component = Qt.createComponent("../src/qml/ComponentMatrixGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const page = component.createObject(testCase, { width: 1200, height: 1000 })
        verify(page !== null)
        wait(50)

        const searchField = findNamedChild(page, "matrixGrammarSearchField")
        verify(searchField !== null, "the grammar search preview must be present")
        compare(searchField.text, "content:remux ")
        const grammarPosition = searchField.mapToItem(page, 0, 0)
        verify(grammarPosition.y >= page.height,
               "the grammar row must start below the initial viewport, like the C++ matrix")
        compare(searchField.highlightedPrefixes.length, 1)
        const prefix = searchField.highlightedPrefixes[0]
        compare(searchField.highlightedText(prefix), "content:")

        const highlight = findNamedChild(searchField, "grammarPrefixHighlight")
        verify(highlight !== null, "the grammar prefix must have a painted highlight")
        verify(highlight.width > 0)
        verify(highlight.height > 0)
        const cursorRect = searchField.positionToRectangle(searchField.cursorPosition)
        const textOffsetX = searchField.cursorRectangle.x - cursorRect.x
        const textOffsetY = searchField.cursorRectangle.y - cursorRect.y
        const prefixStart = searchField.positionToRectangle(prefix.start)
        const prefixEnd = searchField.positionToRectangle(prefix.start + prefix.length)
        const pillPadding = UI.Tokens.inputSearchPillPadding
        const prefixStartX = textOffsetX + prefixStart.x
        const prefixEndX = textOffsetX + prefixEnd.x
        verify(Math.abs(highlight.x - (Math.min(prefixStartX, prefixEndX) - pillPadding)) < 0.01,
               "the pill must follow the rendered prefix start")
        verify(Math.abs(highlight.x + highlight.width
                        - (Math.max(prefixStartX, prefixEndX) + pillPadding)) < 0.01,
               "the pill must cover the rendered prefix end")
        verify(highlight.y <= textOffsetY + prefixStart.y,
               "the grammar pill must cover the rendered prefix top")
        verify(highlight.y + highlight.height
               >= textOffsetY + prefixStart.y + prefixStart.height,
               "the grammar pill must cover the rendered prefix bottom")
        verify(highlight.x + highlight.width <= searchField.width,
               "the grammar pill must remain inside the field")
        verify(highlight.y >= 0 && highlight.y + highlight.height <= searchField.height,
               "the grammar pill must remain inside the field vertically")
        compare(searchField.height, searchField.implicitHeight,
                "the preview must preserve compact control sizing")

        const filterHeader = findNamedChild(page, "matrixSearchFilterHeader")
        verify(filterHeader !== null, "the SearchFilterHeader preview must be present")
        compare(filterHeader.filterOptions.length, 2)
        compare(filterHeader.statusText, "128 matches")
        compare(filterHeader.height, filterHeader.implicitHeight,
                "the toolbar preview must keep its two-row implicit height")
        page.destroy()
    }

    function test_componentMatrixUsesSharedPopoverScaleAndDialogTypes() {
        const component = Qt.createComponent("../src/qml/ComponentMatrixGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const host = galleryHostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        const page = component.createObject(host.contentItem, { width: 1200, height: 1000 })
        verify(page !== null)
        wait(50)

        const scaleSelector = findNamedChild(page, "matrixUiScaleSelector")
        verify(scaleSelector !== null, "the matrix must use CommonUi.UiScaleSelector")
        compare(scaleSelector.percent, 100)
        verify(scaleSelector.spinBox !== undefined)

        const comboDelegate = findNamedChild(page, "matrixComboBoxDelegate")
        verify(comboDelegate !== null, "the matrix must use CommonUi.ComboBoxDelegate")
        verify(comboDelegate.editing)
        compare(comboDelegate.selectedValue, "Normal")
        verify(comboDelegate.acceptSelection(2))
        verify(!comboDelegate.editing, "selecting an item must leave edit mode immediately")
        compare(comboDelegate.committedValue, "High")

        const popoverRows = [
            ["matrixPopoverCardTrigger", "popup"],
            ["matrixHoverPopoverTrigger", "popup"],
            ["matrixTextPopoverTrigger", "popup"],
            ["matrixSearchHelpPopoverTrigger", "popup"],
            ["matrixEffectSliderPopoverTrigger", "popup"]
        ]
        for (let i = 0; i < popoverRows.length; ++i) {
            const trigger = findNamedChild(page, popoverRows[i][0])
            verify(trigger !== null, popoverRows[i][0] + " is missing")
            const host = trigger.parent
            verify(host && host[popoverRows[i][1]], popoverRows[i][0] + " has no shared popup")
            trigger.click()
            wait(20)
            verify(host.popup.opened, popoverRows[i][0] + " did not open its CommonUi popup")
            host.popup.close()
        }

        const previewTrigger = findNamedChild(page, "matrixPreviewDialogTrigger")
        verify(previewTrigger !== null)
        verify(previewTrigger.parent.preview.showPreview())
        compare(previewTrigger.parent.preview.isOpen, true)
        previewTrigger.parent.preview.closePreview("test")

        const settingsTrigger = findNamedChild(page, "matrixUiSettingsDialogTrigger")
        verify(settingsTrigger !== null)
        settingsTrigger.parent.dialogObject.open()
        compare(settingsTrigger.parent.dialogObject.visible, true)
        settingsTrigger.parent.dialogObject.cancel()
        page.destroy()
        host.destroy()
    }

    function test_dialogsGalleryUsesPreviewAndUiSettingsComponents() {
        const component = Qt.createComponent("../src/qml/DialogsToastsGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const host = galleryHostComponent.createObject(testCase)
        verify(host !== null)
        tryVerify(() => host.active)
        const page = component.createObject(host.contentItem, {
            width: 1200,
            height: 1000,
            uiSettingsAppName: "gallery-test",
            uiSettingsLoadPercentProvider: function() { return 100 },
            uiSettingsSavePercentProvider: function() { return true }
        })
        verify(page !== null)

        const previewTrigger = findNamedChild(page, "dialogsToastsPreviewTrigger")
        const settingsTrigger = findNamedChild(page, "dialogsToastsUiSettingsTrigger")
        verify(previewTrigger !== null && settingsTrigger !== null)
        verify(page.previewControl.showPreview())
        compare(page.previewControl.isOpen, true)
        page.previewControl.closePreview("test")
        page.uiSettingsControl.open()
        compare(page.uiSettingsControl.visible, true)
        page.uiSettingsControl.cancel()
        page.destroy()
        host.destroy()
    }

    function test_commonComponentsShowsMasterDetailAndSearchExamples() {
        const component = Qt.createComponent("../src/qml/CommonComponentsGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const page = component.createObject(testCase, { width: 1200, height: 1000 })
        verify(page !== null)
        wait(50)

        const masterDetail = findNamedChild(page, "commonComponentsMasterDetail")
        const searchField = findNamedChild(page, "commonComponentsSearch")
        const searchList = findNamedChild(page, "commonComponentsSearchList")
        verify(masterDetail !== null && searchField !== null && searchList !== null,
               "the components page lost one of its linked examples")

        masterDetail.listView.currentIndex = 1
        compare(masterDetail.currentItem.title, "Document Record #2")
        searchField.text = "quiet"
        compare(searchList.count, 1)
        compare(searchList.model[0], "Quiet City")
        page.destroy()
    }

    function test_segmentedButtonsAndSliderReadoutsStayLinked() {
        const component = Qt.createComponent("../src/qml/StandardWidgetsGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const page = component.createObject(testCase, { width: 1200, height: 1000 })
        verify(page !== null)
        wait(50)

        const day = findNamedChild(page, "segmentedDay")
        const week = findNamedChild(page, "segmentedWeek")
        const month = findNamedChild(page, "segmentedMonth")
        verify(day !== null && week !== null && month !== null,
               "the standard gallery lost its segmented button group")
        verify(week.checked, "Week should be selected initially")
        day.click()
        verify(day.checked)
        verify(!week.checked, "selecting Day should uncheck Week")
        month.click()
        verify(month.checked)
        verify(!day.checked, "the group should keep a single selection")

        const slider = findNamedChild(page, "standardHorizontalSlider")
        const dial = findNamedChild(page, "standardDial")
        const lcd = findNamedChild(page, "standardLcdNumber")
        const verticalSlider = findNamedChild(page, "standardVerticalSlider")
        const verticalFill = findNamedChild(page, "standardVerticalProgressFill")
        verify(slider !== null && dial !== null && lcd !== null
               && verticalSlider !== null && verticalFill !== null,
               "the numeric controls are missing")
        slider.value = 80
        compare(dial.value, 80)
        compare(lcd.value, 80)
        dial.value = 42
        compare(slider.value, 42)
        compare(lcd.value, 42)
        verticalSlider.value = 30
        compare(Math.round(verticalFill.height), Math.round((verticalFill.parent.height - 4) * 0.3))
        page.destroy()
    }

    // The table is the one control the pages edit in place; its contract is what
    // the Views & Delegates tab relies on.
    function test_editableTableCommitsIntoTheRow() {
        const component = Qt.createComponent("../src/qml/ViewsDelegatesGallery.qml")
        compare(component.status, Component.Ready, component.errorString())
        const page = component.createObject(testCase, { width: 1200, height: 1000 })
        verify(page !== null)

        // Find the table by walking the tree; the page has one.
        function findTable(item) {
            for (let i = 0; i < item.children.length; ++i) {
                const child = item.children[i]
                if (child.toString().indexOf("Table") !== -1)
                    return child
                const nested = findTable(child)
                if (nested)
                    return nested
            }
            return null
        }

        const table = findTable(page)
        verify(table !== null, "the Views & Delegates page has no Table")
        verify(table.columns.length === 4, "the table lost a column")
        table.beginEdit(0, 1)
        compare(table.editing, true)
        table.commitEdit("Renamed by the test")
        compare(table.rows[0].title, "Renamed by the test")
        page.destroy()
    }
}
