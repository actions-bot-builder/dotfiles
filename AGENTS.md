# Contributor guidance

This tree is the standalone application repository. Paths in this file and in
app documentation are relative to this tree.

## Build and test

The root `Makefile` is the supported build API:

```sh
make list
make build APP=mymedia CPU=native
make test APP=mymedia CPU=native
make version-auto
make version APP=common-qt
make release-plan
```

Component-local Make targets are available for development. Inspect the
component Makefile for its targets and variables; some component Makefiles do
not define a `help` target. Existing app READMEs and Makefiles document
component-specific dependencies, configuration, and installation notes.
`docs/build-dependencies.md` tracks Arch/CachyOS package groups for each
component. Keep it aligned with the release workflow and each package recipe;
successful CI builds do not replace a clean-machine install check. Builds must
not rely on private checkout paths or credentials.

Run the app integration contracts with `make test-app-integration`. Native C++
tests are registered with CTest; use their Make targets such as
`make -C mymedia test-matching R='watchlist|contract'`, which preserve the
configured test environment. Do not invoke Qt test binaries directly. Run Go
tests from the module with `go test ./...`, and Rust tests from the workspace
with `cargo test` or the owning Make target.

## File summaries

`docs/repo-map.tsv` uses a Go file's leading `//` comment and a C++ app
header's file or class doc comment as its purpose. Add a short summary to Go
files and C++ app `.h`/`.hpp` files when the path and filename alone do not
explain what they contain; skip trivial, self-explanatory shims.

## Ownership

| Area | Responsibility |
|---|---|
| `mymedia/` | Qt watchlist and media browser |
| `watchlistd/` | Go backend and watchlist API |
| `musicplayer/` | Qt music library and player |
| `watchers/` | Rust desktop watchers and Spicetify integration |
| `userscripts/` | IMDb, music-stream, and Watchers Status userscripts plus shared browser libraries |
| `rclone-go/` | Go OmniTray apps and plugins, and Dolphin plugin |
| `plasmoids/` | All Plasma widget packages; app-specific tests stay with their owning app |
| `libs/` | Shared Qt, Go, token, schema, and build libraries |
| `scripts/`, `make/`, `cmake/` | App-owned generators, build helpers, and integration support |
| `tests/` | App-owned build, API, packaging, and cross-component regression tests |

Keep application tests and fixtures beside the app behavior they protect. Test
fixtures must be synthetic and must not contain personal histories, machine
names, private paths, credentials, or real user configuration.

## Persisted data, migrations, and `dotfiles-sync` compatibility

Any change to how data is stored under XDG directories (`$XDG_CONFIG_HOME` /
`~/.config`, `$XDG_DATA_HOME` / `~/.local/share`, `$XDG_CACHE_HOME` /
`~/.cache`) or `$DOTFILES_SYNC_REPO` must be safe for **multi-version jumps**
(e.g. `v0.0.3` -> `v0.0.10`) **and** **skewed PCs**. Because `dotfiles-sync/`
shares important config and state across machines, assume both directions can
occur:

1. **Older data + newer app** (e.g. a skipped upgrade, or a failed/delayed git
   pull on one PC).
2. **Newer data + older app** (e.g. one PC has not updated its binary yet, or a
   rollback occurred).

Follow these rules for persisted config and state files (inbound HTTP/API
request bodies may still reject unknown fields strictly):

- **Always version the format.**
  - C++/Qt JSON: opt into `static constexpr int kDataRevision` with
    `CommonUi::AppConfigBase` and `CommonUi::JsonStore::saveShared()` (key
    `"data_revision"`).
  - QML: use `NativeJsonStore::loadConfig()` / `saveConfig()` with a positive
    revision.
  - Rust JSON: follow `shared_data_revision` (`"data_revision"`), returning
    `0` when absent and `u64::MAX` when corrupt/non-integer.
  - Go / Python / JSONL / SQLite / XML: carry `schema_version` or
    `data_revision` (or format-equivalent marker such as
    `XspfHandler::kDataRevision` or SQLite's `schema_version` setting).
  - Treat a **missing** revision marker as `0` (legacy unversioned), and a
    **corrupt, negative, fractional, boolean, or non-integer** marker as the
    maximum value (`INT_MAX` / `u64::MAX` / `sys.maxsize`) so it is never
    mistaken for an old file and overwritten.
- **Stepwise, idempotent migrations.** Bump the revision whenever a stored
  field is renamed, moved, split, retyped, or removed. Apply ordered,
  cumulative migrations (e.g. `0 -> 1 -> ... -> N`) on load rather than
  assuming the previous release version. Migrations must be safe to re-run if
  an older file reappears later (e.g. after a delayed `dotfiles-sync` pull).
  When moving data to a new destination (such as secrets moved to `.env`),
  verify the new write succeeds before removing the legacy key, and keep read
  shims for legacy shapes.
  - **`AppConfigBase` caveat:** `AppConfigBase::loadFrom()` captures
    `m_savedState` *after* `afterLoad()`. Any field modified inside
    `afterLoad()` looks unchanged during `saveTo()`, while `saveShared()` still
    stamps the new `data_revision`. Track explicit dirty flags (as
    `mymedia/src/core/config.cpp` does) or write migrated keys explicitly with
    `JsonStore::saveShared()` before advancing `data_revision`.
- **Never delete unknown data or downgrade newer revisions.**
  - Do **not** reject unknown keys in persisted JSON config/state files (do not
    use `deny_unknown_fields` or strict key-subset checks on synced files).
  - Preserve unknown keys (both top-level and inside nested objects) when
    rewriting a file. Prefer sparse, changed-field overlays like
    `JsonStore::saveShared()` and `JsonStore::mergeListEdit()` so a stale PC
    running the latest build does not erase fields synced later.
  - When a file declares a revision **higher** than the current build writes,
    load known fields safely with defaults for missing ones, and **refuse to
    overwrite, downgrade, compact destructively, or quarantine** it as corrupt.
  - Never treat unreadable/invalid JSON as empty defaults on write; preserve the
    file (or quarantine to a recovery directory where the store explicitly
    supports rebuilding from an authoritative journal, as `watchlistd` does).
- **Atomic, locked, host-scoped writes.** Write via temp file in the same
  directory + `fsync` + atomic rename (`QSaveFile`, `os.replace`, etc.) under an
  advisory lock (`CommonUi::FileLock` / `flock`). Keep ephemeral or
  machine-local state (caches, window sizes, host-specific paths) out of shared
  configs—use `JsonStore::cachePath()` or `JsonStore::hostConfigPath()`.
- **Test every storage change.** Add unit tests covering:
  1. Multi-step migration from unversioned (`0`) and intermediate revisions,
     plus idempotency when re-run.
  2. Round-trip preservation of unknown future keys (top-level and nested).
  3. Higher-revision and corrupt-revision refusal (no crash, no overwrite, no
     quarantine).
  4. Preservation of invalid/malformed JSON on write.

## Startup readiness for `dotfiles-sync` consumers

`dotfiles-sync` is one live shared application-data checkout across machines;
do not copy it into per-machine data directories or change its storage/migration
policy to work around a launch path. Any app or tool that reads or writes that
checkout must wait for a successful canonical sync before normal work, and
failed/timeout/auth/network/conflict/lock syncs must never silently fall through.

Use `scripts/dotfiles_sync_gate.py` (installed as `dotfiles-sync-gate`), which
owns the host-local coordination marker/coalescing under XDG state and takes
the established `<repo>/.git/dotfiles-sync.lock` writer lock. Reuse its canonical
fetch/commit/rebase/push protocol; never add a competing raw `git pull`, reset,
clean, stash-drop, or competing readiness marker. Launch orchestration must not
require MyToolbox to be running before the gate can sync.

When adding a new `DOTFILES_SYNC_REPO` consumer, a new launch path (desktop
template, installer wrapper, systemd unit, Makefile `run`/`install` target, or
release installer path), update the gate/live inventory and add synthetic tests
for sync-before-exec, failure blocking/retry, coalescing/lock contention, and
marker preservation/rejection. Keep the full contract, first-run requirements,
failure UX, and the explicit direct-binary gap documented in
`docs/dotfiles-sync-readiness.md`; do not claim direct invocations are protected
unless the app entrypoint itself implements the shared readiness hook.

## Shared Qt UI

Qt apps use the shared `QProxyStyle` in `libs/common-qt/src/ui/style/`. Put
shared style behavior there and cover it with Qt Test. The `qcommonuistyle`
plugin and PySide6 bindings are in `libs/common-qt/`; the `CommonUi` QML module
is in `libs/common-qt-qml/`. Use `style-debugger/` and `style-debugger-py/` for
visual review. See `libs/common-qt/API.md` and the app-specific API shards for
shared component contracts.

Release C++ apps link CommonQt statically. Keep this as the supported default:
the measured shared-library build saved about 3.3 MiB of aggregate PSS with the
four usual apps open, while private dirty memory rose and window readiness was
slower. A shared CommonQt library adds a runtime ABI and packaging dependency
for a small, workload-specific saving. The experiment and its measurements are
documented in `libs/common-qt/benchmarks/README.md`; repeat a controlled
benchmark and show a material benefit before proposing shared linkage again.
This guidance concerns C++ CommonQt binary linkage. It does not undo the shared
design-token source or installed CommonUi QML module, which serve theme parity
across Widgets and Plasma.

Generated outputs must be changed through their owning sources. Prefer
`make version-auto` when bumping changed components; both `make version-auto`
and `make version APP=<component>` run the full codegen pipeline automatically
(`generate-pre-version` before bumping and `generate-post-version` plus the
snapshot inventory check after; pass `SKIP_GEN=1` to skip generation). Run
`make generate-all` to regenerate everything without bumping versions, and run
`make check-generated` before submitting changes—it covers CommonUI bindings,
QML exports, API docs, parity matrix, `watchlistd` OpenAPI/GraphQL/userscript
codegen, `contract.revision`, C++ JSON fields, CMake source inventories, design
tokens, and release automation.
