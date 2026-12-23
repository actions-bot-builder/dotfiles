# MyMedia architecture

MyMedia is a local-first Qt client over `watchlistd`. The daemon owns canonical
watchlist state; the local snapshot/outbox is an offline projection. Host-local
config, history, torrent assignments, bookmarks and rules have separate owners.
Keep those categories distinct when moving code.

## Dependency rules

```text
QWidget views / delegates
    │ intents (signals)               ▲ QAbstractItemModel + presentation state
    ▼                                 │
Controllers / presenters (per panel or workflow)
    │
    ▼
Application services / use cases
    │
    ▼
Repositories / local stores ──► WatchlistGateway + generated watchlist API metadata
    │
    └── startup/offline cache, outbox, host-local stores
```

- Views render state and emit intents; they do not construct API clients, read
  cache files, or reach into gateways/repositories. They call the injected
  `WatchlistClient`, `CatalogueController`, or workflow controllers.
- Controllers coordinate one screen/panel or workflow, own selection/dialog
  state, and talk to `WatchlistClient`/services. They do not own network or
  cache persistence.
- Services/repositories own state changes, cache/outbox persistence, retry and
  sync rules. `watchlistd` remains authoritative for daemon-backed data; the
  local snapshot is never a second authoritative store.
- `MainWindow` is the production composition root: it constructs shared
  long-lived services and injects them into feature widgets. Widgets hold
  non-owning pointers. Test harnesses are composition roots for their tests.
- Cross-feature interaction goes through explicit signals or an application
  service, not by asking a tab widget to expose its internal client.
- Add Qt models as projections over repository/service state; avoid duplicating
  a snapshot in a service and a view-owned model without a projection contract.
- Put a seam/interface only at a real IO or test boundary (for example the
  cache `Store`), not around every class.

## Module ownership

| Area | Files | Owns / shared contracts |
|---|---|---|
| `core/` | `config.*`, `settingsmanager.*`, `settingsdialog.*`, `contractgate.*`, `watchlistcache.*`, `models.h`, `main.cpp`, `mainwindow.*`, `imdbapi.*`, `openlibraryclient.*`, `anilistmodels.h`, `styles.h` | Versioned shared config keys (additive contract with `watchlistd`), ignored folders, bootstrap/window state, offline cache and outbox schemas, `MediaItem`, provider clients injected into `CatalogueController`. Uses `AppConfigBase`, `JsonStore`, `ContractRevision`, `ApiErrorInfo`, `QuerySequence`, `NetworkImageCache`, `WindowStateSaver`, `PendingNetworkTracker`, `UpdateNotice`. |
| `catalogue/` | `cataloguecontroller.*`, `addshowdialog.*`, `relatedtitlesdialog.*`, `recommendationsdialog.*`, `cataloguecardgrid.*` | Provider-facing catalogue facade (book/game/reading search, recommendations, related-title cache/fetch, IMDb search/poster/thumbnail cache). Views and delegates never hold provider clients. Uses `AsyncSearchPickerWidget`, `MediaCard`, `NetworkImageCache`, `CatalogueCardGrid`, `EmptyState`, `ScoreBadge`. |
| `watchlist/` | `watchlistclient*`, `watchlisttypes.h`, `watchlistgateway.*`, `watchlistrevisionstream.*`, `watchlistrepository.*`, `watchlistservices.*` | API/SSE transport, playlists, watch orders, library/Kindle/cover writes, catalogue add dispatch, preview, LAN/untracked queries, series-graph and inline-order calls. `WatchlistClient` is the compatibility facade over repository and gateway; pass-through workspace/library/series-graph/inline-order wrappers stay removed. `watchlistrepository.*` owns cached snapshot, ignored ids, startup overlay and durable item-edit outbox. |
| `watchlist/` | `watchlistmodel*`, `watchlistactioncontroller.*`, `relatedpanelcontroller.*`, `itemdetailspresenter.*`, `itemdetails*`, `watchlistwidget*`, `watchlistlanpanel.*`, `watchlistdaemonstatus.*`, `watchlistpoller.*`, `remoteplaybackcontroller.*` | Filter/sort/reorder model, optimistic mutation pairing, related/premieres projection, details cache/mutation dispatch, master/detail UI split across `watchlistwidget*.cpp` shards. LAN status/connect/popover and remote playback are separate children. Uses `MultiTokenFilterProxyModel`, `MasterDetailView`, `StatusController`, `IssueLog`, `LazyReloader`, `AsyncTask`, `WebDAV`/remote playback helpers. |
| `watchlist/` | `watchlistrule*`, `rulebuilder*`, `watchlistwording.*`, `watchlistpersistence.*`, `seriesgraph*`, `inlinewatchorder*`, `watchorder*`, `mediaissuesdialog.*`, `tvmazesyncdialog.*`, `watchlistrowmenu.*`, `watchlistwidgetdialogs.cpp`, `untrackedmediadialog.*` | Rule DSL/editor/preview/wording (daemon evaluates rules; local engine is offline/optimistic fallback), safe-save skeleton preserving unknown keys, heatmap/search, watch-order tables, secondary dialogs. Uses `TableWidget`, `TableActionColumn`, `SnapshotUndoCommand`, `TemplateCompleter`, `HeatmapGridWidget`, `MeterBar`. |
| `library/` | `bookmarkservice.*`, `bookmarkbridgeclient.*`, `bookmarkoutbox*`, `bookmarkjournal.*`, `bookmarkoperation.*`, `bookmarkmodel.*`, `bookmarkdelegate.*`, `bookmarkviewerwidget.*` | Profile-aware Chrome bridge, per-host shared JSONL operation journal, retries and snapshot reconciliation for both bookmark UIs. Only origin-host/profile events dispatch; Chrome Sync carries bookmark state. `BookmarkService` reads the live snapshot from the bridge instead of retaining a second copy. |
| `library/` | `bookmarkcandidates.*`, `bookmarkimportcontroller.*`, `bookmarkimportdialog*`, `kindlecontroller.*`, `kindlelibrary.*`, `kindleimportdialog.*`, `posterreviewdialog.*` | Bookmark import workflow (candidate grouping uses IMDb identity, source deletion retains Chrome instance id) and Kindle SSH/KOReader import plus cover review. Uses `BookmarkService`, `CatalogueController`, `WatchlistClient`, `WatchlistModel`, `Dates`. |
| `media/` | `foldermanager.*`, `historyloader.*`, `historymodel.*`, `historydelegate.*`, `historyentry.h`, `mediatreemodel.*`, `mediatreewidget.*`, `mediatreedelegate.*`, `mediatreepopup.*`, `mpvbrowserwidget*` | Marked-folder lookup, mpv history parsing/rows, media tree/incomplete scan/popup, playback browser. Uses `JsonStore`, `FileLock`, `FileTreeModel`, `OverlayPanel`, `ThumbnailManager`, `SearchFilterHeader`, `AsyncTask`. |
| `media/` | `playbackresolver.*`, `torrent*.{h,cpp}`, `streamassignmentservice.*`, `streamcontroller.*`, `streamdialog*` | Release resolution stays in-app; torrent stream manager/client/resume, shared assignment service, dialog state and workflow controller (daemon readiness/add/fetch/search/stream URLs, mpv launch, resume, versioned search history). Uses `MediaFilenameParser`, `MediaCliUtils`, `TorrentStreamManager`, `TorrentHistory`, `RecentValues`. |

Shared contracts are documented in `libs/common-qt/API.md` and its app shards.
Notable shared replacements include `Dates`, `ScoreBadge`, `PerfTimer` (app
keeps only the `MYMEDIA_PERF` switch), `Text::compactCount` /
`formatClockSeconds`, `PathUtils::formatBytes`, `RecentValues`, `MediaCard`, and
repository update contracts in `libs/dotfiles-qt`. Watchlist revision SSE stays
MyMedia-owned (one consumer).

## State contracts

- IMDb and AniList scores are derived data cached per machine by the daemon and
  overlaid on `MediaItem` responses. They are never journaled and never move the
  revision; `apiItems()` must not persist response fields.
- Torrent search history is a versioned `RecentValues` object
  (`{"data_revision": 1, "queries": [...]}`); legacy object and interim array
  formats migrate on write while preserving unknown keys and refusing newer,
  corrupt-revision or malformed files.
- `WatchlistCache::Store` exists only for domain failure-injection tests; the
  real file store is tested against a failed atomic replacement too.
- `fuzz_json_contracts.cpp` checks serialization stability for `MediaItem`,
  `WatchlistRule` and `RuleCondition`.
- Every persisted format follows the root `AGENTS.md` revision, migration,
  unknown-key and refusal rules. Bookmark details live in
  `docs/bookmark-integration.md`.

## Tests and verification

Run Qt suites through CTest; never invoke Qt test binaries directly. Run the
narrowest target first while editing:

```sh
make -C mymedia test-matching R='watchlist|contract'
make test APP=mymedia CPU=native
make -C libs/common-qt test-cpp
make check-generated
```

| Suites | Covers |
|---|---|
| `watchlist-core-test`, `watchlist-client-test`, `watchlist-mutations-test`, `watchlist-contract-test`, `watchlist-api-models-test`, `watchlist-perf-test`, `watchlist-cache-domain-test` | Cache/outbox/events, SSE, mock daemon, create/patch/delete/restore, daemon fixtures, wire inventory, bounded enrichment, store seam. |
| `watchlist-widget-test`, `watchlist-details-test`, `watchlist-watch-order-test`, `watchlist-series-graph-test`, `rules-test`, `media-issues-test` | Widget interactions/selection/highlights, details/catalogue cards/async cache reads, watch-order tables, heatmap, rule DSL/builder/wording, issues dialog. |
| `general-test`, `media-test`, `bookmarks-test`, `kindle-test`, `torrent-stream-test`, `playback-path-fuzz-test` | Config/settings/providers/tags, folders/tree/history/browser, bookmark bridge/journal/viewer/import, Kindle import/review, torrent/resume/dialog, resolver properties. |
| `libs/common-qt` suites and `style-debugger` galleries | Shared widgets, persistence stores, snapshots, C++/PySide6 gallery parity. |

Test-quality gate: drive production code and assert an observable effect or
invariant; wait on signals/request counts/`QTRY_*` rather than fixed sleeps
unless elapsed time is the behavior under test; use synthetic
`TestEnvironment`/`WidgetHarness`/`MockHttpServer` fixtures and temp dirs; make
a failure name the broken property. Remaining fixed waits must document
debounce/cancel windows, absence checks, blocked `flock`, timers, or concurrency
timing.

A behavior moves to `libs/common-qt` only when it has a stable contract that is
not MyMedia policy. Moved painted components keep a behavior test beside them,
a component snapshot in `common-qt`, C++ and PySide6 gallery examples, a
Shiboken binding when Python instantiates them, and regenerated sources/docs.
