# Code generation for CommonUI and the release pipeline

Start with two changes that can be reviewed independently. Give the release workflow one tested way to determine **which SDK inputs changed**. Make **one meter contract change reach both renderers** and prove it with a test. These address the two ways a correct-looking release can miss a change today.

This is a plan against `50cc318`. The proposals below leave existing release versions, public APIs and stored formats intact. The counts describe this checkout.

[Release work](#release-work) · [CommonUI work](#commonui-work) · [Native plugins and packaging](#native-plugins-bindings-and-installed-packages) · [Implementation order and checks](#implementation-order-and-release-checks)

## Implementation status

- The release and extended Qt workflows share SDK input paths. Release and local checks use the same release test list. CI now uses a Python plan adapter and checks its staged public files against the manifest before contacting GitHub for publication. Superbuild membership is explicit and the SDK smoke packages have a generated profile.
- The meter consumes its generated contract in Widgets and QML. Toast, editor underline, choice control and tab measurements also use generated contract values. The generator retains the contract vocabularies, and the QML suite checks each declared button variant against the native bridge. Both debugger editors and the C++ theme diff consume shared metric descriptors. The galleries use the CommonQt contrast calculation through their respective adapters.
- Native runtime registration comes from header annotations. CMake generates native module descriptors, installs the public QML module for SDK builds, and exposes one target for the three plugins. The media model uses a common role projection for values and lookups. The installer recognizes links to matching widgets installed from a development checkout.
- The remaining proposals below include semantic mappings for the other controls, shared typography, SDK artifact inventories, extracting the shared media target, a clean package install gate, and further consumer migrations.

## What the audit found

- **A workflow trigger can miss an SDK rebuild.** `libs/common-qt-qml/native/CMakeLists.txt` compiles `pie_menu/src/mediahubclient.cpp`, `mediamenuwindow_mpris.cpp` and `mediamenuwindow_mpv.cpp` into `watchersnativeplugin`. A change there matches the outer `release.yml` paths. It misses both the inner `sdk-validation` diff and the push/PR filters in `common-qt-ci.yml`. With an existing SDK tag and an ordinary base, that change alone does not require SDK smoke. A version bump for `pie_menu` alone also misses the SDK.
- **A valid contract edit can have no effect.** In a temporary copy of `libs/design-tokens/contracts/`, changing the button state `hovered` to `pointer-hover` and the toast severity `neutral` to `informative` still passed `go run ./cmd/designtokens --check --contracts <copy>` for all 19 outputs. The schema accepts lists of strings. The Go `componentContract` in `validate.go` drops `variants`, `states`, `controls` and `severities` when decoding the typed model.
- **An emitted value can go unused.** Matching the 63 distinct generated `Contract*Px` and `Contract*Ms` identifiers in `generated_theme_roles.h` against tracked CommonQt source and headers outside that file found zero direct references. Of their 63 QML counterparts, 23 have direct references in other `CommonUi/*.qml` files. This search measures identifier use. Many controls still render correctly because they read the same underlying token directly. Redirecting a YAML field to another token exposes the difference.
- **Several release inventories disagree in scope.** The generated dependency guide describes Go releases as `GOAMD64=v3` across the board. The manifest uses `v1` for `native` and `v3` for the other three targets. The release path list watches `test_commonui_sdk_check.py`, yet neither the release checks' explicit pytest list nor the root `test-python-contracts` list names it.

### Why the release graph matters

There are 37 manifest components, 23 published components and four CPU profiles. These results come from running `cascade_version_bump()` and then `release_plan()` in memory against the original manifest in `scripts/app_build.py`. Counts include the changed root where applicable and exclude GitHub release recovery.

| Simulated root bump | Versions advanced | Affected | Published components selected for build | Test components | SDK version advances |
|---|---:|---:|---:|---:|---|
| `design-tokens` | 21 | 26 | 19 | 21 | Yes |
| `common-qt` | 19 | 22 | 17 | 20 | Yes |
| `common-qt-qml` | 5 | 5 | 3 | 3 | Yes |
| `pie_menu` | 1 | 1 | 1 | 1 | No |

A file match starts validation. Manifest version changes select releases through `depends_on`. The installer orders prerequisites through `install_requires`. The SDK is a versioned source package with `release: false` and `bump_on_dependency_change: true`. Keep these four decisions separate. For example, testing a new snapshot fixture should not bump 19 releases.

## What already works

| Owner | Existing output or behavior | Keep |
|---|---|---|
| `release-components.json`, `release-build-dependencies.json` and `scripts/gen-release-automation.py` | Push/PR filters for release and Safe C++, build/test pacman lists, root CMake subdirectories, `make/native-cpp-apps.mk`, `docs/build-dependencies.md` | Generated regions with marker counts and a read-only check |
| `libs/design-tokens/cmd/designtokens/` | DTCG resolver, tokens, aliases, theme roles and nine YAML contracts feed C++ and QML. Selected data also feeds Python, Rust, Slint, Wails, KDE, Zed and Chrome | One resolver, schema checks, unit conversion and live role references. The ignored design-tool bundle is a separate convenience output |
| `libs/common-qt/scripts/gen_style_contract.py` | Checks 32 style variant ordinals and six metrics against headers, emits C++ tables and `bindings/commonui_style_contract.py` | Stable public names and ordinals, generated Python editor rows |
| `libs/common-qt-qml/scripts/gen_exports.py` | Public `qmldir`, ten forwarding files and a 146-type construction list in `tests/PublicTypes.js` | Explicit public aliases, singleton and private type handling |
| Native CMake and `libs/common-qt/bindings/binding_inventory.py` | Qt generates three tooling files from moc metadata. Shiboken uses filtered typesystem XML and generates wrappers and stubs | Toolchain-dependent output stays in the build tree |
| Root `make check-generated` | Also checks CMake sources, repository map, API docs, parity matrix, snapshot inventory, Watchlist field tables, Qt OpenAPI client and daemon codegen | Extend the owners. Keep the existing API checks and the SDK smoke gate before creating a missing source tag |

## Release work

### R1. Generate validation paths and test selections

**First release PR.** Extend `scripts/gen-release-automation.py` with named input groups for SDK build inputs, SDK probes, visual tests and workflow-specific files. Generate both push/PR regions in `.github/workflows/common-qt-ci.yml` and the SDK path arguments in `.github/workflows/release.yml` from the same groups. Reuse those groups in the existing outer release filters. Render GitHub globs and Git path arguments separately. Keep broad existing coverage while adding missing inputs.

1. Include the native plugin's external sources and headers, relevant root `cmake/` helpers, the SDK recipe, module files, smoke scripts, schemas and generation inputs. Compare the list against configured CMake target sources in the SDK job. Report any repository source outside the declared roots. Keep a small reviewed list for non-CMake inputs such as the packaged debugger icon.
2. Keep the `INITIAL`, full-validation and missing-tag branches explicit. An error contacting the remote must still fail. Keep the image workflow's Docker context, extended CI's image-completion trigger, the independent Safe C++ checks and scheduled API sanity separate.
3. Put shared release test selections behind a Make target or pytest selection read by both CI and local Make. Keep explicit extras for different environments. Today eight files occur only in the local list, including `test_gen_repo_map.py`, and two only in the release list, `test_app_release_status.py` and `test_snapshot_artifacts.py`. Include the SDK probe tests. Check that each selected test also triggers its workflow.
4. Add table-driven cases to `tests/python/test_gen_release_automation.py` and `test_release_workflow.py`. Change one path at a time, including a removed file, a shared media source, a schema, a test, a recipe and unrelated prose. Assert the resulting jobs and test selections, including PRs where the normal build and test matrices do not run.

**Release follow-up.** Path coverage alone cannot fix version propagation. Until the shared media sources move, flag changes to those inputs without the corresponding `common-qt-qml` release cascade when preparing a release. Move the reusable media client into a library target with an explicit manifest owner consumed by both `pie_menu` and the QML plugin. Test the new graph in memory before switching. Avoid making every menu-only change trigger an SDK release.

### R2. Compute the release plan and asset inventory once

The inline Python in `release.yml` reorders components after recovery, formats tags, rebuilds expected filenames, assigns shards and emits matrices. `app_build.py` already orders dependencies in both `release_plan()` and `selected_build_components()`. `scripts/app_release.py` and `installer/commonui_installer/model.py` also implement tag and asset rules. This logic depends on the event, selected version and remote inventory. Run it as tested Python and generate **per-run JSON**.

- Extract pure helpers for dependency ordering, tag formatting and expected assets per component, version and CPU. Reuse `staged_artifact_name`, `runtime_asset_name` and `plasmoid_bundle_asset_name`. Package the helper with the installer in `installer/PKGBUILD` and test it from an isolated install. Preserve validation of downloaded manifests and historical `introduced_in` filtering.
- Let a small CI adapter accept the base plan and optional paginated release data. Return the existing output names and types, labels, ordered components, CPU list, build flags, publish rows and test rows. Preserve the skipped-matrix placeholder. Use `compile_languages` for mixed builds such as `everything-search-gui` and `style-debugger-py`. Keep shard exceptions explicit.
- Compare the expected union across CPUs to the **local staged public files before upload**, then verify the remote inventory. Currently publication derives its expectation from the files it found. Cover multiple artifacts, runtime files, archives, plasmoid bundles, collisions, missing CPUs and extras. Keep license notices staged and outside the public file set as today.
- Keep GitHub I/O, permissions, event conditions, tag checks, draft mutation and immutable-release rules visible in the workflow. Preserve current-main checks before and after uploads and the test-status commit guard. Factor repeated base-fetch, Qt PATH and snapshot collection commands into shared scripts where identical. Reuse `scripts/collect_snapshot_artifacts.py` with job-specific roots and artifact names.

**Exit test.** Compare old and new job outputs on fixed fixtures for no changes, library-only testing, missing base, full validation, full release, draft recovery, complete published releases and stale inventories. Use fake GitHub responses. Switch the workflow only after the comparison passes, then remove the inline implementation. Keep independent hand-authored expected asset names.

### R3. Make build membership and package profiles explicit

- Replace `native_cpp_apps()`'s C++/release/no-slash heuristic with explicit superbuild membership and directory. Generate Make IDs and CMake paths separately. Preserve the 14 current members and order first. Test nested members and independent builds such as `kwin-plugins/thumbnailaside`. Keep source inventory strategy separate. `scripts/gen-cmake-sources.py` already delegates CommonQt and Musicplayer and has per-app exceptions.
- Generate CPU documentation from `cpu_targets`. Add an SDK smoke package profile to `release-build-dependencies.json`. Build and test jobs currently install the union of groups plus extras, regardless of component rows. Document which rows describe building, testing or consuming a prebuilt dependency. For example, MyToolbox bundles a widget that needs the host QML SDK. That alone does not require building Qt in its Go job.
- Extend the existing SDK recipe dependency assertion in `test_release_workflow.py` beyond build/test coverage. Compare build, runtime, optional and test-only sets against both PKGBUILDs and the relevant image profile. Account explicitly for the base container, snapshot fonts and optional QtQuick.Pdf. Keep the recipes authoritative. Trial any smaller per-shard package lists only after clean Arch/CachyOS builds and installs pass without the full CI baseline.

## CommonUI work

### U1. Make the nine contracts observable in controls

**First UI PR.** Use `libs/design-tokens/contracts/meter.yaml` as a small end-to-end case. `libs/common-qt/src/ui/meter_bar.cpp` uses `DesignTokens::Meter::Height` and `DesignTokens::Motion::DurationIndeterminateSlideMs`. `libs/common-qt-qml/CommonUi/MeterBar.qml` uses `Theme.contractMeterHeightPx` and `Theme.contractMeterIndeterminateSlideMs`. The two match until someone redirects the contract.

1. In a synthetic fixture, redirect the meter height to a different valid dimension without changing its original token. Assert that the generated values change on both sides. Build against that fixture in an isolated tree and verify actual uncaptioned height at unit scale in Qt Test and QML. Keep a negative test for a duration used as a length.
2. Use the existing contract constants for Widgets dimensions and timing. Apply scaling once at the painter or layout boundary. Bind the track and default fill to the generated semantic roles while retaining explicit caller overrides. Keep the integer range API in C++ and the normalized fraction in QML.
3. Move the repeated slide fraction `0.3` and lightening factor (`112` in Qt, `1.12` in QML) into typed contract data. Replace the schema's fixed `top-light-112` spelling through an explicit conversion. Validate bounds and test the conversion. Leave clipping, animation lifetime and text layout with each toolkit.
4. Repeat for the other controls only after the fixture catches bypassing the contract. For each field record whether it drives a renderer, a compatibility path, a test or documentation. Remove unused private output after checking downstream consumers. Retain public names where older consumers need them.

| Contract | Next consumer change | Independent acceptance case |
|---|---|---|
| `button.yaml` | Generate the nine supported variant mappings for `NativeTheme::buttonVariants()` and `Theme.qml`'s legacy fallback. Reuse `ThemeCore::buttonVariant` and `buttonFill` for current bridges | Default and compact map to no explicit variant with different density. Flat stays transparent. Verify checked + disabled and pressed contrast under a theme reload |
| `input.yaml` | Extract fill and underline decisions from `drawEditorPanel()` in `style_controls.cpp` and `TextField.qml` into a value function with a thin `NativeTheme` adapter | Disabled + error, focused + error, hover and active popup. Preserve combo-specific surfaces and the separate text area panel |
| `toast.yaml` | Generate severity to glyph and semantic role rows for `in_app_toast.cpp` and `Toast.qml`. Treat QML's documented `info` as a compatibility alias for `neutral` after testing today's fallback | All four severities, unknown string, default timeout, explicit dismissal and last-toast cleanup. Keep undo and request-error actions distinct |
| `choice.yaml` | Bind `CheckBox.qml`, `RadioButton.qml` and the Widgets indicators to the choice geometry and label scale | Partial check, disabled label, high DPI and keyboard focus |
| `list-row.yaml`, `table.yaml` | Adopt the shared row heights, insets and hover roles in delegates and QML rows | Translucent hover over a status tint, selected row, automatic and fixed row heights |
| `tabs.yaml`, `slider.yaml` | Use contract gap and variant names in `TabBar.qml` and Widgets geometry. Use common rail and handle roles for sliders | Pane versus document tabs, close affordance, disabled and endpoint slider colors |

Extend `libs/schemas/component-contract.schema.json`, `validate.go` and `theme_roles.go` together. Decode all four missing lists, reject duplicates and unhandled names, and distinguish rendering hints enforced by tests from generated values. Reject identifier collisions after each backend's name conversion. Preserve color reference chains through `theme-roles.json` and `theme-aliases.json`, including row-hover alpha. Require an explicit reason for fixed colors where a live role is expected.

Keep the component vocabulary narrower than the global style enum. For example, `Button.qml` exposes a separate `compact` flag while the contract lists compact as a variant. `SegmentPosition::Only` and QML's `Segment.None` both mean zero. Map these explicitly in the Qt adapter. A new label-only style should never become a button option through enumeration.

Generate small data tables and shared case IDs for Qt Test, QML and PySide. Use a reviewed set of meaningful combinations, with a reason for unsupported cases. A changed state must either alter a case or fail validation. Keep expected behavior independent of the generator. A test that compares two copies of its output cannot catch a wrong mapping.

### U2. Complete the metric and typography pipeline

The six editable fields appear in `libs/common-qt/style-contract.json`, `ThemeConfig`, Go's `RenderPython`, QML's `configuredMetric` calls and the C++ debugger's form construction. `style-debugger-py/theme_editor.py` already loops over generated rows. `style-debugger/src/theme_editor_window.cpp` still repeats six ranges, labels, object names, tooltips and setup code.

- First extend the existing style generator to expose the six editor rows to C++. Once that works, put the toolkit-independent key, default token path, bounds and unit in a metric descriptor under `libs/design-tokens/`. Keep editor labels, C++ member names, QML property aliases and special presentation in the style descriptor keyed by that ID. Move each existing fact once. Let Go emit the default table and let `gen_style_contract.py` validate the join against the source descriptors. This avoids making the token generator depend on CommonQt or requiring freshly generated files as inputs.
- For `table_row_height_px`, join the default token to `ThemeConfig::tableRowHeightPx`, the 0–64 bounds, `themeTableRowHeight` and `Theme.tableRowHeight`. Preserve zero as “automatic”. Generate a C++ editor view of the same rows the Python editor sees. Use the same rows in `theme_store.cpp`'s `diffThemeConfigs()`, which currently repeats labels and units. Keep the diff labels free of form punctuation. Expose a narrow descriptor API so the debugger never includes a private style header. Keep undo grouping, focus and form layout local. Add a fixture where `corner-radius-px` differs from `radius-base`. Both equal 5 today, but the C++ field and QML fallback read different paths.
- Define the eight font steps once with their QSS names, deltas and minimum size. Replace repeated offsets in `theme_store.cpp`'s `metricTokens()` and `fontScaleDelta()`, `Theme.qml` properties and `resolveTokens()`. Include spacing and radius aliases with explicit units. Preserve `Inherit`, QML-only aliases, replacement order for overlapping names and per-toolkit scaling. Use a finite set of operations such as offset and clamp.
- Check every public `ColorRole` against the generated role mapping without reordering integer values. `theme.h` also contains 54 same-name forwards to `DesignTokens::Palette`. Generate the compatibility members from the existing palette selection or simplify with an alias only if the public type and binding tests permit it. Keep the live theme API as the consumer entry point.

**Exit test.** A synthetic extra metric produces a validated default, editor row and QML property or an explicit exclusion. Check min, max, missing, fractional, out-of-range, reset and hot reload in `theme_test.cpp`, `theme_editor_window_test.cpp`, PySide and `tst_theme_runtime.qml`. Verify sparse overrides stay sparse and a failed reload retains the last good theme.

### U3. Share algorithms and keep compatibility fallbacks small

- `theme_core.h`, `style-debugger/src/tabs/theme_matrix_tab.cpp`, `style-debugger-py/tabs/theme_contrast_tab.py`, `Theme.qml` and `style-debugger-rust/src/qml/ThemeContrastGallery.qml` repeat luminance arithmetic. Two thresholds occur, `0.03928` and `0.04045`. Characterize boundary behavior before choosing one. Expose a numeric contrast ratio via CommonQt, `ThemeTools` and the lightweight theme bridge. Keep black/white selection, preferred ink selection and gallery pass labels separate. Test fractional inputs, ties and low contrast with independent vectors.
- `bindings/python_commonui.py` delegates variant and validation setters to C++ but still implements `make_flat` and `segment` using property writes and repolishing. Compare with `makeFlat` and `setSegmentPosition` in `theme_store.cpp`. C++ also clears the widget's own auto-fill flag. Test that difference before delegating. Bind equivalent operations through `python_gallery_support.h`. Preserve Python's optional toggle color and scroll-area handling. Generate only repetitive names and forwarding metadata.
- Preserve the fallback paths in `Theme.qml` for older native plugins. Test missing methods, incomplete variant maps, score boundaries and live updates. Keep `Services.js` lazy so a theme-only import avoids loading media services. Reuse the current shared theme parser, score evaluator and text utilities.
- Verify the shared behavior in app tests. Exercise `gitgui/src/snapshotdialog.cpp`'s success, danger and primary actions, `soundboard/src/main_window.cpp`'s distinct error style, and MyToolbox's offline and critical colors. Keep business decisions such as when a remote is critical in the app. Preserve the installer's token-only fallback in `warning_accent()` before an SDK is available.

## Native plugins, bindings and installed packages

### N1. Align runtime registration with Qt tooling

The native headers declare 28 named elements including ten singletons. `native/plugin.cpp` manually registers 26 types in `Watchers.Native`. The two small plugins register `NativeTheme` in `CommonUi.ThemeBridge` and `NativeCommonUiHelpers` as `Utilities` in `CommonUi.Helpers`. CMake currently runs `qmltyperegistrar` after linking for tooling. Its generated registration source is outside the runtime path.

1. Add a check first. Compare the sets of URI, version, exported name and singleton status from built metadata, runtime imports and the forwarding targets in `gen_exports.py`. The current forwarder check collects non-singletons across headers without verifying their URI. Reject a type from the wrong plugin, a missing registration or duplicate export. Test the public alias `NetworkImageCache` → `NativeAssetCache`.
2. Derive registration from Qt's metatype data if the build can produce it before linking. Otherwise generate the repetitive registration includes from the existing annotations and explicit target membership. Keep custom factories and engine ownership in the plugin. Choose one runtime registration mechanism per URI. Test two engines, singleton identity within an engine and ordinary construction.
3. Factor the repeated output, install, `qmldir` and tooling setup in `native/CMakeLists.txt` into a CMake helper. Keep target-specific links and flags explicit. Check actual dependencies to keep ThemeBridge and Helpers lightweight.
4. Audit the 28 CommonQt implementation files compiled directly into `watchersnativeplugin`, which also links `common-qt-core`. Compare compile commands after accounting for the source group exceptions in `libs/common-qt/CMakeLists.txt`. Reuse compatible static targets first. Keep narrowly scoped sources when linking a whole group pulls in unrelated dependencies. Measure a clean SDK build and test standalone native builds with media disabled in the embedded CommonQt build.

One export edge case merits a focused test. `gen_exports.py` discovers every `*.qml` file before adding `FORWARDERS`. In a temporary copy, deleting the `NetworkImageCache` mapping while leaving its generated file behind passed `--check`. The generator rediscovered the orphan as an ordinary public export. Identify owned forwarders by generator header, reject orphans in `--check` and report the exact cleanup path. Never remove a hand-authored file through a glob.

### N2. Derive the installed file lists from module ownership

The same module paths recur in `scripts/check_commonui_sdk.py`, `installer/commonui_installer/self_update.py`, `style-debugger-rust/scripts/bundle_runtime.py`, `native_install_smoke.sh`, the SDK recipe and CI target lists. These consumers need different subsets.

| Consumer | Derive | Keep independent |
|---|---|---|
| SDK package | Native target group, URI paths, plugin names, tooling files and public QML assets | Actual installed-file check and import probe |
| Installer | Small required runtime subset plus essential files such as `Services.js`, access wrappers and the probe icon | Minimum SDK version, shadowing detection and a functional probe before replacing widgets |
| Rust debugger | Portable runtime ZIP requirements including all three plugins | Local app QML, archive path checks and rejection of symlinks |
| Musicplayer and MyToolbox plasmoids | SDK requirement marker from the package version | Host SDK imports and legacy private-module read support in `app_release.py` |

Use the module declarations and explicit packaging exceptions to generate relocatable relative paths. Ship required data with each standalone consumer. Never consult a source checkout during installation. Keep one top-level CMake target for the three plugins so the recipe and snapshot job can request it by name. Add negative tests for empty or missing files, a shadowed import, a stale SDK and a new-style widget archive carrying a private module.

The original candidate smoke test copied `CommonUi/` from the checkout into the temporary install. The current smoke test and PKGBUILD share the CMake install rule for those files. Add an isolated package test that builds the exact candidate, installs it in a fresh root and runs imports without source paths or development overrides. Verify Python style loading, the stub, all QML modules and one bundled widget. Keep the existing fast smoke gate and require the package test for packaging changes before tagging.

### N3. Remove repeated native model and binding declarations selectively

- `native/NativeMediaHub.h` and `.cpp` repeat 22 roles in the enum, `roleNames()`, `roleForKey()` and `toRowMap()`. Start with one typed C++ table and derive both lookups. Preserve role IDs, `playerId` → `player.id`, and the computed `previewSource`. Generate projections only if they eliminate another maintained list. Verify round trips, unknown keys and precise changed roles without resetting row identity. Keep dynamic `NativeEntityListModel` roles dynamic.
- Use `typesystem_commonui.xml` for the Python export inventory. Extend `binding_inventory.py` to report exposed types and validate imports against installed stubs in both syntax-highlighting configurations. Keep implicit header dependencies explicit. Leave memory ownership, callbacks, conversions and overload selection in reviewed binding code.
- Use `scripts/gen-cpp-json-fields.py` as a precedent for exact field projections with explicit renames and skips. Extend it only for wire models that actually match. Keep custom parsing, grouped domain objects and persisted data migrations outside the generator.

## Implementation order and release checks

| Order | Independently reviewable change | Ready to merge when |
|---|---|---|
| 1 | R1 path and test selection checks, U1 meter pilot in parallel | A media-source edit selects SDK smoke. A redirected meter dimension changes both measured heights |
| 2 | U1 typed lists and behavioral cases, U2 editor and diff rows | Renaming a state cannot pass silently. One metric change updates both editors and diff output |
| 3 | R2 plan and inventory extraction, N1 registration checks | Existing job outputs match fixtures. Deliberately missing assets or native registrations fail |
| 4 | N2 installation profiles and R3 package checks | A clean packaged install passes without checkout files. Removing a required plugin fails before live replacement |
| 5 | U3 adapter migrations, remaining U1 controls, N1 target reuse and N3 model cleanup | Each change removes a maintained copy and has a consumer-level regression test |

### Verification by change

Run generation explicitly when inputs change. Run the checks on a clean checkout before generation in CI so stale files remain visible. Add outputs to the existing owner and to `make check-generated`. Test two identical generation runs, a missing file, a stale file, an obsolete output and a failed check that leaves tracked files untouched. Declare generator prerequisites in Make if an output becomes another generator's input, including under parallel Make.

| Change | Existing commands |
|---|---|
| Release metadata | `make generate-release-automation`, `make check-release-automation`, `make release-plan BASE=INITIAL PLAN_FORMAT=json`, `make test-python-contracts` |
| Tokens and controls | `make generate-commonui`, `make -C libs/design-tokens test`, `make check-design-tokens`, `make test-commonui-parity` |
| Native and gallery | `make -C libs/common-qt-qml test-native-install`, `make test APP=style-debugger CPU=native`, `make test APP=style-debugger-py CPU=native`, `make test-commonui-sdk-smoke` |
| Consumer and packaging | `make test APP=musicplayer CPU=native`, `make test-plasmoids`, `make test-app-integration` and the proposed clean package install |
| Generated documentation | `make -C libs/common-qt docs`, `make -C libs/common-qt-qml generate-parity-matrix`, `make generate-repo-map`, `make check-generated` |

Keep the 51 Widgets item IDs and sizes flowing from `style-debugger/tests/component_items_snapshot_test.cpp` through `tests/snapshots/style-debugger/items/items.txt`. Validate exactly one QML fixture per ID and check per-case tolerance keys in `item_snapshot_test.py`. Replace the `itemId ===` source scan in `snapshot_inventory.py` with an explicit fixture registry if it starts limiting fixture design. Report construction, behavioral cases and reviewed images separately. The parity matrix's inferred test references are navigation aids. Review image and tolerance changes manually using both debuggers.

### Compatibility and rollback

- Add checks before removing old tables. Compare old and new results on synthetic fixtures, migrate one consumer at a time and remove the old path after parity. Revert the affected generator, generated files and consumer together on regression. Never rewrite a published release to repair it.
- Preserve static CommonQt linkage, public enum ordinals, property names, import URIs and lightweight plugin boundaries. Keep painting, accessibility, input handling, model identity and application-specific layouts in their owning toolkit. Avoid generating whole workflows, debugger windows or application forms.
- This work needs no storage migration or launch changes. Keep shared config revisions, sparse writes, unknown keys, future-revision refusal, malformed-file preservation and the canonical sync gate intact. Treat a future storage change as separate work with migration and skew tests. Keep test homes and fixtures synthetic.
