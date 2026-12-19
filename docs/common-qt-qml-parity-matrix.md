# CommonQt → CommonUi parity matrix

> Generated from `libs/common-qt/API.md` (172 headers) against the current
> `libs/common-qt-qml` tree. Regenerate after adding a bridge or a component.

Statuses: **native** = a `Watchers.Native` type carries the contract; **QML + native** =
a QML component with a native backend; **QML** = a
component reimplements it; **QML module** = a `.pragma library` JS module; **C++ only**
= the API has no QML value or widget surface, with the reason given.

Each row names the surface that carries the contract and the tests that exercise
it. A QML component mirrors the behaviour its own test asserts; the matrix does
not claim line-by-line identity with the C++ implementation.

| Status | Headers |
|---|---|
| QML + native bridge | 13 |
| Native bridge | 24 |
| QML component | 106 |
| QML helper module | 4 |
| C++/widget only | 25 |
| **Total** | 172 |

## QML components with native bridges (13)

| Header | Surface | Tests | Notes |
|---|---|---|---|
| `async_asset_cache.h` | `AsyncAssetCache` | tst_async_asset_cache.qml, tst_commonui.qml | QML value cache with Promise/callback loaders; native typed path is `NativeAssetCache`. |
| `audio_peaks.h` | `WaveformBar / NativeWaveform` | tst_native_bridge.cpp, tst_waveformbar.qml, ItemFixture.qml | Shared ffmpeg peak decoder and cache behind the widget and the QML bridge; `tst_audio_peaks.cpp` covers decode, cache and cancellation. |
| `chromium_bookmarks.h` | `ChromiumBookmarks` | tst_native_repository_services.cpp, tst_repository_services.qml, native_install_smoke.qml | `NativeChromiumBookmarks` behind the QML wrapper. |
| `entity_list_model.h` | `EntityListModel` | tst_native_entity_list_model.cpp, native_install_smoke.qml, tst_commonui.qml | Map-backed rows with dynamic roles, token filtering, and mutations; generic `QList<T>` / `RowBuilder` storage remains C++-only. |
| `file_tree_model.h` | `FileTreeModel` | tst_native_file_tree_model.cpp, native_install_smoke.qml, tst_commonui.qml | Native model with checkable paths and decorate callbacks. |
| `git_repository.h` | `GitRepository` | tst_native_repository_services.cpp, tst_repository_services.qml, native_install_smoke.qml | `NativeGitRepository` sync/async commands. |
| `image_utils.h` | `ImageUtils / NativeImageUtils` | tst_imageutils.qml, tst_native_image_utils.cpp, tst_utility_api.qml | Geometry helpers in QML; pixel operations natively. |
| `mpris_service.h` | `MprisService` | tst_native_mpris_service.cpp, native_install_smoke.qml, tst_commonui.qml | Explicit registration and host window binding. |
| `network_image_cache.h` | `NetworkImageCache` | native_install_smoke.qml, tst_commonui.qml | Typed adapter over `NativeAssetCache`; `cachePathResolver(id, isThumbnail)` maps custom output paths, while QML reports request IDs/local URLs instead of C++ `QPixmap` callbacks. |
| `recent_values.h` | `RecentValues` | tst_native_recent_values.cpp, native_install_smoke.qml, tst_commonui.qml | Persisted recent-value list. |
| `rest_client.h` | `RestClient` | tst_native_rest_client.cpp, native_install_smoke.qml, tst_commonui.qml | QML surface plus `NativeRestClient` callbacks and tracked waits. |
| `text_file_codec.h` | `TextFileCodec` | tst_native_text_file_codec.cpp, native_install_smoke.qml, tst_commonui.qml | Encoding and line-ending preservation. |
| `text_utils.h` | `TextUtils` | tst_native_text_utils.cpp, tst_utility_parity.qml, native_install_smoke.qml | QML surface plus `NativeTextUtils` Qt-semantics helpers. |

## Native bridges (24)

| Header | Surface | Tests | Notes |
|---|---|---|---|
| `api_error.h` | `NativeRestClient` | tst_native_rest_client.cpp | `{ok, error, status, body}` maps and `apiErrorStatusText`. |
| `app_ui_scale.h` | `NativeSettings` | tst_native_bridge.cpp, native_install_smoke.qml | `uiScaleConfigPath`, load/save/apply helpers. |
| `async_video_frame_extractor.h` | `NativeVideoFrameExtractor` | tst_native_video_frame_extractor.cpp, native_install_smoke.qml | Arbitrary position, max width, supersession and seek fallback over the shared C++ class. |
| `audio_format_info.h` | `NativeMediaUtilities` | tst_native_media_utilities.cpp, native_install_smoke.qml | `parseAudioFormatJson` and the FFmpeg helpers. |
| `audio_metadata.h` | `NativeAudioMetadata` | tst_audiometadata.qml, tst_native_audio_metadata.cpp, native_install_smoke.qml | `{properties, pictures, sourceContainer}` maps. |
| `audio_metadata_io.h` | `NativeAudioMetadata` | tst_audiometadata.qml, tst_native_audio_metadata.cpp, native_install_smoke.qml | File read/write/verify/picture operations as async result maps. |
| `browser_launcher.h` | `NativeShell` | tst_native_bridge.cpp, tst_utility_parity.qml, native_install_smoke.qml | `openUrlInBrowser`. |
| `clipboard.h` | `NativeClipboard` | tst_native_bridge.cpp, native_install_smoke.qml | Worker-thread bytes hand-off. |
| `desktop_entry.h` | `NativeShell` | tst_native_bridge.cpp, tst_utility_parity.qml, native_install_smoke.qml | Desktop-entry parsing and launch metadata through the shell bridge. |
| `desktop_launch.h` | `NativeShell` | tst_native_bridge.cpp, tst_utility_parity.qml, native_install_smoke.qml | Application launch and open-with dispatch through the shell bridge. |
| `file_backup.h` | `NativeFileUtilities` | tst_native_file_utilities.cpp | Rotating backups and backup-directory resolution. |
| `file_lock.h` | `NativeFileUtilities` | tst_native_file_utilities.cpp | Nonblocking lock acquisition with held-path reporting. |
| `file_mtime_guard.h` | `NativeFileUtilities` | tst_native_file_utilities.cpp | Preserved-mtime write options instead of an RAII guard. |
| `file_scan.h` | `NativeFileUtilities` | tst_native_file_utilities.cpp | `countTextLines`, `directoryTotals`. |
| `json_store.h` | `NativeJsonStore` | tst_equalizerpresets.qml, tst_native_json_store.cpp, tst_theme_runtime.qml | Atomic object/array reads and writes as result maps. |
| `logging_network_access_manager.h` | `NativeRestClient` | tst_native_rest_client.cpp | Internal network manager used by the bridge. |
| `media_artwork.h` | `NativeImageUtils` | tst_imageutils.qml, tst_native_image_utils.cpp, native_install_smoke.qml | `drawRoundedImage` with grayscale, fallback fill and border. |
| `media_cli_utils.h` | `NativeMediaUtilities` | tst_native_media_utilities.cpp, native_install_smoke.qml | Chapter parsing, audio range filters, and asynchronous audio edits and effect rendering. |
| `media_filename_parser.h` | `NativeMediaUtilities` | tst_native_media_utilities.cpp, native_install_smoke.qml | Season/episode parsing, title cleaning, next-episode lookup. |
| `pending_network_tracker.h` | `NativeRestClient` | tst_native_rest_client.cpp | `waitForTrackedRequests` / `hasTrackedPendingRequests`. |
| `process_runner.h` | `NativeMediaUtilities / NativeGitRepository` | tst_native_media_utilities.cpp, tst_native_repository_services.cpp, native_install_smoke.qml | Bounded-lifetime process execution behind the bridges. |
| `shell_actions.h` | `NativeShell` | tst_native_bridge.cpp, tst_utility_parity.qml, native_install_smoke.qml | Open, reveal, trash, terminal and copy actions. |
| `syntax_highlighter.h` | `NativeHighlighter` | tst_native_highlighter.cpp | KSyntaxHighlighting wrapper for `CodeEditor`. |
| `thumbnail_manager.h` | `NativeAssetCache` | tst_native_asset_cache.cpp | Bounded thumbnails with byte budget; video frames via `NativeVideoFrameExtractor`. |

## QML components (106)

| Header | Surface | Tests | Notes |
|---|---|---|---|
| `async_search_picker_dialog.h` | `AsyncSearchPickerDialog` | tst_asyncsearchpickerdialog.qml, tst_commonui.qml | — |
| `audio_effects.h` | `AudioEffects` | tst_audioeffects.qml, tst_native_media_utilities.cpp, tst_qml_audio_parity.cpp | Defaults, predicates, scale conversions, mpv and FFmpeg filters, plus asynchronous file rendering. |
| `auto_save_buffer.h` | `AutoSaveBuffer` | tst_autosavebuffer.qml, tst_commonui.qml | — |
| `badge_button.h` | `Badge` | tst_viewprimitives.qml, ComponentsFixture.qml, tst_commonui.qml | Badge overlay for changed state. |
| `button_group.h` | `SegmentedButtonGroup` | tst_dialogshells.qml, tst_commonui.qml | Connected buttons sharing one border. |
| `card_action.h` | `CardDelegate` | tst_remainingcomponents.qml, tst_commonui.qml | Clickable/hoverable regions inside a card. |
| `card_delegate.h` | `CardDelegate` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `code_text_edit.h` | `CodeEditor` | tst_findbar.qml, tst_native_highlighter.cpp, native_install_smoke.qml | Line numbers and the owned find bar. |
| `code_view_dialog.h` | `CodeViewDialog` | tst_code_view_dialog.qml, tst_commonui.qml | — |
| `color_field.h` | `ColorField` | tst_colorpickerpopup.qml, tst_commonui.qml | — |
| `color_picker.h` | `ColorPickerPopup` | tst_colorpickerpopup.qml, native_install_smoke.qml, tst_commonui.qml | HSV picker with remembered custom colours. |
| `color_swatch_button.h` | `ColorSwatchButton` | tst_sweepcomponents.qml, tst_commonui.qml | — |
| `color_utils.h` | `ColorUtils` | tst_utility_api.qml, tst_commonui.qml | — |
| `column_persistence.h` | `Table` | tst_table_persistence.qml, tst_commonui.qml | `persistenceKey` plus injectable load/save/clear state. |
| `combo_box_delegate.h` | `ComboBoxDelegate` | tst_comboboxdelegate.qml, tst_commonui.qml | — |
| `compact_line_edit.h` | `TextField` | tst_additionalcomponents.qml, tst_asyncsearchpicker.qml, tst_focuscontrollers.qml | Dense variant is the default `TextField` metrics. |
| `compact_spin_box.h` | `SpinBox` | tst_spinbox.qml, ComponentsFixture.qml, ItemFixture.qml | Dense value editor. |
| `confirm_button.h` | `ConfirmButton` | tst_deletable_item_controller.qml, ItemFixture.qml, tst_commonui.qml | — |
| `context_menu.h` | `ContextMenuBuilder` | tst_contextmenus.qml, tst_commonui.qml | Pre-wired copy/open/reveal actions. |
| `debouncer.h` | `Debouncer` | tst_core_helpers.qml, tst_commonui.qml | — |
| `deletable_item_controller.h` | `DeletableItemController` | tst_deletable_item_controller.qml, tst_commonui.qml | — |
| `design_tokens.h` | `Tokens` | tst_insetpanel.qml, tst_theme_runtime.qml, tst_viewprimitives.qml | Generated design tokens. |
| `dialog_helpers.h` | `MessageDialog / ConfirmationDialog` | tst_sweepcomponents.qml, tst_commonui.qml | Shared message, confirmation and button rows. |
| `drag_auto_scroller.h` | `DragAutoScroller` | tst_dragautoscroller.qml, tst_commonui.qml | — |
| `effect_slider_popover.h` | `EffectSliderPopover` | tst_popovercomponents.qml, tst_commonui.qml | — |
| `empty_state.h` | `EmptyState` | tst_sweepcomponents.qml, tst_commonui.qml | — |
| `equalizer_button.h` | `EqualizerPanel` | tst_additionalcomponents.qml, tst_commonui.qml | Equalizer toggle inside the panel header. |
| `equalizer_panel.h` | `EqualizerPanel` | tst_additionalcomponents.qml, tst_commonui.qml | — |
| `equalizer_presets.h` | `EqualizerPresets` | tst_equalizerpresets.qml, tst_qml_audio_parity.cpp | — |
| `error_details_dialog.h` | `ErrorDetailsDialog` | tst_dialogshells.qml, tst_commonui.qml | — |
| `error_toast.h` | `ErrorToast` | tst_errortoast.qml, ItemFixture.qml, tst_commonui.qml | — |
| `escape_handler.h` | `EscapeHandler` | tst_escapehandler.qml, tst_commonui.qml | — |
| `extended_selection.h` | `ExtendedSelection` | tst_extendedselection.qml, tst_commonui.qml | — |
| `feedback_button.h` | `FeedbackButton` | tst_sweepcomponents.qml, tst_commonui.qml | — |
| `file_preview_pane.h` | `FilePreviewPane` | tst_filepreviewpane.qml, tst_commonui.qml | — |
| `filter_pill_bar.h` | `FilterPillBar` | tst_smallcontrols.qml, tst_commonui.qml | — |
| `find_bar.h` | `FindBar` | tst_findbar.qml, tst_commonui.qml | — |
| `focus_navigator.h` | `FocusNavigator` | tst_focuscontrollers.qml, tst_commonui.qml | — |
| `footer_panel.h` | `FooterPanel` | tst_viewprimitives.qml, ComponentsFixture.qml, ItemFixture.qml | — |
| `form_field.h` | `FormField` | tst_sweepcomponents.qml, tst_commonui.qml | — |
| `heatmap_grid_widget.h` | `HeatmapGrid` | tst_additionalcomponents.qml, tst_commonui.qml | Transposable colour-mapped matrix. |
| `history_completer.h` | `HistoryCompleter` | tst_additionalcomponents.qml, tst_commonui.qml | — |
| `hover_action_controller.h` | `HoverActionController` | tst_hoveractioncontroller.qml, tst_commonui.qml | — |
| `hover_popover.h` | `HoverPopover` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `in_app_toast.h` | `Toast / ToastStack` | ComponentsFixture.qml, tst_commonui.qml | In-window notifications with severity and dismissal. |
| `inline_completer.h` | `InlineCompleter` | tst_smallcontrols.qml, tst_commonui.qml | — |
| `inline_label_edit.h` | `InlineLabelEdit` | tst_additionalcomponents.qml, tst_smallcontrols.qml, tst_commonui.qml | — |
| `inset_panel.h` | `InsetPanel` | tst_insetpanel.qml, ItemFixture.qml, tst_commonui.qml | — |
| `interactive_card_delegate.h` | `BaseCardDelegate` | tst_remainingcomponents.qml, tst_commonui.qml | Card base with painted hit regions. |
| `issue_log.h` | `StatusController / IssuesDialog` | tst_dialogshells.qml, tst_statuscontroller.qml, tst_commonui.qml | Warnings and errors for status indicators. |
| `issues_dialog.h` | `IssuesDialog` | tst_dialogshells.qml, tst_commonui.qml | — |
| `item_editor_guard.h` | `ComboBoxDelegate / InlineLabelEdit` | tst_additionalcomponents.qml, tst_comboboxdelegate.qml, tst_smallcontrols.qml | In-place table editing without an RAII guard. |
| `lazy_file_tree_widget.h` | `FileTree` | tst_additionalcomponents.qml, tst_filetree.qml, tst_commonui.qml | Lazy explorer over `FileTreeModel`. |
| `lazy_reloader.h` | `LazyReloader` | tst_core_helpers.qml, tst_commonui.qml | — |
| `lru_cache.h` | `LruCache` | tst_lru_cache.qml, tst_commonui.qml | — |
| `master_detail_view.h` | `MasterDetailView` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `media_card.h` | `MediaCard` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `media_header_panel.h` | `MediaHeaderPanel` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `meter_bar.h` | `MeterBar` | tst_viewprimitives.qml, ComponentsFixture.qml, ItemFixture.qml | — |
| `model_utils.h` | `ModelUtils` | tst_searchhighlighter.qml, tst_utility_api.qml, tst_commonui.qml | Search tokens, role mapping and proxy helpers. |
| `multi_token_filter_proxy_model.h` | `MultiTokenFilterModel` | tst_multi_token_filter_model.qml, tst_commonui.qml | Every token must match a role value. |
| `navigation_history.h` | `NavigationHistory` | tst_navigationhistory.qml, tst_commonui.qml | — |
| `overlay_panel.h` | `OverlayPanel` | tst_additionalcomponents.qml, tst_commonui.qml | — |
| `panel_focus_controller.h` | `PanelFocusController` | tst_focuscontrollers.qml, tst_commonui.qml | — |
| `path_completer.h` | `PathCompleter` | tst_pathcontrols.qml, tst_commonui.qml | — |
| `path_input_row.h` | `PathInputRow` | tst_pathcontrols.qml, tst_commonui.qml | — |
| `path_list_editor.h` | `PathListEditor` | tst_pathcontrols.qml, tst_commonui.qml | — |
| `persisted_splitter.h` | `SplitterView` | ItemFixture.qml, tst_commonui.qml | Pane sizes restored through the view state hooks. |
| `persistent_menu.h` | `PersistentMenu` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `popover_card.h` | `PopoverCard` | tst_popovercomponents.qml, tst_commonui.qml | — |
| `preview_dialog.h` | `PreviewDialog` | tst_previewdialog.qml, tst_commonui.qml | — |
| `query_sequence.h` | `QuerySequence` | tst_core_helpers.qml, tst_commonui.qml | — |
| `resizable_text_edit.h` | `ResizableTextArea` | tst_additionalcomponents.qml, tst_commonui.qml | Prefers the height left over by the layout. |
| `row_selection_delegate.h` | `ListItem` | tst_viewprimitives.qml, ComponentsFixture.qml, tst_commonui.qml | Rounded row highlight. |
| `score_badge.h` | `ScoreBadge` | tst_utility_api.qml, tst_viewprimitives.qml, ComponentsFixture.qml | — |
| `search_bar.h` | `SearchField` | tst_focuscontrollers.qml, tst_searchlistcontroller.qml, ItemFixture.qml | Grammar prefixes and inline completion. |
| `search_filter_header.h` | `SearchFilterHeader` | tst_searchfilterheader.qml, ItemFixture.qml, tst_commonui.qml | — |
| `search_help_popover.h` | `SearchHelpPopover` | tst_searchhelppopover.qml, tst_commonui.qml | — |
| `search_highlighter.h` | `SearchHighlighter` | tst_searchhighlighter.qml, SearchHighlightFixture.qml, tst_commonui.qml | — |
| `search_line_edit.h` | `SearchField` | tst_focuscontrollers.qml, tst_searchlistcontroller.qml, ItemFixture.qml | Debounced search input. |
| `search_list_controller.h` | `SearchListController` | tst_searchlistcontroller.qml, tst_commonui.qml | — |
| `searchable_item_picker_dialog.h` | `SearchableItemPicker` | tst_asyncsearchpicker.qml, tst_commonui.qml | Debounced picker with key/display selection. |
| `selection_keeper.h` | `SelectionKeeper` | tst_selectionkeeper.qml, tst_commonui.qml | — |
| `settings_dialog_base.h` | `SettingsDialog` | tst_dialogshells.qml, tst_commonui.qml | Shared settings shell; `UiSettingsDialog` for scale. |
| `shortcut_help_dialog.h` | `ShortcutHelpDialog` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `shortcut_map.h` | `ShortcutMap` | tst_shortcutmap.qml, tst_commonui.qml | — |
| `small_button.h` | `Button` | tst_dialogshells.qml, tst_extendedstandardcontrols.qml, tst_remainingcomponents.qml | Compact size variant. |
| `snapshot_undo_command.h` | `UndoController` | tst_undocontroller.qml, tst_commonui.qml | Snapshot-based undo entries. |
| `splitter.h` | `SplitterView` | ItemFixture.qml, tst_commonui.qml | Grip look and shared divider theme. |
| `standard_list_item_delegate.h` | `ListItem` | tst_viewprimitives.qml, ComponentsFixture.qml, tst_commonui.qml | Presentation roles and the painted row. |
| `state_history.h` | `StateHistory` | tst_statehistory.qml, tst_commonui.qml | — |
| `status_controller.h` | `StatusController` | tst_statuscontroller.qml, tst_commonui.qml | — |
| `style_contract.h` | `Tokens` | tst_insetpanel.qml, tst_theme_runtime.qml, tst_viewprimitives.qml | Dynamic style properties as token bindings. |
| `tab_widget.h` | `TabBar / TabPane` | ComponentsFixture.qml, ItemFixture.qml, TabsFixture.qml | Tab bar with inset close buttons and content pane. |
| `table_action_column.h` | `TableActionColumn` | tst_remainingcomponents.qml, tst_commonui.qml | — |
| `table_widget.h` | `Table` | tst_table_persistence.qml, tst_commonui.qml | Hover row highlight, flexible columns, inline editors. |
| `tag_chip_editor.h` | `TagChipEditor` | tst_tagchipeditor.qml, ItemFixture.qml, tst_commonui.qml | — |
| `tag_popup.h` | `TagChipEditor` | tst_tagchipeditor.qml, ItemFixture.qml, tst_commonui.qml | Selected-first popup ordering. |
| `template_completer.h` | `TemplateCompleter` | tst_templatecompleter.qml, tst_commonui.qml | — |
| `text_popover.h` | `TextPopover` | tst_popovercomponents.qml, tst_commonui.qml | — |
| `theme.h` | `Theme` | tst_additionalcomponents.qml, tst_clickable_affordances.qml, tst_colorpickerpopup.qml | — |
| `undo_controller.h` | `UndoController` | tst_undocontroller.qml, tst_commonui.qml | — |
| `undo_toast.h` | `UndoToast` | tst_additionalcomponents.qml, tst_smallcontrols.qml, tst_commonui.qml | — |
| `unsaved_changes.h` | `UnsavedChangesDialog` | tst_dialogshells.qml, tst_commonui.qml | Save/discard/cancel choice. |
| `waveform_bar.h` | `WaveformBar` | tst_waveformbar.qml, ItemFixture.qml, tst_commonui.qml | — |
| `window_chrome.h` | `ClientWindowChrome` | ComponentsFixture.qml, tst_commonui.qml | Themed client titlebar for eligible windows. |

## QML helper modules (4)

| Header | Surface | Tests | Notes |
|---|---|---|---|
| `date_utils.h` | `DateUtils` | tst_utility_parity.qml, tst_commonui.qml | UTC calendar-day helpers. |
| `path_utils.h` | `PathUtils` | tst_utility_parity.qml, tst_commonui.qml | `~`, `$VAR`, `file://` and canonicalisation stages; native lookup for process variables with injectable overrides. |
| `tag_names.h` | `TagNames` | tst_utility_parity.qml, tst_commonui.qml | Normalisation and stable case-insensitive sorting. |
| `tree_utils.h` | `TreeUtils` | tst_utility_parity.qml, tst_commonui.qml | Chain compression and ignore-pattern compilation. |

## C++/widget only (25)

| Header | Reason |
|---|---|
| `app_bootstrap.h` | `main()` concern of each C++ app; QML hosts own their own bootstrap. |
| `app_config.h` | Revision-guarded INI config; QML hosts use `NativeJsonStore` JSON configs. |
| `async_task.h` | Template helper compiled into C++ consumers; no QML value boundary. |
| `audio_engine.h` | QWidget-only surface; QML apps use the rewritten CommonUi component instead. |
| `code.h` | Umbrella header. |
| `core.h` | Umbrella header. |
| `file_classification.h` | QWidget-only surface; QML apps use the rewritten CommonUi component instead. |
| `file_preview_audio_provider.h` | QWidget-only surface; QML apps use the rewritten CommonUi component instead. |
| `gtest_gui_printers.h` | Test-only diagnostics. |
| `gtest_printers.h` | Test-only diagnostics. |
| `heap_footprint.h` | Allocator tuning for one-off loads in C++ processes. |
| `icons.h` | QIcon resolution for widget apps; QML hosts use theme image providers. |
| `ini_document.h` | Ordered INI reader for `.conf` files; QML uses `NativeJsonStore`. |
| `job_queue.h` | C++ thread-pool generations; QML uses `NativeAssetCache`/`NativeMediaUtilities`. |
| `media.h` | Umbrella header. |
| `perf_timer.h` | Scoped instrumentation compiled into C++ code. |
| `prelude.h` | Precompiled-header convenience header. |
| `proxy_style.h` | The shared QStyle for widget apps. |
| `qt_queued_callable.h` | C++ callable helper for `QMetaObject::invokeMethod`. |
| `reorder_mime.h` | Drag MIME payload for C++ models; QML drags use model roles. |
| `session_journal.h` | Crash-recovery journal of C++ windows; QML hosts use `AutoSaveBuffer`. |
| `shutdown_signal_watcher.h` | Signal forwarding installed by each C++ `main()`. |
| `single_instance.h` | Local-socket single-instance guard owned by each C++ app. |
| `ui.h` | Umbrella header. |
| `widgets.h` | Umbrella header for the widget set. |
