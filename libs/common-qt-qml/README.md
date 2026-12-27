# CommonQt QML (`CommonUi`)

The Qt Quick face of the shared style. The CommonUi QML module and the CommonQt
`QProxyStyle` use generated theme roles and component color contracts from
`libs/design-tokens`. They keep separate painting code for their toolkits and
read the same palette, control states, metrics, and live `theme.json`
overrides. Change the source tokens and contracts, then run
`make generate-tokens`; do not maintain a second color map in `Theme.qml`.
Run `make` commands in this README from the repository root.

The native QML project remains configurable on its own. CommonUI SDK packaging
enables it from the CommonQt project so its helpers reuse the same CMake targets
and do not compile a second copy of the CommonQt libraries.

Most controls and controllers are ordinary `.qml` files. A few backends that
need D-Bus, filesystem traversal, network decoding, or video frame extraction
live in the compiled `Watchers.Native` Qt plugin. `CommonUi` wrappers present
those types to QML, so both a Plasma widget and a `qtbridge` application can use
them when the plugin is installed and its import path is configured. This is
native C++ behind a QML API; Rust applications can also register separate Rust
objects with `qtbridge` when application-specific behavior belongs there.

## Matching the painted style

Each control is a port of a painter in `libs/common-qt/src/ui/style/`, not
an independent design: `drawButtonPanel` for buttons, `drawEditorPanel` for the
line edits, combo boxes and spin boxes, `drawIndicator` for the check boxes,
and the `CC_*` complex controls for the sliders and spin boxes. Two rules that
trip people up when reading the QML:

- **Fields have no outline.** A text field, combo box or spin box is a
  borderless rounded fill — `@input-idle-surface` at rest, `@input-hover-surface`
  under the pointer, `@input-surface` with focus — plus an underline. The
  underline is *not* a straight bar: `drawEditorUnderline()` strokes a single
  arc whose ends curve up 2.5px (the style caps the radius there whatever the
  control's 5px corner is) and the fill sits behind it, so the field reads as a
  shallow well. It is 1px `@border` at rest, 2px `@accent` under focus, 2px
  `@danger-hover` when invalid. `EditorUnderline.qml` is that painter; other
  controls should use it rather than drawing a `Rectangle`. It clips to the
  underline's 2.5px radius like `drawEditorUnderline()`, not to the fill's
  larger corner radius, so the rule reaches the bottom corners instead of
  leaving dark wedges outside the arcs. The combo field sits
  on `@combo-popup-surface` instead. An invalid field is tinted with `@danger`
  at 18%; a disabled one sits on `@elevated` with no underline.
- **Buttons are clean, flat fills.** A button is its variant fill with no
  outline, inset shadow or raised light/dark edge bands, the 5px theme radius
  (4 when compact) and 12px side padding (8 when compact). A checked button
  takes `@selection`, hovering it `@selection-toggled-hover`, and hover on an
  unchecked one mixes toward `@selection-hover` (or `@focused` when compact).
  Pressing darkens the fill; keyboard focus adds the 2px accent ring.

`TextField.validation` mirrors the two text styles the galleries use: `valid`
is the success ink (`setTextStyle(edit, SuccessText)`), `error` is
`setValidationError()`. Neither adds a green or red outline.

One control is deliberately *not* pixel-matched. The C++ galleries' progress
bars are painted by Qt's Fusion fallback, which the style does not override:
the reference snapshot shows a 1px white frame (the palette's `Light` role) and
a segmented chunk. `ProgressBar` here paints the theme's `@accent` bar instead
of reproducing an artifact of an unthemed control. If the widget look should
win, that is a style change in `common-qt` first, not a QML-only one.

Control heights come from the theme font's line height plus the stylesheet's
8px + 2px; the dense step (`compact`) is `@control-height`, 24px.

## What is in the module

`CommonUi/` is the module directory (import path parent: this directory).

| Type | C++ counterpart / role |
|---|---|
| `Theme` (singleton) | `Palette`, `ColorRole`, `Spacing`, the `@token` scale, and live `theme.json` overrides |
| `ColorUtils`, `ImageUtils`, `ModelUtils` | colour parsing/contrast, image crop and fit geometry, and query/selection helpers for QML row arrays |
The header-by-header mapping, including the C++-only headers and why, is in
`docs/common-qt-qml-parity-matrix.md` at the repository root. From the
repository root, regenerate it with
`make -C libs/common-qt-qml generate-parity-matrix` and verify it with
`make -C libs/common-qt-qml check-parity-matrix`.

| `DateUtils`, `PathUtils`, `TagNames`, `TextUtils`, `TreeUtils` | date formatting, path expansion, tag normalization, text algorithms, ASCII trees and ignore-pattern helpers |
| `Label` | `TextStyles` (`body`, `muted`, `caption`, `section`, `title`, `mono`) |
| `Button` | `QPushButton` variants, `SmallButton` (`compact`), `setSegmentPosition()` |
| `CommandLinkButton` | `QCommandLinkButton`: accessible, keyboard-activatable title and description action |
| `CheckBox`, `RadioButton` | `QCheckBox` (including tristate), `QRadioButton` |
| `TextField`, `TextArea` | `QLineEdit`, `QPlainTextEdit`; `validation` is `setValidationError()` |
| `ComboBox` | `QComboBox` |
| `FontComboBox` | `QFontComboBox` |
| `SpinBox` | `QSpinBox` and `QDoubleSpinBox`; real values, decimal precision, locale formatting, bounds and stepping |
| `Slider`, `Dial`, `ProgressBar` | `QSlider`, `QDial`, `QProgressBar` |
| `SeekBar` | `QSlider` bound to a playback position: a drag previews the seek, release commits it, and keyboard/wheel steps commit at once |
| `WaveformBar` | Seekable waveform with optional external position ownership, so a caller can keep its position binding while handling seek requests |
| `GroupBox` | `QGroupBox`, including `checkable`/`checked` |
| `KeySequenceEdit` | `QKeySequenceEdit`: captures up to four key chords, commits after an idle timeout, and supports Escape cancellation and Backspace clear |
| `LcdNumber` | `QLCDNumber`: seven-segment decimal/hex/octal/binary display, decimal points, clipping and overflow notification |
| `UiScaleSelector` | `UiScaleSelector`: one-percent stepper from 75% to 300%, with injected read/write callbacks for app scale policy |
| `Panel`, `Card`, `Header` | the shared surfaces and section headers |
| `CircularAvatar` | profile image with an antialiased circular clip and optional border |
| `Badge`, `ScoreBadge` | the status pills and `ScoreBadge`'s rating bands |
| `MeterBar` | `MeterBar` |
| `ScrollBar`, `ToolTip` | the shared scrollbar and tooltip looks |
| `TabBar`, `TabButton`, `TabPane` | `TabBar`/`TabWidget`. `TabButton` draws the `pane` skin (`drawPaneTabShape`) and the plain `document` skin; `TabBar` keeps tabs at their size hint, with `variant`, `closable` and `tabs`; `TabPane` frames the page and opens its top edge under the selected tab |
| `ClientWindowChrome` | `client_window_chrome.cpp`: the frameless client frame, titlebar icon/title and edge-to-edge min/max/close cells; its border strips call `startSystemResize()`, and the titlebar calls `startSystemMove()` |
| `CodeEditor` | `CodeTextEdit`: monospace text area with a line-number gutter and shared `KSyntaxHighlighting`; `syntaxLanguage` pins a language, empty auto-detects, and `filePath` selects by filename before content detection |
| `CodeViewDialog` | formatted, read-only and copyable text or JSON with the shared syntax highlighter |
| `FilePreviewPane` | `FilePreviewPane`: bounded text samples, image/PDF/video/directory previews, fullscreen viewing, copy feedback, and per-instance cancellable video-frame requests |
| `AsyncSearchPicker`, `AsyncSearchPickerDialog`, `SearchableItemPicker` | Asynchronous query-and-pick surface with cancellable stale results, thumbnails, preferred selection and external search sources; a modal wrapper with custom options content and commit/cancel handling; plus the static searchable modal picker |
| `FindBar` | `CodeTextEdit::findBar()`: debounced case-insensitive search, match count, wrapping navigation, and current/all-match decoration |
| `PersistentMenu`, `ContextMenuBuilder` | checkable menu entries that stay open, standard copy/reveal/browser actions, and QML menu construction |
| `OpenWithDialog` | searchable Quick chooser backed by native discovery of MIME-compatible desktop applications, with launch delegation and cancellation |
| `FocusNavigator`, `PanelFocusController` | QML keyboard-routing helpers for focus rings, search/list navigation, panel activation, and type-to-search |
| `NavigationHistory` | `NavigationHistory<T>`: bounded value history, duplicate comparison, forward-branch trimming, and back/forward navigation |
| `RecentValues` | newest-first, capped and normalized history persisted through the native atomic JSON store |
| `ChromiumBookmarks`, `GitRepository` | Chromium-family bookmark JSON loading and safe sync/async Git commands through native process adapters |
| `AudioEffects`, `EqualizerPresets` | `AudioEffects` (bands, defaults, predicates, scale conversions, mpv `af` chain, FFmpeg `-filter_complex` graph, and cancellable async file rendering with a completion signal) and `EqualizerPresets` (the 17 shipped presets, validation, replacement/shadowing, and the persisted `equalizer_presets.json`); effects are plain `{ gains, preampDb, tempoPercent, pitchPercent }` objects, and `renderAudioArgs()` remains available when a host needs to construct the FFmpeg arguments itself |
| `SearchHighlighter` | `SearchHighlighter`: the terms a query paints for each list field, tokenized by `ModelUtils.searchTokens()` and rendered by `toRichText()` from the shared `TextUtils` span search; bind it to a `Text { textFormat: Text.RichText }`, because `Label` is plain text |
| `SearchFilterHeader` | `SearchFilterHeader`: text search, filter checkboxes, optional search-row actions, and result count |
| `SearchHelpPopover` | `SearchHelpPopover`: caller-provided, selectable search syntax examples in a clamped popover |
| `SearchListController` | `SearchListController`: QML key-routing helpers for search/list navigation, activation, selection ranges, and type-to-search |
| `EscapeHandler`, `ShortcutMap`, `HoverActionController` | host-routed double-Escape handling, normalized shortcut registration/dispatch, and delayed hover tracking with restart/cancel callbacks |
| `SelectionKeeper` | `SelectionKeeper`: captures and restores a list row by a stable model key across refreshes |
| `Debouncer`, `LazyReloader`, `QuerySequence` | QML equivalents for delayed callbacks, coalesced reloads, and stale asynchronous response tokens |
| `ExtendedSelection` | `ExtendedSelection`: stable-key multi-selection with Ctrl/Shift range helpers and refresh persistence |
| `DragAutoScroller` | `DragAutoScroller`: edge-triggered timer that asks a host view to scroll during a drag |
| `StatusController` | `StatusController`: severity text that reverts to the latest idle text, including persistent messages |
| `AutoSaveBuffer` | `AutoSaveBuffer`: keyed debounced writes, ordered synchronous flush, dirty-key inspection, and discard operations |
| `StateHistory` | `StateHistory<T>`: bounded value snapshots with undo, redo, duplicate suppression, and redo invalidation |
| `Table` | `QTableView` chrome: sortable headers, in-cell editors, optional full-row hover bands and soft section dividers; `ColumnPersistence` parity for custom labels, default/fixed/flexible widths, visible-column guards, debounced atomic persistence, restore/reset state, and a header visibility/reset menu |
| `ListItem` | `StandardListItemDelegate`: the 36px row with the title over an optional subtitle, a trailing pill (`tag`), the selection fill and the hairline under every row but the current one. Galleries draw rows with this instead of a hand-built tile per delegate |
| `ListRow` | Compact list rows: the selected, alternating and pointer-hover fills and the click/cursor behavior, so a page does not hand-build a row and end up without a hover highlight |
| `ClickableText` | A label that acts like a link: pointer cursor, hover ink (`restColor` → `hoverColor`) and `clicked`, so a clickable name never reads as body text |
| `ClickableArea` | The pointer target for already-drawn content: pointing cursor, `hovered` and `clicked` in one item, replacing a hand-rolled HoverHandler/TapHandler pair |
| `TableHeader` | `applyTableStyle()`'s header strip: @table-header-bg, the 2px top highlight, the bottom hairline and the font-derived height (`max(18, fontMetrics.height + 4)`) that keeps it from reading as padded |
| `FooterPanel` | `FooterPanel`: the status strip, with a left group (the default children) and an assigned `rightContent` group |
| `Toast`, `ToastStack` | `InAppToast`: the tinted severity card, and the singleton that posts and stacks it into a window (`ToastStack.post(root, title, message, severity, timeout)`) |
| `ErrorToast` | `ErrorToast`: click-through API error notification with the structured error payload and an eight-second timeout |
| `InsetPanel` | `InsetPanel`: compact horizontal row with shared insets, spacing, height, and dividers |
| `ColorPickerPopup` | `ColorPicker`: QML HSV/RGB/alpha editor; recent colors use the same cache file as the C++ dialog |
| `PreviewDialog` | `PreviewDialog`: fullscreen dimmed image preview, bounded aspect-ratio scaling, and click/Escape dismissal |
| `PopoverCard`, `TextPopover`, `EffectSliderPopover` | reusable anchored popover surface, bounded scrollable text popup, and signed range slider with the native `valueChanged(int)` contract exposed as `valueEdited(int)` |
| `UiSettingsDialog`, `UiScaleSelector` | save-on-accept scale settings with per-application atomic JSON persistence and an injectable policy callback |
| `ComboBoxDelegate` | table combo editor that commits on selection or focus loss and cancels on Escape |
| `ToolButton` | `QToolButton`: auto-raise styling and delayed, menu-button, and instant popup modes |
| `DialogButtonBox` | `QDialogButtonBox`: themed Accept, Cancel, and Apply actions with horizontal or vertical layout |
| `CalendarWidget` | `QCalendarWidget`: localized month navigation, optional week numbers, and date selection |
| `EntityListModel` | QML-facing row-map `QAbstractListModel` with dynamic roles, token filtering, stable-key lookup, and mutation signals; this is a QML-friendly model, not the C++ template storage type |
| `MultiTokenFilterModel` | Pure QML array-backed counterpart to `MultiTokenFilterProxyModel`; matches all query tokens across configured properties, with category and row predicates |
| `AsyncAssetCache` | Generic cache for QML values with asynchronous callback/Promise loaders, request deduplication, bounded concurrency, stale-result suppression, and LRU eviction |
| `Watchers.Native.NativeJsonStore` | QML bridge for JSON paths, object/array persistence, config defaults, changed-field saves, and revision conflicts |
| `Watchers.Native.NativeMediaUtilities` | QML-friendly filename/chapter parsing and audio format/encoder helpers; process-backed media operations complete asynchronously |
| `Watchers.Native.NativeMediaHub` | QML list-model adapter over `pie_menu`'s shared `MediaHubClient` for browser and MPRIS players, with the same commands and decoded `previewImage(playerId)` frames; `previewChanged(playerId)` reports newly available frames |
| `Watchers.Native.NativeMediaPreview` | Scene-graph preview item that paints `NativeMediaHub.previewImage()` directly, keeping the previous frame visible across rapid video updates; `livePreview: false` freezes the first captured frame as a static fallback |
| `Watchers.Native.NativeKeySequence` | Canonical `QKeySequence` portable-text formatting for `KeySequenceEdit`, so key names and modifier order match the C++ shortcut code |
| `Watchers.Native.NativeImageUtils` | Pixel-level counterpart of the `ImageUtils` singleton: `centerCropSquare`, `fitToSize`, `readScaledToFit` and `drawRoundedImage` (rounded clipping, grayscale, fallback fill, border) over `CommonUi::ImageUtils`/`MediaArtwork`; images cross as base64 PNG data URLs with `{ok, dataUrl, width, height, devicePixelRatio}` or `{ok: false, error}` |
| `Watchers.Native.NativeVideoFrameExtractor` | QML bridge over `CommonUi::AsyncVideoFrameExtractor` (the same class `NativeAssetCache` uses): arbitrary timestamp, `maxWidth`, supersession, cancellation, and the shared seek fallback that retries earlier positions; `frameReady(filePath, positionSeconds, frame)` carries `{ok, dataUrl, width, height}` or `{ok: false, error}` because QML cannot hold a `QImage` |
| `Watchers.Native.NativeAudioMetadata` | TagLib-backed `AudioMetadata`: `{properties, pictures, sourceContainer}` maps in and out, base64 picture payloads, QML-safe image helpers, and asynchronous read/write/verify/picture/duration operations that report `{ok, error, ...}` maps |
| `TextFileCodec` | Native adapter for `TextFileCodec`: BOM/encoding and mixed-line-ending preserving decode/encode, metadata, local file loading, and atomic save |
| `FileTreeModel` | `FileTreeModel`: a full multi-root `QAbstractItemModel` with QML file predicates, directory pruning, display-name/decorate callbacks, path lookup and check state; use `FileTree` for lazy expansion |
| `NetworkImageCache` | `NetworkImageCache`, `ThumbnailManager`, and the QImage-backed cache operations: asynchronous network/local image decoding, bounded image/thumbnail memory, persistent and transient URLs, cancellation, and video-frame thumbnail extraction |
| `MprisService` | `MprisService`: MPRIS2 D-Bus registration and player/root adaptors, host-owned playback state, and request signals for playback commands |
| `UndoController`, `StateHistory` | named independent snapshot histories with active-stack undo/redo actions and bounded per-stack state |
| `DeletableItemController` | deduplicated asynchronous deletion, queued restore while deletion is in flight, confirm-button binding, and optional undo toasts |
| `EditorUnderline` | `drawEditorUnderline()`; used by the field controls |

Every clickable element has to offer the pointing cursor. The shared controls
carry it (`Button`, `ListRow`, `ClickableText`, `ClickableArea`, the rows and
cells that act on a click); page code that adds a `TapHandler` or a clickable
`MouseArea` pairs it with a sibling `HoverHandler { cursorShape:
Qt.PointingHandCursor }` or uses one of those components.
`scripts/check-qml-click-cursors.py` (run by `make lint-qml`) fails on a
clickable handler without a cursor; a deliberate non-affordance (a backdrop that
dismisses, a panel background that refreshes, a titlebar drag, table/tree row
selection) opts out with a `click-cursor: exempt` comment and a reason.

`SearchListController` and `SelectionKeeper` are pure QML helpers. Hosts route
keyboard events and bracket model replacement explicitly:

```qml
SearchField {
    id: searchField
    Keys.onPressed: event => searchList.handleSearchKey(event)
}
ListView {
    id: results
    currentIndex: -1
    Keys.onPressed: event => searchList.handleListKey(event)
    onCurrentIndexChanged: selectionKeeper.captureCurrent()
}
SearchListController { id: searchList; searchField: searchField; listView: results }
SelectionKeeper { id: selectionKeeper; listView: results; keyRole: "id" }
```

Before replacing the list model, call `selectionKeeper.beginRebuild()`, assign the
model, then call `selectionKeeper.endRebuild()` to restore the keyed row.
`FocusNavigator` and `PanelFocusController` use the same host-routed key pattern.
`EscapeHandler`, `ShortcutMap` and `HoverActionController` also leave window
input ownership to the host: route Escape/key sequences and pointer
enter/move/leave events into their methods. This keeps them usable in both
Plasma and `qtbridge` windows without installing QWidget event filters.
For `ExtendedSelection`, pass the original model as `sourceModel`, bind row
appearance to `selectedKeys`, and forward clicks to
`selectIndex(index, event.modifiers)`. `DragAutoScroller` receives `updatePointer(y, height)` during
a drag; apply each `scrollRequested(direction, step)` to the view's scrollbar
and call `stop()` when the drag ends.

The Plasma widgets consume this module directly. The small widgets import
`"../../../common-ui"` through the central `plasmoids/common-ui` link and use
`UI.Theme` and the shared controls. The maintained Event Calendar fork in
`plasmoids/org.kde.plasma.eventcalendarfork` imports `CommonUi 1.0 as UI`
directly, with no package-local `theme/` namespace. A widget that adds another
copy of a painter has drifted.

`CodeEditor` uses `Watchers.Native.NativeHighlighter` on the `QTextDocument`
exposed by Qt Quick's `TextEdit.textDocument`. The native adapter shares the
language detector, token-role mapping and character-format builder with
`CommonUi::SyntaxHighlighter`; the editor still renders and edits through Qt
Quick. Its `FindBar` asks that same highlighter to decorate every match while
the editor keeps normal syntax formats. `NativeColorHistory` reads and writes
the shared `$XDG_CACHE_HOME/common-qt/custom-colors.json` store with a lock and
atomic replacement, so QML and C++ pickers share recent colors.

Most controls above are QML files. A small compiled `Watchers.Native` plugin
provides OS-facing services, persistence and media helpers, and the
KSyntaxHighlighting adapter that Qt Quick does not expose as a QML type. Both
Plasma widgets and Rust/Qt Quick apps load the same CommonUi files and plugin;
the plugin must be installed or added to the QML import path in either host.
Build it with
`make -C libs/common-qt-qml build-native` and install it for Plasma with
`make -C libs/common-qt-qml install-native`. Building the plugin requires
Qt 6 Quick/Qml development files, `pkg-config`, LuaJIT, TagLib, and the
KF6 Syntax Highlighting CMake development package; hosts using `CodeEditor`
also need its runtime shared library. Hosts constructing `FilePreviewPane` need
the Qt Quick PDF QML module. Its default native reader is built with
`Watchers.Native`; text reads are capped at 1 MiB and video frames are decoded
asynchronously with the same extractor used by the C++ widget.

`Button` renders its icon through `org.kde.kirigami`'s `Icon`, so a theme icon
name (`icon.name`) and a url (`icon.source`) both work and symbolic icons take
the button's ink. Every consumer here runs on Plasma, where Kirigami is present;
a Qt/QML app outside KDE would need it installed for that one type.

`Dial` needs a Qt Quick Controls release that ships one (Qt 6.12 here); the
module already requires Qt ≥ 6.10 because of `qtbridge`.

## Tests

```sh
make -C libs/common-qt-qml test
make -C libs/common-qt-qml test-theme
```

The full target runs the visual and native suites. `test-theme` runs live
theme override checks at scale factors 1.0, 1.25, and 1.5 with isolated config
directories. The visual suite starts with `tests/snapshot_test.py`: it renders the component,
tab, and circular-avatar fixtures offscreen and compares each with its
committed baseline (0.5% pixel budget, 12/255 channel tolerance; text-heavy
fixtures carry measured budgets that also cover CI vs developer-host font
rasterization). Baselines are produced with the CI toolchain (official Arch Qt,
see `.github/docker/common-qt/Dockerfile.ci`); when updating one, also verify
`snapshot` and `snapshot-items` under both the CI image and a local Qt build. The circular
avatar fixture uses a deterministic SVG at the Twitch avatar's 25px size. It
also diffs `tests/snapshots/TabsFixture.qml` against the C++
`libs/common-qt/tests/snapshots/style/tabs.png` (12% budget: the scene is
cross-language, so text rasterization and the QTabWidget page cannot match
byte for byte) and probes the palette — every role in `PROBE_ROLES` is read from
`ThemePalette.qml` and has to appear as painted pixels in both this render and the C++
`tests/snapshots/style-debugger/standard-widgets.png`. That is what keeps
the QML faces of the theme honest against the `QProxyStyle` painter. The
components baseline also carries the picker panel and the chrome a dialog is
framed with, so a change in either shows up as a pixel difference. After
reviewing a render, rewrite one baseline with
`make -C libs/common-qt-qml snapshot-update FIXTURE=circular-avatar`, or
rewrite all baselines with `make -C libs/common-qt-qml snapshot-update`.

Second, `tests/item_snapshot_test.py` renders each control in `CommonUi` on its
own canvas, at the size the C++ style renders it in
`tests/snapshots/style-debugger/items/items.txt`, and compares them one by
one (`make -C libs/common-qt-qml snapshot-items`). A whole fixture compares layouts as much as
painters; this is what holds a single button, field, tab shape, spin box, scroll
bar, tag badge, toast, search/filter header, inset panel and footer strip to
their measured budgets - 50 items.

Two limits of the toolkit set those budgets, and they are measured, not assumed:

- **Text rasterization still differs.** Shared `Label`, button and editor text,
  plus the module's plain `Text` items, sets `renderType: Text.NativeRendering`,
  so the platform engine grid-fits those glyphs like Qt Widgets. Rich-text
  previews and Qt Quick Controls' internal template text still use the
  distance-field renderer, and the same 13px font can draw "Unchecked" a few
  pixels wider here, so text items carry a measured ceiling instead of the 1%
  budget.
- **Qt Quick Controls positions template content on fractional pixels.** A
`ScrollBar` puts its handle at `position * (available - handle)` without
rounding, so where the C++ slider rect is a whole-pixel rect both handle edges
antialias: 11% of a 12x160 scroll bar, on a control whose total handle is 350
pixels.

### Popups, pickers and dialogs

`SelectionPanel.qml` is the body of `CommonUi::SelectionPopupBox`: an optional
section heading, a compact search field, 24px rows carrying the selection fill
and a tick, and an optional Clear row. `SelectionPopup.qml` is that panel in a
popup with `openAt(x, y)`, which places it at the point that opened it - the
widget box is a `Qt::Popup` frame popped at its owner, not a centred dialog.

`ChromeDialog.qml` frames an internal dialog with `ClientWindowChrome`: the same
24px titlebar, title and control cells as the application window, with the
dialog's content under the bar. The C++ dialogs carry the shared chrome too, so
an in-app dialog reads as a window of this app rather than a platform sheet.

`style-debugger-rust/src/qml/DialogsToastsGallery.qml` uses all three: its
tag and selection pickers are `SelectionPopup`s opened against their triggers,
and its four dialogs are `ChromeDialog`s.

Then `qmltestrunner` offscreen against this directory, importing the module the
way a Plasma widget does. It covers every `qmldir` entry constructing, the
palette's contrast invariants, button variants/segments, text validation,
placeholder rendering, the `ScoreBadge` bands, `GroupBox` checked-behaviour and
self-sizing, `Table` column sizing/sorting and cell editing, the pane tab's
fills, the editor underline's painted-arc contract, `FooterPanel`'s two groups,
the toast stack's post/dismiss bookkeeping, control heights, `Dial` value
mapping, the Atkinson default font and the font list. `make test-commonui-parity` runs
it with the C++ library suite.

## Consumers

- Plasma widgets: `plasmoids/common-ui` is a symlink to this module, so
  `import "../../../common-ui" as UI` inside a widget keeps working and a
  widget package installed by symlink resolves the same files. The public
  `make install-plasmoids` target restores a missing link. Edit components
  here, never in the link.
- `style-debugger-rust`: adds this directory as a QML import path and uses
  `import CommonUi`.
- A C++ app: `engine.addImportPath("<checkout>/libs/common-qt-qml")` then
  `import CommonUi` in its QML, or install the directory into a QML import path.

## Using it

```qml
import QtQuick
import QtQuick.Controls as QQC
import CommonUi

QQC.ApplicationWindow {
    color: Theme.window

    ColumnLayout {
        anchors.centerIn: parent
        spacing: Theme.space8

        Label { text: "Section"; textStyle: "section" }
        Button { text: "Accent"; variant: "primary" }
        TextField { placeholderText: "Name"; validation: "valid" }
    }
}
```

Import QtQuick Controls under a namespace (`as QQC`): the module's type names
(`Button`, `Label`, `CheckBox`, …) intentionally shadow the stock ones, and a
plain `import QtQuick.Controls` next to `import CommonUi` makes those names
ambiguous.

## Parity with the C++ widgets

Claims below were measured on Qt 6.12.1; the probe is the inline QML in each
row's evidence column, run with
`QT_QPA_PLATFORM=offscreen qml probe.qml`.

| `style-debugger` (C++) | Qt Quick status |
|---|---|
| `QPushButton`, `SmallButton` | `Button`, `Button { compact: true }` |
| `QToolButton` | `ToolButton` covers auto-raise styling plus delayed, menu-button, and instant popup modes |
| `QCheckBox` tristate | `CheckBox { tristate: true }` works; the indicator draws a dash for `PartiallyChecked` |
| `QRadioButton` | `RadioButton` |
| `QLineEdit` | `TextField`; the template has no placeholder, the module draws one |
| `QPlainTextEdit` | `TextArea` (sized from its wrapped content) |
| `QComboBox` | `ComboBox` (styled popup and delegate) |
| `QFontComboBox` | `FontComboBox` over `Qt.fontFamilies()` |
| `QSpinBox`, `QDoubleSpinBox` | `SpinBox`; set `decimals` for real-valued ranges and use `valueLocale`, `prefix`, `suffix`, and `specialValueText` for formatted editing |
| `QSlider` | `Slider` |
| `QDial` | `Dial` — Qt Quick Controls ships one here (`QQC.Dial { from: 0; to: 100; value: 65 }` loads) |
| `QLCDNumber` | `LcdNumber` paints seven-segment decimal, hexadecimal, octal, or binary values with decimal points, styles, and overflow reporting |
| `QProgressBar` | `ProgressBar`, horizontal; a vertical bar needs a custom paint |
| `QScrollBar`, `QScrollArea` | `ScrollBar`, `ScrollView` |
| `QGroupBox` | `GroupBox`. Qt Quick's own has neither `checkable` nor `checked` (`Cannot assign to non-existent property "checked"`), so the module adds both |
| `QCalendarWidget` | `CalendarWidget` supplies localized month navigation, optional week numbers, and date selection |
| `QDateTimeEdit`, `QDateEdit` | `DateTimeEdit` supplies editable date/time text and a `MonthGrid` popup |
| `QTimeEdit` | `TimeEdit` supplies section-aware HH:mm:ss editing, stepping, and bounded time values |
| `QCommandLinkButton` | `CommandLinkButton` provides an accessible title, description, and command mark |
| `QKeySequenceEdit` | `KeySequenceEdit` records portable key sequences and supports pause-to-commit, clear, and Escape to cancel |
| `QDialogButtonBox` | `DialogButtonBox` supplies themed Accept, Cancel, and Apply actions in horizontal or vertical layouts |
| `QTextBrowser` | `Label { textFormat: Text.RichText }` plus `onLinkActivated` |
| `QTableView`/delegates | `Table` provides sortable rows, in-cell editors, optional hover/divider bands, and persistent column layout; specialized list/tree delegates use `ListView` |

The color, tag, text, date, path, and tree utility facades delegate their
algorithms to the separately loadable `CommonUi.Helpers` QML plugin. That
plugin links the shared CommonQt UI/core groups and does not load the media
stack. `AudioEffects` and `EqualizerPresets` remain backed by
`Watchers.Native`, which owns media rendering and preset storage. Install
`CommonUi/Helpers` alongside `CommonUi/ThemeBridge` and `Watchers/Native` when
deploying this module outside the repository build tree. The `commonui-sdk`
Arch package installs these modules for released app widgets. Each SDK-based
widget bundle records its minimum SDK version, which the CommonUI installer
checks before replacing the installed widget.

## What does not port to QML

These are the parts a QML app cannot reuse as-is. Review them against a real
port rather than treating them as permanent.

- **`QProxyStyle` painting.** It only paints `QWidget`s, so it cannot style a
  Qt Quick scene. The QML side paints its controls separately, while `Theme`
  reads the generated design-token defaults and the same live `theme.json`
  color and metric overrides as the Widgets style. The paint code remains
  separate because it targets a different scene graph.
- **`libs/common-qt` C++ components** are `QWidget`s and cannot be embedded in
  Qt Quick. Their visual counterparts are separate QML implementations listed
  above; host-specific behavior still needs a QML or native/Rust bridge.
- **The library's model contracts.** `Watchers.Native` exposes QML adapters for
  `EntityListModel` and `FileTreeModel`, and the QML galleries exercise them.
  The map-backed list adapter does not provide `EntityListModel<T>`'s typed
  `QList<T>`/`QStandardItemModel` storage or `RowBuilder`; the file-tree model
  does not support C++ subclass overrides or custom node subclasses. The pure
  QML `MultiTokenFilterModel` accepts row objects and property names, with
  category and row predicates receiving JavaScript values instead of model
  indexes.
- **A few value helpers have QML-shaped inputs or outputs.** `ModelUtils` uses
  explicit row arrays and an injected clipboard callback instead of
  `QAbstractItemView`/`QModelIndex`. `ImageUtils` supplies crop/fit geometry;
  Qt Quick `Image` owns decoding and pixel allocation. `ModelUtils` and
  `TextUtils` use `NativeTextUtils` for Qt's exact `QString::toCaseFolded()` and
  `QTextDocumentFragment` behavior.
- **Host context remains explicit for some helpers.** `PathUtils.expand()` uses
  a caller-supplied environment map or lookup callback when provided; by default
  it reads only the referenced process variable through `NativeShell`, matching
  CommonQt without copying the entire environment into QML.
- **`qtbridge` specifics** (all verified in `style-debugger-rust`):
  `QApp::load_qml_from_file` needs a URL, so the app passes
  `file://$CARGO_MANIFEST_DIR/src/qml/Main.qml`; a bare path fails silently
  (the engine quits with status 0). QML `console.log` output is swallowed
  unless `QT_FORCE_STDERR_LOGGING=1`. `#[qobject(Singleton)]` types and slots
  are the supported bridge; anything the bridge cannot expose yet is a
  native-side design question, not a QML limitation.

## Remaining API parity work

The visual widget ports and several native-backed contracts are available, but
the CommonQt [`API.md`](../common-qt/API.md) also exports typed models, generic
caches, and host-specific helpers.
The following contracts remain outside this QML/native module or have a
deliberately narrower QML surface:

- `Table` accepts JavaScript arrays and the new map-backed `EntityListModel`;
  the model is QML-friendly but does not expose `EntityListModel<T>`'s typed
  `QList<T>`, `QStandardItemModel` storage, or `RowBuilder` contract.
- `FileTreeModel` exposes the common roles and traversal options to QML, but
  does not support C++ subclass overrides of `createNode()`/`data()` or mutable
  custom node subclasses. The visual `FileTree` remains lazy and is separate
  from the fully built model.
- `AsyncSearchPicker` and the searchable picker dialogs now have QML surfaces.
  `FilePreviewPane` uses `NativePreviewReader` for bounded text decoding and
  asynchronous video frames. SVG canvas-colour detection remains caller-owned:
  the host passes a `canvasColor` in the preview result, as tested by
  `tst_filepreviewpane.qml`.
- `AsyncAssetCache` carries arbitrary QML values through Promise or completion-
  callback loaders, deduplicates requests, bounds concurrency, and drops stale
  results. A QML callback cannot be moved off the GUI thread: loaders must use
  asynchronous I/O or hand work to a native worker, so generic parity for an
  arbitrary JavaScript closure is a documented limitation, not a gap to fix.
  `NetworkImageCache` is the typed adapter that performs that hand-off — XDG
  thumbnails, `ffmpegthumbnailer`, the ffmpeg frame fallback, and bounded
  decoding all run natively. It reports request IDs and local-file URLs through
  signals instead of delivering `QPixmap` values to C++ callbacks. The
  `cachePathResolver(id, isThumbnail)` property matches CommonQt's custom output
  path resolver; `diskPathResolver` separately maps a remote source URL to an
  existing local file.
  `NativeVideoFrameExtractor` exposes the same `AsyncVideoFrameExtractor` for
  arbitrary timestamps, widths, supersession and cancellation.
  `MprisService` is exposed through `CommonUi.MprisService`; QML hosts register
  it explicitly and may bind a `QWindow` for native Raise/activate behavior.
- `LruCache` carries arbitrary QML values with count/byte bounds, pinned keys,
  non-promoting `peek()`, predicate removal, and least-to-most recent key order.
  Its value-size callback runs on the QML thread.
- `FileUtilities` exposes `FileScan`, `FileBackup`, and `FileLock` through
  native Qt file operations. Line scans return `{ok, lineCount, error}` rather
  than `std::optional`; its QML lock acquisition is nonblocking by default.
- `NativeJsonStore` exposes atomic JSON object/array reads and writes, path
  helpers, defaults overlays, and revision-guarded config patches as maps and
  lists. Its result maps include structured errors instead of optional values.
- `ModelUtils` receives selected row numbers and QML values because Qt Quick
  does not expose `QAbstractItemView` or `QModelIndexList`. Callers supply row
  extraction and clipboard callbacks; `tst_utility_api.qml` covers ordering,
  fallback selection, and copy failure.
- `NativeImageUtils` returns `{ok, dataUrl, width, height, devicePixelRatio}`
  maps instead of `QImage`/`QPixmap`. PNG data is copied through the QML value
  boundary and capped at 32 MiB; scaled decode and cached thumbnail paths avoid
  creating full-size JavaScript image buffers for large files.
- `AudioMetadata` crosses the QML boundary as `{properties, pictures,
  sourceContainer}` maps, and picture bytes are base64 strings, so a large cover
  is copied through the GUI thread rather than shared. `atomicRewriteFile()`
  runs its QML mutation callback synchronously on the QML thread by design (the
  callback has to see the temporary path), so it is for short edits, not for
  long-running work.
- `RestClient` uses CommonQt's JSON request handling and exposes asynchronous
  request IDs/signals plus `ApiErrorInfo` maps. The process-wide pending-request
  wait is asynchronous in QML so the event loop stays responsive; arbitrary
  host-created `QNetworkAccessManager` instances cannot yet be registered from
  QML, and the callback configurator is not exposed.
- `UndoController` coordinates named snapshot histories with QML callbacks but
  does not create `QAction`s for a QWidget host. Snapshot-based
  `NavigationHistory` and `StateHistory` are available in QML.
- Native clipboard copying, detached commands, browser launching, filesystem
  actions, and MIME-matched application discovery have bridge methods.
  `CommonUi.OpenWithDialog` is the shared Qt Quick chooser; a host may supply
  its launcher callback or use the native launch method.

This list is the current parity boundary; do not describe the migration as a
complete port of every header in the CommonQt [`API.md`](../common-qt/API.md)
until the generic typed-cache, typed model, image-cache options, and remaining
host-specific contracts have a matching and tested surface.

`AudioEffects.renderAudioAsync(effects, inputFile, outputFile, timeoutMs)` is
the QML-safe counterpart to blocking `CommonUi::renderAudioFile()`. It returns
a request ID; `AudioEffects.renderFinished(requestId, succeeded, error,
cancelled)` reports completion, and `cancelRender(requestId)` cancels the
operation. The native adapter probes source bit depth asynchronously, encodes
to a same-directory temporary file, and replaces the destination only after a
successful nonempty render. A probe failure falls back to the encoder defaults,
matching the C++ helper's behavior when probing returns no format information.

`NavigationHistory` now ports the bounded value-history behavior. QML hosts own
their mouse-button input events and call `navigate(forward)`; the C++ widget
event filter remains host-specific.
