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
- [x] `make generate-repo-map && make check-repo-map`: 3,093 files current.
- [x] `cd libs/design-tokens && go test ./...`.
- [x] `PYTHONPATH=installer python3 -m pytest -q installer/tests`: 91 tests and
      69 subtests passed.
- [x] Reproduced the reported installer CI failure. The row-status test mixed
      an installed `intel13` build with a runner-selected CPU; it now selects
      `intel13` explicitly. The exact CI-style
      `PYTHONPATH=installer QT_QPA_PLATFORM=offscreen python3 -m unittest
      discover -s installer/tests -v` run passes all 89 tests.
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
      each), the QML suite passed 516 tests, and CTest passed 23/23.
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
- [x] `make generate-repo-map && make check-repo-map` passes for 3,093 files.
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

## Release and desktop follow-up

These actions require a published package/release or the user's desktop and
remain after local code verification:

- [ ] Re-run the App Releases workflow after the local CI fixes are committed
      and pushed. The v0.0.9 MyToolbox assets will appear only after the
      release workflow passes checks, builds, and tests; current published
      assets stop at v0.0.7. New release runs expose component/version labels
      so the installer can identify active jobs after these workflow changes
      land on main.

- [ ] Keep the `commonui-sdk` source tag and package version aligned for each
      release. Tag `commonui-sdk-v0.0.5` was absent during the reported failure;
      it is now visible at the current main commit. The installer update path
      no longer depends on the tag appearing before validated source is
      available.
- [ ] This host currently has `commonui-sdk 0.0.4-1` and a user-local
      `CommonUi` QML module that may shadow the system one. Do not remove or
      replace either automatically. After the SDK package is published, update
      it deliberately and use the SDK diagnostic to check the effective import
      path.
- [ ] Install the downloaded MusicPlayer, Everything Search, Cliphist, and
      MyMedia releases through the CommonUI installer on CachyOS; verify new
      widgets use live theme overrides and the old MusicPlayer bundle remains
      usable through upgrade and rollback.
- [ ] Observe the four-app idle/active desktop and plasmashell after update.
      Do not claim a plasmashell RAM improvement from the passive sample above.
