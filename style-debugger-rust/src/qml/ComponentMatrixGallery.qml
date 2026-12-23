pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import CommonUi

// Table-driven QML counterpart of the C++ ComponentMatrixTab. Each entry keeps
// the catalog's id, component class, label and explanation, with a live sample
// from the closest available CommonUi control.
Item {
    id: page

    readonly property url previewImageSource: "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='640' height='480'%3E%3Crect width='640' height='480' fill='%232d3541'/%3E%3Ctext x='320' y='225' text-anchor='middle' fill='%2389b4fa' font-family='sans-serif' font-size='32' font-weight='bold'%3EPreview%3C/text%3E%3Ctext x='320' y='270' text-anchor='middle' fill='%23cdd6f4' font-family='sans-serif' font-size='18'%3EClick or press Esc to close%3C/text%3E%3C/svg%3E"

    readonly property var catalogGroups: [
        {
            title: "Text inputs",
            rows: [
                ["compact-line-edit/empty","CompactLineEdit","CompactLineEdit · empty","Compact row height with a placeholder only."],
                ["compact-line-edit/filled","CompactLineEdit","CompactLineEdit · prefilled","Constructor text and a selection, as after a reload."],
                ["compact-spin-box/ranged","CompactSpinBox","CompactSpinBox · bounded","Integer field with a range and a suffix."],
                ["compact-double-spin-box/precise","CompactDoubleSpinBox","CompactDoubleSpinBox · decimals","Fractional field with two decimals and a unit suffix."],
                ["search-line-edit/plain","SearchLineEdit","SearchLineEdit · plain","Debounced search field with no extras."],
                ["inline-label-edit/display","InlineLabelEdit","InlineLabelEdit · display then edit","Read-only-looking label that turns into a field when clicked."],
                ["form-field/labelled-hint","FormField","FormField · label, control, hint","The shared label + control + help-text stack."],
                ["path-input-row/text","PathInputRow","PathInputRow · text path","Path field with the browse affordance hidden for a plain text value."],
                ["resizable-text-edit/items","ResizableTextEdit","ResizableTextEdit · items","Multi-line editor with a drag grip and two configured path entries."],
                ["resizable-text-edit/fixed-height","ResizableTextEdit","ResizableTextEdit · fixed","Same editor with the grip hidden: the layout owns the height."]
            ]
        },
        {
            title: "Search bars",
            rows: [
                ["search-bar/plain","SearchBar","SearchBar · placeholder only","Bare search input with no grammar, help or history."],
                ["search-bar/grammar","SearchBar","SearchBar · grammar prefixes","Prefix tokens are painted as soft green pills as they are typed."],
                ["search-bar/help","SearchBar","SearchBar · help popover","Trailing question button opens an app-supplied help popover."],
                ["search-bar/history","SearchBar","SearchBar · history completion","Stored queries become completions, shown on request rather than always."],
                ["search-filter-header/options","SearchFilterHeader","SearchFilterHeader · search, filters, count","Toolbar combining the debounced field, option checkboxes and a match count."],
                ["filter-pill-bar/counts","FilterPillBar","FilterPillBar · pills and badges","Filter pills with a checked state and a count badge."],
                ["find-bar/target","FindBar","FindBar · bound to an editor","Small in-editor find bar wired to a text editor."]
            ]
        },
        {
            title: "Buttons and chips",
            rows: [
                ["button-group/segmented","ButtonGroup","ButtonGroup · segmented","Connected buttons sharing one border, one checked."],
                ["small-button/text","SmallButton","SmallButton · text","The shared compact button in its default variant."],
                ["small-button/icon","SmallButton","SmallButton · icon and text","Icon-leading compact button used in toolbars."],
                ["badge-button/pending","BadgeButton","BadgeButton · pending changes","A compact button that marks unapplied changes with a dot."],
                ["confirm-button/two-step","ConfirmButton","ConfirmButton · two-step confirm","Destructive action whose first click arms a confirmation."],
                ["feedback-button/copied","FeedbackButton","FeedbackButton · transient feedback","Button that swaps its label for a short confirmation and resets."],
                ["color-swatch-button/opaque","ColorSwatchButton","ColorSwatchButton","Color swatch that opens the shared picker."],
                ["color-swatch-button/alpha","ColorSwatchButton","ColorSwatchButton · alpha","Same swatch with an alpha value shown in the label."],
                ["color-field/picker","ColorField","ColorField","Inline color field with text entry and a picker button."],
                ["score-badge/values","ScoreBadge","ScoreBadge · rating ramp","The same pill for three scores: the fill and ink follow the value."],
                ["tag-chip-editor/suggestions","TagChipEditor","TagChipEditor · suggestions","Chips picked from a suggestion list."],
                ["tag-chip-editor/custom","TagChipEditor","TagChipEditor · free form","Custom tags typed by the user, no suggestion list."],
                ["tag-chip-editor/read-only","TagChipEditor","TagChipEditor · read only","Chips displayed without add or remove affordances."]
            ]
        },
        {
            title: "Panels and popovers",
            rows: [
                ["footer-panel/groups","FooterPanel","FooterPanel · left and right groups","Compact footer with controls separated into left and right groups."],
                ["inset-panel/status-divider","InsetPanel","InsetPanel · status and action","Compact related controls separated by a themed divider."],
                ["popover-card/body","PopoverCard","PopoverCard","The shared floating card used for popovers."],
                ["hover-popover/content","HoverPopover","HoverPopover","Card that appears next to the widget it describes."],
                ["text-popover/text","TextPopover","TextPopover","Hover card specialised for a paragraph of text."],
                ["search-help-popover/html","SearchHelpPopover","SearchHelpPopover","Rich-text help card opened by the search bar's question button."],
                ["effect-slider-popover/range","EffectSliderPopover","EffectSliderPopover","Signed slider popover used for tempo and pitch."],
                ["empty-state/action","EmptyState","EmptyState · title, message, action","The shared empty view with a primary action."],
                ["undo-toast/title","UndoToast","UndoToast","Slim toast with an Undo action, as posted after a destructive edit."],
                ["error-toast/api-error","ErrorToast","ErrorToast","Failed-request toast; clicking it opens the details dialog."],
                ["persistent-menu/checkable","PersistentMenu","PersistentMenu · stays open","Menu whose checkable entries keep it open while toggling."],
                ["selection-popup/multi","SelectionPopupBox","SelectionPopupBox · multi select","Searchable multi-select popup with an \"All\" clear option."],
                ["tag-popup/tags","TagPopupBox","TagPopupBox","Tag selection popup: selected tags first, then the rest."]
            ]
        },
        {
            title: "Lists, tables and tabs",
            rows: [
                ["table-widget/hover","TableWidget","TableWidget · hover band","Row hover highlight over a table with a stretch column."],
                ["table-widget/divider","TableWidget","TableWidget · section divider","Divider shade after a row groups the table by section."],
                ["lazy-file-tree/root","LazyFileTreeWidget","LazyFileTreeWidget · root","Lazily populated tree over a directory."],
                ["lazy-file-tree/checkable","LazyFileTreeWidget","LazyFileTreeWidget · checkboxes","Checkable rows with deletion enabled, as in a library scan."],
                ["splitter/grip","GripSplitter","GripSplitter · grip handle","Two panes with the shared grip handle between them."],
                ["splitter/persisted","PersistedSplitter","PersistedSplitter · saved sizes","Grip splitter that restores its sizes from the app's state file."],
                ["path-list-editor/rows","PathListEditor","PathListEditor · rows","Editable list of folders with add and remove affordances."],
                ["master-detail/model","MasterDetailView","MasterDetailView","Searchable master list beside a detail pane, sizes pinned."],
                ["tab-widget/close-and-add","TabWidget","TabWidget · close and add","Tabs with inset close buttons and the trailing \"+\"."],
                ["tab-widget/document","TabWidget","TabWidget · document mode","Borderless panes, for a document window rather than a settings page."],
                ["tab-bar/close-buttons","TabBar","TabBar · close buttons","The bare tab bar the tab widget installs."]
            ]
        },
        {
            title: "Cards, media and values",
            rows: [
                ["equalizer-button/pending","EqualizerButton","EqualizerButton · active","Header button that marks non-flat equalizer settings."],
                ["media-card/poster","MediaCard","MediaCard · poster and title","Poster card with a wrapped caption."],
                ["media-header-panel/beside","MediaHeaderPanel","MediaHeaderPanel · poster beside synopsis","Episode header with poster, synopsis and score."],
                ["media-header-panel/above","MediaHeaderPanel","MediaHeaderPanel · poster above","The same header stacked for narrow panes and cards."],
                ["equalizer-panel/default","EqualizerPanel","EqualizerPanel · full deck","Ten bands, preamp and the live tempo/pitch popovers."],
                ["equalizer-panel/minimal","EqualizerPanel","EqualizerPanel · flat-only","Same deck with the live effect popovers and download action hidden."],
                ["waveform-bar/position","WaveformBar","WaveformBar · position and loop","Seek bar with a play head and A/B loop markers, no decoded file."],
                ["meter-bar/determinate","MeterBar","MeterBar · determinate","Bounded bar with a caption."],
                ["meter-bar/indeterminate","MeterBar","MeterBar · indeterminate","Same bar when the total is unknown."],
                ["heatmap-grid/data","HeatmapGridWidget","HeatmapGridWidget","Activity grid with row and column headers."],
                ["file-preview-pane/text","FilePreviewPane","FilePreviewPane · text file","Preview of a text file with the header strip."]
            ]
        },
        {
            title: "Application chrome",
            rows: [
                ["ui-scale-selector/percent","UiScaleSelector","UiScaleSelector · percentage","The shared UI scale stepper."],
                ["ui-settings-dialog/scale","UiSettingsDialog","UiSettingsDialog · scale tab","Settings dialog for the UI scale, built on SettingsDialogBase."]
            ]
        },
        {
            title: "Editors",
            rows: [
                ["code-text-edit/line-numbers","CodeTextEdit","CodeTextEdit · line numbers","Plain-text code editor with the shared line-number gutter."]
            ]
        },
        {
            title: "Dialogs",
            rows: [
                ["error-details-dialog/api-error","ErrorDetailsDialog","ErrorDetailsDialog","Details dialog for a failed request."],
                ["preview-dialog/image","PreviewDialog","PreviewDialog","Image preview shell."],
                ["shortcut-help-dialog/entries","ShortcutHelpDialog","ShortcutHelpDialog","Keyboard shortcut reference."],
                ["settings-dialog-base/fields","SettingsDialogBase","SettingsDialogBase","Settings shell with one tab of shared fields."],
                ["issues-dialog/log","IssuesDialog","IssuesDialog","Batched issue log dialog."]
            ]
        },
        {
            title: "Delegates",
            rows: [
                ["delegate/standard-list-item","StandardListItemDelegate","StandardListItemDelegate · list row","The shared list row painter, with search highlighting."],
                ["delegate/row-selection","RowSelectionDelegate","RowSelectionDelegate · table rows","Selection chrome for table and tree rows."],
                ["delegate/combo-box","ComboBoxDelegate","ComboBoxDelegate · inline column","A column edited through a combo box of fixed options."]
            ]
        }
    ]

    readonly property real catalogContentHeight: catalogColumn.implicitHeight

    readonly property int configurationCount: {
        let count = 0
        for (const group of catalogGroups)
            count += group.rows.length
        return count
    }
    readonly property int componentCount: {
        const classes = ({})
        for (const group of catalogGroups)
            for (const entry of group.rows)
                classes[entry[1]] = true
        return Object.keys(classes).length
    }
    readonly property var rowsUsingGenericPreview: {
        const rows = []
        for (const group of catalogGroups) {
            for (const entry of group.rows) {
                if (previewComponent(entry[1], entry[0]) === genericPreview)
                    rows.push(entry[0])
            }
        }
        return rows
    }

    function previewComponent(componentName, rowId) {
        if (rowId === "compact-spin-box/ranged")
            return integerSpinPreview
        if (rowId === "compact-double-spin-box/precise")
            return decimalSpinPreview
        if (rowId === "inline-label-edit/display")
            return inlineLabelPreview
        if (rowId === "form-field/labelled-hint")
            return formFieldPreview
        if (rowId === "path-input-row/text")
            return pathInputPreview
        if (rowId.indexOf("resizable-text-edit/") === 0)
            return resizableTextPreview
        if (rowId === "search-filter-header/options")
            return searchFilterPreview
        if (rowId === "filter-pill-bar/counts")
            return filterPillPreview
        if (rowId === "find-bar/target")
            return findBarPreview
        if (rowId === "button-group/segmented")
            return segmentedPreview
        if (rowId === "confirm-button/two-step")
            return confirmButtonPreview
        if (rowId === "feedback-button/copied")
            return feedbackButtonPreview
        if (componentName === "ColorSwatchButton")
            return swatchPreview
        if (componentName === "FooterPanel")
            return footerPanelPreview
        if (componentName === "InsetPanel")
            return insetPanelPreview
        if (componentName === "PopoverCard")
            return popoverCardPreview
        if (componentName === "HoverPopover")
            return hoverPopoverPreview
        if (componentName === "TextPopover")
            return textPopoverPreview
        if (componentName === "SearchHelpPopover")
            return searchHelpPopoverPreview
        if (componentName === "EffectSliderPopover")
            return sliderPreview
        if (componentName === "PersistentMenu")
            return menuButtonPreview
        if (componentName === "EmptyState")
            return emptyPreview
        if (componentName === "UndoToast")
            return undoToastPreview
        if (componentName === "ErrorToast")
            return errorToastPreview
        if (componentName === "SelectionPopupBox" || componentName === "TagPopupBox")
            return selectionPopupPreview
        if (componentName === "TableWidget")
            return tablePreview
        if (componentName === "LazyFileTreeWidget")
            return fileTreePreview
        if (componentName === "PathListEditor")
            return pathListPreview
        if (componentName === "MasterDetailView")
            return masterDetailPreview
        if (componentName === "TabWidget")
            return tabPreview
        if (componentName === "TabBar")
            return tabBarPreview
        if (componentName === "MediaHeaderPanel")
            return mediaHeaderPreview
        if (componentName === "EqualizerPanel")
            return equalizerPreview
        if (componentName === "WaveformBar")
            return waveformPreview
        if (componentName === "HeatmapGridWidget")
            return heatmapPreview
        if (componentName === "FilePreviewPane")
            return filePreview
        if (componentName === "UiScaleSelector")
            return scalePreview
        if (componentName === "PreviewDialog")
            return previewDialogPreview
        if (componentName === "UiSettingsDialog")
            return uiSettingsDialogPreview
        if (componentName === "CodeTextEdit")
            return codePreview
        if (componentName === "StandardListItemDelegate" || componentName === "RowSelectionDelegate")
            return listItemPreview
        if (componentName === "ComboBoxDelegate")
            return comboBoxPreview
        if (componentName === "ErrorDetailsDialog" || componentName === "PreviewDialog"
                || componentName === "ShortcutHelpDialog" || componentName === "SettingsDialogBase"
                || componentName === "IssuesDialog" || componentName === "UiSettingsDialog")
            return dialogCardPreview
        if (componentName === "SpinBox" || componentName === "CompactSpinBox")
            return integerSpinPreview
        if (componentName.indexOf("Search") >= 0 || componentName === "FindBar")
            return searchPreview
        if (componentName.indexOf("Tag") >= 0 || componentName === "FilterPillBar")
            return tagPreview
        if (componentName === "ColorField")
            return colorPreview
        if (componentName.indexOf("Button") >= 0 || componentName.indexOf("Dialog") >= 0
                || componentName.indexOf("Popover") >= 0 || componentName.indexOf("Toast") >= 0
                || componentName.indexOf("Popup") >= 0 || componentName.indexOf("Menu") >= 0)
            return buttonPreview
        if (componentName === "ScoreBadge")
            return scorePreview
        if (componentName.indexOf("Meter") >= 0 || componentName.indexOf("Waveform") >= 0
                || componentName.indexOf("Equalizer") >= 0)
            return meterPreview
        if (componentName.indexOf("Table") >= 0 || componentName.indexOf("Delegate") >= 0
                || componentName.indexOf("Tree") >= 0 || componentName.indexOf("MasterDetail") >= 0)
            return tablePreview
        if (componentName.indexOf("Media") >= 0 || componentName.indexOf("Card") >= 0)
            return cardPreview
        if (componentName.indexOf("Splitter") >= 0)
            return splitterPreview
        if (componentName.indexOf("Tab") >= 0)
            return tabPreview
        if (componentName.indexOf("Edit") >= 0 || componentName.indexOf("Field") >= 0
                || componentName.indexOf("Path") >= 0 || componentName.indexOf("Form") >= 0
                || componentName.indexOf("Code") >= 0)
            return fieldPreview
        if (componentName === "EmptyState")
            return emptyPreview
        return genericPreview
    }

    function previewHeight(componentName, rowId) {
        if (rowId.indexOf("compact-line-edit/") === 0 || rowId === "search-line-edit/plain"
                || rowId.indexOf("search-bar/") === 0)
            return 48
        if (rowId === "path-input-row/text")
            return 48
        if (rowId === "table-widget/hover")
            return 180
        if (rowId === "table-widget/divider")
            return 200
        if (rowId.indexOf("lazy-file-tree/") === 0)
            return 180
        if (rowId.indexOf("splitter/") === 0)
            return 80
        if (rowId === "path-list-editor/rows")
            return 130
        if (rowId === "master-detail/model")
            return 240
        if (rowId === "tab-widget/close-and-add")
            return 120
        if (rowId === "tab-widget/document")
            return 100
        if (rowId === "tab-bar/close-buttons")
            return 48
        if (rowId.indexOf("equalizer-panel/") === 0)
            return 220
        if (rowId.indexOf("media-header-panel/") === 0)
            return 220
        if (rowId === "file-preview-pane/text")
            return 180
        if (rowId === "code-text-edit/line-numbers")
            return 190
        if (rowId.indexOf("dialog") >= 0 || rowId === "ui-settings-dialog/scale")
            return 100
        if (rowId === "form-field/labelled-hint")
            return 82
        if (rowId === "resizable-text-edit/items")
            return 160
        if (rowId === "resizable-text-edit/fixed-height")
            return 140
        if (rowId === "search-filter-header/options")
            return 58
        if (rowId === "find-bar/target")
            return 112
        if (componentName.indexOf("Media") >= 0 || componentName.indexOf("Card") >= 0)
            return 150
        if (componentName.indexOf("Table") >= 0 || componentName.indexOf("Delegate") >= 0
                || componentName.indexOf("Tree") >= 0 || componentName.indexOf("MasterDetail") >= 0
                || componentName.indexOf("Tab") >= 0 || componentName.indexOf("Splitter") >= 0)
            return 72
        return 38
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.smallPadding
        spacing: Theme.space6

        Label {
            Layout.fillWidth: true
            text: qsTr("%1 components · %2 configurations · %3 groups")
                  .arg(page.componentCount).arg(page.configurationCount)
                  .arg(page.catalogGroups.length)
            textStyle: "caption"
        }

        QQC.ScrollView {
            id: catalogScroll
            objectName: "componentMatrixCatalogScroll"

            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true
            contentWidth: catalogColumn.implicitWidth
            contentHeight: catalogColumn.implicitHeight

            ScrollBar.vertical: ScrollBar { policy: QQC.ScrollBar.AlwaysOn }

            ColumnLayout {
                id: catalogColumn
                objectName: "componentMatrixCatalogColumn"

                x: 0
                y: 0
                width: catalogScroll.availableWidth
                spacing: Tokens.space10

                Repeater {
                    model: page.catalogGroups

                    delegate: GroupBox {
                        id: groupBox
                        required property var modelData

                        title: modelData.title
                        Layout.fillWidth: true

                        ColumnLayout {
                            anchors.left: parent.left
                            anchors.right: parent.right
                            Layout.fillWidth: true
                            spacing: Theme.space8

                            Repeater {
                                id: entryRepeater
                                model: groupBox.modelData.rows

                                delegate: Item {
                                    id: catalogRow
                                    required property var modelData
                                    required property int index

                                    property var fields: modelData
                                    readonly property string componentName: fields[1]
                                    readonly property int rowContentHeight:
                                        Math.max(descriptionColumn.implicitHeight,
                                                 page.previewHeight(componentName, fields[0]))

                                    Layout.fillWidth: true
                                    implicitHeight: rowContentHeight + Theme.space6

                                    RowLayout {
                                        anchors.fill: parent
                                        spacing: Tokens.space10

                                        ColumnLayout {
                                            id: descriptionColumn

                                            Layout.preferredWidth: 260
                                            Layout.maximumWidth: 260
                                            spacing: Theme.space2

                                            Label {
                                                Layout.fillWidth: true
                                                text: catalogRow.fields[2]
                                                textStyle: "title"
                                                wrapMode: Text.Wrap
                                            }

                                            Label {
                                                Layout.fillWidth: true
                                                text: catalogRow.fields[3]
                                                textStyle: "caption"
                                                wrapMode: Text.Wrap
                                            }
                                        }

                                        Item {
                                            id: previewHost

                                            Layout.fillWidth: true
                                            Layout.fillHeight: true
                                            implicitHeight: page.previewHeight(catalogRow.componentName,
                                                                              catalogRow.fields[0])

                                            Loader {
                                                id: previewLoader

                                                anchors.fill: parent
                                                sourceComponent: page.previewComponent(catalogRow.componentName,
                                                                                      catalogRow.fields[0])
                                            }

                                            Binding {
                                                target: previewLoader.item
                                                property: "catalogRow"
                                                value: catalogRow.fields
                                                when: previewLoader.status === Loader.Ready
                                                      && previewLoader.item !== null
                                                      && previewLoader.item.hasOwnProperty("catalogRow")
                                            }
                                        }
                                    }
                                }
                            }
                        }
                    }
                }

                Item { Layout.fillHeight: true; implicitHeight: Theme.space8 }
            }
        }
    }

    Component {
        id: fieldPreview

        Item {
            id: fieldPreviewRoot
            property var catalogRow: []
            anchors.fill: parent

            TextField {
                readonly property var fields: fieldPreviewRoot.catalogRow
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: implicitHeight
                compact: true
                placeholderText: fields.length > 0 && fields[0].indexOf("compact-line-edit") === 0
                                 ? qsTr("Compact single-line text")
                                 : fields.length > 0 ? fields[1] : qsTr("Text input")
                text: fields.length > 0 && fields[0].indexOf("filled") >= 0
                      ? qsTr("Prefilled value") : ""
            }
        }
    }

    Component {
        id: searchPreview

        Item {
            id: searchPreviewRoot
            property var catalogRow: []
            anchors.fill: parent

            SearchField {
                id: searchPreviewField
                property var catalogRow: searchPreviewRoot.catalogRow
                objectName: catalogRow.length > 0 && catalogRow[0] === "search-bar/grammar"
                            ? "matrixGrammarSearchField" : ""
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: implicitHeight
                compact: true
                placeholderText: {
                    if (catalogRow.length === 0)
                        return qsTr("Search…")
                    const rowId = catalogRow[0]
                    if (rowId === "search-line-edit/plain")
                        return qsTr("Search…")
                    if (rowId === "search-bar/plain")
                        return qsTr("Search everything…")
                    if (rowId === "search-bar/grammar")
                        return qsTr("content:remux tag:4k")
                    if (rowId === "search-bar/help")
                        return qsTr("Search with help")
                    if (rowId === "search-bar/history")
                        return qsTr("Search recent…")
                    return qsTr("Search…")
                }
                grammarPrefixes: catalogRow.length > 0 && catalogRow[0] === "search-bar/grammar"
                                 ? ["content:", "tag:", "year:"] : []
                text: catalogRow.length > 0 && catalogRow[0] === "search-bar/grammar"
                      ? "content:remux " : ""
                syntaxHelpEnabled: catalogRow.length > 0 && catalogRow[0] === "search-bar/help"

                HistoryCompleter {
                    target: searchPreviewField
                    entries: ["remux", "tag:4k", "year:1965"]
                    enabled: searchPreviewField.catalogRow.length > 0
                             && searchPreviewField.catalogRow[0] === "search-bar/history"
                }
            }
        }
    }

    Component {
        id: integerSpinPreview

        Item {
            anchors.fill: parent

            SpinBox {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: implicitHeight
                from: 0
                to: 240
                value: 42
                suffix: " min"
            }
        }
    }

    Component {
        id: decimalSpinPreview

        Item {
            anchors.fill: parent

            SpinBox {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: implicitHeight
                from: 0
                to: 2
                decimals: 2
                stepSize: 0.05
                value: 1.25
                suffix: "×"
                Component.onCompleted: Qt.callLater(function() { value = 1.25 })
            }
        }
    }

    Component {
        id: inlineLabelPreview

        Item {
            anchors.fill: parent

            InlineLabelEdit {
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                width: Math.min(parent.width, 260)
                height: implicitHeight
                text: qsTr("Double-click to rename")
            }
        }
    }

    Component {
        id: formFieldPreview

        Item {
            anchors.fill: parent

            FormField {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: implicitHeight
                label: qsTr("Display name")
                hint: qsTr("Shown in notifications and the window title.")
                TextField {
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: implicitHeight
                }
            }
        }
    }

    Component {
        id: pathInputPreview

        Item {
            anchors.fill: parent

            PathInputRow {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: implicitHeight
                path: "/srv/library"
                placeholderText: "/absolute/path"
                compact: true
                validationEnabled: false
            }
        }
    }

    Component {
        id: resizableTextPreview

        ColumnLayout {
            id: resizablePreview
            property var catalogRow: []
            anchors.fill: parent
            spacing: Theme.space2

            Label {
                Layout.fillWidth: true
                text: resizablePreview.catalogRow[0] === "resizable-text-edit/items"
                      ? qsTr("Paths") : qsTr("Notes")
                textStyle: "title"
            }

            Label {
                Layout.fillWidth: true
                visible: resizablePreview.catalogRow[0] === "resizable-text-edit/items"
                         || resizablePreview.catalogRow[0] === "resizable-text-edit/fixed-height"
                text: resizablePreview.catalogRow[0] === "resizable-text-edit/items"
                      ? qsTr("One path per line") : qsTr("No grip, layout-controlled height")
                textStyle: "caption"
                font.italic: true
            }

            ResizableTextArea {
                Layout.fillWidth: true
                Layout.fillHeight: true
                preferredHeight: 100
                resizeEnabled: resizablePreview.catalogRow[0] === "resizable-text-edit/items"
                text: resizablePreview.catalogRow[0] === "resizable-text-edit/items"
                      ? "~/Videos\n~/Downloads" : ""
                placeholderText: resizablePreview.catalogRow[0] === "resizable-text-edit/fixed-height"
                                 ? qsTr("No grip, layout-controlled height") : ""
            }
        }
    }

    Component {
        id: searchFilterPreview

        Item {
            anchors.fill: parent

            SearchFilterHeader {
                objectName: "matrixSearchFilterHeader"
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.verticalCenter: parent.verticalCenter
                height: implicitHeight
                searchPlaceholder: qsTr("Filter records…")
                filterOptions: [
                    { text: qsTr("Watched"), checked: false, tooltip: qsTr("Only records marked as watched") },
                    { text: qsTr("Missing"), checked: false, tooltip: "" }
                ]
                statusText: qsTr("128 matches")
            }
        }
    }

    Component {
        id: filterPillPreview

        FilterPillBar {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width
            height: implicitHeight
            exclusive: true
            selectedId: 0
            items: [
                { id: 0, label: qsTr("All") },
                { id: 1, label: qsTr("Missing"), count: 12 },
                { id: 2, label: qsTr("Watched") }
            ]
        }
    }

    Component {
        id: findBarPreview

        Item {
            property var catalogRow: []
            anchors.fill: parent

            CodeEditor {
                id: previewEditor
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: parent.top
                height: 72
                lineNumbersVisible: false
                text: "Find me\nand me"
            }

            FindBar {
                id: previewFindBar
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.top: previewEditor.bottom
                targetEditor: previewEditor
                height: implicitHeight
                Component.onCompleted: startSearch()
            }
        }
    }

    Component {
        id: segmentedPreview

        SegmentedButtonGroup {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            checkedIndex: 1
            Button { text: qsTr("Day"); compact: true }
            Button { text: qsTr("Week"); compact: true }
            Button { text: qsTr("Month"); compact: true }
        }
    }

    Component {
        id: buttonPreview

        Button {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            compact: true
            text: {
                if (catalogRow.length === 0)
                    return qsTr("Action")
                const rowId = catalogRow[0]
                if (rowId === "small-button/text") return qsTr("Small")
                if (rowId === "small-button/icon") return qsTr("Open")
                if (rowId === "badge-button/pending") return qsTr("Changes")
                if (rowId === "equalizer-button/pending") return qsTr("Equalizer")
                if (rowId === "persistent-menu/checkable") return qsTr("View")
                return qsTr("Action")
            }
            icon.name: catalogRow.length > 0 && catalogRow[0] === "small-button/icon"
                       ? "document-open" : ""
            changesPending: catalogRow.length > 0
                            && (catalogRow[0] === "badge-button/pending"
                                || catalogRow[0] === "equalizer-button/pending")
        }
    }

    Component {
        id: confirmButtonPreview

        ConfirmButton {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            compact: true
            text: qsTr("Delete")
            promptText: qsTr("Really delete?")
            variant: "default"
        }
    }

    Component {
        id: feedbackButtonPreview

        FeedbackButton {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            compact: true
            text: qsTr("Copy")
            feedbackText: qsTr("Copied!")
        }
    }

    Component {
        id: tagPreview

        TagChipEditor {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: parent.width
            height: implicitHeight
            editable: catalogRow.length === 0 || catalogRow[0].indexOf("read-only") < 0
            tags: catalogRow.length > 0 && catalogRow[0].indexOf("read-only") >= 0
                  ? [qsTr("LOCKED"), qsTr("STATIC")]
                  : catalogRow.length > 0 && catalogRow[0].indexOf("custom") >= 0
                    ? [qsTr("dynamic-tag")] : [qsTr("CORE"), qsTr("UI")]
            suggestions: [qsTr("CORE"), qsTr("UI"), qsTr("DESKTOP")]
        }
    }

    Component {
        id: swatchPreview

        ColorSwatchButton {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: catalogRow.length > 0 && catalogRow[0] === "color-swatch-button/alpha"
                  ? qsTr("Overlay") : qsTr("Accent")
            colorValue: catalogRow.length > 0 && catalogRow[0] === "color-swatch-button/alpha"
                        ? "#a0202020" : "#6a9ed8"
            showValue: catalogRow.length > 0 && catalogRow[0] === "color-swatch-button/alpha"
        }
    }

    Component {
        id: colorPreview

        ColorField {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(parent.width, 240)
            value: "#d89e6a"
            alphaEnabled: true
        }
    }

    Component {
        id: scorePreview

        Row {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            spacing: Theme.space6
            ScoreBadge { score: 2; text: "2.0" }
            ScoreBadge { score: 6.5; text: "6.5" }
            ScoreBadge { score: 9.5; text: "9.5" }
        }
    }

    Component {
        id: footerPanelPreview

        FooterPanel {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: implicitHeight
            leftDividerVisible: true
            Label { text: qsTr("3 peers"); anchors.verticalCenter: parent.verticalCenter }
            Label { text: qsTr("Connected"); anchors.verticalCenter: parent.verticalCenter }
            rightContent: Row {
                anchors.verticalCenter: parent.verticalCenter
                Label { text: qsTr("Updated just now") }
            }
        }
    }

    Component {
        id: insetPanelPreview

        InsetPanel {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            Label { text: qsTr("3 peers") }
            Rectangle {
                Layout.minimumWidth: 1
                Layout.maximumWidth: 1
                Layout.fillHeight: true
                color: Theme.borderSubtle
            }
            Button { text: qsTr("Connect"); compact: true; variant: "flat" }
        }
    }

    Component {
        id: popoverCardPreview

        Item {
            id: popoverCardPreviewHost
            property var catalogRow: []
            readonly property alias popup: cardPopup
            anchors.fill: parent

            Button {
                id: cardTrigger
                objectName: "matrixPopoverCardTrigger"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Show popover card")
                compact: true
                onClicked: cardPopup.showBelow(cardTrigger)
            }

            PopoverCard {
                id: cardPopup
                width: 280
                height: 72
                Label {
                    width: 260
                    height: 52
                    text: qsTr("PopoverCard owns this themed popup surface.")
                    textStyle: "caption"
                    wrapMode: Text.Wrap
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
    }

    Component {
        id: hoverPopoverPreview

        Item {
            id: hoverPopoverPreviewHost
            property var catalogRow: []
            readonly property alias popup: hoverPopup
            anchors.fill: parent

            Button {
                id: hoverTrigger
                objectName: "matrixHoverPopoverTrigger"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Show hover details")
                compact: true
                onClicked: {
                    const point = hoverTrigger.mapToItem(null, hoverTrigger.width, hoverTrigger.height)
                    hoverPopup.showAt(point.x, point.y)
                }
            }

            HoverPopover {
                id: hoverPopup
                width: 260
                height: 72
                autoHideMs: 2000
                Label {
                    width: 220
                    text: qsTr("More information appears next to the item.")
                    textStyle: "caption"
                    wrapMode: Text.Wrap
                }
            }
        }
    }

    Component {
        id: textPopoverPreview

        Item {
            id: textPopoverPreviewHost
            property var catalogRow: []
            readonly property alias popup: textPopup
            anchors.fill: parent

            Button {
                id: textTrigger
                objectName: "matrixTextPopoverTrigger"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Show text popover")
                compact: true
                onClicked: {
                    const point = textTrigger.mapToItem(null, textTrigger.width, textTrigger.height)
                    textPopup.showText(qsTr("TextPopover displays longer notes in a scrollable card."),
                                      point.x, point.y)
                }
            }

            TextPopover {
                id: textPopup
                autoHideMs: 2000
            }
        }
    }

    Component {
        id: searchHelpPopoverPreview

        Item {
            id: searchHelpPreviewHost
            property var catalogRow: []
            readonly property alias popup: helpPopup
            anchors.fill: parent

            Button {
                id: helpTrigger
                objectName: "matrixSearchHelpPopoverTrigger"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Search syntax help")
                compact: true
                onClicked: helpPopup.showBelow(helpTrigger)
            }

            SearchHelpPopover {
                id: helpPopup
                preferredWidth: 420
                preferredHeight: 240
                html: "<h3>Search syntax</h3><p><b>content:</b> text</p><p><b>tag:</b> label</p>"
            }
        }
    }

    Component {
        id: sliderPreview

        Item {
            id: sliderPreviewHost
            property var catalogRow: []
            readonly property alias popup: effectPopup
            anchors.fill: parent

            Button {
                id: effectTrigger
                objectName: "matrixEffectSliderPopoverTrigger"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Tempo · 6%")
                compact: true
                onClicked: {
                    const point = effectTrigger.mapToItem(null, effectTrigger.width, effectTrigger.height)
                    effectPopup.showAt(point.x, point.y)
                }
            }

            EffectSliderPopover {
                id: effectPopup
                minimum: -20
                maximum: 20
                signedValue: true
                value: 6
            }
        }
    }

    Component {
        id: menuButtonPreview

        Button {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: qsTr("View")
            compact: true
            variant: "flat"
            icon.name: "view-list-details"
            onClicked: checkableMenu.open()

            PersistentMenu {
                id: checkableMenu
                Component.onCompleted: {
                    addCheckableAction(qsTr("Show hidden"), true)
                    addCheckableAction(qsTr("Group by folder"), false)
                }
            }
        }
    }

    Component {
        id: undoToastPreview

        UndoToast {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: implicitHeight
            timeoutMs: 0
            title: qsTr("3 files removed")
        }
    }

    Component {
        id: selectionPopupPreview

        SelectionPanel {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(parent.width, 320)
            height: 142
            title: qsTr("Pick:")
            searchPlaceholder: qsTr("Filter…")
            items: ["Alpha", "Beta", "Gamma"]
            selectedItems: ["Beta"]
            showClearOption: true
        }
    }

    Component {
        id: errorToastPreview

        ErrorToast {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(parent.width, 340)
            height: implicitHeight
            timeoutMs: 0
            error: ({ httpStatus: 502, endpoint: "/api/v1/library",
                      method: "GET", errorCode: "bad_gateway",
                      message: qsTr("The server did not answer in time.") })
        }
    }

    Component {
        id: fileTreePreview

        FileTree {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 180
            rootPaths: ["/sample-library"]
            checkboxesEnabled: catalogRow.length > 0
                               && catalogRow[0] === "lazy-file-tree/checkable"
            deleteEnabled: checkboxesEnabled
            expandedKeys: ({ "/sample-library": true })
            directoryProvider: function(path) {
                if (path !== "/sample-library")
                    return []
                return [
                    { name: "episode-01.mkv", path: "/sample-library/episode-01.mkv", isFile: true },
                    { name: "episode-02.mkv", path: "/sample-library/episode-02.mkv", isFile: true },
                    { name: "notes.txt", path: "/sample-library/notes.txt", isFile: true }
                ]
            }
        }
    }

    Component {
        id: pathListPreview

        PathListEditor {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: implicitHeight
            paths: ["/usr/share", "/tmp"]
            maximumListHeight: 72
        }
    }

    Component {
        id: masterDetailPreview

        MasterDetailView {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 240
            searchPlaceholder: qsTr("Search…")
            statusFormat: ""
            model: [
                { title: "Record 1", subtitle: "Library item" },
                { title: "Record 2", subtitle: "Library item" },
                { title: "Record 3", subtitle: "Library item" }
            ]
            Label { anchors.centerIn: parent; text: qsTr("Detail pane") }
        }
    }

    Component {
        id: tabBarPreview

        TabBar {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            tabs: [qsTr("One"), qsTr("Two")]
            closable: true
        }
    }

    Component {
        id: mediaHeaderPreview

        MediaHeaderPanel {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(parent.width, 500)
            height: 210
            orientation: catalogRow.length > 0 && catalogRow[0] === "media-header-panel/above"
                         ? "vertical" : "horizontal"
            posterHeight: catalogRow.length > 0 && catalogRow[0] === "media-header-panel/above"
                          ? 96 : 180
            posterFixedWidth: catalogRow.length > 0 && catalogRow[0] === "media-header-panel/above"
                              ? 96 : 0
            scorePercent: 90
            synopsis: catalogRow.length > 0 && catalogRow[0] === "media-header-panel/above"
                      ? qsTr("Stacked layout for a narrow pane.")
                      : qsTr("A long synopsis that wraps beside the poster.")
        }
    }

    Component {
        id: equalizerPreview

        EqualizerPanel {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 220
            gains: [0, 3, 5, 2, 0, -2, 1, 4, 2, 0]
            showTempo: catalogRow.length === 0 || catalogRow[0] === "equalizer-panel/default"
            showPitch: showTempo
            showDownload: showTempo
        }
    }

    Component {
        id: waveformPreview

        WaveformBar {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: implicitHeight
            durationMs: 180000
            positionMs: 70000
            loopAMs: 35000
            loopBMs: 120000
            peaks: [0.2, 0.6, 0.4, 0.9, 0.3, 0.8, 0.5, 0.7, 0.25, 0.55]
            rmsValues: [0.15, 0.3, 0.25, 0.45, 0.2, 0.4, 0.28, 0.35, 0.18, 0.3]
        }
    }

    Component {
        id: heatmapPreview

        HeatmapGrid {
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            rowHeaders: ["Mon", "Tue", "Wed"]
            columnHeaders: ["AM", "Noon", "PM", "Night"]
            cellWidth: 48
            cellHeight: 24
            markedRow: 1
            markedColumn: 2
            cells: [
                { row: 0, col: 0, value: 0.2 }, { row: 0, col: 1, value: 0.4 },
                { row: 0, col: 2, value: 0.7 }, { row: 0, col: 3, value: 0.3 },
                { row: 1, col: 0, value: 0.6 }, { row: 1, col: 1, value: 0.5 },
                { row: 1, col: 2, value: 0.9 }, { row: 1, col: 3, value: 0.4 },
                { row: 2, col: 0, value: 0.3 }, { row: 2, col: 1, value: 0.7 },
                { row: 2, col: 2, value: 0.4 }, { row: 2, col: 3, value: 0.8 }
            ]
        }
    }

    Component {
        id: filePreview

        FilePreviewPane {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 180
            mode: "text"
            title: qsTr("notes.txt")
            text: "Sample preview text\nSecond line"
            currentFilePath: "/tmp/notes.txt"
            nativeProvidersEnabled: false
        }
    }

    Component {
        id: scalePreview

        UiScaleSelector {
            objectName: "matrixUiScaleSelector"
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: 140
            percent: 100
        }
    }

    Component {
        id: codePreview

        CodeEditor {
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 190
            syntaxLanguage: "C++"
            text: "void open() {\n    ready = true;\n}"
        }
    }

    Component {
        id: listItemPreview

        ListItem {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            title: catalogRow.length > 0 && catalogRow[0] === "delegate/row-selection"
                   ? qsTr("Selected row") : qsTr("Record title")
            subtitle: catalogRow.length > 0 && catalogRow[0] === "delegate/row-selection"
                      ? qsTr("Selection chrome") : qsTr("Description with matching text")
            tag: "READY"
            selected: catalogRow.length > 0 && catalogRow[0] === "delegate/row-selection"
        }
    }

    Component {
        id: comboBoxPreview

        ComboBoxDelegate {
            id: comboBoxDelegatePreview
            objectName: "matrixComboBoxDelegate"
            property string committedValue: ""
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: 220
            options: [qsTr("Low"), qsTr("Normal"), qsTr("High")]
            onCommitRequested: value => committedValue = value
            Component.onCompleted: beginEdit(qsTr("Normal"))
        }
    }

    Component {
        id: previewDialogPreview

        Item {
            id: previewDialogPreviewHost
            property var catalogRow: []
            readonly property alias preview: previewDialog
            anchors.fill: parent

            Button {
                id: previewTrigger
                objectName: "matrixPreviewDialogTrigger"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Open image preview")
                compact: true
                onClicked: previewDialog.showPreview(page.previewImageSource)
            }

            PreviewDialog {
                id: previewDialog
                imageSource: page.previewImageSource
            }
        }
    }

    Component {
        id: uiSettingsDialogPreview

        Item {
            id: uiSettingsPreviewHost
            property var catalogRow: []
            readonly property alias dialogObject: settingsDialog
            anchors.fill: parent

            Button {
                id: settingsTrigger
                objectName: "matrixUiSettingsDialogTrigger"
                anchors.left: parent.left
                anchors.verticalCenter: parent.verticalCenter
                text: qsTr("Interface settings")
                compact: true
                onClicked: settingsDialog.open()
            }

            UiSettingsDialog {
                id: settingsDialog
                objectName: "matrixUiSettingsDialog"
                appName: "style-debugger-rust-preview"
                dialogTitle: qsTr("Interface")
                loadPercentProvider: function() { return 100 }
                savePercentProvider: function() { return true }
            }
        }
    }

    Component {
        id: dialogCardPreview

        Card {
            id: dialogPreviewCard
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 84
            Label {
                anchors.fill: parent
                anchors.margins: Theme.space8
                text: dialogPreviewCard.catalogRow.length > 0
                      ? dialogPreviewCard.catalogRow[1] : qsTr("Dialog component")
                textStyle: "section"
                wrapMode: Text.Wrap
                verticalAlignment: Text.AlignVCenter
            }
        }
    }

    Component {
        id: meterPreview

        MeterBar {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            caption: "68%"
            value: 0.68
        }
    }

    Component {
        id: tablePreview

        Table {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: catalogRow.length > 0 && catalogRow[0] === "table-widget/divider" ? 200 : 180
            rowHeight: 34
            hoverRowHighlight: catalogRow.length > 0 && catalogRow[0] === "table-widget/hover"
            dividerAfterRow: catalogRow.length > 0 && catalogRow[0] === "table-widget/divider" ? 2 : -1
            columns: catalogRow.length > 0 && catalogRow[0] === "table-widget/divider"
                     ? [{ title: qsTr("Name"), role: "name" },
                        { title: qsTr("Status"), role: "status" }]
                     : [{ title: qsTr("Name"), role: "name" },
                        { title: qsTr("Kind"), role: "kind" },
                        { title: qsTr("Size"), role: "size" }]
            rows: catalogRow.length > 0 && catalogRow[0] === "table-widget/divider"
                  ? [{ name: qsTr("Item 1"), status: qsTr("Ready") },
                     { name: qsTr("Item 2"), status: qsTr("Ready") },
                     { name: qsTr("Item 3"), status: qsTr("Ready") },
                     { name: qsTr("Item 4"), status: qsTr("Ready") },
                     { name: qsTr("Item 5"), status: qsTr("Ready") },
                     { name: qsTr("Item 6"), status: qsTr("Ready") }]
                  : [{ name: qsTr("Row 1"), kind: "video", size: "1.2 GiB" },
                     { name: qsTr("Row 2"), kind: "video", size: "1.2 GiB" },
                     { name: qsTr("Row 3"), kind: "video", size: "1.2 GiB" },
                     { name: qsTr("Row 4"), kind: "video", size: "1.2 GiB" }]
        }
    }

    Component {
        id: cardPreview

        MediaCard {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            width: Math.min(parent.width, 300)
            height: 150
            score: 9.0
            scoreText: "9.0"
            title: qsTr("Sample title")
            metadata: qsTr("Example media item")
        }
    }

    Component {
        id: splitterPreview

        SplitterView {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 64
            splitRatio: 0.5
            Rectangle { color: Theme.surface }
            Rectangle { color: Theme.elevated }
        }
    }

    Component {
        id: tabPreview

        TabPane {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.right: parent.right
            anchors.verticalCenter: parent.verticalCenter
            height: 72
            tabs: [qsTr("One"), qsTr("Two")]
            Label { text: qsTr("Tab content"); Layout.alignment: Qt.AlignCenter }
        }
    }

    Component {
        id: emptyPreview

        EmptyState {
            property var catalogRow: []
            anchors.fill: parent
            title: qsTr("Nothing here yet")
            message: qsTr("Add a folder to start indexing.")
            actionText: qsTr("Add folder")
        }
    }

    Component {
        id: genericPreview

        Label {
            property var catalogRow: []
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: catalogRow.length > 0 ? catalogRow[1] : qsTr("Component preview")
            textStyle: "caption"
            elide: Text.ElideRight
        }
    }
}

