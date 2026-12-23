"""Generate docs/common-qt-qml-parity-matrix.md from CommonQt's API index.

The per-header mapping below is curated judgement: the name-based default only
covers headers whose CamelCase form matches a QML component or native type, and
everything else is listed explicitly with its surface or its reason. Run with
--check to verify the committed document is current.
"""
import re, os, sys, glob
from collections import Counter

QML = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
APP_ROOT = os.path.abspath(os.path.join(QML, '..', '..'))
sys.path.insert(0, os.path.join(APP_ROOT, 'scripts'))
from app_layout import repository_root_for_app_tree

REPO_ROOT = str(repository_root_for_app_tree(APP_ROOT))
CQ = os.path.join(APP_ROOT, 'libs/common-qt')

rows = []
for line in open(os.path.join(CQ, 'API.md')):
    m = re.match(r'\|\s*\[`([^`]+)`\]\(api/([^)]+)\)\s*\|\s*([^|]+?)\s*\|\s*(\d+)\s*\|\s*(.*?)\s*\|', line)
    if m:
        rows.append((m.group(1), m.group(3), int(m.group(4))))

qml_files = {os.path.basename(p)[:-4] for p in glob.glob(os.path.join(QML, 'CommonUi/*.qml'))}
from pathlib import Path
from gen_exports import native_exports

native_types = {class_name for class_name, _, _ in native_exports(Path(QML) / "native")}
test_bodies = {}
for p in glob.glob(os.path.join(QML, 'tests/**/*.qml'), recursive=True) + \
         glob.glob(os.path.join(QML, 'native/tests/*.cpp')):
    test_bodies[os.path.basename(p)] = open(p, errors='ignore').read()

# header -> (kind, surface, note)
N = 'native'
B = 'both'
Q = 'qml'
J = 'js'
C = 'cpp'
M = {
    'async_video_frame_extractor.h': (N, 'NativeVideoFrameExtractor', 'Arbitrary position, max width, supersession and seek fallback over the shared C++ class.'),
    'async_asset_cache.h': (B, 'AsyncAssetCache', 'QML value cache with Promise/callback loaders; native typed path is `NativeAssetCache`.'),
    'audio_format_info.h': (N, 'NativeMediaUtilities', '`parseAudioFormatJson` and the FFmpeg helpers.'),
    'audio_metadata.h': (N, 'NativeAudioMetadata', '`{properties, pictures, sourceContainer}` maps.'),
    'audio_metadata_io.h': (N, 'NativeAudioMetadata', 'File read/write/verify/picture operations as async result maps.'),
    'audio_effects.h': (Q, 'AudioEffects', 'Defaults, predicates, scale conversions, mpv and FFmpeg filters, plus asynchronous file rendering.'),
    'audio_peaks.h': (B, 'WaveformBar / NativeWaveform', 'Shared ffmpeg peak decoder and cache behind the widget and the QML bridge; `tst_audio_peaks.cpp` covers decode, cache and cancellation.'),
    'media_cli_utils.h': (N, 'NativeMediaUtilities', 'Chapter parsing, audio range filters, and asynchronous audio edits and effect rendering.'),
    'media_filename_parser.h': (N, 'NativeMediaUtilities', 'Season/episode parsing, title cleaning, next-episode lookup.'),
    'media_artwork.h': (N, 'NativeImageUtils', '`drawRoundedImage` with grayscale, fallback fill and border.'),
    'image_utils.h': (B, 'ImageUtils / NativeImageUtils', 'Geometry helpers in QML; pixel operations natively.'),
    'file_scan.h': (N, 'NativeFileUtilities', '`countTextLines`, `directoryTotals`.'),
    'file_backup.h': (N, 'NativeFileUtilities', 'Rotating backups and backup-directory resolution.'),
    'file_lock.h': (N, 'NativeFileUtilities', 'Nonblocking lock acquisition with held-path reporting.'),
    'file_mtime_guard.h': (N, 'NativeFileUtilities', 'Preserved-mtime write options instead of an RAII guard.'),
    'thumbnail_manager.h': (N, 'NativeAssetCache', 'Bounded thumbnails with byte budget; video frames via `NativeVideoFrameExtractor`.'),
    'network_image_cache.h': (B, 'NetworkImageCache', 'Typed adapter over `NativeAssetCache`; `cachePathResolver(id, isThumbnail)` maps custom output paths, while QML reports request IDs/local URLs instead of C++ `QPixmap` callbacks.'),
    'pending_network_tracker.h': (N, 'NativeRestClient', '`waitForTrackedRequests` / `hasTrackedPendingRequests`.'),
    'api_error.h': (N, 'NativeRestClient', '`{ok, error, status, body}` maps and `apiErrorStatusText`.'),
    'logging_network_access_manager.h': (N, 'NativeRestClient', 'Internal network manager used by the bridge.'),
    'rest_client.h': (B, 'RestClient', 'QML surface plus `NativeRestClient` callbacks and tracked waits.'),
    'json_store.h': (N, 'NativeJsonStore', 'Atomic object/array reads and writes as result maps.'),
    'chromium_bookmarks.h': (B, 'ChromiumBookmarks', '`NativeChromiumBookmarks` behind the QML wrapper.'),
    'git_repository.h': (B, 'GitRepository', '`NativeGitRepository` sync/async commands.'),
    'clipboard.h': (N, 'NativeClipboard', 'Worker-thread bytes hand-off.'),
    'text_file_codec.h': (B, 'TextFileCodec', 'Encoding and line-ending preservation.'),
    'recent_values.h': (B, 'RecentValues', 'Persisted recent-value list.'),
    'entity_list_model.h': (B, 'EntityListModel', 'Map-backed rows with dynamic roles, token filtering, and mutations; generic `QList<T>` / `RowBuilder` storage remains C++-only.'),
    'file_tree_model.h': (B, 'FileTreeModel', 'Native model with checkable paths and decorate callbacks.'),
    'mpris_service.h': (B, 'MprisService', 'Explicit registration and host window binding.'),
    'syntax_highlighter.h': (N, 'NativeHighlighter', 'KSyntaxHighlighting wrapper for `CodeEditor`.'),
    'shell_actions.h': (N, 'NativeShell', 'Open, reveal, trash, terminal and copy actions.'),
    'browser_launcher.h': (N, 'NativeShell', '`openUrlInBrowser`.'),
    'desktop_entry.h': (N, 'NativeShell', 'Desktop-entry parsing and launch metadata through the shell bridge.'),
    'desktop_launch.h': (N, 'NativeShell', 'Application launch and open-with dispatch through the shell bridge.'),
    'app_ui_scale.h': (N, 'NativeSettings', '`uiScaleConfigPath`, load/save/apply helpers.'),
    'path_utils.h': (J, 'PathUtils', '`~`, `$VAR`, `file://` and canonicalisation stages; native lookup for process variables with injectable overrides.'),
    'date_utils.h': (J, 'DateUtils', 'UTC calendar-day helpers.'),
    'tag_names.h': (B, 'TagNames', 'Normalisation and stable case-insensitive sorting through CommonUi.Helpers.'),
    'search_tokens.h': (N, 'NativeTextUtils', 'Core-only quoted search tokenization also used by the native entity list and Widgets models.'),
    'tree_utils.h': (J, 'TreeUtils', 'Chain compression and ignore-pattern compilation.'),
    'text_utils.h': (B, 'TextUtils', 'QML surface plus `NativeTextUtils` Qt-semantics helpers.'),
    'model_utils.h': (Q, 'ModelUtils', 'Search tokens, role mapping and proxy helpers.'),
    'button_group.h': (Q, 'SegmentedButtonGroup', 'Connected buttons sharing one border.'),
    'tab_widget.h': (Q, 'TabBar / TabPane', 'Tab bar with inset close buttons and content pane.'),
    'table_widget.h': (Q, 'Table', 'Hover row highlight, flexible columns, inline editors.'),
    'column_persistence.h': (Q, 'Table', '`persistenceKey` plus injectable load/save/clear state.'),
    'splitter.h': (Q, 'SplitterView', 'Grip look and shared divider theme.'),
    'persisted_splitter.h': (Q, 'SplitterView', 'Pane sizes restored through the view state hooks.'),
    'window_chrome.h': (Q, 'ClientWindowChrome', 'Themed client titlebar for eligible windows.'),
    'standard_list_item_delegate.h': (Q, 'ListItem', 'Presentation roles and the painted row.'),
    'interactive_card_delegate.h': (Q, 'BaseCardDelegate', 'Card base with painted hit regions.'),
    'card_action.h': (Q, 'CardDelegate', 'Clickable/hoverable regions inside a card.'),
    'row_selection_delegate.h': (Q, 'ListItem', 'Rounded row highlight.'),
    'item_editor_guard.h': (Q, 'ComboBoxDelegate / InlineLabelEdit', 'In-place table editing without an RAII guard.'),
    'snapshot_undo_command.h': (Q, 'UndoController', 'Snapshot-based undo entries.'),
    'unsaved_changes.h': (Q, 'UnsavedChangesDialog', 'Save/discard/cancel choice.'),
    'issue_log.h': (Q, 'StatusController / IssuesDialog', 'Warnings and errors for status indicators.'),
    'in_app_toast.h': (Q, 'Toast / ToastStack', 'In-window notifications with severity and dismissal.'),
    'heatmap_grid_widget.h': (Q, 'HeatmapGrid', 'Transposable colour-mapped matrix.'),
    'lazy_file_tree_widget.h': (Q, 'FileTree', 'Lazy explorer over `FileTreeModel`.'),
    'search_bar.h': (Q, 'SearchField', 'Grammar prefixes and inline completion.'),
    'search_line_edit.h': (Q, 'SearchField', 'Debounced search input.'),
    'searchable_item_picker_dialog.h': (Q, 'SearchableItemPicker', 'Debounced picker with key/display selection.'),
    'settings_dialog_base.h': (Q, 'SettingsDialog', 'Shared settings shell; `UiSettingsDialog` for scale.'),
    'code_text_edit.h': (Q, 'CodeEditor', 'Line numbers and the owned find bar.'),
    'color_picker.h': (Q, 'ColorPickerPopup', 'HSV picker with remembered custom colours.'),
    'resizable_text_edit.h': (Q, 'ResizableTextArea', "Prefers the height left over by the layout."),
    'context_menu.h': (Q, 'ContextMenuBuilder', 'Pre-wired copy/open/reveal actions.'),
    'multi_token_filter_proxy_model.h': (Q, 'MultiTokenFilterModel', 'Every token must match a role value.'),
    'tag_popup.h': (Q, 'TagChipEditor', 'Selected-first popup ordering.'),
    'dialog_helpers.h': (Q, 'MessageDialog / ConfirmationDialog', 'Shared message, confirmation and button rows.'),
    'design_tokens.h': (Q, 'Tokens', 'Generated design tokens.'),
    'style_contract.h': (Q, 'Tokens', 'Dynamic style properties as token bindings.'),
    'equalizer_button.h': (Q, 'EqualizerPanel', 'Equalizer toggle inside the panel header.'),
    'compact_line_edit.h': (Q, 'TextField', 'Dense variant is the default `TextField` metrics.'),
    'compact_spin_box.h': (Q, 'SpinBox', 'Dense value editor.'),
    'small_button.h': (Q, 'Button', 'Compact size variant.'),
    'badge_button.h': (Q, 'Badge', 'Badge overlay for changed state.'),
    'process_runner.h': (N, 'NativeMediaUtilities / NativeGitRepository', 'Bounded-lifetime process execution behind the bridges.'),
    'app_bootstrap.h': (C, '', '`main()` concern of each C++ app; QML hosts own their own bootstrap.'),
    'app_config.h': (C, '', 'Revision-guarded INI config; QML hosts use `NativeJsonStore` JSON configs.'),
    'async_task.h': (C, '', 'Template helper compiled into C++ consumers; no QML value boundary.'),
    'code.h': (C, '', 'Umbrella header.'),
    'core.h': (C, '', 'Umbrella header.'),
    'media.h': (C, '', 'Umbrella header.'),
    'ui.h': (C, '', 'Umbrella header.'),
    'widgets.h': (C, '', 'Umbrella header for the widget set.'),
    'prelude.h': (C, '', 'Precompiled-header convenience header.'),
    'gtest_printers.h': (C, '', 'Test-only diagnostics.'),
    'gtest_gui_printers.h': (C, '', 'Test-only diagnostics.'),
    'heap_footprint.h': (C, '', 'Allocator tuning for one-off loads in C++ processes.'),
    'icons.h': (C, '', 'QIcon resolution for widget apps; QML hosts use theme image providers.'),
    'ini_document.h': (C, '', 'Ordered INI reader for `.conf` files; QML uses `NativeJsonStore`.'),
    'job_queue.h': (C, '', 'C++ thread-pool generations; QML uses `NativeAssetCache`/`NativeMediaUtilities`.'),
    'perf_timer.h': (C, '', 'Scoped instrumentation compiled into C++ code.'),
    'qt_queued_callable.h': (C, '', 'C++ callable helper for `QMetaObject::invokeMethod`.'),
    'reorder_mime.h': (C, '', 'Drag MIME payload for C++ models; QML drags use model roles.'),
    'session_journal.h': (C, '', 'Crash-recovery journal of C++ windows; QML hosts use `AutoSaveBuffer`.'),
    'shutdown_signal_watcher.h': (C, '', 'Signal forwarding installed by each C++ `main()`.'),
    'single_instance.h': (C, '', 'Local-socket single-instance guard owned by each C++ app.'),
    'proxy_style.h': (C, '', 'The shared QStyle for widget apps.'),
}

def camel(h):
    base = h[:-2] if h.endswith('.h') else h
    return ''.join(w.capitalize() for w in base.split('_'))

def tester_key(name):
    # Dedicated behaviour tests first, then the broad registration/sweep test,
    # then render fixtures. The document shows three, so alphabetical order
    # used to hide a dedicated test behind fixtures and tst_commonui.qml.
    if name == 'tst_commonui.qml':
        return (2, name)
    if name.startswith('tst_'):
        return (0, name)
    return (1, name)

def testers(names):
    found = set()
    searched_names = set(names)
    searched_names.update('Native' + name for name in names if 'Native' + name in native_types)
    for name in searched_names:
        for fname, body in test_bodies.items():
            # Tests construct types from strings like "import CommonUi\nType",
            # where the escaped newline leaves the type glued to a word
            # character and a plain word boundary would miss it.
            normalized = body.replace('\\n', '\n').replace('\\t', '\t')
            if re.search(r'\b' + re.escape(name) + r'\b', normalized):
                found.add(fname)
    return sorted(found, key=tester_key)

def classify(header):
    if header in M:
        return M[header]
    c = camel(header)
    if c in native_types and c in qml_files:
        return (B, c, '')
    if c in native_types:
        return (N, c, '')
    if c in qml_files:
        return (Q, c, '')
    if ('Native' + c) in native_types:
        return (N, 'Native' + c, '')
    return (C, '', '')

out = []
counts = Counter()
sweep_only = []
for header, group, loc in rows:
    kind, surface, note = classify(header)
    counts[kind] += 1
    label = {'native': 'native', 'both': 'QML + native', 'qml': 'QML', 'js': 'QML module', 'cpp': 'C++ only'}[kind]
    if not surface:
        out.append((group, header, label, '—', '', note))
        continue
    found = testers([part.strip().split(' ')[0] for part in surface.split('/')]) if surface else []
    if found == ['tst_commonui.qml']:
        sweep_only.append(header)
        note = (note + ' ' if note else '') + 'Only the registration sweep constructs it today.'
    out.append((group, header, label, surface or '—', ', '.join(found[:3]), note))

kind_names = {'native': 'Native bridge', 'both': 'QML + native bridge', 'qml': 'QML component', 'js': 'QML helper module',
              'cpp': 'C++/widget only'}
lines = []
lines.append('# CommonQt → CommonUi parity matrix\n')
lines.append(f'> Generated from `libs/common-qt/API.md` ({len(rows)} headers) against the current')
lines.append('> `libs/common-qt-qml` tree. Regenerate after adding a bridge or a component.\n')
lines.append('Statuses: **native** = a `Watchers.Native` type carries the contract; **QML + native** =')
lines.append('a QML component with a native backend; **QML** = a')
lines.append('component reimplements it; **QML module** = a `.pragma library` JS module; **C++ only**')
lines.append('= the API has no QML value or widget surface, with the reason given.\n')
lines.append('Each row names the surface that carries the contract and the tests that exercise')
lines.append('it. A QML component mirrors the behaviour its own test asserts; the matrix does')
lines.append('not claim line-by-line identity with the C++ implementation.\n')
lines.append('| Status | Headers |')
lines.append('|---|---|')
for kind in ('both', 'native', 'qml', 'js', 'cpp'):
    lines.append(f'| {kind_names[kind]} | {counts[kind]} |')
lines.append(f'| **Total** | {len(rows)} |\n')
if sweep_only:
    lines.append(f'{len(sweep_only)} rows are constructed by the registration sweep alone: they load')
    lines.append('and expose the documented API, but no dedicated behaviour test exercises them.\n')

for kind, title in (('both', 'QML components with native bridges'), ('native', 'Native bridges'), ('qml', 'QML components'), ('js', 'QML helper modules')):
    selected = [r for r in out if r and {'both': 'QML + native', 'native': 'native', 'qml': 'QML', 'js': 'QML module'}[kind] == r[2]]
    lines.append(f'## {title} ({len(selected)})\n')
    lines.append('| Header | Surface | Tests | Notes |')
    lines.append('|---|---|---|---|')
    for group, header, _label, surface, tests, note in sorted(selected, key=lambda r: r[1]):
        lines.append(f'| `{header}` | `{surface}` | {tests or "—"} | {note or "—"} |')
    lines.append('')

cpp = [r for r in out if r and r[2] == 'C++ only']
lines.append(f'## C++/widget only ({len(cpp)})\n')
lines.append('| Header | Reason |')
lines.append('|---|---|')
for group, header, _label, surface, tests, note in sorted(cpp, key=lambda r: r[1]):
    lines.append(f'| `{header}` | {note or "QWidget-only surface; QML apps use the rewritten CommonUi component instead."} |')
lines.append('')

target = os.path.join(APP_ROOT, 'docs/common-qt-qml-parity-matrix.md')
text = '\n'.join(lines)
make_directory = os.path.relpath(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))), REPO_ROOT
)

if '--check' in sys.argv:
    current = open(target).read() if os.path.exists(target) else ''
    if current != text:
        print(f'{target} is stale; run: make -C {make_directory} generate-parity-matrix',
              file=sys.stderr)
        sys.exit(1)
    print(f'ok: {os.path.relpath(target, REPO_ROOT)} is up to date ({len(rows)} headers)')
else:
    os.makedirs(os.path.dirname(target), exist_ok=True)
    with open(target, 'w') as handle:
        handle.write(text)
    print('wrote', os.path.relpath(target, REPO_ROOT), 'counts', dict(counts), 'total', len(rows))
