# mymedia refactor checklist

Review checklist for the app/common-qt boundary. Use it to find the owner of a
behavior, the suite that proves it, and the build step that catches a stale
inventory. `module-audit.md` records the per-family consumer map; this file is
the verification order.

## Boundary rule

A behavior moves to `libs/common-qt` only when it has a stable contract that is
not MyMedia policy. App-owned content, labels, workflows and wire schemas stay
here. A moved component keeps its behavior test beside it, and a painted one
also gets a component snapshot and a C++/PySide6 gallery example.

## Shared contracts added in this pass

| Contract | Header | Replaces | Consumers |
|---|---|---|---|
| `CommonUi::RecentValues` | `common-qt/recent_values.h` | `streamdialog_detail::torrentSearchHistory` / `rememberTorrentSearch` JSON list; gitgui `RepoHistory` JSON list | MyMedia torrent search, gitgui repository history |
| `CommonUi::Text::formatClockSeconds` | `common-qt/text_utils.h` | `streamdialog_detail::humanPosition` clock math | MyMedia stream dialog |
| `CommonUi::MediaCard` | `common-qt/media_card.h` | deleted `catalogue/cataloguemediacard.*` | `RelatedTitleCard`, `RecommendationCard` |
| `CommonUi::PathUtils::formatBytes` | `common-qt/path_utils.h` | deleted `streamdialog_detail::humanSize` | MyMedia torrent file sizes |

`Text::stripHtml` replaces the deleted `cleanHtmlSummary` forwarding shim in
`core/models.h`.

## Modules

| Module | Files | Shared base | Owning suite | Status |
|---|---|---|---|---|
| `catalogue/` add flow | `addshowdialog.*` | `AsyncSearchPickerWidget`, `TabWidget`, `TagChipEditor`, `Text::stripHtml` | `general-test`, `watchlist-details-test` | reviewed; app-specific orchestration |
| `catalogue/` related and recommendations | `relatedtitlesdialog.*`, `recommendationsdialog.*`, `cataloguepostercache.*` | `MediaCard`, `MediaHeaderPanel`, `EmptyState`, `ScoreBadge`, `NetworkImageCache` | `watchlist-details-test` | migrated card shell to `MediaCard`; poster cache stays app-local policy |
| `core/` config and settings | `config.*`, `settingsmanager.*`, `settingsdialog.*` | `AppConfigBase`, `JsonStore`, `SettingsDialogBase`, path rows/editor | `general-test` | reviewed; app-specific keys and tabs |
| `core/` models | `models.h`, `anilistmodels.h` | `Dates`, `MediaFilenameParser`, `TagNames`, `Text` | `general-test`, `watchlist-api-models-test` | reviewed; item contract stays app-owned |
| `core/` bootstrap | `main.cpp`, `mainwindow.*`, `ipccommand.h` | `AppBootstrap`, `WindowStateSaver`, `PendingNetworkTracker`, `dotfiles-qt` | `general-test` | reviewed |
| `core/` providers | `imdbapi.*`, `openlibraryclient.*` | `ApiErrorInfo`, `QuerySequence`, `NetworkImageCache` | `general-test` | reviewed |
| `core/` contract and cache | `contractgate.*`, `watchlistcache.*` | `dotfiles-qt` contract revision, `JsonStore` | `watchlist-contract-test`, `watchlist-cache-domain-test` | reviewed |
| `library/` bookmarks | `bookmarkservice.*`, `bookmarkbridgeclient.*`, `bookmarkoutbox.*`, `bookmarkoperation.*`, `bookmarkmodel.*`, `bookmarkdelegate.*`, `bookmarkviewerwidget.*`, `bookmarkcandidates.*`, `bookmarkimportdialog*` | `ChromiumBookmarks`, `JsonStore`, `AsyncTask`, `EntityListModel`, `StandardListItemDelegate`, `SearchFilterHeader`, `PreviewDialog`, `TagChipEditor` | `bookmarks-test` | one app-owned service handles both UIs; source deletions retain Chrome profile and bookmark instance identity |
| `library/` Kindle | `kindlelibrary.*`, `kindleimportdialog.*`, `posterreviewdialog.*` | `Dates`, shared dialogs/lists | `kindle-test` | reviewed; SSH and KOReader parsing stays app-owned |
| `media/` folders and tree | `foldermanager.*`, `mediatreemodel.*`, `mediatreewidget.*`, `mediatreedelegate.*`, `mediatreepopup.*` | `FileTreeModel`, `ThumbnailManager`, `OverlayPanel`, `SearchHighlighter` | `media-test` | reviewed |
| `media/` history and browser | `historyloader.*`, `historymodel.*`, `historydelegate.*`, `historyentry.h`, `mpvbrowserwidget*` | `StandardListItemDelegate`, `MultiTokenFilterProxyModel`, `AsyncTask`, `ThumbnailManager` | `media-test` | reviewed |
| `media/` playback resolution | `playbackresolver.*` | `MediaFilenameParser`, `MediaCliUtils` | `media-test`, `playback-path-fuzz-test` | reviewed; resolver has no second consumer |
| `media/` torrents and stream dialog | `torrent*.*`, `streamdialog*`, `streamassignments.*` | `RecentValues`, `Text::formatClockSeconds`, `PathUtils::formatBytes`, `JsonStore`, `MediaFilenameParser` | `torrent-stream-test` | migrated history/clock/size formatting |
| `watchlist/` client | `watchlistclient*`, `watchlistgateway.*`, `watchlistapicall.*`, `watchlistrevisionstream.*` | `PendingNetworkTracker`, `LoggingNetworkAccessManager`, `PerfTimer`, `ApiErrorInfo` | `watchlist-core-test`, `watchlist-client-test`, `watchlist-mutations-test` | reviewed; cache/outbox ordering stays together |
| `watchlist/` model | `watchlistmodel*`, `watchlistmodels.*`, `relateditemsmodel.*`, `relateditemsdelegate.*` | `MultiTokenFilterProxyModel`, `ModelUtils`, `ReorderMime`, `PerfTimer` | `watchlist-core-test`, `watchlist-widget-test` | reviewed; roles are app-owned |
| `watchlist/` widget | `watchlistwidget*`, `watchlistrowmenu.*`, `untrackedmediadialog.*` | `MasterDetailView`, `StatusController`, `FocusNavigator`, `SelectionKeeper`, `FilterPillBar`, `IssueLog`, `NavigationHistory`, `LazyReloader` | `watchlist-widget-test` | reviewed; composition stays app-owned |
| `watchlist/` details | `itemdetailswidget*`, `mediaissuesdialog.*` | `AutoSaveBuffer`, `JobQueue`, `AsyncVideoFrameExtractor`, `HoverActionController`, `TextPopover`, `InlineLabelEdit`, `ScoreBadge` | `watchlist-details-test`, `media-issues-test` | reviewed |
| `watchlist/` rules | `watchlistrule*`, `rulebuilder*`, `watchlistruleschema.*`, `watchlistwording.*` | `TableWidget`, `TableActionColumn`, `SnapshotUndoCommand`, `TemplateCompleter`, `ColorSwatchButton` | `rules-test` | reviewed; DSL schema stays the single source of truth |
| `watchlist/` watch order | `watchorder*`, `inlinewatchorder*`, `watchordermodels.*`, `watchordertable.*` | `TableWidget`, `ComboBoxDelegate`, `SearchableItemPickerDialog`, `EmptyState`, `PerfTimer` | `watchlist-watch-order-test` | reviewed |
| `watchlist/` series graph | `seriesgraph*`, `tvmazesyncdialog.*` | `HeatmapGridWidget`, `AsyncSearchPickerWidget`, `ConfirmButton`, `NetworkImageCache` | `watchlist-series-graph-test` | reviewed |
| `watchlist/` daemon status | `watchlistdaemonstatus.*`, `watchlistpoller.*` | `IssueLog`, `Dates`, `JsonStore` | `watchlist-widget-test` | reviewed |
| Generated client | `src/gen/**` | `openapi.yaml` | `watchlist-api-models-test`, `watchlist-contract-test` | generated; never hand-edited |

## Test suites

| CTest target | Source | Covers | Quality notes |
|---|---|---|---|
| `general-test` | `general_test.cpp` | config, settings, providers, bootstrap helpers, media tag normalization | `normalizesTagsForMediaItems` checks normalized API round-trips and model rows; broad mixed suite, split only if a failure stops being local |
| `media-test` | `media_test.cpp` | folders, tree, history, browser | only Qt's double-click interval wait remains; it is the fixture, not synchronization |
| `torrent-stream-test` | `torrent_stream_test.cpp` | torrent metadata, resume, stream dialog | dialog/layout waits are `qWaitForWindowExposed`/`QTRY_*`; size assertion uses shared `formatBytes` (`2.9 KB`) |
| `playback-path-fuzz-test` | `playback_path_fuzz_test.cpp` | resolver properties | deterministic, no fixed waits |
| `bookmarks-test` | `bookmarks_test.cpp` | bookmark model, shared service, durable outbox, viewer, Watchlist import | covers transactional queue persistence, profile-aware recovery, correlated late responses, bookmark instance deduplication, import-and-delete only after confirmed Watchlist success, candidate parsing and provider genre merge |
| `kindle-test` | `kindle_test.cpp` | KOReader parsing, SSH import, review | reviewed |
| `rules-test` | `rules_test.cpp` | rule DSL, schema, builder, wording | large; field lists come from the schema |
| `watchlist-core-test` | `watchlist_core_test.cpp` | client cache/outbox/events, SSE | waits on request counts and model state |
| `watchlist-api-models-test` | `watchlist_api_models_test.cpp` | wire-to-domain field inventory | now included in `mymedia-tests` |
| `watchlist-client-test` | `watchlist_client_test.cpp` | client against mock daemon | request hand-off uses `QTRY_*`; remaining waits assert the absence of a debounced or duplicate request |
| `watchlist-widget-test` | `watchlist_widget_test.cpp` | widget interactions, selection, playback, field-specific highlights | `searchTermsReachTheListDelegatesAndOnlyLatestDimsUpToDate` verifies title-only, notes-only, combined and ignored related terms; two bounded waits assert no late cover search |
| `watchlist-mutations-test` | `watchlist_mutations_test.cpp` | create/patch/delete/restore | reviewed |
| `watchlist-series-graph-test` | `series_graph_test.cpp` | IMDb-to-AniList graph, heatmap | waits that are debounce/cancel behavior are labeled as such; state waits use `QTRY_*` |
| `watchlist-watch-order-test` | `watch_order_test.cpp` | watch-order tables | mutation waits use `QTRY_*`; unchanged-row checks use one event pass |
| `watchlist-details-test` | `watchlist_details_test.cpp` | details pane, catalogue cards | `notesRefreshKeepsCaretAndSelectionFlushesToPreviousItem` verifies same-item caret preservation and edit ownership after selection; only the blocked `flock` case keeps a bounded wait |
| `watchlist-perf-test` | `watchlist_perf_test.cpp` | bounded enrichment | `clientCoalescesRapidRevisions` requires one in-flight request plus one coalesced follow-up and asserts the newest response wins |
| `watchlist-contract-test` | `watchlist_contract_test.cpp` | daemon contract fixtures | reviewed |
| `media-issues-test` | `media_issues_test.cpp` | issues dialog actions | `testMediaIssuesButtonAndDialog` shows the dialog, checks the visible issue title, and verifies Unignore emits the selected ID and state |
| `mymedia-domain-gtest` | `watchlist_cache_domain_test.cpp` | cache store seam | `SaveReportsAFailedFileStoreWrite` drives the real QSaveFile path with a file blocking its parent; mock-store cases still cover deterministic failure paths |

Fuzz smoke targets (`mymedia-fuzz-*`) are conditional on
`DOTFILES_ENABLE_FUZZERS`; `tests/api_sanity_checks.py` is a live-network check
and is not part of the default run.

## Test-quality gate

Before a suite counts as verified, check:

- The test drives production code and asserts an observable effect, invariant,
  edge case or regression, not a duplicated constant.
- Async work waits on a signal, request count or `QTRY_*`, not a fixed sleep,
  unless elapsed time is the behavior under test.
- Fixtures use `TestEnvironment`/`WidgetHarness`/`MockHttpServer` and temp dirs;
  no real config, daemon, clipboard, browser or notifications.
- A failure names the property that broke.

The synchronization sweep replaced fixed sleeps with `QTRY_*`,
`qWaitForWindowExposed`, signal spies, or request counts in MyMedia and
CommonQt. The remaining `qWait` calls are deliberate: debounce/cancel windows,
"no request was sent" absence checks, a blocked `flock`, toast/meter timers, and
JobQueue concurrency timing. Each such case says what elapsed time proves;
none is used to wait for a state that has an observable signal.

## UI migration checklist

For every moved painted component:

1. Behavior test beside the component in `common-qt/tests/`.
2. Component snapshot in `style_snapshot_test.cpp` and
   `tests/snapshots/style/`.
3. C++ gallery example in `style-debugger/src/tabs/`.
4. PySide6 gallery example in `style-debugger-py/tabs/`.
5. Shiboken header/type/XML entry when Python instantiates it.
6. `make -C libs/common-qt generate-sources` and `make -C libs/common-qt docs`.
7. `make -C libs/common-qt test-snapshots` after reviewing changed images.

`MediaCard` is covered at every step: `media-card` and `media-card-states`
snapshots (default, placeholder, compact, and wrapped-title layouts), both
ratings tabs, and the `MediaCard` Shiboken binding.

## Notes carried forward

- Legacy `torrent_search_history.json` files use `{"queries": [...]}`, while
  `CommonUi::RecentValues` now reads and writes a JSON array. The first new
  search can replace the old object and lose its entries. This is a known
  compatibility gap, not a pattern to copy: preserve or import the legacy
  values before changing the store again, and add migration coverage under the
  persisted-data rules in `AGENTS.md`.
- `MediaCard` keeps the catalogue's 266x188 poster default; a second consumer
  changes it with `setPosterHeight()`/`setPosterFixedWidth()` rather than forking
  the shell.
- `RecentValues` matches duplicates case-insensitively by default (queries);
  gitgui passes `Qt::CaseSensitive` because filesystem paths are.
- `watchlist-api-models-test` is now part of the `mymedia-tests` build target;
  previously it was registered with CTest but omitted from the aggregate.
- `WatchlistCache::Store` exists only so the domain suite can inject read/write
  failures. It is a review point under the repository's no-mock-only-interface
  rule; the temp-dir fixture now also verifies the real file store reports a
  failed write.
- CommonQt now owns `tag_names_test.cpp` for normalization and stable sorting.
  `common_qt_store_test.cpp` also verifies that a failed atomic replacement
  leaves the old file contents intact.
- The ScoreBadge live-theme case creates the `commonui` style through
  `QStyleFactory` and verifies the same visible badge receives the changed fill
  and keeps its label. This exercises the plugin path used by PySide6.
- `fuzz_json_contracts.cpp` checks serialization stability after reloading
  `MediaItem`, `WatchlistRule` and `RuleCondition`, so silent field loss traps.
- Python binding tests call `TagChipEditor`, `ScoreBadge` and `MediaCard`
  directly; the seven-tab gallery snapshots continue to cover their shared
  rendering states.
- The assertion scan over the suites found no empty or assertion-free behavior
  tests; the `_data()` providers are table builders, not test cases.

## Verification order

```sh
make -C libs/common-qt test-cpp
make -C gitgui test
make -C mymedia test
make -C style-debugger test
make -C style-debugger-py test
make -C libs/common-qt test-snapshots
make -C libs/common-qt check-docs check-sources
python3 scripts/gen-cpp-json-fields.py --check
make check-repo-map
make -C watchlistd test
```

Run the narrowest target first while editing. The final Watchlistd run is the
repository baseline check requested by the refactor brief.
