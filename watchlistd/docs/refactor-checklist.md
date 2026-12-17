# watchlistd audit checklist

Walk this list when touching a module. Each row names the invariant that module
owns, the files that implement it, and the tests that cover it. Every non-test
file appears in one of the two tables; the generated files appear only in the
second, and `generate.go` only holds their directives.

Verify a change with, in order:

```
gofmt -l .                     # must print nothing
go vet ./...
golangci-lint run ./...        # project default linters
make -C watchlistd test
```

## Review pass: shared contracts, dead parameters, hot paths

| Change | Files | Why | Verified by |
|---|---|---|---|
| One event-store sentinel | `event_storage.go`, `storage_state.go`, `storage_mutations.go`, `storage_items_load.go`, `storage_items_mutate.go`, `storage_items_upsert.go`, `patch_transaction.go`, `patch_recovery.go` | Ten sites built the same `errors.New`/`fmt.Errorf` message, so callers could not tell "no store yet" apart from a real write failure. `errEventStoreNotConfigured` is now the one value; the message is unchanged. | `go test ./...`; the message is still asserted nowhere, so `errors.Is` is the contract |
| One optional config read | `mymedia_config.go`, `media_inventory.go`, `omdb.go`, `availability.go`, `torrentsearch.go`, `watchorder_check.go`, `watchorder_status.go` | Six sites repeated `readMymediaConfig` plus the `os.ErrNotExist` filter and warning. `readMymediaConfigIfPresent` returns `(cfg, ok)`; a machine without mymedia still reads the zero value silently, and a real read failure still warns once. | `go test ./...` |
| Shared API message bodies | `api_errors.go`, `api_items.go`, `api_items_progress.go`, `api_server.go` | `"request body is required"` and `"id is required"` were repeated in five handlers; both are now constants next to the error codes they pair with. | `go test ./...` |
| No unused parameters | `api_catalogue.go`, `availability.go`, `calendar.go`, `history_collect.go`, `relatedtitles_refresh.go`, `tvmaze.go`, `tvmaze_refresh.go`, `watchorder_premiere.go` | `unparam` proved each argument was dead at every call site: the request context was overwritten by the job context, the books-directory bool and source revision were ignored, the mpv log scan ignored its base directory, the missing-title helper's result was discarded, `force` never reached TVMaze, and the premiere repair's result was discarded. `RefreshShowTVMaze` loses `force` too, because the candidate selection already reads `opts.Force`. | `unparam` (0 findings on the extra linter set), `go test ./...` |
| Revision derivation cannot fail | `revision.go`, `compaction.go`, `store_jsonl_append.go`, `store_jsonl_derived.go`, `revision_test.go`, `regression_replay_test.go` | `revisionForState` returned an error from `hash.Hash.Write`, which cannot fail, so seven call sites carried an unreachable branch that could invalidate a store a peer had already validated. | `go test ./...` |
| `Append` split by responsibility | `store_jsonl_append.go` | One 45-branch function did identity assignment, receipt dedupe, journal append, torn-line repair, directory sync and index refresh. `appendJournalLine` owns the file write and reports whether bytes may have committed; `syncJournalDirectory` owns the first-event durability; `updateJournalIndexAfterAppend` owns the cached scan. The `mayHaveCommitted` distinction is unchanged. | `go test ./...` (`TestStore...`, `TestJournal...`, replay regressions) |
| `loadJournalsLocked` split | `store_jsonl_load.go` | The 38-branch loader mixed source discovery, the full-scan decision and replay. `journalSources` lists journals (and reports the missing directory as "found none"); `nodesNeedingFullScan` returns the overlapping nodes and now skips its map entirely when offsets are absent, so compaction and full replay no longer allocate a per-node map and its slices. | `go test ./...` (`TestArchivedJournalIndexSkipsCoveredArchives`, `TestJournalIndexSkipsCoveredPrefixAndAppliesTail`) |
| `Compact` split | `compaction.go` | The threshold check, coverage refusal and rebuild decision now live in `planCompaction`; the decision is a value (`rebuild`, `uncompacted`) that `Compact` applies. Warning ordering and refusal conditions are unchanged. | `go test ./...` (snapshot convergence, compaction future fields) |
| `fetchOrGetWatchOrder` split | `api_watchorder.go` | The stored-record answer ("usable and not forced", or "forced but checked moments ago") moved to `storedWatchOrderAnswers`; the caller keeps the repair. | `go test ./...` (`watchorder_*`) |
| Journal scan allocates no string | `store_jsonl_load.go` | `strings.TrimSpace(scanner.Text())` copied every journal line before trimming. `scanner.Bytes()` is valid until the next `Scan`, so trimming the view is equivalent and the replay path stops allocating a string per line. | `go test ./...`; the bytes view is not retained (`scanner.Bytes` contract) |
| Prune streams the journal | `compaction.go` | `pruneJournal` loaded the whole journal, converted it to a string and split it into every line before validating it. `journalScanner` now validates line by line, so peak memory is one line instead of the file, and the corrupt-line number and messages are unchanged. | `go test ./...` (`TestPruneJournal*`) |
| Exit code from `run` | `cmd/watchlistd/main.go` | `os.Exit` skipped the deferred signal cleanup; `main` now returns the code so the defer runs. Exit codes are unchanged. | `go build ./...` and `unparam`/`gocritic` clean |
| Typed storage directory names | `storage_paths.go`, `localstate.go`, `contractrevision.go`, `torrenttrackers.go`, `journal_index.go`, `daemon.go` | `"mymedia"` and `"mytoolbox"` were repeated across the storage layout; a typo would split one store in two. They are now `mymediaDirName`/`mytoolboxDirName`. `internal/config` and `cmd/watchlistd` keep their literals because they are different packages, so the shared names cannot reach them. | `go test ./...` |
| Redundant conversions removed | `api_playlists.go`, `api_related.go`, `api_server.go`, `storage_mutations.go`, `watchorder_premiere.go`, `watchorder_seasons.go`, `watchorder_status.go`, `watchorder_timeline.go`, and the tests named below | Generated fields are already the target type (`MediaId` is an alias for `string`, `Progress`/`TotalUnits` are `*uint32`), so the conversions were no-ops. The `uint64(...)` casts in `watchorder_test.go` stay: they convert a `FlexUint64` for `require.Equal`. | `unconvert` (0 findings on the extra linter set), `go test ./...` |
| Test helpers lose dead parameters | `client_anilist_test.go`, `daemon_test.go`, `lanserve_test.go`, `journal_index_test.go`, `internal/version/contract_test.go`, `watchorder_seen_test.go` | `unparam` proved an unused server return, an unused daemon return, an unused base directory, a node id that was always `"node-a"`, a revision that was always `sha256:compile`, and a probe entry that was always row 81. The constants replace the last two so the fixture value is named once. | `go test ./...` |
| Retired-node prune is covered | `store_jsonl_test.go` | `pruneJournalWithTestLeases`'s `retired` argument was always false, so pruning a node without lease evidence was untested. `TestPruneJournalAllowsARetiredNodeWithoutLeaseEvidence` asserts the archive is written. | `go test ./...` |
| One file-lock pair | `filelock.go` (was `filelock_linux.go` + `filelock_other.go`) | The wrapper duplicated `go-common/filelock`'s no-op policy for other platforms in a second build-tagged file. One untagged wrapper now compiles everywhere, because `go-common/filelock` already returns no-op releases off Linux and stays the single policy owner. | `go build ./...` on all platforms; `storage_lock_linux_test.go`, `watchorder_store_lock_linux_test.go`, `make check-repo-map` (the map was regenerated) |
| One playback field copy | `history_collect.go` | The local and torrent sources repeated the same three assignments behind the same freshness check. `applyWatchRecord` owns that copy, so a row field cannot be added to only one source. | `go test ./...` (`history_test.go`, `history_parse_test.go`, `regression_partial_events_test.go`) |
| No dead exported accessor | `models.go` | `MediaItem.Metadata()` returned `cloneMediaItem(m)` and had no caller; the clone helper is what every call site uses. | `rg '\.Metadata\(\)'` (no matches), `go build ./...` |
| No vacuous test assertions | suite-wide | The two replay tests without a direct assertion delegate every comparison to `requireReplayStable`; nothing else was found. | the audit scripts below |

## Verification matrix (every module, this pass)

```
gofmt -l .                        -> no output
go vet ./...                      -> clean
go build ./...                    -> clean
golangci-lint run ./...            -> 0 issues
golangci-lint run -c <extra set>    -> 0 issues
go test -count=1 ./...              -> ok (root 715 top-level tests, 104 test files;
                                       cmd/ + internal/ 11 tests)
```

The extra set was `dupl, gocyclo, misspell, unconvert, unparam, usestdlibvars,
prealloc, gocritic`, each at its own default settings (`dupl` at its 150-token
threshold). It is what found the dead parameters and the high-complexity
functions. The 45-token `dupl` run from the test audit still reports the same
six functions, all listed under "Considered and left alone".

| Module | Files verified | Status |
|---|---|---|
| Journal records | `events.go`, `event_payload.go` | unchanged; tests green |
| Replay | `events_apply.go`, `event_storage.go` | sentinel shared; tests green |
| Journal read | `store_jsonl.go`, `store_jsonl_load.go`, `journal_index.go` | loader split, scan allocation removed; tests green |
| Journal append | `store_jsonl_append.go` | append split; tests green |
| Snapshot / compaction | `compaction.go`, `snapshot_file.go`, `snapshot_guard.go` | plan split, prune streams; tests green |
| Derived metadata | `store_jsonl_derived.go` | revision call simplified; tests green |
| Item storage | `storage_*.go`, `filelock.go` | sentinel + conversions; tests green |
| Revision | `revision.go`, `contractrevision.go` | error return removed, dir name typed; tests green |
| Machine-local state | `localstate.go`, `localpaths.go`, `manual_metadata.go`, `hidden.go`, `sidecar.go` | dir name typed; tests green |
| API handlers | `api_*.go`, `generated_handler.go`, `validation.go`, `hub.go` | shared messages, `switch`, no-ops removed; tests green |
| Watch order | `watchorder_*.go` | policy split, dead parameter removed; tests green |
| Providers | `client_*.go`, `tvmaze*.go`, `imdb.go`, `omdb.go`, `openlibrary.go`, `seriesgraph.go`, `preview.go`, `provider_*.go`, `anilist_ratelimit.go` | config helper, `force` removed; tests green |
| Related titles | `related_*.go`, `relatedtitles_*.go` | config helper, unused result removed; tests green |
| Ratings | `item_ratings.go` | error return removed, status typed; tests green |
| Availability | `availability.go`, `availability_match.go`, `media_inventory.go` | books-directory result removed, config helper; tests green |
| Watch history / playback | `history_*.go`, `mpvlogwatch.go`, `playback.go` | dead base directory removed; tests green |
| Calendar | `calendar.go` | unused source revision removed; tests green |
| Torrents | `torrentsearch*.go`, `torrentstorage.go`, `torrentstream_*.go`, `torrenttrackers.go` | config helper, dir name typed; tests green |
| LAN | `lanserve_dav.go`, `lanserve_discovery.go`, `lanserve_inventory.go` | books-directory result removed; tests green |
| Election / leases | `election.go`, `lease_publication.go`, `leases_git.go` | unchanged; tests green |
| Daemon | `daemon.go`, `background_health.go`, `maintenance.go`, `mymedia_config.go` | config helper, dir name typed; tests green |
| Patch WAL | `patch_receipt.go`, `patch_recovery.go`, `patch_transaction.go` | sentinel shared; tests green |
| Playlists | `playlists.go`, `api_playlists.go` | no-op conversions removed; tests green |
| Domain / plumbing | `models.go`, `domain_values.go`, `jsonutil.go`, `json_record.go`, `cache_ttl.go`, `generate.go`, `doc.go` | unchanged |
| Provider regressions | `testdata/provider`, `testdata/journal` | synthetic provider payloads; `RefreshShowTVMaze` call updated |
| Test scaffolding | `testhelpers_test.go`, `sandbox_test.go`, `*_test.go` | dead test parameters removed, retired prune test added |
| `internal/config` | `config.go` | unchanged |
| `internal/version` | `version.go`, `contract.go`, `contract_test.go` | test helper constant added |
| `cmd/watchlistd` | `main.go` | returns the exit code |
| `cmd/gen-userscript-api` | `main.go`, `client.go`, `jsdoc.go` | unchanged |
| `anilist` | `generate.go`, `generated.go` (generated) | unchanged |
| `api` | `gen.go` (generated) | unchanged |

No change to `openapi.yaml` or `contract.revision`, so `mymedia` and the
userscript client need no regeneration. `git status` confirms both untouched.

## Review pass: error identity, body leaks, bug-focused linters

A second, separate linter set was run with only bug-finding checks enabled:
`errcheck, errorlint, gosec, bodyclose, nilerr, nilnil, wastedassign,
forcetypeassert, exhaustive, makezero, musttag, noctx, rowserrcheck,
sqlclosecheck` (plus `gofmt`). `contextcheck` was dropped after its first run:
the store deliberately takes no `context.Context` (only providers and git do),
so its ~20 reports were correct-by-design call sites, not defects.

Changed:
- `calendar.go`: three `fmt.Errorf` chains wrapped the underlying cause with
  `%v` (gist revision lookup, decode of the published gist, gist patch). The
  sentinel and the cause now both use `%w`, so a caller or a test can inspect a
  `*GistAuthOrNotFoundError` or a `net.Error` behind the deferral. Message text
  is unchanged.
- `leases_git.go`, `localstate.go`, `patch_recovery.go`, `snapshot_file.go`
  (two sites), `store_jsonl_derived.go`: the same pattern, so the secondary
  error now sits in the chain next to the primary one.
- `store_jsonl_append.go`: a torn-line write keeps its close failure in the
  chain, but branches on a non-nil close first: `%w` on a nil close would have
  turned `(close: <nil>)` into `%!w(<nil>)`.
- `anilist_ratelimit_test.go`, `calendar_test.go`: three response bodies
  (`Post`, `GetGist`, `PatchGist`) were never closed, leaking the connection
  for the rest of the test binary.

Checked and deliberately left alone (counts re-measured with
`--max-same-issues 0`: golangci-lint caps identical messages at three by
default, which had hidden all but the first few of each):
- `nilerr` (6): every site is a documented skip, where an unreadable directory
  or a failed `Stat` must not abort an inventory scan.
- `nilnil` (17): every site reports an absent value — no title match, no airing
  entry, no score yet, no WAL file, item not found, empty event delta, a path
  already covered or not media — as `(nil, nil)`. Read individually to confirm
  none of them swallows a failure.
- `exhaustive` (14): the production `switch` statements end in a `default` or a
  trailing fallback return that handles a newly generated enum member; the rest
  are `reflect.Kind` switches inside test helpers.
- `gosec` G115 (49 in hand-written code, 58 with tests): every site converts an
  AniList/provider id (`uint64` ↔ `int64`), a count or length, or a season
  number. The season narrowing is either produced by `parseSeasonNumber`
  (`ParseUint(..., 32)`, `n > 0`) or guarded by an explicit `> math.MaxUint32`
  check in `watchorder_patch.go` and `watchorder_seasons.go`; no unchecked
  client input reaches a narrowing.
- `gosec` G404 / G101 (2): rate-limit jitter does not need `crypto/rand`, and
  the flagged string is a public token URL, not a credential.
- `forcetypeassert` (20): 18 are test-local assertions of a helper's own return
  value; the two production ones are safe by construction — `net.Listen("tcp")`
  always yields a listener whose `Addr()` is `*net.TCPAddr`, and the `sync.Map`
  at `relatedtitles_refresh.go` only ever stores `*sync.Mutex`.
- `bodyclose` in `api_contract_items_test.go`: the helper closes the body via
  `t.Cleanup`, which the linter cannot see across the call.

## Review pass: shared state and lock order

Beyond the race detector, every piece of mutable shared state was traced to the
lock that guards it.

- **Lock order.** Storage mutations take the storage-root `flock` before the
  in-process `fileMu`. Watch-order writes take the same root lock before the
  `watch_orders.json` `flock`, then `watchOrderFileMu`. Store compaction holds
  `JSONLStore.mu` while deriving the watch-order-owned season overlay, which
  reads `watch_orders.json` under `watchOrderFileMu`; that path therefore nests
  `JSONLStore.mu` → `watchOrderFileMu`. Keep reads that acquire
  `watchOrderFileMu` outside later store operations, and keep the lock order
  documented here aligned with the actual call chains.
- **`localPathsFor` scans outside its cache lock.** It starts a bounded refresh
  outside `localPathCacheMu`, serves a same-marker cached result while that
  refresh runs, and bounds a cold-cache wait. Cache invalidation advances a
  generation so an old scan cannot repopulate invalidated entries. Test cleanup
  waits for outstanding scans before resetting package state.
- **Store views.** Every `JSONLStore` field is read and written under
  `store.mu`; `cachedState` is replaced, never mutated in place, so a view may
  share it. The `...Locked` helpers and `observeEvent` assume the caller holds
  the lock, which is why `SaveDerivedMetadata` reaches it through
  `beginDerivedEdit` and `Compact`/`loadStateLocked` are the only callers of
  `observeEvent`. `loadTrashLocked` used to hand out items by value without
  `cloneMediaItem`, which shares every pointer field with that cached state; it
  now clones like `loadItemsLocked` and `loadItemsMetadata`, so the "callers
  may not write through the view" rule needs no exception.
- **Scan of package-level state.** A script matched every global declared in a
  `var (...)` block next to a mutex against the functions that touch it and
  checked that each function takes that mutex; it found no unguarded access (the
  remaining hits were declaration lines and immutable regexes).
- **Struct-held state** follows the same pattern: `EventHub` sends and closes
  subscriber channels under one mutex; `backgroundHealth`, `itemRatingsCache`,
  `relatedFeed`, `remoteInventoryCache`, the LAN peer map (readers copy peers
  out under `RLock`) and the torrent service's separate `mu`/`lifecycleMu` each
  guard all of their fields; `background_jobs.go` is a byte-identical move of
  the block it replaced.
- **Resources.** Both `time.NewTicker` uses (`api_contract.go` heartbeat,
  `torrentstream_service.go` reaper) stop the ticker with `defer`, and the SSE
  subscription is released with `defer GlobalHub.Unsubscribe`. No hand-written
  code uses `os.WriteFile`, `os.Create` or `O_TRUNC` on shared state: every
  JSON/journal/snapshot write goes through
  `writeFileAtomicInDir`/`omnitray.WriteFileAtomic`. `go.mod` declares Go 1.27,
  so the `for range` loops that launch `go func` capture per iteration.

```
go test -race -count=1 ./...                     -> ok (52s)
go test -race -shuffle=on -count=2 ./...          -> ok (103s)
go test -race -cpu=1,4 -count=3 -run \
  'Test.*(Concurrent|Race|Parallel|Broadcast|Subscribe|Shutdown|Trash|Lock.*)' .  -> ok (40s)
GOOS=darwin GOARCH=amd64 go build                 -> clean
GOOS=linux  GOARCH=amd64 go build                 -> clean
GOOS=windows GOARCH=amd64 go build                -> fails inside omnitray-go
                                                     (`syscall.Mkfifo`), a dependency
```

Two production functions are referenced only from tests and are left in place
because they document the inverse of a production mapping: `domainWatchOrderRecord`
(`watchorder_api.go`, used by `watchorder_test.go` for the API↔domain round trip)
and `invalidateLocalPathCache` (`localpaths.go`, used by tests that mark folders
mid-run).

Test assertions (`testifylint`):
- Six `require` calls sat inside `httptest` handler goroutines, where a failing
  `require` calls `t.FailNow` from a goroutine that is not the test's own: the
  `Goexit` kills the handler before it writes a response, so the client waits
  instead of the test failing. They now use `assert`, which records the failure
  and lets the handler answer (`api_contract_providers_test.go` three times,
  `media_types_test.go` twice, `api_contract_localpaths_test.go` once).
- Left alone: `doJSON` in the concurrency test and the two `go func` save
  helpers. Each defers `wg.Done`, so a failing `require` still releases the
  wait group and the test fails without hanging.
- The `float-compare`, `empty` and `contains` suggestions are style: the
  playback and history tests compare exact expected seconds, which is the point
  of those assertions.
- The two replay tests still assert only through `requireReplayStable`, as
  recorded under "Test suite audit"; one remaining `t.Skip` is the shared-writer
  lock test, which only runs on Linux.

The surviving `errorlint` and `bodyclose` counts are zero; the project's own
config still reports 0 issues across both runs.

## Still open

| Finding | Files | Obstacle |
|---|---|---|
| Event-store sentinel in API bodies | `api_items.go`, `api_server.go`, `media_inventory.go` | Those three return the unprefixed `"event store is not configured"` to clients; folding them into the sentinel would change an API message the contract does not own. |
| `setOptional` zero value | `tvmaze_refresh.go` | Both callers use zero for "unknown", so encoding a tri-state would push the decision into every caller; `setOptional` stays. |

## Changes so far

| Change | Files | Why | Verified by |
|---|---|---|---|
| Direct contract mapping | `api_contract.go`, `api_contract_mapping_test.go` | `encodeAPIItems` marshaled the whole list and unmarshaled it into the contract type, building two full copies per `/api/items` response. Benchmark on the same 500 `fullyPopulatedMediaItem` copies, 3 runs each: 7.5-8.0 ms / 2.7 MB / 27 533 allocs for the round trip, 0.39-0.42 ms / 481 KB / 3 001 allocs for the mapping. The mapping shares the item's strings and pointees; callers only serialize the result and the items they pass are already clones. A randomized equivalence run (200 000 items: nil, empty and zero values, `MaxUint32`, `MaxInt64`, non-UTC and monotonic times) found one divergence the fixtures missed: `json/v2` omits a `*time.Time` whose instant is zero, so `apiTimePtr` drops it too rather than emitting `0001-01-01T00:00:00Z`. | `TestAPIItemMappingMatchesTheContractEncoding`, `TestAPIItemMappingMatchesTheContractEncodingOverRandomItems` (byte-compare the mapping against the round trip it replaced, including absent-vs-empty members and zero-time pointers), `TestEncodeAPIItemsPreservesOrderAndLength` |
| One optional-scalar setter | `tvmaze_refresh.go` | `setOptionalUint32` and `setOptionalString` were the same function over different zero values. | `tvmaze_refresh_test.go`, `tvmaze_sweep_test.go` |
| One locked item read | `store_jsonl.go` | `LoadItem` and `LoadTrashItem` repeated the lock, state load and clone; they now select the map through one helper. | `store_jsonl_test.go`, `storage_test.go` |
| Scalar payloads without `json.Marshal` | `jsonutil.go`, `storage_mutations.go` | Six sites marshaled a `uint32` or `bool` and branched on an error that cannot occur. `jsonNumber`/`jsonBool` encode directly, so the unreachable branches are gone. | `storage_test.go`, `event_storage_test.go`, `regression_partial_events_test.go` |
| Dead loop-variable copies | `torrentsearch.go`, `storage_test.go` | Go 1.22 per-iteration loop variables made `name := name` and `id := id` dead. | `make -C watchlistd test` |
| Allocation-free first rune | `imdb.go`, `revision.go`, `imdb_test.go` | `[]rune(query)[0]` allocated a rune slice per search to read one byte; `utf8.DecodeRuneInString` yields the same first rune. The revision buffer no longer assigns `append(r.buf[:0], ...)` to a second variable, which read as appending into the wrong slice. | `TestImdbSearchUsesTheFirstRuneAsTheSuggestionSection`, `revision_test.go` |
| Empty collections asserted as arrays | `api_contract_test.go` | The "arrays are never null" invariant was only checked through decoders that accept null; the new test compares the raw bodies of every empty collection endpoint. | `TestEmptyCollectionsEncodeAsArrays` |
| No single-call closures, no string byte copies | `storage_mutations.go`, `storage_state.go`, `watchorder_store.go` | Two lock helpers were handed a closure that only called one function; `watchOrderContentEqual` converted both byte slices to strings to compare them. | `watchorder_store_test.go`, `storage_test.go` |
| One public-engine fetch | `torrentsearch.go`, `torrentsearch_{nyaa,rutor,piratebay}.go` | Three engines repeated the same request, status check and bounded read; Rutor lacked the per-request timeout the other two had. | `TestSearchRutorParsesRows`, `TestSearchPirateBayParsesJSON`, `TestSearchNyaaParsesRSS`, `TestPublicEnginesAreAvailableWithoutConfiguration` |
| `overlayLocalItems` | `localstate.go` | Saving decoded and re-encoded the items object once per item. Two 1000-item benchmark runs: 0.98-1.05 s / 365 MB / 2.04 M allocs before, 3-5 ms / 1.4 MB / 16 k after. The gap grows with item count, so a small library sees a small absolute win. | `localstate_test.go` |
| Null array from a zero response | `api_catalogue.go`, `api_contract_test.go` | `/api/anime/recommendations` answered `GetAnimeRecommendations200JSONResponse{}` when it had no id to look up. That response type is a slice, so the zero value is nil and the contract's array became `null`. It now returns an empty slice, and `TestEmptyCollectionsEncodeAsArrays` covers the endpoint. | `TestEmptyCollectionsEncodeAsArrays` |
| One scan predicate | `tvmaze.go`, `tvmaze_schedule_test.go`, `media_types_test.go` | `shouldCheckShow` repeated the TV, force and ignored checks `shouldCheckShowWithStamp` already makes, then read the per-machine cache per item. Production only ever calls the stamp version with the batch-stamped map, so the wrapper was dead code presenting itself as the scan decision. | `TestShouldCheckShow` (the test now builds the stamp from `GetItemLastChecked`, the read the scan's batch loader mirrors) |
| Patched transitive modules | `go.mod`, `go.sum` | `govulncheck` reached four known vulnerabilities: `pion/dtls` v3.0.11, `pion/stun` v3.0.0 (both through the torrent client) and `go.opentelemetry.io/otel` v1.45.0. Upgraded to v3.1.4, v3.1.5 and v1.47.0. The standard-library fix is covered by the module's `go 1.27.5` directive; there is no separate `toolchain` directive. | `govulncheck ./...`, `make -C watchlistd test` |
| Catalogue endpoints under test | `api_catalogue_test.go`, `api_watchorder_test.go` | `SearchBooks` and `CheckAnimeWatchOrders` were the two uncovered API handlers. The book test stubs the search URL the lazily built client reads, so the mapping (key forms, trimmed title, absent author/year/cover) and the 404-is-final rule are asserted against canned payloads; the watch-order test points the AniList endpoint at a GraphQL error to check the handler's `updated_count`/`failed_count`/`failures` mapping, and asserts a second request neither calls the provider nor clears the running sweep's guard. | `TestSearchBooksEndpointMapsOpenLibraryResults`, `TestSearchBooksEndpointReportsProviderFailure`, `TestSearchBooksEndpointRejectsABlankQuery`, `TestCheckAnimeWatchOrdersEndpointReportsProviderFailures`, `TestCheckAnimeWatchOrdersEndpointDoesNotStackRuns` |
| `beginDerivedEdit` | `store_jsonl_derived.go` | Five methods repeated the same ctx check, id validation and lock-then-read preamble; `HasDerivedMetadata` was the one variant without the id check. | `store_jsonl_derived_test.go` |
| One stub response builder | `testhelpers_test.go`, five provider test files | `jsonResponse`, `tvmazeResponse`, `imdbScalar`, `seriesGraphScalar`, `scalarResponse` and `openLibraryResponse` were identical. | `make -C watchlistd test` |
| One season-ownership predicate | `watchorder_airing.go` | The batch closure and the single-item predicate carried the same four-part check (type, record found, title match, non-zero season count). | `watchorder_*_test.go` |
| Package rules only | `doc.go` | The file-group map duplicated `docs/repo-map.tsv` and went stale; it now holds only rules grep cannot show. | review |
| Stable sidecar bytes | `localstate.go`, `sidecar.go`, `api_server.go` | json/v2 iterates a map in random order, so `library_state.json` came out in a different byte order on every save. `decorateWatchlistRevision` hashes that file, so a save that changed nothing still moved the revision clients compare. `writeJSONSidecar` now encodes deterministically for the same reason. | `TestSaveLocalStateRewritesIdenticalBytes`, `TestLocalStatePatchChangesWatchlistRevision` |
| Dead parameters dropped | `calendar.go`, `calendar_test.go` | `currentCalendarSourceRevision(ctx, repoPath)` used neither, and `patchCalendarGist` took a repo path and a revision it was documented to use but ignored. | `calendar_test.go` |
| Tag edits re-read the journal first | `storage_mutations.go` | `UpdateTags` read item state before any append, and `Append` is what re-reads the journals, so a tag edit could act on an item a peer journal had already deleted. It now calls `prepareItemMutationLocked` like every other item mutation. | `TestItemMutationsSeeAPeerDeleteTheirCacheMissed` |
| Watch-order broadcast carries the file digest | `watchorder_store.go`, `api_watchorder.go` | A watch-order save broadcast the bare journal revision, which that save does not change, so two consecutive edits sent the same string and a subscribed client that already held it ignored the second. All three call sites now broadcast `watchOrderRevision`, and the comment above the call ("its digest rides the revision") is finally true. | `TestSavingWatchOrdersBroadcastsARevisionAClientCanSee` |

## Modules

| Module | Files | Invariant that must hold | Covered by |
|---|---|---|---|
| Journal records | `events.go`, `event_payload.go` | Event shapes and payload keys are append-only; a new member never renames one. | `api_test.go`, `event_storage_test.go`, `compaction_future_fields_test.go` |
| Replay | `events_apply.go`, `event_storage.go` | Applying the journal is idempotent and order-independent across nodes; a failed append reports whether it may have committed. | `regression_replay_test.go`, `regression_partial_events_test.go`, `events_replay_test.go`, `journal_fixture_test.go`, `event_storage_test.go` |
| Journal read | `store_jsonl.go`, `store_jsonl_load.go`, `journal_index.go` | The snapshot offset fast path never skips an event; a corrupt line is counted, not fatal; `Store.LoadItem` hands out a clone, never the cached value. | `store_jsonl_test.go`, `journal_index_test.go` |
| Journal append | `store_jsonl_append.go` | Sequencing, the per-event byte limit and cache invalidation stay under the journal lock; no duplicate or lost line. | `store_jsonl_test.go`, `regression_journal_test.go` |
| Snapshot / compaction | `compaction.go`, `snapshot_file.go`, `snapshot_guard.go` | Compaction may drop only journal bytes the snapshot covers; the replayed state never changes and members this build does not model are never dropped (it refuses instead). | `snapshot_convergence_test.go`, `compaction_future_fields_test.go`, `regression_replay_test.go` |
| Derived metadata | `store_jsonl_derived.go` | Provider fields and user tag suppressions stay separate; a missing sidecar is not an error. | `store_jsonl_derived_test.go`, `regression_derived_metadata_test.go` |
| Item storage | `storage_checks.go`, `storage_items_events.go`, `storage_items_load.go`, `storage_items_metadata.go`, `storage_items_mutate.go`, `storage_items_upsert.go`, `storage_lock.go`, `storage_mutations.go`, `storage_paths.go`, `storage_state.go`, `filelock.go` | Every item mutation holds the storage lock and re-reads the journals (`Append` does, or `prepareItemMutationLocked` before reading) so it never acts on a cache a peer write has outdated; `errItemNotFound` and a write failure stay distinguishable. | `storage_test.go`, `view_state_test.go`, `storage_lock_linux_test.go`, `filelock_linux_test.go` |
| Revision | `revision.go`, `contractrevision.go` | Every `MediaItem` field reaches the digest; two builds agree on the encoding; an unstamped build neither claims nor trusts a contract revision. | `revision_test.go`, `contractrevision_test.go`, `contracts_test.go` |
| Machine-local state | `localstate.go`, `localpaths.go`, `manual_metadata.go`, `hidden.go`, `sidecar.go` | Nothing machine-local reaches the journal; a corrupt sidecar is quarantined and rebuilt; sidecar writes are atomic and deterministic; a cache hands out copies. | `localstate_test.go`, `localpaths_test.go`, `manual_metadata_test.go`, `hidden_test.go` |
| API handlers | `api_catalogue.go`, `api_contract.go`, `api_errors.go`, `api_items.go`, `api_items_hidden.go`, `api_items_ignored.go`, `api_items_progress.go`, `api_items_refresh.go`, `api_playback.go`, `api_playlists.go`, `api_related.go`, `api_server.go`, `api_torrents.go`, `api_watchorder.go`, `generated_handler.go`, `validation.go`, `hub.go` | Typed responses match the contract; a storage failure is retryable 500, a refusal is 4xx; contract arrays are never null (the provider-backed ones build results with `make`, the rest are asserted empty by `TestEmptyCollectionsEncodeAsArrays` — which is how `/api/anime/recommendations` was caught returning its zero value, a nil slice, when it had no id); every contract member of `MediaItem` is mapped. | `api_test.go`, `api_contract_test.go`, `api_contract_server_test.go`, `api_contract_items_test.go`, `api_contract_localpaths_test.go`, `api_contract_providers_test.go`, `api_contract_mapping_test.go`, `api_contract_setup_test.go`, `api_catalogue_test.go`, `api_items_hidden_test.go`, `api_items_type_test.go`, `api_playlists_test.go`, `api_torrents_test.go`, `api_watchorder_test.go`, `api_watch_order_throttle_test.go`, `maintenance_contract_test.go`, `validation_test.go` |
| Watch order | `watchorder_airing.go`, `watchorder_api.go`, `watchorder_check.go`, `watchorder_json.go`, `watchorder_mark_transaction.go`, `watchorder_merge.go`, `watchorder_model.go`, `watchorder_overrides.go`, `watchorder_patch.go`, `watchorder_premiere.go`, `watchorder_seasons.go`, `watchorder_status.go`, `watchorder_store.go`, `watchorder_timeline.go` | A record belongs to one show; seasons, links and progress survive a merge and a round trip; a save broadcasts the decoration a client polls, since `watch_orders.json` is not journaled. | `watchorder_test.go`, `watchorder_check_test.go`, `watchorder_completion_test.go`, `watchorder_display_order_test.go`, `watchorder_fixture_test.go`, `watchorder_json_test.go`, `watchorder_link_test.go`, `watchorder_merge_test.go`, `watchorder_missing_earlier_test.go`, `watchorder_new_badge_test.go`, `watchorder_ownership_test.go`, `watchorder_played_regression_test.go`, `watchorder_progress_unit_test.go`, `watchorder_real_seasons_test.go`, `watchorder_season_layout_test.go`, `watchorder_season_override_test.go`, `watchorder_seasons_test.go`, `watchorder_seen_test.go`, `watchorder_store_test.go`, `watchorder_store_lock_linux_test.go`, `watchorder_torrent_status_test.go`, `watchorder_tracking_test.go`, `season_heuristics_fuzz_test.go` |
| Providers | `client_anilist.go`, `client_anilist_airing.go`, `client_anilist_graph.go`, `client_anilist_rating.go`, `client_gist.go`, `client_igdb.go`, `client_tvmaze.go`, `client_wikidata.go`, `anilist_ratelimit.go`, `tvmaze.go`, `tvmaze_refresh.go`, `imdb.go`, `omdb.go`, `openlibrary.go`, `seriesgraph.go`, `preview.go`, `provider_http.go`, `provider_retry.go` | Retry budgets are bounded and honour cancellation; a metadata client maps answers into domain values and never writes watchlist state, so a failure cannot half-apply an item. | `client_anilist_test.go`, `client_wikidata_test.go`, `anilist_ratelimit_test.go`, `imdb_test.go`, `openlibrary_test.go`, `seriesgraph_test.go`, `tvmaze_refresh_test.go`, `tvmaze_schedule_test.go`, `tvmaze_sweep_test.go` |
| Related titles | `related_feed.go`, `related_feed_posters.go`, `related_items.go`, `related_titles.go`, `relatedtitles_ratings.go`, `relatedtitles_refresh.go` | A hidden related item is matched by the feed row's item id; a stale sidecar is refreshed, not trusted. | `related_items_test.go`, `related_titles_test.go`, `relatedtitles_ratings_test.go` |
| Ratings | `item_ratings.go` | Scores are derived data: never journaled, refreshed on the provider schedule. | `item_ratings_test.go` |
| Availability | `availability.go`, `availability_match.go`, `media_inventory.go` | A scan honours cancellation and only reads; `remoteAvailability` folds peer files into a cached map and writes nothing. | `availability_test.go`, `media_inventory_test.go`, `media_types_test.go` |
| Watch history / playback | `history_collect.go`, `history_export.go`, `history_merge.go`, `history_mpv.go`, `mpvlogwatch.go`, `playback.go` | A host only writes its own snapshot; merging keeps one record per show, newest timestamp wins, and a resume position never moves backwards for the same file. An entry the scan no longer mentions survives only while its path still matches the title, unless a player reported the item explicitly. A playback report updates history, never item metadata. | `history_test.go`, `history_parse_test.go`, `history_export_test.go`, `playback_test.go` |
| Calendar | `calendar.go` | A populated calendar is never replaced by an empty result, locally or in the Gist; the Gist PATCH carries the ETag just read and a 412 defers, while a 400 (GitHub rejecting `If-Match`) retries unconditionally — deliberate, and the only path that can overwrite a concurrent publish; DTSTAMP derives from `AddedAt` so an unchanged calendar keeps its bytes. | `calendar_test.go`, `TestSyncCalendarGistRecoversFrom400WithoutIfMatch`, `TestSyncCalendarDeterministicDTSTAMP` |
| Torrents | `torrentsearch.go`, `torrentsearch_jackett.go`, `torrentsearch_nyaa.go`, `torrentsearch_piratebay.go`, `torrentsearch_rutor.go`, `torrentstorage.go`, `torrentstream_http.go`, `torrentstream_service.go`, `torrentstream_stream.go`, `torrenttrackers.go` | Pieces stay bounded and in memory; one request helper serves the public engines; a failing search engine degrades to a warning. | `torrentsearch_test.go`, `torrentstorage_test.go`, `torrentstream_test.go`, `torrenttrackers_test.go` |
| LAN | `lanserve_dav.go`, `lanserve_discovery.go`, `lanserve_inventory.go` | `SetServing` is the single switch: discovery advertises `serving` from it, and a peer's start/stop request changes only this host's server. | `lanserve_test.go` |
| Election / leases | `election.go`, `lease_publication.go`, `leases_git.go` | `masterOnly` maintenance actions refuse off-master with 409; an expired or malformed lease is ignored. The API port, not the lease, keeps one daemon per host serving. | `election_test.go`, `lease_publication_test.go`, `leases_git_test.go` |
| Daemon | `daemon.go`, `background_health.go`, `maintenance.go`, `mymedia_config.go` | Shutdown waits for in-flight requests and jobs; a browser origin cannot trigger maintenance; config defaults never override an explicit setting. | `daemon_test.go`, `background_health_test.go`, `maintenance_contract_test.go` |
| Patch WAL | `patch_receipt.go`, `patch_recovery.go`, `patch_transaction.go` | An interrupted patch is rolled forward exactly once, never half-applied; an undecodable intent is quarantined and left to the client's retry. | `patch_receipt_test.go`, `patch_recovery_test.go`, `patch_transaction_test.go` |
| Playlists | `playlists.go` | A playlist name or media id is validated before it becomes a path; names are ordered and foreign files skipped. | `playlists_test.go`, `api_playlists_test.go` |
| Domain / plumbing | `models.go`, `domain_values.go`, `jsonutil.go`, `json_record.go`, `cache_ttl.go`, `generate.go`, `doc.go` | `cloneMediaItem` copies every reference field; a bounded TTL cache hands out copies; deterministic encoding is used for every file the revision hashes. | `models_test.go`, `cache_ttl_test.go`, `media_types_test.go` |
| Provider regressions | `testdata/provider`, `testdata/journal` | Synthetic provider payloads keep replaying to the expected state. | `provider_regression_test.go`, `regression_derived_metadata_test.go`, `regression_helpers_test.go`, `regression_journal_test.go`, `regression_partial_events_test.go`, `regression_replay_test.go`, `journal_fixture_test.go` |
| Test scaffolding | `testhelpers_test.go`, `sandbox_test.go` | `TestMain` redirects HOME, XDG dirs and TMPDIR into a sandbox under `/dev/shm` (or `TMPDIR`); helpers clone fixtures instead of mutating them. | every test |

## Subpackages and generated code

| Package | Files | Rule | Covered by |
|---|---|---|---|
| `internal/config` | `config.go` | Only the watchlist settings are read; an empty lease path fails. | `config_test.go` |
| `internal/version` | `version.go`, `contract.go` | An unstamped build neither claims nor trusts a contract revision. | `contract_test.go` |
| `cmd/watchlistd` | `main.go` | Serves the API without a desktop or tray session. | `make -C watchlistd build` compiles it; `daemon_test.go` covers the `Daemon` it starts. |
| `cmd/gen-userscript-api` | `main.go`, `client.go`, `jsdoc.go` | The generated client exposes only JSON and empty responses, keeps wire types, and rewrites the file only when its bytes change. | `main_test.go`, `client_test.go`, `jsdoc_test.go` |
| `anilist` | `generate.go`, `generated.go` (generated) | Query changes come from `operations.graphql` + `schema.graphql`; never hand-edit `generated.go`. | the `watchorder_*` tests construct its nodes; `make -C watchlistd generate-watchlist-api` for regeneration |
| `api` | `gen.go` (generated) | From `openapi.yaml`; never hand-edit. | `make generate-watchlist-api`, `contracts_test.go` |

## Test suite audit

Objective checks, re-run when the suite changes:

- **Assertion coverage.** Parsing each `func Test…(*testing.T)` body for
  `t.Fatal`/`t.Error`/`require.`/`assert.` leaves two tests with no direct
  assertion: `TestReplayConvergesAcrossPermutationsAndDuplicateEvents` and
  `TestReplayRandomizedEventSetsAreOrderIndependentAndIdempotent`. Both delegate
  every comparison to `requireReplayStable`, so they are covered, not vacuous.
- **Duplicate code.** `golangci-lint --default=none --enable dupl` with a
  45-token threshold reports six functions in three files: hide/unhide for
  hidden ids (`api_items_hidden.go`), hide/unhide for related ids
  (`api_related.go`), and notes/tags updates (`api_items_progress.go`). Each
  parses the id, calls one mutation and builds a per-operation response union,
  listed under "Considered and left alone". The reported test duplicates are
  fixture literals.
- **Error handling.** `nilerr` reports six sites (`availability_match.go`,
  `media_inventory.go`, `preview.go`, `snapshot_guard.go`); each is the module's
  documented "an unreadable entry is not fatal" policy, not a swallowed write.
- **Dependencies.** `govulncheck ./...` reports no reachable vulnerability:
  `pion/dtls` v3.1.4, `pion/stun` v3.1.5 and `go.opentelemetry.io/otel` v1.47.0
  close the module side, and `go 1.27.5` in `go.mod` includes the
  GO-2026-6859 `net/http` header-race fix around `MaxBytesReader`, reached
  through the torrent upload handler.
- **Test inventory.** Counts are intentionally not pinned in this checklist;
  use `go test -list` when reviewing the current suite. A test that asserts a
  production constant is legitimate only when the constant is the invariant
  (`store_jsonl_test.go` counts replayed events against
  `DefaultCompactionSize`). The only stubs are HTTP transports
  (`stubHTTPClient`, `jsonResponse`); a test asserts on the transport only for
  a request shape the contract owns (a path or a query), as
  `TestImdbSearchUsesTheFirstRuneAsTheSuggestionSection` does.
- **Time behaviour.** The pacing, retry, debounce, heartbeat and idle-reaper
  timer checks use `testing/synctest` virtual time. Other tests select on
  bounded `time.After` conditions (`watchorder_check_test.go`,
  `tvmaze_sweep_test.go`, `storage_test.go`, `related_titles_test.go`).
  Production `LANService.resendRequest` waits between UDP retries in its own
  goroutine.
- **Hermeticity.** No test reads `~/.config/mymedia` or `~/.cache`; `TestMain`
  redirects `HOME`, XDG and `TMPDIR` into the sandbox, and the tests that name
  those paths (`calendar_test.go` git fixtures) run against a temp root.
  `make test-race` is the separate concurrency check and is not part of the
  default target.

## Test rules

- A provider test stubs the transport (`stubHTTPClient`, `jsonResponse`) and
  asserts the mapped domain value; it asserts on the request only when the
  request shape is the contract (a query parameter, a path).
- A test asserts a contract or an invariant. Mirroring a production constant or
  asserting that a stub was called proves nothing.
- A test that depends on time injects the clock (`ttlCache.now`,
  `LANService.now`) or selects on a job signal with a bounded timeout; no test
  sleeps to advance time.
- A contract mapping test compares against the JSON round trip, so a field added
  to both the domain type and the contract fails until the mapping carries it.

## Considered and left alone

- `api_items_progress.go` (`UpdateNotes`/`UpdateTags`) and
  `api_items_hidden.go`/`api_related.go` (hide/unhide) repeat a five-line
  prologue: parse the id, reject a missing body, call the mutation, map the
  error. The response union types are generated per operation and cannot be
  constructed by one generic without reflection, so a helper would move the
  lines, not remove them.
- `storage_mutations.go` repeats the id-validate and lock prologue in
  `mutateItemErr` and `UpdateTags`. The two differ in whether
  `prepareItemMutationLocked` runs, so collapsing them would hide the finding
  below rather than fix it.
- Sidecar reads are not unified the way `writeJSONSidecar` unifies writes: each
  reader has its own policy (strict wrap, warn-and-default, missing-as-empty,
  version gate), so a `readJSONSidecar` generic would only move the `ReadFile`
  and `Unmarshal` lines and add a type parameter to learn.
- `lanserve_dav.go:mimeTypeFor` looks duplicated only to a detector that
  normalizes string literals; the cases are distinct extensions.
- `setOptional[T]` keeps the zero value as its clear signal because both callers
  (an upcoming season count and an upcoming air date) use zero for "unknown".
  Encoding a tri-state would push that decision into every caller.

## Open findings (not yet changed)

- `decorateWatchlistRevision` reads and hashes `watch_orders.json` and
  `library_state.json` on every revision poll, SSE heartbeat and broadcast. A
  size+mtime cache would cut the steady allocation, but a same-size rewrite
  inside one timestamp tick could serve a stale revision, so it needs a
  content-aware invalidation before it is safe.
- `events.go:mergeItemPayload` marshals the existing item, unmarshals it into a
  member map, merges the patch and marshals again. It runs per partial event
  during replay; a field-dispatch applier would remove the round trip but must
  reproduce the same unknown-member behavior.
- `calendar.go:renderCalendarICS` writes long lines unfolded: RFC 5545 folds at
  75 octets, and a revision or a long title passes that. Calendar clients are
  lenient in practice, so this is a spec deviation, not a known break. Fixing it
  means a fold helper over every property line, and the Gist keeps the bytes it
  is given.
- `store_jsonl_load.go:loadJournalsLocked` builds a `filesByNode` map and an
  all-pairs disjointness check for the archive case, once per load.
- `client_igdb.go:SearchGames` escapes only `"` in the search literal, so a
  query containing `\` (or a control character) produces an invalid Apicalypse
  body. The fix depends on the query language's escape rules, which this
  repository cannot verify against the live API, so it is documented instead of
  guessed.
- `api_contract.go:apiInt64Ptr` widens a `uint64` provider id with a plain
  conversion. A value above `MaxInt64` would wrap negative where the round trip
  failed instead; `openapi.yaml` declares the field `int64` because TVMaze ids
  fit it, so the wrap is unreachable for a conforming provider.

## Review pass: shared ID normalization, one lease predicate, cheaper read projections

No contract, journal-format or sidecar-byte change. Every edit below is a
same-behavior substitution checked against the call sites in this tree; the
module matrix above still names every file and its invariant.

| Change | Files | Why | Gated by |
|---|---|---|---|
| `cleanID` replaces the hand-written `ToLower(TrimSpace(...))` copies | `api_watchorder.go`, `client_anilist_airing.go`, `relatedtitles_ratings.go`, `watchorder_store.go`, `watchorder_check.go`, `localstate.go`, `patch_receipt.go` | One normalization rule for ids, titles and cache keys; the copies could drift. `ToLower` and `TrimSpace` commute (case folding never touches whitespace), so each swap is byte-identical. | `api_watch_order_throttle_test.go`, `watchorder_store_test.go`, `storage_test.go` (check-cache key tests), `localstate_test.go`, `patch_receipt_test.go` |
| `imdb.go` stops shadowing `cleanID` with a local variable | `imdb.go` | A local named after the package function hid the helper from every reader of `Artwork`; the local is now `cid`. | `imdb_test.go` |
| `leaseRecordUsable` owns the four shared lease checks | `election.go`, `lease_publication.go` | The election filter and the publication probe repeated the same hostname/clock/expiry checks; only the liveness window differs and stays with the publication caller. | `election_test.go`, `lease_publication_test.go` |
| Watch-order views read one `LoadItemsMetadata` projection | `watchorder_api.go` | `apiWatchOrderView` loaded the full item set twice per call (view + enrichment) and cloned notes/synopsis/tags/genres nothing in the enrichment reads; one projection now serves both passes, and `GetWatchOrders`/`apiWatchOrderRecord` use the same projection. All fields the enrichment reads (id, type, title, progress, completion, playback stamps, updated_at) survive the projection. | `watchorder_ownership_test.go`, `watchorder_display_order_test.go`, `watchorder_torrent_status_test.go`, `watchorder_missing_earlier_test.go`, `watchorder_new_badge_test.go`, `watchorder_played_regression_test.go` |
| `trackedMediaClaims` uses the metadata projection | `media_inventory.go` | It reads only id, type, title and last watched path; the full clone copied text fields it never touches. | `media_inventory_test.go` |
| `linkedMarkOperationPrefix` names the receipt namespace | `watchorder_mark_transaction.go` | The prefix is part of the operation-id protocol shared with patch receipts, not an inline literal. | `watchorder_seen_test.go` (linked-mark recovery) |

Deliberately unchanged in this pass (reasons recorded in the sections above):
`decorateWatchlistRevision` per-poll hashing, `mergeItemPayload`'s JSON round
trip, ICS line folding, the IGDB search literal escaping, and the `apiInt64Ptr`
widening. Also left for a compile-verified pass: typing
`ViewHistoryEntry.Kind` as a named string type, which crosses the API mapping
and several test helpers that construct it from plain strings.

The verification gate for this earlier pass was recorded but not run at the
time. The follow-up below adds the checks to CI and records the current
verification separately.

    gofmt -l .
    go vet ./...
    make -C watchlistd test
    make -C watchlistd test-race

Race follow-up: `TestPlaybackReportAppendsResumableViewHistory` hardcoded its
peer snapshot as `host-a`, so on a host actually named `host-a` the
"peer" file was this host's own snapshot and the merge correctly kept both
records (`require.Len(local, 1)` saw 2). The peer name now avoids `os.Hostname()`;
no production code changed for this failure.

## Review follow-up: state safety, contract enforcement, and CI gates

The cross-module review findings were checked against this tree and addressed
where they apply to `watchlistd`:

- Revision broadcasts are change signals. SSE handlers re-read and decorate
  the current revision once, so local-state broadcasts cannot be decorated
  twice or overtake a later journal update.
- Manual metadata ownership is cleared when a provider upsert or media-type
  override supersedes the protected values. Sidecar write errors now propagate
  through mutation paths.
- Torrent add, reap, drop, and close operations share lifecycle synchronization;
  watch-order and storage-file mutations use a consistent in-process and
  cross-process lock order.
- Journal replay counts survive a raw `Load` and no-op compaction. AniList
  transient failures remain retryable; anime search, detached watch-order
  jobs, local-path scanning, LAN shutdown waits, and Gist retry errors follow
  the documented fallback and cancellation behavior.
- Every JSON object request body rejects unknown fields. Generated bindings and
  the contract digest are checked together, and the contract test exercises an
  unknown PATCH property.
- Regression coverage includes mixed mutations and replay, concurrent SSE and
  revision reads, torrent lifecycle races, malformed parser inputs, response
  schema validation, and shared configuration repository rebase behavior. Dotfiles sync ignores
  recovery directories and no longer silently keeps one host's watch-order
  file during a merge.
- CI runs Go tests automatically for watchlist and shared Go-library changes,
  alongside race, stress, deadlock, fuzz-smoke, lint, vulnerability, codegen,
  and OpenAPI breaking-change checks. NilAway now runs as a blocking static
  check; broad shadow/dead-code reports remain advisory while their findings
  are triaged.

Repository-wide shell setup validation and live third-party provider checks
remain owned by the root setup and sanity workflows; they are outside the
`watchlistd` changes in this follow-up. The existing LAN and daemon lifecycle
tests cover the affected components without adding a monolithic two-daemon
subprocess test to a package with shared process-wide state.
