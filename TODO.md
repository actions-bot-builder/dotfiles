# Common UI and app build review

This is the handoff plan and record for the build/theme/memory work. It includes
what the user asked for, decisions made during the conversation, implementation
status, evidence, and the remaining local and release follow-up.

## Goal and user decisions

- Review and improve the pipeline used to build and install daily apps on
  CachyOS KDE Plasma. Initial review scope: root `Makefile`, `AGENTS.md`,
  `docs/repo-map.tsv`, `libs/common-qt`, and `libs/common-qt-qml`.
- Prioritize downloaded app releases and the CommonUI installer.
- Keep both Qt Widgets and QML. Use `libs/design-tokens` to align theme roles
  and controls so plasmoids look like the apps. Do not remove this shared
  token/QML theme work.
- Preserve the already-installed MusicPlayer plasmoid while new downloads move
  to the versioned CommonUi SDK and live theme overrides.
- RAM scenario: four C++ apps open together while idle (MusicPlayer,
  Everything Search, Cliphist, MyMedia), plus active windows and plasmashell.
- The installer should recover missing supported Arch/CachyOS dependencies
  itself where it can request authorization, and explain precisely when a
  prerequisite cannot be bootstrapped.
- Development installs of apps such as MyToolbox and `watchlistd` must be
  distinguishable from published releases without hiding release availability
  or changing the apps' normal runtime behavior. A development build must run
  the same app code and checks as the published app so it remains a valid test
  build. Keep provenance outside the executable; do not add development-mode
  bypasses or change app data/config behavior. The user keeps important app
  data in `dotfiles-sync`; the same live shared data is used on the current
  machine and the other machines. Do not copy it into per-machine app data or
  redesign its storage/migration policy. Add the critical startup-readiness
  integration below so data-consuming apps wait for a successful sync before
  reading that shared checkout.
- A dynamic CommonQt shared library was considered for RAM. The measured gain
  was too small to justify its runtime ABI and packaging cost. Keep app
  releases statically linked to CommonQt and document this as project guidance.
  This decision is separate from sharing design tokens and the CommonUi QML
  module.

## Repository constraints

- The root `Makefile` is the supported build API. Use app/component Make
  targets.
- Native Qt tests run through their Make targets; do not invoke Qt test
  binaries directly. Run cross-component contracts with
  `make test-app-integration`.
- Run Go tests from the module. Update generated files only through their
  generators and run available `--check` modes.
- Persisted configuration changes must follow `AGENTS.md` versioning,
  migration, unknown-field-preservation, locking, and malformed-file rules.
- Fixtures must be synthetic. Do not include personal histories, machine
  names, credentials, or real user config.
- The user authorized implementation and verification. Do not publish releases,
  change installed packages, or restart/alter the live desktop as part of this
  local work.

## Findings and measurements

- The original app/plasmoid bundles could load several separate CommonUi QML
  copies. Shared generated tokens and a versioned QML SDK reduce visual drift
  and duplicated theme sources while preserving old bundles during upgrades.
- An earlier QML prototype suggested roughly 2.3 MiB lower aggregate PSS when
  four processes used one shared theme-module instance instead of three
  copies. Treat that as a prototype observation, separate from the final
  CommonQt shared-library benchmark above; it was not a controlled release
  comparison.
- Five interleaved, isolated runs compared static and versioned shared CommonQt
  builds for MusicPlayer, Everything Search, Cliphist, and MyMedia. The helper
  uses fresh XDG homes, `bwrap`, a private D-Bus session, Xvfb, and fails closed
  without its sandbox.
- Four apps open together: median PSS was 155,055 KiB static versus 151,692 KiB
  shared (3,363 KiB, about 3.3 MiB or 2.2% lower with shared linkage). Private
  dirty memory was 97,784 versus 98,048 KiB, so it rose 264 KiB with shared
  linkage. The final window became ready at 805 ms static versus 939 ms shared.
  After resizing, PSS was 155,097 versus 151,597 KiB.
- When run alone, shared builds used 0.7–1.0 MiB more PSS per app. This small
  multi-process saving is not worth making release binaries depend on a
  separately upgraded CommonQt ABI/package. Keep production builds static.
- The four staged static executables total 31,448,824 bytes; the shared
  executables plus two required CommonQt DSOs total 25,006,840 bytes (about
  6.1 MiB smaller before packaging/compression). This disk saving is also small.
- A passive sample of plasmashell was about 615–621 MiB PSS. It was not a
  controlled before/after measurement and the live desktop was left untouched.
- Reproduction steps and full solo-app values are in
  `libs/common-qt/benchmarks/README.md`. Build scratch/results are under ignored
  `.build/review/`.

## Implemented

- Generated semantic theme roles and aliases from `libs/design-tokens` for
  both the CommonQt Widgets path and CommonUi QML palette; shared control/color
  state rules; alpha-preserving row hover; runtime QML theme tests at 1.0,
  1.25, and 1.5 scale factors.
- Migrated shared app/plasmoid controls and theme consumers toward the CommonUi
  API, including removing the duplicate Event Calendar CommonUi source copy.
  Added lazy QML helper/service accessors so theme-only imports do not eagerly
  load optional plugins.
- Updated MyToolbox's collapsed Twitch/link repeaters to defer delegates and
  kept its L4D2 server feed normalized across old/new records; it now carries
  join addresses into the widget's connect action. On Arch KDE, joins must
  invoke `steam 'steam://connect/<ip>:<port>'` directly; opening the scheme
  through the generic URL handler does not launch Steam reliably. The widget
  now uses `NativeShell.runDetachedShellCommand()` with a shell-quoted argument.
  Regression tests cover the data shape and helpers.
- Added a versioned CommonUi SDK marker for new widget bundles, a package
  version floor, install-time SDK probing before replacing widgets, and legacy
  bundled-module support. Added installer/self-update handling and regression
  tests for compatibility and safe failure behavior.
- Hardened SDK package bootstrapping against release-order races. SDK update
  builds now pin the exact checked repository revision; the PKGBUILD uses the
  immutable version tag when published and permits a matching `main` checkout
  before tag creation, while rejecting a source/package version mismatch. The
  local SDK install target also pins the committed checkout. The installer
  records CommonUI SDK as an optional package dependency, allowing an older
  installer to update itself even when SDK package resolution would otherwise
  block the update; the new installer then repairs the SDK before changing
  SDK-backed widgets.
- Improved the CommonUI SDK probe to list all earlier-path module conflicts
  together and state that it leaves files untouched. Added troubleshooting
  guidance. The current host probe finds user-local `ThemeBridge`, `Helpers`,
  and `Watchers.Native` modules ahead of `/usr/lib/qt6/qml`.
- The installer distinguishes standard MyToolbox and `watchlistd` development
  installs through a small, private sidecar written by their `make install`
  targets. The installer reads that file without executing either installed
  app. A successful release install removes the sidecar transactionally; a
  failed release install restores it. Published release availability is shown
  independently, with the selected release offered as an update.
- App startup and daemon behavior remain unchanged by development detection.
  MyToolbox retains its existing dirty-tree/non-main version-check behavior;
  the installer does not add a new channel-based bypass. The sidecar only
  describes the build that the normal install target placed on disk.
- The shared QML Button falls back to semantic design-token colors if an older
  ThemeBridge lacks button variants or supplies colors without readable text
  contrast. RAM Snapshot and Disk Usage already provide visible action labels;
  this fallback keeps those labels readable while the installer reports stale
  module shadowing.
- Self-update build stages and Ninja task counts now reach the invoking
  terminal, installer log, and GUI status instead of staying hidden in the
  cache log.
- The installer adds an information icon on app rows when the release manifest
  declares a version newer than the latest complete published assets. Its
  tooltip reports the declared and installable versions, and says when a
  version-matched App Releases build/test/publish job is active. The workflow
  includes component/version labels in those job names so the installer does
  not infer app status from an unrelated global run.
- The SDK package configures CommonQt and its QML plugins in one CMake tree.
  QML helpers reuse the existing CommonQt static archives rather than
  compiling a second CommonQt dependency tree.
- Added an opt-in experimental shared CommonQt build for local measurement;
  the supported root build forces it off by default. Added the isolated
  four-app benchmark helper and documented why shared linkage is not worth
  adopting.
- Updated app build/release docs, package dependency notes, release workflow
  path filters, theme-contract tests, and generated repo-map output.
- Updated this guidance in `README.md`, `AGENTS.md`, and
  `commonui-sdk/README.md`: static CommonQt linkage remains the supported
  release choice; shared design tokens and the QML theme SDK remain in use.

## Verification status

- [x] `make check-design-tokens`: 19 generated files current.
- [x] `python3 scripts/gen-cpp-json-fields.py --check`.
- [x] `make -C libs/common-qt-qml check-parity-matrix`: 172 headers current.
- [x] `make generate-repo-map && make check-repo-map`: 3,096 files current.
- [x] `cd libs/design-tokens && go test ./...`.
- [x] `PYTHONPATH=installer python3 -m pytest -q installer/tests`: 91 tests and
      69 subtests passed.
- [x] Reproduced the reported installer CI failure. The row-status test mixed
      an installed `intel13` build with a runner-selected CPU; it now selects
      `intel13` explicitly. The exact CI-style
      `PYTHONPATH=installer QT_QPA_PLATFORM=offscreen python3 -m unittest
      discover -s installer/tests -v` now passes all 102 tests.
- [x] Fixed the native server join action to run `steam` with a quoted
      `steam://connect/<ip>:<port>` argument, matching the Arch KDE behavior
      reported by the user. `make test-plasmoids` passes 42 QML tests and the
      L4D2 Go package test passes.
- [x] Regenerated and checked `libs/common-qt/cmake/sources.cmake` with
      `make -C libs/common-qt generate-sources` and `check-sources`.
- [x] API docs and version checks pass: the CommonQt API generator reports
      current docs, and `check_version.py` reports 0.0.3 files agree.
- [x] MyToolbox QML suites and `go test ./mytoolbox/l4d2` pass after switching
      its server join action to the explicit Steam command.
- [x] `make -C libs/common-qt test-matching R='theme'`: 1/1 passed after the
      final C++ theme changes and regenerated source list.
- [x] Benchmark build and five-run comparison completed; results recorded
      above and in the benchmark README.
- [x] Release, release-plan, workflow, and setup Python suites: 317 passed.
- [x] `make -C libs/common-qt-qml test`: snapshot checks passed, all 50 QML
      items stayed within the C++ visual thresholds, staged install smoke
      passed 22 tests, the theme runtime passed at all three scales (5 tests
      each), the QML suite passed 517 tests, and CTest passed 23/23.
- [x] `make test-app-integration` after the Steam command and installer CPU
      test changes: exited 0; Event Calendar/CommonUi contracts passed 21 tests.
- [x] Root production builds passed for MusicPlayer, Everything Search,
      Cliphist, and MyMedia with CommonQt statically linked. The shared option
      is `OFF` in the isolated production build cache. Cleared Cliphist's
      missing `RecentValues::Options::normalizer` initializer warning and
      rebuilt it without warnings.
- [x] `git diff --check` passes. The full diff/status was inspected; build and
      benchmark output remains ignored under `.build/review/`, with no host
      paths or user data in the tracked changes.
- [x] Fixed the reported self-update failure where `commonui-sdk-v0.0.5` had
      not yet been published when the installer attempted to build SDK 0.0.5.
      Installer self-update tests cover missing SDK, missing QML plugin,
      already healthy SDK, and repair of a newer installed SDK. All 8
      self-update tests pass; both installer packaging tests pass; both
      PKGBUILDs pass `bash -n`; and a real `makepkg --nobuild --nodeps` check
      confirmed a matching `main` source can be prepared when the SDK tag is
      absent. `make -n install-commonui-sdk` confirms the local target pins
      `HEAD`.
- [x] Diagnosed the reported apparent hang: the process was compiling the
      CommonQt SDK, and its cache log advanced through a 234-task build into a
      second 213-task CommonQt build while compiler processes remained active.
      The duplicate tree was the long delay. Added live stdout/log streaming,
      GUI build-stage/task progress, and regression tests for output relay and
      status updates, then merged both SDK build graphs.
- [x] Configured the combined SDK CMake mode and standalone QML CMake mode
      successfully. The combined Ninja graph has one `common-qt-core` build
      directory, and `commonui_helpers` links to that tree's CommonQt archives.
- [x] Confirm a fresh supported CommonQt configure emits
      `-DCOMMON_QT_EXPERIMENTAL_SHARED=OFF` by default.
- [x] `make generate-repo-map && make check-repo-map` passes for 3,096 files.
- [x] `make check-design-tokens`, C++ JSON field check, QML parity matrix,
      Python syntax checks, and benchmark shell syntax checks pass.
- [x] Confirmed why MyToolbox showed a development notice: the installed binary
      embeds the dirty-tree marker, which bypasses only MyToolbox's own startup
      version check. The installer uses separate state. Local installed state
      is v0.0.7/intel13; GitHub's manifest declares v0.0.9, while the newest
      complete published release for each optimized CPU target is v0.0.7.
- [x] Added the installer release-status information icon and tooltip, with
      model and Qt window coverage for pending and actively building releases.
      The declared version does not change the install action or the
      published-version comparison.
- [x] Investigated public App Releases run #68 at commit `48a03fa`. Its checks
      failed because a release-plan contract still expected the old PKGBUILD
      `tag=` syntax; the C++ app test failed because MusicPlayer's QML test
      imported the native build directory but omitted the shared `CommonUi`
      source module. Updated both contracts/import arguments locally.
- [x] Relevant Python release/installer suites: 314 passed, 61 subtests passed.
      MusicPlayer plasmoid QML tests: 40 passed. `make test-ctest-selection`:
      6/6 passed. Release workflow YAML and changed Python files parse cleanly.
- [x] CommonUI SDK shadow-path regression tests: 2 passed. The installed SDK
      probe passes with `QML2_IMPORT_PATH=/usr/lib/qt6/qml`; the default probe
      on this host reports all three stale user-local plugin modules.
- [x] Development-build UI, release install-state handling, sidecar security,
      token-based QML button fallbacks, and missing-SDK bootstrap regressions
      pass their targeted suites. The installer reads sidecars only and never
      executes an installed app to inspect it.
- [x] Confirmed there are no changes to `mytoolbox` or `watchlistd` runtime
      entry points/version logic for development detection. Their standard
      `make install` targets write provenance outside the binaries; release
      installs remove the marker transactionally.
- [x] Full root `make test`: all 30 component test targets passed.
- [x] `make test-app-integration` passed with the project's Event Calendar
      Python dependencies in a temporary venv: RAM/build guards, shell checks,
      398 Python contracts, plasmoid tests, and Event Calendar/CommonUi QML
      contracts all passed. A first run stopped only because this host lacked
      the declared `icalendar` test dependency; no system packages were changed.
- [x] `make -C libs/common-qt check-docs check-sources`: generated API docs and
      `cmake/sources.cmake` are current, covering the reported stale-source CI
      failure.

## Installer reliability gate

Treat the following as release blockers. Local unit tests are useful, but they
do not prove a first-time install or self-update on a clean CachyOS machine.

- [x] Audit dependency declarations against every build/install command. In
      particular compare `commonui-sdk/VERSION`, `commonui-sdk/PKGBUILD`, the
      installer SDK requirement copied into `/usr/lib/commonui-installer`, and
      `installer/PKGBUILD`'s `commonui-sdk` optional dependency. The installer
      floor now matches the single SDK VERSION source, tests fail on drift, and
      the release workflow installs every SDK `depends`/`makedepends` package
      and runs the generated CommonQt source/doc checks.
- [ ] Exercise dependency recovery using the packaged installer on a clean
      CachyOS VM. Cover absent `base-devel`/`makepkg`, `git`, `commonui-sdk`,
      and at least one SDK `makedepends` package; ensure Polkit authorizes the
      pacman operations and `makepkg --syncdeps` uses the configured
      `PACMAN_AUTH=(pkexec)` path. Verify that every required dependency is
      installed before the SDK/installer builds continue and that the app
      installs only after dependency setup succeeds.
- [ ] Cover recovery failures without leaving a half-updated installer or
      widgets: Polkit cancellation/denial, missing `pkexec` or `pacman`, no
      network, package mirror failure, pacman lock held, makepkg failure, and
      SDK package installation failure. The UI and log must identify the
      failed prerequisite and give a next step. A failed SDK check must leave
      existing widget links and user data intact.
- [ ] Review the complete self-update dependency path in
      `installer/commonui_installer/self_update.py`: bootstrap tools, fetch the
      exact checked installer revision, select a matching SDK tag or validated
      matching `main` source, resolve SDK build dependencies, build both
      packages, install through Polkit, and restart/reload only when required.
      Local implementation and tests cover base-devel/fakeroot detection, an
      exact fetched revision check, matching SDK tag/main recipe and VERSION
      validation, first install/current/older/newer SDK paths, SDK install and
      post-install verification failures, and mismatched revision/recipe/VERSION
      refusal. Packaged clean-machine validation of an older installer remains.
- [ ] Review the “hangs indefinitely” report on slow and silent subprocesses.
      Current output streaming exposes makepkg lines, but a long quiet step can
      still look stuck. Local code now emits periodic `STATUS:` heartbeats,
      bounds network metadata/download waits, and handles terminal cancellation
      without terminating an active pacman transaction; tests cover heartbeats
      and timeout exit 124. GUI/live-desktop smoke validation remains.
- [ ] Run the packaged installer smoke matrix from a non-root desktop account:
      first install with all prerequisites missing, update from the last
      published installer, repeat update (idempotence), install an SDK-backed
      app, and recover after an interrupted build. Confirm a release update
      installs the requested full Git revision and does not depend on private
      checkout paths or credentials.
- [ ] Verify package and release ordering from a clean clone: generate/check
      CommonQt sources and docs; produce release plan; build SDK before
      SDK-backed app bundles; ensure each bundle contains its required QML
      module; then validate package dependencies and every selected CPU asset.
      The release checks job now runs CommonQt source/doc checks and the SDK
      dependency baseline matches the recipe; multi-component release installs
      now roll back earlier dependency components together with state, and a
      failed restore retains its recovery backup. Clean-clone/package smoke
      validation remains.
- [ ] Keep QML module ownership safe during setup. Rehearse SDK upgrade with
      legacy bundled widgets, foreign symlinks, and user-local modules shadowing
      `/usr/lib/qt6/qml`. Setup must report conflicts before changing links,
      preserve user files, and never silently replace foreign symlinks. Do not
      auto-migrate the current user's local modules.
- [ ] Keep development detection an external label only. Re-review the diff to
      confirm `rclone-go/mytoolbox/main.go`, MyToolbox version-check logic,
      `watchlistd/cmd/watchlistd/main.go`, and watchlistd version logic remain
      unchanged; normal `make install` must run the same app behavior and data
      paths as before. Only the sidecar and installer presentation may differ.
      Confirm release installs clear sidecars transactionally and release
      availability remains visible while a dev binary is installed.
- [ ] After local checks pass, push/commit the fixes and inspect the actual
      App Releases run through build, test, and publish. Confirm the installer
      recognizes the exact component/version run and offers no release until
      all required assets for the selected CPU are complete.

## Critical task: gate app startup on successful `dotfiles-sync` synchronization

This is a user requirement, not an optional convenience. The user's machines
intentionally share the same application data through the configured
`dotfiles-sync` checkout. The current development machine already uses that
same data; the clean-machine installer trial must model an existing shared-data
setup rather than inventing a fresh or per-machine dataset. Before an app that
reads or writes this checkout starts normal work, it must wait for the
canonical `dotfiles-sync` synchronization attempt to finish successfully. A
timeout, network/authentication error, Git conflict, lock failure, or failed
sync must not silently fall through and let an app read stale/half-updated
files. Show/log a useful retry path and leave the repository and app data
recoverable.

### Why this needs its own integration

- The CommonUI installer currently saves configured repository paths and puts
  `DOTFILES_SYNC_REPO` into generated desktop launch wrappers and user-service
  drop-ins. `installer/commonui_installer/launch_app.py` then directly execs
  the app. A configured path is not evidence that a pull/sync succeeded.
- The generated desktop wrappers cover the installer's desktop entries only.
  Systemd services, direct binary invocations, source/development `make run`
  paths, and other repo-owned launchers need to be inventoried so they do not
  bypass the same readiness gate.
- MyToolbox currently starts its Dotfiles watcher and calls
  `WaitForRemoteSync` in `rclone-go/mytoolbox/main.go`, but after a 60-second
  timeout it logs a warning and continues. This is best-effort and does not
  satisfy the requirement. Also, MyToolbox is both an app and the existing
  owner of important sync behavior, so making it wait on a gate that itself
  requires MyToolbox to run could deadlock. Design the coordinator boundary
  with that dependency in mind.
- `watchlistd`, Rust watchers, MyMedia, and other consumers read shared
  configuration/data through `DOTFILES_SYNC_REPO` or repository-backed paths.
  Their launch ordering must be considered together; independently starting
  several apps must not trigger concurrent Git operations or let one consumer
  race a working-tree update.
- The existing MyToolbox writer coordinates repository mutations with a
  shared lock (`.git/dotfiles-sync.lock`, via `libs/go-common/filelock`). Any
  readiness/sync coordinator must use the established lock and canonical sync
  owner/protocol. Do not add a competing raw `git pull` that races MyToolbox's
  commit/rebase/push flow or discards local edits.

### Required investigation and implementation

- [x] Trace the canonical `dotfiles-sync` update lifecycle end to end: which
      process fetches/pulls/rebases, commits local app/config changes, handles
      conflict recovery, owns the lock, and reports a completed successful
      sync. Distinguish that data-repository sync from `scripts/app-update.sh`,
      which pulls this source-code repository before rebuilding an app.
- [x] Inventory every runtime consumer and every supported launch route.
      Include C++/Qt apps, Rust watchers, Go `watchlistd` and MyToolbox, app
      desktop files, CommonUI-generated wrappers, systemd user units, tray or
      shell launchers, and root `make run`/component development launch paths.
      Identify which apps actually depend on the shared checkout and gate all
      such consumers consistently; do not delay unrelated apps without a
      demonstrated data dependency.
- [x] Design one serialized readiness mechanism around the existing
      `DOTFILES_SYNC_REPO` setting and canonical sync owner. It must not depend
      on a consumer app already being fully started if that app is also the
      sync owner. Consider a dedicated user-session sync coordinator/service
      or a narrowly scoped pre-launch helper, and document why the selected
      design cannot deadlock. Coalesce concurrent app launches into one sync
      attempt and make all waiters observe the same result.
- [x] Define success precisely: successful completion of the canonical sync
      protocol for the configured checkout, no active Git operation or
      unresolved conflict, and a known checked-out revision/state. Readiness
      must be tied to the configured repository and current attempt; a stale
      marker from another path, earlier boot/session, or failed newer attempt
      must not count as success. Keep status/locks host-local under XDG state or
      the repo's established lock location; never commit machine readiness
      markers into shared `dotfiles-sync`.
- [x] Put the gate at orchestration/launch boundaries so release and
      development builds run the same app binary and normal app logic. Do not
      add dev-only bypasses, alter app version/provenance checks, change app
      config/data locations, create a second copy of shared data, or relax
      existing data migration/versioning safeguards. If direct binary launch
      cannot be covered without app changes, explicitly document the gap and
      propose the smallest uniform app-side hook for review instead of claiming
      all launches are protected.
- [x] Specify failure and offline behavior before implementation. At minimum,
      a failed required sync must prevent affected apps from entering normal
      operation, explain the sync error and repository path, and provide a
      retry route. Never silently proceed just because a timer expired. Any
      deliberate offline/stale-data override must be explicit, visible, and
      reviewed as a separate user-facing policy; do not make it the default.
- [x] Preserve all local and remote changes during synchronization. Respect
      the existing lock, Git rebase/conflict protocol, uncommitted changes,
      auth method, and bounded network operations. On interruption, release
      locks and report recoverable Git state; do not reset, clean, stash-drop,
      overwrite, or delete user data. Ensure data reads cannot overlap a
      working-tree update (hold a read/coordination lock or establish an
      equivalent safe snapshot boundary).
- [x] Wire the same readiness contract into CommonUI-generated desktop
      wrappers, relevant systemd user services, and supported development
      launch targets. Set `DOTFILES_SYNC_REPO` from configured installer paths
      for services as well as desktop entries. Do not assume users only launch
      through the installer UI, and do not claim a unit is ordered by a
      dependency that is not installed/enabled on a bare machine.
- [x] Add synthetic regression tests for: sync success before exec; delayed
      sync and multiple simultaneous launchers; failure/timeout/auth/network
      errors blocking exec; stale/mismatched readiness markers; lock contention
      with the MyToolbox writer; merge/rebase conflict; interruption and retry;
      missing/unconfigured sync repo policy; desktop/service/dev launch-path
      coverage; and preservation of the repo's preexisting working-tree and
      data contents on failure. Tests must not use personal shared data or
      machine paths.
- [ ] Validate on a disposable bare CachyOS KDE user account/VM using the
      same configured `dotfiles-sync` repo and data model as the user's other
      PCs. Confirm login/startup ordering, launching MyMedia/other Qt apps,
      Rust watchers, `watchlistd`, MyToolbox, service restarts, no-network and
      failed-sync behavior, and retry after connectivity returns. Confirm
      successful sync is recorded before each dependent process starts normal
      work, with no duplicate app instances or concurrent Git writers.
- [x] Update the installer/setup and app documentation with the actual
      readiness contract, first-run requirements, failure/retry UX, supported
      launch paths, and the explicit fact that `dotfiles-sync` is the same
      shared data set across machines. Update `AGENTS.md` to require this gate
      for new consumers and tests for every new launch path. Regenerate/check
      repo maps if tracked file inventory changes.

### Handoff context and source map

The delegated reviewer/implementer should start with the following command
from the repository root. It collects the user constraints, installer launch
and service setup, existing MyToolbox Git synchronization/locking behavior,
the Go/Rust/Qt consumers, their service units, and the related test/build
contracts without including real `dotfiles-sync` contents:

```bash
yek AGENTS.md TODO.md README.md Makefile installer/README.md \
  installer/commonui_installer/launch_app.py \
  installer/commonui_installer/model.py \
  installer/commonui_installer/main.py \
  installer/commonui_installer/self_update.py \
  installer/tests/test_model.py installer/tests/test_window_status.py \
  rclone-go/mytoolbox/main.go rclone-go/mytoolbox/dotfiles \
  rclone-go/mytoolbox/config rclone-go/mytoolbox/mytoolbox.service \
  rclone-go/mytoolbox/Makefile \
  watchlistd/cmd/watchlistd/main.go watchlistd/internal/config \
  watchlistd/daemon.go watchlistd/maintenance.go watchlistd/watchlistd.service \
  watchlistd/Makefile watchlistd/README.md \
  watchers/src watchers/watchers.service watchers/Makefile \
  mymedia/src/core/config.cpp mymedia/Makefile mymedia/*.desktop \
  musicplayer/src musicplayer/Makefile musicplayer/*.desktop \
  everything-search everything-search-gui/Makefile \
  everything-search-gui/*.desktop \
  cliphist-gui/Makefile cliphist-gui/*.desktop \
  zettelkasten-app/Makefile zettelkasten-app/*.desktop \
  libs/go-common/filelock libs/common-qt/include/common-qt/git_repository.h \
  libs/common-qt/src/core/git_repository.cpp libs/dotfiles-qt \
  scripts/app-update.sh scripts/setup_symlinks.py \
  tests/shell/test-app-update.sh docs/build-dependencies.md
```

Do not pass the actual shared checkout to `yek`; it contains the user's live
data. Expand this source map during the consumer inventory with any additional
`rg -l 'DOTFILES_SYNC_REPO|dotfiles-sync'` results that are runtime consumers,
excluding generated maps and tests unless they protect the launch/sync contract.

## Release and desktop follow-up

These actions require a published package/release or the user's desktop and
remain after local code verification:

- [ ] Re-run the App Releases workflow after these local fixes are committed
      and pushed. The current local release plan selects `watchlistd v0.0.5`,
      `mymedia v0.0.9`, `musicplayer v0.0.9`, `mytoolbox v0.0.11`,
      `style-debugger-rust v0.0.7`, `userscripts v0.0.5`, and `watchers v0.0.5`,
      along with CommonUI SDK v0.0.6. Verify the published assets for
      each selected CPU target and that the installer reports the
      version-matched run correctly.

- [x] Bumped `common-qt-qml` to v0.0.4 and the installed CommonUI SDK to
      v0.0.6 so the button contrast fix reaches systems using the package. The
      version cascade also advances MusicPlayer, MyToolbox, and the QML style
      debugger. Local SDK source tags `v0.0.3` through `v0.0.5` are present;
      self-update can build validated matching `main` during the short period
      before the v0.0.6 tag is published.
- [ ] This host's installed `commonui-sdk 0.0.5-2` predates the new v0.0.6
      button fallback. User-local plugins under
      `~/.local/lib/qt6/qml/CommonUi/{ThemeBridge,Helpers}` and
      `~/.local/lib/qt6/qml/Watchers/Native` still precede and differ from the
      package-managed modules. The SDK probe succeeds when `QML2_IMPORT_PATH`
      points at `/usr/lib/qt6/qml`. Back up those local module directories
      outside Qt's import path, rerun the SDK probe, then retry Plasma widget
      setup. Do not move or replace these user files automatically.
- [ ] Confirm SDK dependency self-healing on a clean CachyOS test machine with
      missing `commonui-sdk`, `base-devel`, and one SDK build dependency. The
      installer probes the required SDK before widget-link changes; self-update
      repairs or builds the SDK with `makepkg --syncdeps` and Polkit pacman,
      and now reports missing `pacman` or `pkexec` directly. User-local QML
      modules that shadow the package remain a manual, reversible migration:
      back them up outside Qt's import path, then rerun the probe. Do not remove
      user modules automatically.
- [ ] Validate the sidecar flow on the development desktop: install each app
      through its normal `make install` target, verify the installer shows a
      development build while keeping published release availability visible,
      then install a release and confirm its marker clears. The app code and
      service names remain the normal production ones.
- [ ] Install the downloaded MusicPlayer, Everything Search, Cliphist, and
      MyMedia releases through the CommonUI installer on CachyOS; verify new
      widgets use live theme overrides and the old MusicPlayer bundle remains
      usable through upgrade and rollback.
- [ ] Observe the four-app idle/active desktop and plasmashell after update.
      Do not claim a plasmashell RAM improvement from the passive sample above.

## Local verification still to record

- [ ] Re-run `make test-app-integration` after the final SDK/app version
      cascade and capture the process exit code. The latest tool session ended
      after printing the final Event Calendar/CommonUi QML contract results,
      but its overall `make` exit status was not recorded in this handoff.
