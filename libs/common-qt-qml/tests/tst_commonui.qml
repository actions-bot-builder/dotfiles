import QtQuick
import QtTest
import CommonUi
import "PublicTypes.js" as PublicTypes

// Behavioural tests for the shared module. They load the module directory the
// way a Plasma widget does (`-import` on the module parent), so registration,
// theme tokens and the control contracts are covered without a C++ build:
//
//   make -C libs/common-qt-qml test
TestCase {
    id: testCase
    name: "CommonUi"

    function create(source) {
        const object = Qt.createQmlObject(source, testCase, "tst_commonui")
        verify(object !== null, "did not instantiate: " + source)
        return object
    }

    function linearChannel(channel) {
        return channel <= 0.03928 ? channel / 12.92 : Math.pow((channel + 0.055) / 1.055, 2.4)
    }

    function luminance(color) {
        return 0.2126 * linearChannel(color.r) + 0.7152 * linearChannel(color.g)
                + 0.0722 * linearChannel(color.b)
    }

    function contrast(a, b) {
        const high = Math.max(luminance(a), luminance(b))
        const low = Math.min(luminance(a), luminance(b))
        return (high + 0.05) / (low + 0.05)
    }

    function rgbHex(color) {
        function byte(value) {
            const hex = Math.round(value * 255).toString(16)
            return hex.length < 2 ? "0" + hex : hex
        }
        return "#" + byte(color.r) + byte(color.g) + byte(color.b)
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

    function findNamedObject(object, name) {
        if (!object)
            return null
        if (object.objectName === name)
            return object
        const groups = []
        if (object.children !== undefined)
            groups.push(object.children)
        if (object.resources !== undefined)
            groups.push(object.resources)
        for (let g = 0; g < groups.length; ++g) {
            for (let i = 0; i < groups[g].length; ++i) {
                const nested = findNamedObject(groups[g][i], name)
                if (nested !== null)
                    return nested
            }
        }
        return null
    }

    function test_clientWindowChromeUsesTheTitlebarTokens() {
        const chrome = create("import CommonUi\nClientWindowChrome { width: 600; height: 400 }")
        compare(chrome.controlCellWidth,
                Tokens.windowButtonSize + 2 * Tokens.windowTitlebarSideInset)
        compare(chrome.titleReserve, 3 * chrome.controlCellWidth)
        chrome.destroy()
    }

    function test_formatDevTitleAddsSuffixOnlyForDevelopmentBuilds() {
        compare(Theme.formatDevTitle("Media", false), "Media")
        compare(Theme.formatDevTitle("Media", true), "Media (DEVELOPMENT)")
        compare(Theme.formatDevTitle("", true), "")
        compare(Theme.formatDevTitle("Media (DEVELOPMENT)", true), "Media (DEVELOPMENT)")
        compare(Theme.formatDevTitle(undefined, true), "")
        compare(Theme.formatDevTitle("Media"),
                Theme.isDevelopment ? "Media (DEVELOPMENT)" : "Media")
    }

    function test_everyRegisteredTypeInstantiates() {
        const types = PublicTypes.types
        for (let i = 0; i < types.length; ++i) {
            const object = Qt.createQmlObject("import CommonUi\n" + types[i] + " {}",
                                              testCase, "type-" + types[i])
            verify(object !== null, types[i] + " did not instantiate")
            object.destroy()
        }
    }

    function test_scriptUtilitiesAreExportedByCommonUiModule() {
        verify(typeof ColorUtils.parseHexColor === "function")
        verify(typeof ImageUtils.centerCropRect === "function")
        verify(typeof ModelUtils.searchTokens === "function")
        verify(typeof DateUtils.day === "function")
        verify(typeof PathUtils.expand === "function")
        verify(typeof TagNames.normalizeTags === "function")
        verify(typeof TreeUtils.buildAsciiTree === "function")
    }

    function test_watcherDatasourceExposesMissingExportState() {
        const source = create("import CommonUi\nWatcherDataSource { source: 'missing-test-source'; runtimeDirectory: '/nonexistent/watchers-test' }")
        verify(!source.loaded)
        verify(source.error.length > 0)
        verify(!source.manualBusy)
        source.destroy()
    }

    function test_alertCardToneUsesWarningTokens() {
        const danger = create("import CommonUi\nAlertCard { title: 'Error' }")
        const warning = create("import CommonUi\nAlertCard { tone: 'warning'; title: 'Waiting' }")
        compare(danger.color.toString(), Theme.dangerSurface.toString())
        compare(danger.border.color.toString(), Theme.danger.toString())
        compare(warning.color.toString(), Theme.warningSurface.toString())
        compare(warning.border.color.toString(), Theme.warningBorder.toString())
        compare(warning.accentColor.toString(), Theme.warning.toString())
        danger.destroy()
        warning.destroy()
    }

    function test_errorCalloutTextSupportsSelectionWithoutEditing() {
        const text = create("import QtQuick\nTextEdit { text: 'SMART response failed'; readOnly: true; selectByMouse: true; wrapMode: TextEdit.Wrap }")
        compare(text.readOnly, true)
        compare(text.selectByMouse, true)
        compare(text.text, "SMART response failed")
        text.destroy()
    }

    function test_defaultFontIsAtkinson() {
        // The C++ library sets the Atkinson face on QApplication (theme.cpp);
        // the QML face of the theme must pick the same family, not whatever the
        // desktop hands Qt Quick.
        const families = Qt.fontFamilies()
        const installed = families.some(function (family) {
            return family.toLowerCase().indexOf("atkinson") === 0
        })
        if (!installed) {
            verify(Theme.fontFamily.length > 0, "no fallback font family")
            warn("Atkinson Hyperlegible is not installed; checked the fallback only")
            return
        }
        verify(Theme.fontFamily.toLowerCase().indexOf("atkinson") === 0,
               "the theme font is " + Theme.fontFamily)
    }

    function test_controlHeightsFollowTheStylesheet() {
        // Height is the font line height plus the stylesheet's 8px + 2px; the
        // dense step is @control-height. A regression in either shows up here
        // before a snapshot has to explain it.
        const button = create("import CommonUi\nButton { text: 'x' }")
        const compact = create("import CommonUi\nButton { text: 'x'; compact: true }")
        const field = create("import CommonUi\nTextField { width: 120 }")
        const combo = create("import CommonUi\nComboBox { width: 120; model: ['one'] }")
        compare(compact.implicitHeight, Theme.controlHeight)
        verify(button.implicitHeight > compact.implicitHeight)
        compare(field.implicitHeight, button.implicitHeight)
        compare(combo.implicitHeight, button.implicitHeight)
        compare(field.leftPadding, Tokens.inputPaddingHorizontal)
        compare(compact.leftPadding, Theme.smallPadding)
        compare(combo.leftPadding, Tokens.inputPaddingHorizontal)
        compare(combo.rightPadding,
                Tokens.inputPaddingHorizontal + combo.indicator.width + Tokens.space4)
        button.destroy()
        compact.destroy()
        field.destroy()
        combo.destroy()
    }

    function test_sharedTextUsesNativeGlyphRendering() {
        // The widgets' font engine grid-fits glyphs; Qt Quick's default
        // distance-field text does not, so the shared label opts into the
        // native renderer to keep the gallery's type close to the C++ one.
        const label = create("import CommonUi\nLabel { text: 'Ag' }")
        compare(label.renderType, Text.NativeRendering)
        label.destroy()
    }

    function test_editorUnderlineIsAnArcNotABar() {
        // drawEditorUnderline() caps the curve radius at 2.5px and paints the
        // line 1px above the bottom edge; the controls pass 1px (rest) or 2px
        // (focus). The painter is a Canvas, so assert its contract rather than
        // its pixels: the field's background must hold an EditorUnderline.
        const field = create("import CommonUi\nTextField { width: 140; text: 'x' }")
        let underline = null
        for (let i = 0; i < field.background.children.length; ++i) {
            const child = field.background.children[i]
            if (child.thickness !== undefined && child.color !== undefined)
                underline = child
        }
        verify(underline !== null, "the field has no EditorUnderline")
        compare(underline.thickness, 1)
        compare(underline.radius, 2.5)
        // drawEditorUnderline() clips to the underline radius, not the field's
        // frame radius; clipping to the latter cut the rule out of the corners.
        compare(underline.clipRadius, 2.5)
        compare(underline.color.toString(), Theme.border.toString())
        field.destroy()
    }

    function test_themeKeepsBodyTextReadable() {
        // The palette is shared with the C++ style; this guards the invariants a
        // page relies on rather than restating hex values.
        verify(contrast(Theme.text, Theme.window) >= 4.5, "body ink is below WCAG AA on the window")
        verify(contrast(Theme.dimText, Theme.window) >= 3.0, "dim ink is unreadable on the window")
        compare(Theme.space16, Theme.space8 * 2)
        compare(Theme.radius > 0, true)
    }

    function test_tagStyleMatchesCommonQtReferenceSamples() {
        // These are captured from CommonQt::getTagStyle() using the default
        // theme. Hashing and tint selection are display logic, so the QML
        // singleton must produce the same deterministic colours.
        compare(rgbHex(TagStyle.background("anime")), "#7a607b")
        compare(rgbHex(TagStyle.border("anime")), "#e0a4b8")
        compare(rgbHex(TagStyle.text("anime")), "#ffdce8")
        compare(rgbHex(TagStyle.background("action")), "#5b4b52")
        compare(rgbHex(TagStyle.background("adult")), "#566d63")
        compare(rgbHex(TagStyle.background("genre")), "#59668c")
        compare(rgbHex(TagStyle.background("tag-1")), "#726687")
    }

    function test_tokensMatchTheme() {
        compare(Theme.window.toString(), Tokens.colorSurfaceWindow.toString())
        compare(Theme.surface.toString(), Tokens.colorSurfaceDefault.toString())
        compare(Theme.accent.toString(), Tokens.colorAccentPrimary.toString())
        compare(Theme.radius, Tokens.geometryRadiusBase)
        compare(Theme.controlHeight, Tokens.geometryControlHeightPx)
        compare(Theme.fontSize, Tokens.fontSizeBase)
    }

    function test_buttonVariantDrivesFillAndInk() {
        const button = create("import CommonUi\nButton { text: 'Save'; variant: 'primary' }")
        compare(button.fillColor.toString(), Theme.accent.toString())
        compare(button.ink.toString(), Theme.textOnAccent.toString())

        button.variant = "danger"
        compare(button.fillColor.toString(), Theme.danger.toString())
        compare(button.ink.toString(), Theme.textOnAccent.toString())

        button.variant = "success"
        compare(button.fillColor.toString(), Theme.success.toString())

        button.enabled = false
        compare(button.ink.toString(), Theme.dimText.toString())
        // The painter keeps a disabled button on the window fill instead of a
        // faded variant colour.
        compare(button.fillColor.toString(), Theme.window.toString())
        button.destroy()
    }

    function test_buttonVariantFallbackKeepsTextReadableWithoutNativeVariantColors() {
        const fallback = Theme.buttonVariantColors("accent", false, {})
        compare(fallback.rest.toString(), Theme.focused.toString())
        compare(fallback.hover.toString(), Theme.selection.toString())
        compare(fallback.ink.toString(), Theme.text.toString())

        const primaryFallback = Theme.buttonVariantColors("primary", false, {})
        compare(primaryFallback.rest.toString(), Theme.accent.toString())
        verify(primaryFallback.ink.toString() !== "#000000")

        const unreadableNativeColors = {
            accent: { rest: "#000000", hover: "#000000", ink: "#000000" }
        }
        const readableFallback = Theme.buttonVariantColors("accent", false, unreadableNativeColors)
        verify(Theme.colorContrastRatio(readableFallback.rest, readableFallback.ink) >= 4.5)
        const flatFallback = Theme.buttonVariantColors("flat", false, {
            flat: { rest: "transparent", hover: "transparent", ink: "#000000" }
        })
        verify(Theme.colorContrastRatio(Theme.window, flatFallback.ink) >= 4.5)

        const button = create("import CommonUi\nButton { text: 'Refresh'; variant: 'accent' }")
        compare(button.text, "Refresh")
        verify(button.ink.toString() !== "#000000")
        button.destroy()
    }

    function test_changedButtonUsesTheSharedBadgeTokens() {
        const button = create("import CommonUi\nButton { text: 'Changed'; compact: true; "
                              + "changesPending: true; width: 80; height: 24 }")
        const marker = findNamedChild(button, "changesPendingIndicator")
        verify(marker !== null, "the changed button has no badge marker")
        compare(button.ink.toString(), Theme.danger.toString())
        compare(marker.color.toString(), Theme.danger.toString())
        compare(marker.x + marker.width, button.width - Tokens.buttonChangeIndicatorInset)
        compare(marker.y + marker.height, button.height - Tokens.buttonChangeIndicatorInset)

        button.changesPending = false
        compare(marker.visible, false)
        button.destroy()
    }

    function test_buttonCompactAndSegmentedMetrics() {
        const regular = create("import CommonUi\nButton { text: 'x' }")
        const compact = create("import CommonUi\nButton { text: 'x'; compact: true }")
        verify(compact.implicitHeight < regular.implicitHeight)

        compare(compact.cornerTopLeft, Theme.smallRadius)
        compact.segmentPosition = Button.First
        compare(compact.cornerTopLeft, Theme.smallRadius)
        compare(compact.cornerTopRight, 0)
        compact.segmentPosition = Button.Last
        compare(compact.cornerTopLeft, 0)
        compare(compact.cornerTopRight, Theme.smallRadius)
        compact.segmentPosition = Button.Middle
        compare(compact.cornerTopRight, 0)
        compare(compact.cornerBottomRight, 0)

        regular.destroy()
        compact.destroy()
    }

    function test_textFieldEditorPanelStates() {
        // The style paints a borderless well with a bottom underline, not an
        // outlined box.
        const field = create("import CommonUi\nTextField { width: 160 }")
        compare(field.validation, "none")
        compare(field.fillColor.toString(), Theme.inputIdle.toString())
        compare(field.underlineColor.toString(), Theme.border.toString())

        field.validation = "error"
        compare(field.underlineColor.toString(), Theme.dangerHover.toString())
        verify(field.fillColor.r > Theme.window.r, "the error field is not tinted")

        // `valid` is the shared success ink, as the C++ gallery's
        // setTextStyle(edit, SuccessText) does; it is not a green border.
        field.validation = "valid"
        compare(field.color.toString(), Theme.successHover.toString())
        compare(field.underlineColor.toString(), Theme.border.toString())

        field.enabled = false
        compare(field.fillColor.toString(), Theme.elevated.toString())
        compare(field.underlineColor.a, 0)
        field.destroy()
    }

    function test_comboBoxRowsRenderTheirModelText() {
        const combo = create("import CommonUi\nComboBox { width: 160; model: ['Alpha', 'Beta'] }")
        compare(combo.count, 2)
        compare(combo.textAt(0), "Alpha")

        combo.popup.open()
        wait(50)
        const row = combo.popup.contentItem.itemAtIndex(0)
        verify(row !== null, "the dropdown did not create its first row")
        compare(row.contentItem.text, "Alpha")
        combo.popup.close()
        combo.destroy()
    }

    function test_textFieldDrawsItsPlaceholder() {
        // T.TextField has no placeholder item of its own; the module draws one.
        const field = create("import CommonUi\nTextField { width: 120; "
                             + "placeholderText: 'Search…' }")
        let placeholder = null
        for (let i = 0; i < field.children.length; ++i) {
            if (field.children[i].text === "Search…")
                placeholder = field.children[i]
        }
        verify(placeholder !== null, "the placeholder item is missing")
        compare(placeholder.text, "Search…")
        compare(placeholder.anchors.leftMargin, Tokens.inputPaddingHorizontal)
        compare(field.placeholderVisible, true)

        field.text = "typed"
        compare(field.placeholderVisible, false)
        compare(placeholder.text, "Search…")
        field.destroy()
    }

    function test_labelTextStyles() {
        const mono = create("import CommonUi\nLabel { text: 'x'; textStyle: 'mono' }")
        compare(mono.font.family, Theme.monoFontFamily)
        compare(mono.font.pixelSize, Theme.xsFontSize)

        const section = create("import CommonUi\nLabel { text: 'x'; textStyle: 'section' }")
        compare(section.color.toString(), Theme.accent.toString())
        compare(section.font.weight, Font.DemiBold)

        mono.destroy()
        section.destroy()
    }

    function test_scoreBadgeBands() {
        // Port of CommonUi::ScoreBadge: the default score stops in
        // common-qt's theme_store.cpp decide the fill, and 9+ uses the one
        // configured ink.
        const low = create("import CommonUi\nScoreBadge { score: 2.4; text: '2.4' }")
        const high = create("import CommonUi\nScoreBadge { score: 8.7; text: '8.7' }")
        const excellent = create("import CommonUi\nScoreBadge { score: 9.6; text: '9.6' }")
        const unrated = create("import CommonUi\nScoreBadge { text: 'IMDB: Loading…' }")

        compare(low.fillColor.toString(), Theme.scoreLow.toString())
        compare(high.fillColor.toString(), Theme.scoreHigh.toString())
        compare(excellent.fillColor.toString(), Theme.scoreExcellent.toString())
        compare(unrated.fillColor.toString(), Theme.elevated.toString())
        verify(low.fillColor.toString() !== high.fillColor.toString())
        compare(excellent.inkColor.toString(), Theme.scoreExcellentInk.toString())

        // A new rating repaints the existing badge.
        low.score = 9.6
        compare(low.fillColor.toString(), excellent.fillColor.toString())

        low.destroy()
        high.destroy()
        excellent.destroy()
        unrated.destroy()
    }

    function test_groupBoxCheckedEnablesContent() {
        // Qt Quick's GroupBox has no checked state; this is the property the
        // module adds on top of it, with QGroupBox's disable-the-content rule.
        const box = create("import QtQuick\nimport CommonUi\n"
                           + "GroupBox { checkable: true; checked: true; width: 200; "
                           + "TextField { width: 100 } }")
        const field = box.contentItem.children[0]
        verify(field !== null && field !== undefined, "group content was not found")
        compare(field.enabled, true)

        box.checked = false
        compare(field.enabled, false)
        box.checked = true
        compare(field.enabled, true)
        box.destroy()
    }

    function test_groupBoxSizesItselfFromContent() {
        // A GroupBox has to report an implicit size or a layout collapses it and
        // stacks the next group on top of its content.
        const box = create("import QtQuick\nimport QtQuick.Layouts\nimport CommonUi\n"
                           + "GroupBox { title: 'Section'; ColumnLayout {"
                           + " Text { text: 'one' } Text { text: 'two' } } }")
        verify(box.implicitWidth > 0, "group width collapsed")
        verify(box.implicitHeight > box.topPadding + box.bottomPadding,
               "group height does not contain its content")
        verify(box.contentItem.width > 0)
        compare(box.contentItem.height,
                box.implicitHeight - box.topPadding - box.bottomPadding)
        box.destroy()
    }

    function test_checkBoxMarksItsStates() {
        const box = create("import CommonUi\nCheckBox { text: 'x'; tristate: true }")
        compare(box.marked, false)
        compare(box.indicator.color.toString(), Theme.surface.toString())

        box.checkState = Qt.PartiallyChecked
        compare(box.marked, true)
        compare(box.indicator.color.toString(), Theme.selection.toString())
        compare(box.indicator.border.color.toString(), Theme.accent.toString())

        box.checkState = Qt.Unchecked
        compare(box.marked, false)

        box.enabled = false
        verify(box.indicator.opacity < 1)
        box.destroy()
    }

    function test_dialMapsValueToPosition() {
        const dial = create("import CommonUi\nDial { from: 0; to: 100; value: 25 }")
        verify(Math.abs(dial.position - 0.25) < 0.001)
        dial.value = 80
        verify(Math.abs(dial.position - 0.8) < 0.001)
        dial.destroy()
    }

    function test_codeEditorNumbersItsLines() {
        const editor = create("import CommonUi\nCodeEditor { width: 320; height: 160; "
                              + "text: 'one\\ntwo\\nthree' }")
        compare(editor.lineCount, 3)
        compare(editor.lineNumbers, "1\n2\n3")
        // The gutter is a real column next to the text; the editor exposes it
        // so a page can hide it or widen it without reaching into internals.
        verify(editor.gutterWidth > 0)
        compare(editor.font.family, Theme.monoFontFamily)
        editor.text = "one"
        compare(editor.lineNumbers, "1")
        editor.destroy()
    }

    function test_codeEditorConnectsNativeSyntaxAndSearch() {
        const editor = create("import CommonUi\nCodeEditor { width: 320; height: 160; "
                              + "syntaxLanguage: 'C++'; text: 'int value = 1;' }")
        compare(editor.activeSyntaxLanguage, "C++")
        verify(editor.nativeHighlighter !== null)
        verify(editor.nativeHighlighter.textDocument !== null)

        editor.nativeHighlighter.searchText = "value"
        compare(editor.nativeHighlighter.searchMatches.length, 1)
        compare(editor.nativeHighlighter.searchMatches[0].start, 4)

        editor.syntaxLanguage = ""
        editor.text = "{\"status\": \"ok\"}"
        tryCompare(editor, "activeSyntaxLanguage", "JSON")
        editor.destroy()
    }

    function test_tableEditsACellAndReportsIt() {
        const table = create("import CommonUi\nTable { width: 400; height: 160; "
                             + "columns: [{ title: 'Title', role: 'title', editable: true }, "
                             + "{ title: 'Status', role: 'status', editable: true, "
                             + "options: ['Running', 'Ended'] }]; "
                             + "rows: [{ title: 'A', status: 'Running' }] }")
        const edited = []
        table.cellEdited.connect((row, role, value) => edited.push([row, role, value]))

        // A read-only column does not open an editor; an editable one does.
        table.beginEdit(0, 0)
        compare(table.editing, true)
        table.commitEdit("Renamed")
        compare(table.editing, false)
        compare(table.rows[0].title, "Renamed")
        compare(edited.length, 1)
        compare(edited[0][1], "title")

        table.beginEdit(0, 1)
        table.commitEdit("Ended")
        compare(table.rows[0].status, "Ended")
        compare(edited.length, 2)

        // Cancelling leaves the value alone.
        table.beginEdit(0, 0)
        table.cancelEdit()
        compare(table.rows[0].title, "Renamed")

        table.destroy()
    }

    function test_tableTextEditorCommitsWhenFocusLeaves() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 480; height: 220; visible: true; "
                            + "Table { objectName: 'editTable'; width: 400; height: 120; "
                            + "columns: [{ title: 'Title', role: 'title', width: 260, editable: true }, "
                            + "{ title: 'Other', role: 'other', width: 140 }]; "
                            + "rows: [{ title: 'A', other: 'unchanged' }] } "
                            + "Button { objectName: 'focusSink'; y: 150; text: 'Outside table' } }")
        const table = findNamedChild(host.contentItem, "editTable")
        const focusSink = findNamedChild(host.contentItem, "focusSink")
        verify(table !== null)
        verify(focusSink !== null)
        const edits = []
        table.cellEdited.connect((row, role, value) => edits.push([row, role, value]))

        table.beginEdit(0, 0)
        wait(0)
        compare(table.editing, true)
        const textEditor = findNamedChild(table, "tableTextEditor")
        verify(textEditor !== null)
        tryVerify(() => textEditor.visible)
        textEditor.text = "Renamed"
        tryVerify(() => textEditor.activeFocus)

        // Moving focus out is the ordinary completion gesture in a table; the
        // user should not have to press Enter to restore the read-only cell.
        focusSink.forceActiveFocus()
        tryVerify(() => focusSink.activeFocus)
        tryVerify(() => !textEditor.activeFocus)
        tryVerify(() => !table.editing)
        compare(table.rows[0].title, "Renamed")
        verify(!textEditor.visible)
        compare(edits.length, 1)
        compare(edits[0][2], "Renamed")

        host.destroy()
    }

    function test_tableTextEditorEscapeCancelsWithoutCommitting() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 480; height: 220; visible: true; "
                            + "Table { objectName: 'editTable'; width: 400; height: 120; "
                            + "columns: [{ title: 'Title', role: 'title', editable: true }]; "
                            + "rows: [{ title: 'Original' }] } }")
        const table = findNamedChild(host.contentItem, "editTable")
        verify(table !== null)
        const edits = []
        table.cellEdited.connect((row, role, value) => edits.push([row, role, value]))

        table.beginEdit(0, 0)
        wait(0)
        const textEditor = findNamedChild(table, "tableTextEditor")
        verify(textEditor !== null)
        tryVerify(() => textEditor.activeFocus)
        textEditor.text = "Uncommitted"
        keyClick(Qt.Key_Escape)

        tryVerify(() => !table.editing)
        verify(!textEditor.visible)
        compare(table.rows[0].title, "Original")
        compare(edits.length, 0)
        host.destroy()
    }

    function test_tableComboEditorCommitsOnSelection() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 480; height: 220; visible: true; "
                            + "Table { objectName: 'editTable'; width: 400; height: 120; "
                            + "columns: [{ title: 'Status', role: 'status', editable: true, "
                            + "options: ['Running', 'Ended'] }]; "
                            + "rows: [{ status: 'Running' }] } "
                            + "Button { objectName: 'focusSink'; y: 150; text: 'Outside table' } }")
        const table = findNamedChild(host.contentItem, "editTable")
        const focusSink = findNamedChild(host.contentItem, "focusSink")
        verify(table !== null)
        verify(focusSink !== null)
        const edits = []
        table.cellEdited.connect((row, role, value) => edits.push([row, role, value]))

        table.beginEdit(0, 0)
        wait(0)
        const comboEditor = findNamedChild(table, "tableComboEditor")
        verify(comboEditor !== null)
        tryVerify(() => comboEditor.visible)
        compare(comboEditor.currentIndex, 0)
        tryVerify(() => comboEditor.activeFocus)

        mouseClick(focusSink)
        tryVerify(() => !table.editing)
        compare(table.rows[0].status, "Running")
        edits.length = 0

        table.beginEdit(0, 0)
        tryVerify(() => comboEditor.visible)
        tryVerify(() => comboEditor.activeFocus)
        comboEditor.popup.open()
        tryVerify(() => comboEditor.popupOpen)
        tryVerify(() => comboEditor.popup.contentItem.itemAtIndex(1) !== null)

        // Selecting an option from the open popup commits the cell and returns
        // the table to its normal text delegate immediately.
        const secondOption = comboEditor.popup.contentItem.itemAtIndex(1)
        mouseClick(secondOption, secondOption.width / 2, secondOption.height / 2)
        tryVerify(() => !table.editing)
        compare(table.rows[0].status, "Ended")
        verify(!comboEditor.visible)
        compare(edits.length, 1)
        compare(edits[0][2], "Ended")

        host.destroy()
    }

    function test_tableComboEditorCommitsWhenPopupClosesAndFocusLeaves() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 480; height: 220; visible: true; "
                            + "Table { objectName: 'editTable'; width: 400; height: 120; "
                            + "columns: [{ title: 'Status', role: 'status', editable: true, "
                            + "options: ['Running', 'Ended'] }]; "
                            + "rows: [{ status: 'Running' }] } "
                            + "Button { objectName: 'focusSink'; y: 150; text: 'Outside table' } }")
        const table = findNamedChild(host.contentItem, "editTable")
        const focusSink = findNamedChild(host.contentItem, "focusSink")
        verify(table !== null)
        verify(focusSink !== null)
        const edits = []
        table.cellEdited.connect((row, role, value) => edits.push([row, role, value]))

        table.beginEdit(0, 0)
        wait(0)
        const comboEditor = findNamedChild(table, "tableComboEditor")
        verify(comboEditor !== null)
        tryVerify(() => comboEditor.activeFocus)
        comboEditor.popup.open()
        tryVerify(() => comboEditor.popupOpen)

        // Change the pending choice, then close the popup without activating a
        // row. Focus leaving the editor commits the displayed choice exactly
        // once and restores the normal cell text delegate.
        comboEditor.currentIndex = 1
        comboEditor.popup.close()
        tryVerify(() => !comboEditor.popupOpen)
        focusSink.forceActiveFocus()
        tryVerify(() => focusSink.activeFocus)
        tryVerify(() => !table.editing)
        compare(table.rows[0].status, "Ended")
        verify(!comboEditor.visible)
        compare(edits.length, 1)
        compare(edits[0][2], "Ended")

        host.destroy()
    }

    function test_tableComboEditorEscapeCancelsEdit() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 480; height: 220; visible: true; "
                            + "Table { objectName: 'editTable'; width: 400; height: 120; "
                            + "columns: [{ title: 'Status', role: 'status', editable: true, "
                            + "options: ['Running', 'Ended'] }]; "
                            + "rows: [{ status: 'Running' }] } }")
        const table = findNamedChild(host.contentItem, "editTable")
        verify(table !== null)
        const edits = []
        table.cellEdited.connect((row, role, value) => edits.push([row, role, value]))

        table.beginEdit(0, 0)
        wait(0)
        const comboEditor = findNamedChild(table, "tableComboEditor")
        verify(comboEditor !== null)
        tryVerify(() => comboEditor.activeFocus)
        comboEditor.currentIndex = 1
        keyClick(Qt.Key_Escape)

        tryVerify(() => !table.editing)
        verify(!comboEditor.visible)
        compare(table.rows[0].status, "Running")
        compare(edits.length, 0)
        host.destroy()
    }

    function test_comboBoxDelegateCommitsOnFocusLossAndEscapeCancels() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 420; height: 120; visible: true; "
                            + "ComboBoxDelegate { objectName: 'comboEditor'; width: 180; "
                            + "options: ['Running', 'Ended'] } "
                            + "Button { objectName: 'focusSink'; x: 220; text: 'Outside editor' } }")
        const editor = findNamedChild(host.contentItem, "comboEditor")
        const focusSink = findNamedChild(host.contentItem, "focusSink")
        verify(editor !== null)
        verify(focusSink !== null)
        const committed = []
        let canceled = 0
        editor.commitRequested.connect(value => committed.push(value))
        editor.cancelRequested.connect(() => ++canceled)

        verify(editor.beginEdit("Running"))
        tryVerify(() => editor.activeFocus)
        editor.currentIndex = 1
        focusSink.forceActiveFocus()
        tryVerify(() => !editor.editing)
        compare(committed.length, 1)
        compare(committed[0], "Ended")

        verify(editor.beginEdit("Ended"))
        tryVerify(() => editor.activeFocus)
        editor.currentIndex = 0
        keyClick(Qt.Key_Escape)
        tryVerify(() => !editor.editing)
        compare(committed.length, 1)
        compare(canceled, 1)
        compare(editor.currentIndex, 1)

        host.destroy()
    }

    function test_tableHoverBandAndSectionDividerMatchWidgetTableOptions() {
        const host = create("import QtQuick\nimport QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 480; height: 220; visible: true; "
                            + "Table { objectName: 'hoverTable'; width: 400; height: 120; "
                            + "hoverRowHighlight: true; dividerAfterRow: 0; "
                            + "columns: [{ title: 'Name', role: 'name' }]; "
                            + "rows: [{ name: 'First' }, { name: 'Second' }] } }")
        const table = findNamedChild(host.contentItem, "hoverTable")
        verify(table !== null)
        tryVerify(() => host.active)

        const hoverBand = findNamedChild(table, "tableRowHoverBand")
        const sectionDivider = findNamedChild(table, "tableSectionDivider")
        verify(hoverBand !== null)
        verify(sectionDivider !== null)
        tryVerify(() => sectionDivider.visible)
        verify(!hoverBand.visible)

        mouseMove(table, 24, table.headerHeight + table.rowHeight / 2)
        tryCompare(table, "hoveredRowIndex", 0)
        tryVerify(() => hoverBand.visible)

        host.destroy()
    }

    function test_tableSortsAndSizesColumns() {
        const table = create("import CommonUi\nTable { width: 400; "
                             + "columns: [{ title: 'ID', role: 'id', width: 60 }, "
                             + "{ title: 'Title', role: 'title' }]; "
                             + "rows: [{ id: 'b', title: 'Beta' }, { id: 'a', title: 'Alpha' }] }")
        compare(table.sortedRows.length, 2)
        // The header strip is font-derived, not the old fixed 28px.
        verify(table.headerHeight < 28)
        compare(table.columnWidth(0), 60)
        // The flexible column takes what the fixed ones leave over.
        compare(table.columnWidth(1), 340)
        compare(table.cellText(table.rows[1], table.columns[1]), "Alpha")

        // A header click sorts by that column, and a second click reverses it.
        table.sortColumn = 1
        compare(table.sortedRows[0].title, "Alpha")
        table.sortOrder = Qt.DescendingOrder
        compare(table.sortedRows[0].title, "Beta")
        table.destroy()
    }

    function test_tableConsumesEntityListModelRolesFiltersAndEdits() {
        const model = create("import CommonUi\nEntityListModel { keyRole: 'id'; "
                             + "searchableRoles: ['title', 'status']; rows: ["
                             + "{ id: 'beta', title: 'Beta Town', status: 'Running' },"
                             + "{ id: 'alpha', title: 'Alpha City', status: 'Ended' },"
                             + "{ id: 'quiet', title: 'Quiet City', status: 'Running' }] }")
        const table = create("import CommonUi\nTable { width: 400; "
                             + "columns: [{ title: 'Title', role: 'title' }, "
                             + "{ title: 'Status', role: 'status', editable: true, "
                             + "options: ['Running', 'Ended'] }] }")
        table.rows = model
        compare(table.rowCount, 3)
        compare(table.sortedRows.length, 3)
        table.sortColumn = 0
        compare(table.sortedRows[0].title, "Alpha City")

        model.searchText = "quiet running"
        compare(table.rowCount, 1)
        compare(table.sortedRows[0].id, "quiet")

        let edited = null
        table.cellEdited.connect((row, role, value) => edited = { row, role, value })
        table.beginEdit(0, 1)
        table.commitEdit("Ended")
        compare(model.rowForKey("quiet").status, "Ended")
        compare(edited.role, "status")
        compare(edited.value, "Ended")
        compare(table.rowCount, 0)

        model.searchText = ""
        compare(table.rowCount, 3)
        verify(model.appendEntity({ id: "new", title: "New Entry", status: "Running" }))
        compare(table.rowCount, 4)
        verify(model.removeByKey("new"))
        compare(table.rowCount, 3)

        table.destroy()
        model.destroy()
    }

    function test_tabButtonUsesThePaneFills() {
        const tab = create("import CommonUi\nTabButton { text: 'One' }")
        // Unselected tabs sit on @surface; the selected one takes @window so it
        // joins the pane below, with the accent ink.
        compare(tab.fillColor.toString(), Theme.surface.toString())
        tab.checked = true
        compare(tab.fillColor.toString(), Theme.window.toString())
        compare(tab.inkColor.toString(), Theme.accent.toString())
        tab.checked = false
        compare(tab.inkColor.toString(), tab.inkColor.toString())
        verify(tab.implicitHeight > Theme.controlHeight, "the tab has no bar height")
        tab.destroy()
    }

    function test_tabBarKeepsTabLabelsAndCurrentItemInSync() {
        const bar = create("import CommonUi\nTabBar { tabs: ['Details', 'Episodes', 'Availability']; currentIndex: 1 }")
        compare(bar.count, 3)
        compare(bar.currentItem.text, "Episodes")
        bar.currentIndex = 2
        compare(bar.currentItem.text, "Availability")
        bar.destroy()
    }

    function test_fontComboBoxListsInstalledFamilies() {
        const families = Qt.fontFamilies()
        verify(families.length > 0, "the test environment reports no font families")

        const picker = create("import CommonUi\nFontComboBox { width: 200 }")
        compare(picker.count, families.length)
        verify(picker.currentIndex >= 0, "the closed font picker has no selected family")
        compare(picker.currentFontFamily, picker.textAt(picker.currentIndex))

        picker.currentIndex = 1
        compare(picker.currentFontFamily, families[1])
        picker.destroy()
    }

    function test_dateTimeEditOpensCalendarAndCommitsSelectedDate() {
        const picker = create("import CommonUi\nDateTimeEdit { width: 240; "
                              + "value: new Date(2025, 10, 19, 15, 41) }")
        compare(picker.displayText, "19 11 2025 15:41")

        picker.openCalendar()
        compare(picker.popupOpen, true)
        compare(picker.displayedMonth, 10)
        picker.moveMonth(1)
        compare(picker.displayedMonth, 11)
        compare(picker.displayedYear, 2025)

        picker.chooseDate(new Date(2025, 11, 8))
        compare(picker.popupOpen, false)
        compare(picker.value.getFullYear(), 2025)
        compare(picker.value.getMonth(), 11)
        compare(picker.value.getDate(), 8)
        compare(picker.value.getHours(), 15)
        compare(picker.value.getMinutes(), 41)
        compare(picker.displayText, "08 12 2025 15:41")
        picker.destroy()
    }

    function test_footerPanelHostsBothGroups() {
        // The C++ FooterPanel hands out leftLayout()/rightLayout(); the QML one
        // is a default alias (left) plus an assigned object (right). The panel
        // has to adopt the right group, or it renders and is never seen.
        const panel = create("import QtQuick\nimport CommonUi\n"
                             + "FooterPanel { width: 400; Label { text: 'Left' } "
                             + "rightContent: Row { Button { text: 'Right' } } }")
        compare(panel.implicitHeight, Theme.controlHeight + 2)
        compare(panel.leftContent.length, 1)
        compare(panel.leftContent[0].text, "Left")
        verify(panel.rightContent !== null, "the right group was not kept")
        compare(panel.rightContent.parent.parent, panel,
                "the right group was never adopted")

        panel.addLeftDivider()
        compare(panel.leftDividerVisible, true)
        panel.destroy()
    }

    function test_toastPostsStacksAndDismisses() {
        // InAppToast::postStacked(): posting creates one stack per window and
        // stacks the toasts bottom-up; dismissing the last one removes the
        // stack so it stops swallowing clicks.
        const host = create("import QtQuick\nItem { width: 400; height: 300 }")
        const first = ToastStack.post(host, "Saved", "Media library refreshed", "success", 0)
        const second = ToastStack.post(host, "Failed", "Connection refused", "error", 0)
        verify(first !== null && second !== null)
        compare(ToastStack.stacks.length, 1, "posting created more than one stack")
        compare(first.parent, second.parent, "toasts did not share one stack")
        compare(first.title, "Saved")
        compare(second.message, "Connection refused")
        verify(first.tint.toString() !== second.tint.toString(),
               "severities share one tint")

        const stack = first.stack
        first.dismiss()
        verify(second.parent === stack.children[0], "the stack went too early")
        second.dismiss()
        compare(ToastStack.stacks.length, 0, "the empty stack was left behind")
        host.destroy()
    }

    function test_toastWidthFollowsContentAndHostBounds() {
        const host = create("import QtQuick\nItem { width: 900; height: 300 }")
        const narrow = ToastStack.post(host, "Saved", "", "success", 0)
        const wide = ToastStack.post(host, "Saved", "A long message that should wrap when the host becomes narrow. ".repeat(5), "success", 0)
        compare(narrow.width, Theme.contractToastMinWidthPx)
        compare(wide.width, Theme.contractToastMaxWidthPx)
        host.width = 200
        compare(narrow.width, host.width - 2 * Theme.contractToastMarginPx)
        compare(wide.width, narrow.width)
        narrow.dismiss()
        wide.dismiss()
        host.destroy()
    }

    function test_searchFieldDebouncesAndQueuesClearImmediately() {
        const field = create("import CommonUi\nSearchField { debounceMs: 25 }")
        const queries = []
        field.searchQueued.connect(query => queries.push(query))

        field.text = "tag:comfort"
        compare(queries.length, 0)
        wait(60)
        compare(queries.length, 1)
        compare(queries[0], "tag:comfort")

        field.text = ""
        field.cleared()
        compare(queries.length, 2)
        compare(queries[1], "")
        compare(field.highlightedPrefixes.length, 0)
        field.text = "x tag:comfort"
        field.grammarPrefixes = ["tag:"]
        compare(field.highlightedText(field.highlightedPrefixes[0]), "tag:")
        field.destroy()
    }

    function test_textFieldClearButtonUsesPointingHandCursor() {
        const field = create("import CommonUi\nTextField { width: 160; text: 'clearable text'; clearButtonEnabled: true }")
        let cleared = 0
        field.cleared.connect(() => ++cleared)
        const clear = findNamedChild(field, "textFieldClearAction")
        verify(clear !== null, "clear action missing")
        const hover = findNamedObject(clear, "textFieldClearHover")
        verify(hover !== null, "clear action has no explicit hover cursor")
        compare(hover.cursorShape, Qt.PointingHandCursor)
        clear.clicked()
        compare(field.text, "")
        compare(cleared, 1)
        field.destroy()
    }

    function test_feedbackAndConfirmButtonsRestoreTheirIdleState() {
        const feedback = create("import CommonUi\nFeedbackButton { text: 'Copy'; variant: 'default' }")
        feedback.showFeedback("Copied!", 0)
        compare(feedback.text, "Copied!")
        compare(feedback.showingFeedback, true)
        feedback.reset()
        compare(feedback.text, "Copy")
        compare(feedback.showingFeedback, false)
        feedback.destroy()

        const confirm = create("import CommonUi\nConfirmButton { text: 'Delete'; variant: 'default'; timeoutMs: 0 }")
        let confirmations = 0
        confirm.confirmed.connect(() => ++confirmations)
        confirm.handleClick()
        compare(confirm.text, confirm.promptText)
        compare(confirm.confirming, true)
        confirm.handleClick()
        compare(confirm.text, "Delete")
        compare(confirm.confirming, false)
        compare(confirmations, 1)
        confirm.destroy()
    }

    function test_filterPillsSupportExclusiveAndMultipleSelection() {
        const pills = create("import CommonUi\nFilterPillBar { items: ["
                            + "{ id: 'all', label: 'All', count: 14 }, 'Shows'] }")
        compare(pills.itemId(pills.items[0], 0), "all")
        pills.choose("all", true)
        compare(pills.selectedId, "all")
        compare(pills.selectedIds.length, 1)
        pills.choose(1, true)
        compare(pills.selectedId, 1)
        pills.exclusive = false
        pills.selectedIds = ["all"]
        pills.choose(1, true)
        compare(pills.selectedIds.length, 2)
        pills.choose("all", false)
        compare(pills.selectedIds, [1])
        pills.destroy()
    }

    function test_splitterClampsBoundariesAndResizesPanes() {
        const splitter = create("import QtQuick\nimport CommonUi\nSplitterView { width: 210; height: 60; "
                               + "Rectangle { color: 'red' } Rectangle { color: 'blue' } }")
        compare(splitter.paneCount, 2)
        splitter.setBoundary(0, 0.7)
        verify(Math.abs(splitter.splitRatio - 0.7) < 0.01)
        verify(splitter.currentRatios()[0] * splitter.availableLength > splitter.availableLength / 2)
        splitter.setBoundary(0, -4)
        verify(splitter.currentRatios()[0] * splitter.availableLength >= splitter.minimumPaneSize)
        splitter.destroy()
    }

    function test_tableColumnVisibilityOrderAndWidthsAreMutable() {
        const table = create("import CommonUi\nTable { width: 420; columns: ["
                            + "{ title: 'ID', role: 'id' }, { title: 'Title', role: 'title' }, "
                            + "{ title: 'Status', role: 'status' }] }")
        table.setColumnVisible(1, false)
        compare(table.hiddenColumns, [1])
        compare(table.visibleColumnIndices, [0, 2])
        table.setColumnOrder([2, 0, 1])
        compare(table.visibleColumnIndices, [2, 0])
        table.setColumnWidth(2, 120)
        compare(table.columnWidth(2), 120)
        table.setColumnVisible(1, true)
        compare(table.visibleColumnIndices, [2, 0, 1])
        table.destroy()
    }

    function test_tagAndPathListsSupportUndoRedo() {
        const tags = create("import CommonUi\nTagChipEditor { tags: ['anime'] }")
        verify(tags.addTag("comfort"))
        compare(tags.tags, ["anime", "comfort"])
        verify(tags.removeTag(0))
        compare(tags.tags, ["comfort"])
        verify(tags.undo())
        compare(tags.tags, ["anime", "comfort"])
        verify(tags.redo())
        compare(tags.tags, ["comfort"])
        tags.destroy()

        const paths = create("import CommonUi\nPathListEditor { paths: ['/one'] }")
        verify(paths.addPath("/two"))
        verify(paths.movePath(1, 0))
        compare(paths.paths, ["/two", "/one"])
        verify(paths.undo())
        compare(paths.paths, ["/one", "/two"])
        verify(paths.redo())
        compare(paths.paths, ["/two", "/one"])
        paths.destroy()
    }

    function test_inlineCompleterCommitsTheBestCandidate() {
        const host = create("import QtQuick\nimport CommonUi\nItem { width: 240; height: 32; "
                            + "TextField { objectName: 'targetField'; text: 'Al' } "
                            + "InlineCompleter { objectName: 'completer'; target: parent.children[0]; "
                            + "prefixCandidates: ['Alpha', 'Al'] } }")
        const completer = findNamedChild(host, "completer")
        const target = findNamedChild(host, "targetField")
        wait(0)
        compare(completer.ghostText, "pha")
        verify(completer.commit())
        compare(target.text, "Alpha")
        target.text = "al"
        wait(0)
        compare(completer.ghostText, "pha")
        verify(completer.commit())
        compare(target.text, "Alpha")
        host.destroy()
    }

    function test_nativeShellValidatesPathsAndColorPickerParsesAlpha() {
        const bridge = create("import QtQml\nimport Watchers.Native 1.0 as NativeBridge\n"
                              + "QtObject { property var shell: NativeBridge.NativeShell }")
        const directory = bridge.shell.validatePath("/tmp", "directory")
        verify(directory.valid)
        verify(directory.isDirectory)
        const file = bridge.shell.validatePath("/etc/hosts", "file")
        verify(file.valid)
        verify(file.isFile)
        bridge.destroy()

        const picker = create("import CommonUi\nColorPickerPopup {}")
        const parsed = picker.parseHex("#11223380")
        verify(parsed !== null)
        compare(rgbHex(parsed), "#112233")
        verify(Math.abs(parsed.a - 128 / 255) < 0.005)
        picker.destroy()
    }
}
