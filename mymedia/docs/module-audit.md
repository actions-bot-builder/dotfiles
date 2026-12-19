# mymedia module audit

Where each mymedia module belongs, which shared `common-qt` contracts it uses,
and what to re-check after a change. App-local bases stay with the feature that
owns their content and actions. Move a component to `common-qt` when it has a
stable contract beyond this app.

Update this table when a module gains or loses a shared base.

## Shared extractions

| Contract | Lives in | Replaces | Consumers |
|---|---|---|---|
| `CommonUi::Dates` (`date_utils.h`) | `libs/common-qt/src/core/date_utils.cpp` | deleted `src/core/dates.*` | `core/models.h`, `kindlelibrary`, `seriesgraphmodel`, `watchlistpoller`, `itemdetails*`, `watchlistrule*` |
| `CommonUi::ScoreBadge` (`score_badge.h`) | `libs/common-qt/src/ui/score_badge.cpp` | deleted `setScoreBadge()`/`createScoreBadge()` from `core/styles.h` | `itemdetails*`, `relatedtitlesdialog`, `recommendationsdialog`, `style-debugger` ratings tab |
| `CommonUi::PerfTimer` (`perf_timer.h`) | `libs/common-qt/src/core/perf_timer.cpp` | deleted `src/core/perf.h` | `watchlistcache`, `watchlistclient`, `watchlistmodel*`, `watchlistwidget`, `itemdetails*`, `inlinewatchorder*` |
| `CommonUi::Text::compactCount` (`text_utils.h`) | `libs/common-qt/src/core/text_utils.cpp` | deleted local `compactVoteCount()` in `relatedtitlesdialog.cpp` | `itemdetails*`, `relatedtitlesdialog` |
| `CommonUi::Text::formatClockSeconds` (`text_utils.h`) | `libs/common-qt/src/core/text_utils.cpp` | deleted clock math in `streamdialog_detail::humanPosition` | `streamdialog*` |
| `CommonUi::PathUtils::formatBytes` (`path_utils.h`) | `libs/common-qt/src/core/path_utils.cpp` | deleted `streamdialog_detail::humanSize` | `streamdialog*` |
| `CommonUi::RecentValues` (`recent_values.h`) | `libs/common-qt/src/core/recent_values.cpp` | deleted torrent-search JSON list code in `streamdialog_internal.h` | `streamdialog*`; gitgui `RepoHistory` |
| `CommonUi::MediaCard` (`media_card.h`) | `libs/common-qt/src/media/media_card.cpp` | deleted `catalogue/cataloguemediacard.*` | `RelatedTitleCard`, `RecommendationCard` |
| Repository update/contract support | `libs/dotfiles-qt` | moved `AppUpdater`, `VersionChecker`, `ContractRevision`, `UpdateNotice`, and `UpdateLogDialog` out of CommonQt | `mymedia`, `musicplayer`, `zettelkasten-app` |

The app keeps only `MYMEDIA_PERF` as its opt-in switch; the timer itself is
shared. `ScoreBadge` owns score coloring, while MyMedia formats provider name,
season, and vote count. The `score-badges`, `formatted-score-badges` and
`meters` snapshots in `common-qt`, plus the "Score Badges && Meters" tabs in
both style debuggers, cover those rendering contracts. Watchlist revision SSE
handling is MyMedia-owned because its event shape and reconnect policy have one
consumer.

## Modules

### `catalogue/`

| Family | Owns | Shared base | Verdict |
|---|---|---|---|
| `addshowdialog.*` | Search-and-add flow across video/book/manga/novel/game. | `AsyncSearchPickerWidget`, `TabWidget`, `TagChipEditor` | app-specific orchestration |
| `relatedtitlesdialog.*` | Related-title cards and relation filters. | `MediaCard`, `NetworkImageCache`, `EmptyState`, `MediaHeaderPanel`, `ScoreBadge`, `SmallButton` | app-specific |
| `recommendationsdialog.*` | AniList recommendation cards; membership and target URLs come from the daemon. | `MediaCard`, `NetworkImageCache`, `EmptyState`, `MediaHeaderPanel`, `ScoreBadge` | app-specific |

### `core/`

| Family | Owns | Shared base | Verdict |
|---|---|---|---|
| `config.*` | On-disk keys shared with `watchlistd`; additive-only contract. | `AppConfigBase`, `JsonStore` | app-specific data contract |
| `settingsmanager.*` | Ignored-folder list with merge-on-write. | `JsonStore` | app-specific |
| `settingsdialog.*` | Settings tabs and field wiring. | `SettingsDialogBase`, `PathInputRow`, `PathListEditor`, `ResizableTextEdit`, `UiScaleSelector` | app-specific tabs |
| `contractgate.*` | Refuses a build whose stamped contract revision differs from origin. | `DotfilesQt::ContractRevision` | app-specific |
| `watchlistcache.*` | Offline cache and the durable outbox schemas. | `JsonStore` (file layout), `PerfTimer` | app-specific schema |
| `models.h` | `MediaItem` and provider result models. | `Dates`, `JsonStore`, `MediaFilenameParser`, `TagNames`, `Text` | domain model |
| `dates.*`, `perf.h` | — | moved to `common-qt` | deleted |
| `styles.h` | Theme alias shim used across the app. | `theme.h`, `createTagBadge` | app-side shorthand only |
| `main.cpp`, `mainwindow.*` | Process bootstrap, tabs, window state, update notice. | `AppBootstrap` pattern, `WindowStateSaver`, `PendingNetworkTracker`, `DotfilesQt::UpdateNotice` | app-specific |
| `imdbapi.*`, `openlibraryclient.*`, `anilistmodels.h` | Provider clients and wire models. | `ApiErrorInfo`, `QuerySequence`, `NetworkImageCache` | app-specific |
| `ipccommand.h` | IPC payload. | — | app-specific |

### `library/`

| Family | Owns | Shared base | Verdict |
|---|---|---|---|
| `bookmarkservice.*`, `bookmarkbridgeclient.*`, `bookmarkoutbox.*`, `bookmarkoperation.*` | Shared profile-aware Chrome bridge, per-host shared JSONL operation journal, retries and snapshot reconciliation for both bookmark UIs. | `ChromiumBookmarks`, `JsonStore`, `AsyncTask` | one application-owned service; only origin-host/profile events dispatch; Chrome Sync carries bookmark state |
| `bookmarkmodel.*`, `bookmarkdelegate.*`, `bookmarkviewerwidget.*` | Chrome bookmark list, filter header, detail pane and user actions. | `EntityListModel`, `StandardListItemDelegate`, `SearchFilterHeader` | view delegates mutations to `BookmarkService` |
| `bookmarkcandidates.*`, `bookmarkimportdialog*`, `bookmarkimportdialogpreview.cpp` | Pure media candidate extraction; dialog preview, tags, source bookmark identities and import actions. | `ChromiumBookmarks`, `MediaHeaderPanel`, `TagChipEditor`, `PreviewDialog`, `Splitter`, `ContextMenu` | candidate grouping uses IMDb media identity while source deletions retain Chrome instance identity |
| `kindlelibrary.*`, `kindleimportdialog.*`, `posterreviewdialog.*` | SSH reads, KOReader progress, cover review. | `Dates` | app-specific |

### `media/`

| Family | Owns | Shared base | Verdict |
|---|---|---|---|
| `foldermanager.*` | Marked-folder lookup and nearest-surviving ancestor. | `JsonStore`, `FileLock` | app-specific |
| `historyloader.*`, `historymodel.*`, `historydelegate.*`, `historyentry.h` | mpv log parsing and history rows. | `StandardListItemDelegate`, `MultiTokenFilterProxyModel`, `ThumbnailManager`, `PathUtils` | app-specific parser |
| `mediatreemodel.*`, `mediatreewidget.*`, `mediatreedelegate.*`, `mediatreepopup.*` | Marked-folder tree, incomplete-file scan, popup. | `FileTreeModel`, `ThumbnailManager`, `OverlayPanel`, `SearchHighlighter` | app-specific node state |
| `mpvbrowserwidget*` | Playback browser and its history tab. | `SearchFilterHeader`, `AsyncTask`, `ThumbnailManager` | app-specific |
| `playbackresolver.*`, `torrent*.{h,cpp}` | Release resolution, torrent stream client and resume. | `MediaFilenameParser`, `MediaCliUtils` | app-specific; the resolver stays in the app (see its header) |
| `streamdialog*` | Magnets/assignments/files window. | `JsonStore`, theme, dialogs | app-specific |

### `watchlist/`

| Family | Owns | Shared base | Verdict |
|---|---|---|---|
| `watchlistclient*`, `watchlistgateway.*`, `watchlistrevisionstream.*` | API access, cache, outbox, playlists, watch orders, watchlist revision events. | MyMedia-owned `WatchlistRevisionStream`, `PendingNetworkTracker`, `LoggingNetworkAccessManager`, `PerfTimer`, `ApiErrorInfo` | app-specific protocol |
| `watchlistmodel*` | Filterable/sortable item model and drag reorder. | `MultiTokenFilterProxyModel`, `ModelUtils`, `ReorderMime`, `PerfTimer` | app-specific roles |
| `watchlistwidget*` | Main window: master/detail, toolbar, selection, actions. | `MasterDetailView`, `StatusController`, `FocusNavigator`, `SelectionKeeper`, `FilterPillBar`, `IssueLog`, `NavigationHistory`, `LazyReloader` | app-specific composition |
| `watchlistdaemonstatus.*`, `watchlistpoller.*` | Health/LAN polling and issue-log mirroring. | `IssueLog`, `Dates`, `JsonStore` | app-specific |
| `watchlistrule*`, `rulebuilder*`, `watchlistwording.*` | Rule DSL, editor, preview and wording. The daemon evaluates rules and returns derived badge/priority fields on item responses; the local engine is the offline and optimistic fallback. | `TableWidget`, `TableActionColumn`, `SnapshotUndoCommand`, `TemplateCompleter`, `ColorSwatchButton`, `Dates`, `JsonStore` | app-specific DSL |
| `seriesgraph*` | IMDb-to-AniList resolution, heatmap, search popover. | `HeatmapGridWidget`, `AsyncSearchPickerWidget`, `ConfirmButton`, `NetworkImageCache` | app-specific |
| `inlinewatchorder*`, `watchorder*` | Inline and dialog watch-order tables. | `TableWidget`, `TableActionColumn`, `ComboBoxDelegate`, `SearchableItemPickerDialog`, `EmptyState`, `PerfTimer` | app-specific |
| `itemdetails*` | Details pane, preview frame, playlists. | `AutoSaveBuffer`, `JobQueue`, `AsyncVideoFrameExtractor`, `HoverActionController`, `TextPopover`, `InlineLabelEdit`, `PreviewDialog` | app-specific |
| `itemdetails*` badge row | Formats IMDB and AniList score text, season, and compact vote count. | `ScoreBadge`, `Text::compactCount` | app formatting over shared rendering |
| `mediaissuesdialog.*` | Daemon media issues with ignore/re-check. | `EmptyState` | app-specific actions |
| `watchlistrowmenu.*`, `watchlistwidgetdialogs.cpp`, `untrackedmediadialog.*` | Row context menu, secondary dialogs. | `PersistentMenu`, `CodeViewDialog`, `BrowserLauncher` | app-specific |

## Tests

Run through CTest; do not execute binaries directly.

| Suite | Covers | Notes |
|---|---|---|
| `watchlist_core_test.cpp` | Client/cache/outbox, offline edits, events. | executable spec for `watchlistclient*` |
| `watchlist_client_test.cpp` | Client against a mock daemon, cache reconciliation, SSE recovery. | |
| `watchlist_widget_test.cpp` | Widget interactions, selection, keyboard, playback, field-specific search highlights. | `searchTermsReachTheListDelegatesAndOnlyLatestDimsUpToDate` keeps field-only and combined terms with their painted title or notes; `widgetRefreshesOnSseStateChange` counts only the collection request. |
| `watchlist_details_test.cpp` | Details pane, add-show, related-title and recommendation cards. | `notesRefreshKeepsCaretAndSelectionFlushesToPreviousItem` protects same-item cursor position and selection ownership; `notesAutosaveFlushOnImmediateNavigationOrSelectionChange` covers the disk flush. |
| `watchlist_mutations_test.cpp` | Create/patch/delete/restore and optimistic rows. | |
| `watch_order_test.cpp`, `series_graph_test.cpp` | Watch-order tables and heatmap. | |
| `rules_test.cpp`, `general_test.cpp`, `media_test.cpp` | DSL, config, media parsing. | |
| `torrent_stream_test.cpp`, `playback_path_fuzz_test.cpp` | Torrent/resume handlers and fuzz smoke. | |
| `bookmarks_test.cpp`, `kindle_test.cpp` | Bookmark model/viewer; Kindle import/review. | |
| `media_issues_test.cpp`, `watchlist_contract_test.cpp`, `watchlist_api_models_test.cpp` | Issues dialog, daemon contract, wire payloads. | |
| `watchlist_perf_test.cpp` | Bounded enrichment. | |
| `watchlist_cache_domain_test.cpp` | Cache store seam and file path. | gtest |
| `date_utils_test.cpp` (common-qt) | ISO/TBA date parsing. | moved from `dates_domain_test.cpp`; Qt Test, data-driven |

## Verification checklist

Every module is covered by one of the suites below; run the module's suite while
working and the full set before handing back.

| Module | Suites | Also check |
|---|---|---|
| `catalogue/` (adds, related, recommendations) | `general-test`, `watchlist-widget-test` (related/recommendation buttons) | `compactCount` in shared `component-helpers-test` |
| `core/` (config, cache, models, contract gate) | `general-test`, `watchlist-core-test`, `watchlist-api-models-test`, `watchlist-contract-test`, `watchlist-cache-domain-test` | `docs/repo-map.tsv`, contract revision |
| `library/` (bookmarks, Kindle) | `bookmarks-test`, `kindle-test` | import dialogs previews |
| `media/` (folders, history, tree, stream dialog) | `media-test`, `torrent-stream-test`, `playback-path-fuzz-test` | `streamdialog*` size formatting |
| `watchlist/` (client, model, widget, rules, orders, details) | `watchlist-core-test`, `watchlist-client-test`, `watchlist-mutations-test`, `watchlist-widget-test`, `watchlist-details-test`, `watchlist-perf-test`, `rules-test`, `watch-order-test`, `series-graph-test`, `media-issues-test` | SSE, offline outbox, provider scores |

Cross-cutting checks:

The checked entries below preserve results from the original module audit.
Some aggregate target names in that record have since moved; use current target
names from the owning Makefiles for new work.

- [x] `make -C libs/common-qt test` (53 C++ suites and Python widget bindings, including pixel/snapshot tests)
- [x] `make -C libs/common-qt package-smoke` (staged install, public header and style-plugin consumer)
- [x] `make -C libs/dotfiles-qt test` (3 moved repository-support suites)
- [x] `make -C style-debugger test` (gallery, showcase, theme editor)
- [x] `make -C style-debugger-py test` (Python bindings and gallery snapshot)
- [x] `make -C mymedia test` (18 QtTest targets plus the configured domain GTest; 19 entries)
- [x] Generated CMake source list, CommonQt API docs, C++ JSON field inventory,
      and repository map (the historical aggregate `make lint-cpp`; current
      checks are `make -C libs/common-qt check-sources check-docs`,
      `python3 scripts/gen-cpp-json-fields.py --check`, and
      `make check-repo-map`)
- [x] `make -C watchlistd test-race`, `make -C watchlistd fmt`, `go vet ./...`, and `golangci-lint run ./...`
- [x] `make -C watchlistd test` (passed as the final verification)

When a module gains a shared base:

- [ ] Move the behavior to `common-qt`, with its test beside it.
- [ ] Delete the app-local copy (no forwarding shim).
- [ ] Add a style snapshot if it paints; update `update-snapshots` once reviewed.
- [ ] Add it to the `style-debugger` and `style-debugger-py` galleries in the same tab.
- [ ] Run `make -C libs/common-qt generate-sources` and
      `make -C libs/common-qt docs`.

## Test-quality pass

Each suite is reviewed for these before it counts as verified:

- [ ] Asserts behavior the user can observe, not a mirror of the implementation
      or a duplicated production constant.
- [ ] Waits on observable state (`QSignalSpy`, `QTRY_*`, server request count),
      never a fixed sleep for synchronization.
- [ ] Drives the real object under test: no wiring assertions that would pass
      with the production code deleted, no mock of the thing being tested.
- [ ] Hermetic: temporary directories, `MockHttpServer`, no real daemon,
      browser, clipboard, notifications or `~/.config/mymedia`.
- [ ] Failure names the property that broke, so a red run points at the cause.

Suites that still contain fixed waits (review, do not assume they are wrong):
`media-test`, `torrent-stream-test`, `watchlist-perf-test`,
`watchlist-series-graph-test`, `watchlist-client-test`,
`watchlist-watch-order-test`, `watchlist-widget-test`,
`watchlist-core-test`, `watchlist-details-test`.

## Provider scores

IMDb and AniList scores are derived data: the daemon caches them per machine
(`item_ratings.json` under the provider-check cache) and overlays them on
`MediaItem` responses, refreshed on the provider-check cycle. They are not
journaled and never move the revision; `apiItems()` may not be treated as a
place to persist a response field. Each provider is independent, and an absent
score hides only its own badge. The app renders what it receives: opening a
title costs no provider call.
