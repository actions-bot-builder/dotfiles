# Apps

![musicplayer](./.github/images/musicplayer.png)
![mymedia](./.github/images/mymedia.png)
![audio-editor](./.github/images/audio-editor.png)
![everything-search-gui](./.github/images/everything-search-gui.png)
![plasmoids](./.github/images/plasmoids.png)
![rclone-dolphin-theme](./.github/images/rclone-dolphin-theme.png)

This tree contains application sources, shared libraries, generated contracts,
tests and their local build helpers. It builds from its own sources plus each
app's documented system dependencies. Runtime configuration and service
credentials come from each app's documented config or environment.

## Component licenses

`release-components.json` records an SPDX license expression and the applicable
license texts for every shared component and app. Qt-based components use
GPL-3.0-or-later where their dependencies permit it. The Rust Qt Bridge app
uses GPL-3.0-only: Qt Bridge 0.4.1 offers a commercial license or an
LGPL-3.0-only option, and the [OSADL compatibility matrix](https://www.osadl.org/fileadmin/checklists/matrixseqexpl.json)
does not list that LGPL option as compatible with GPL-3.0-or-later. Apache-2.0
is used where the component's dependencies permit it. `everything-search` remains
dual-licensed under MIT or Apache-2.0. The Rust Qt and Slint debugger binaries
are GPL-3.0-only because their selected linked dependencies are version 3 only. The license
texts are in `LICENSES/`; upstream code and assets keep their own copyright
notices and license texts. This is a component-license index, not an umbrella
license for the repository.

## Dependency map

[`release-components.json`](release-components.json) is the source of truth for
build dependencies and the additional `dependency_nodes` entries for individual
userscripts and installer-managed Plasma widgets. `make version APP=<component>`
uses that graph to bump transitive release dependents. For example,
`watchlistd` changes cascade to `mymedia`, the userscript bundle, and Watchers;
`mymedia` changes cascade to the IMDb userscript bundle and its dependent
Watchers release. Owned artifact IDs and bundled Plasma plugin IDs can also be
passed to `make version`, which maps them to their version owner.

Widgets installed directly by CommonUI Installer have no separate release
version in this repository. Their source and dependencies are shown in the map,
and the installer distributes them from the current repository revision. The
Media (Pie Menu) widget is `org.commonui.media` and depends on `pie_menu` plus
the CommonUI SDK; the two Music Player controls are separate widgets bundled by
`musicplayer`.

The diagram is generated from the manifest by `make generate-all`,
`make version-auto`, and `make version APP=<component>` (or directly via
`make generate-dependency-graph`). `make check-dependency-graph` is an optional
local check; it is not part of CI.

Arrows point from a dependency to the component or artifact that requires it.
`ships` and `installs` edges show which app bundle or installer provides a widget.

<!-- BEGIN GENERATED DEPENDENCY GRAPH -->
```mermaid
flowchart LR
    classDef sdk fill:#7346b5,color:#fff,stroke:#4c2b7c
    classDef app fill:#286b9b,color:#fff,stroke:#174565
    classDef library fill:#52745a,color:#fff,stroke:#34503b
    classDef api fill:#8a6d35,color:#fff,stroke:#624b24
    classDef artifact fill:#a05d43,color:#fff,stroke:#70402f
    classDef script fill:#8b4d76,color:#fff,stroke:#623553
    classDef installer fill:#555,color:#fff,stroke:#333
    component_design_tokens["design-tokens<br/>shared library"]:::library
    component_common_qt["common-qt<br/>shared library"]:::library
    component_dotfiles_qt["dotfiles-qt<br/>shared library"]:::library
    component_common_qt_qml["common-qt-qml<br/>shared library"]:::library
    component_common_qt_wails["common-qt-wails<br/>shared library"]:::library
    component_go_common["go-common<br/>shared library"]:::library
    component_commonui_sdk["commonui-sdk<br/>SDK"]:::sdk
    component_omnitray_plugin_api["omnitray-plugin-api<br/>API / protocol"]:::api
    component_omnitray["omnitray<br/>shared library"]:::library
    component_omnitray_rclone_plugin["omnitray-rclone-plugin<br/>shared library"]:::library
    component_watchers_protocol["watchers-protocol<br/>API / protocol"]:::api
    component_watchlist_api["watchlist-api<br/>API / protocol"]:::api
    component_style_debugger_py["style-debugger-py<br/>shared library"]:::library
    component_audio_editor["audio-editor<br/>app"]:::app
    component_cliphist_gui["cliphist-gui<br/>app"]:::app
    component_everything_search["everything-search<br/>shared library"]:::library
    component_everything_search_gui["everything-search-gui<br/>app"]:::app
    component_gitgui["gitgui<br/>app"]:::app
    component_kanata_viewer["kanata-viewer<br/>app"]:::app
    component_kwin_thumbnailaside["kwin-thumbnailaside<br/>app"]:::app
    component_musicplayer["musicplayer<br/>app"]:::app
    component_mymedia["mymedia<br/>app"]:::app
    component_osd_overlay["osd-overlay<br/>app"]:::app
    component_pie_menu["pie_menu<br/>app"]:::app
    component_prompter["prompter<br/>app"]:::app
    component_soundboard["soundboard<br/>app"]:::app
    component_style_debugger["style-debugger<br/>app"]:::app
    component_style_debugger_rust["style-debugger-rust<br/>app"]:::app
    component_style_debugger_rust_slint["style-debugger-rust-slint<br/>app"]:::app
    component_style_debugger_wails["style-debugger-wails<br/>app"]:::app
    component_style_debugger_wails_fluidui["style-debugger-wails-fluidui<br/>shared library"]:::library
    component_watchlistd["watchlistd<br/>app"]:::app
    component_watchers["watchers<br/>app"]:::app
    component_mytoolbox["mytoolbox<br/>app"]:::app
    component_dolphin_omnitray_rclone_plugin["dolphin-omnitray-rclone-plugin<br/>app"]:::app
    component_userscripts["userscripts<br/>app"]:::app
    component_yek_prompt["yek-prompt<br/>app"]:::app
    component_zettelkasten_app["zettelkasten-app<br/>app"]:::app
    commonui_installer["CommonUI Installer"]:::installer
    artifact_plasmoid_com_user_devices_bottlenecks_alerts(["Devices, Bottlenecks &amp; Alerts<br/>Plasma widget"]):::artifact
    commonui_installer -->|installs| artifact_plasmoid_com_user_devices_bottlenecks_alerts
    component_commonui_sdk -->|required by| artifact_plasmoid_com_user_devices_bottlenecks_alerts
    artifact_plasmoid_com_weather_widget(["Weather Widget Plus<br/>Plasma widget"]):::artifact
    commonui_installer -->|installs| artifact_plasmoid_com_weather_widget
    component_commonui_sdk -->|required by| artifact_plasmoid_com_weather_widget
    artifact_plasmoid_org_commonui_diskusage(["Disk Usage (CommonUI)<br/>Plasma widget"]):::artifact
    commonui_installer -->|installs| artifact_plasmoid_org_commonui_diskusage
    component_commonui_sdk -->|required by| artifact_plasmoid_org_commonui_diskusage
    artifact_plasmoid_org_commonui_media(["Media (Pie Menu)<br/>Plasma widget"]):::artifact
    commonui_installer -->|installs| artifact_plasmoid_org_commonui_media
    component_commonui_sdk -->|required by| artifact_plasmoid_org_commonui_media
    component_pie_menu -->|required by| artifact_plasmoid_org_commonui_media
    artifact_plasmoid_org_commonui_psssnapshot(["RAM Snapshot (PSS)<br/>Plasma widget"]):::artifact
    commonui_installer -->|installs| artifact_plasmoid_org_commonui_psssnapshot
    component_commonui_sdk -->|required by| artifact_plasmoid_org_commonui_psssnapshot
    artifact_plasmoid_org_kde_plasma_eventcalendarfork(["Event Calendar<br/>Plasma widget"]):::artifact
    commonui_installer -->|installs| artifact_plasmoid_org_kde_plasma_eventcalendarfork
    component_commonui_sdk -->|required by| artifact_plasmoid_org_kde_plasma_eventcalendarfork
    artifact_userscript_imdb_watchlist(["IMDb Watchlist<br/>userscript"]):::script
    component_userscripts -->|ships| artifact_userscript_imdb_watchlist
    component_watchlist_api -->|required by| artifact_userscript_imdb_watchlist
    component_mymedia -->|required by| artifact_userscript_imdb_watchlist
    artifact_userscript_music_stream_saver(["Music Stream Saver<br/>userscript"]):::script
    component_userscripts -->|ships| artifact_userscript_music_stream_saver
    component_watchers_protocol -->|required by| artifact_userscript_music_stream_saver
    artifact_userscript_watchers_status(["Watchers Status<br/>userscript"]):::script
    component_userscripts -->|ships| artifact_userscript_watchers_status
    component_watchers_protocol -->|required by| artifact_userscript_watchers_status
    artifact_userscript_youtube_subscriptions(["YouTube Subscriptions<br/>userscript"]):::script
    component_userscripts -->|ships| artifact_userscript_youtube_subscriptions
    artifact_plasmoid_org_commonui_musicplayer_control(["Music Player Desktop Control<br/>Plasma widget"]):::artifact
    component_musicplayer -->|ships| artifact_plasmoid_org_commonui_musicplayer_control
    artifact_plasmoid_org_commonui_musicplayer_taskbar(["Music Player Taskbar<br/>Plasma widget"]):::artifact
    component_musicplayer -->|ships| artifact_plasmoid_org_commonui_musicplayer_taskbar
    artifact_bundle_musicplayer_common(["musicplayer shared widget assets<br/>runtime"]):::artifact
    component_musicplayer -->|ships| artifact_bundle_musicplayer_common
    artifact_plasmoid_com_user_mytoolbox_widget(["MyToolbox Status<br/>Plasma widget"]):::artifact
    component_mytoolbox -->|ships| artifact_plasmoid_com_user_mytoolbox_widget
    artifact_bundle_mytoolbox_common(["mytoolbox shared widget assets<br/>runtime"]):::artifact
    component_mytoolbox -->|ships| artifact_bundle_mytoolbox_common
    component_design_tokens -->|required by| component_common_qt
    component_common_qt -->|required by| component_dotfiles_qt
    component_common_qt -->|required by| component_common_qt_qml
    component_design_tokens -->|required by| component_common_qt_qml
    component_design_tokens -->|required by| component_common_qt_wails
    component_common_qt -->|required by| component_commonui_sdk
    component_common_qt_qml -->|required by| component_commonui_sdk
    component_style_debugger_py -->|required by| component_commonui_sdk
    component_pie_menu -->|required by| component_commonui_sdk
    component_omnitray_plugin_api -->|required by| component_omnitray
    component_omnitray -->|required by| component_omnitray_rclone_plugin
    component_omnitray_plugin_api -->|required by| component_omnitray_rclone_plugin
    component_watchlistd -->|required by| component_watchlist_api
    component_common_qt -->|required by| component_style_debugger_py
    component_common_qt -->|required by| component_audio_editor
    component_dotfiles_qt -->|required by| component_audio_editor
    component_common_qt -->|required by| component_cliphist_gui
    component_dotfiles_qt -->|required by| component_cliphist_gui
    component_common_qt -->|required by| component_everything_search_gui
    component_dotfiles_qt -->|required by| component_everything_search_gui
    component_everything_search -->|required by| component_everything_search_gui
    component_common_qt -->|required by| component_gitgui
    component_dotfiles_qt -->|required by| component_gitgui
    component_common_qt -->|required by| component_kanata_viewer
    component_dotfiles_qt -->|required by| component_kanata_viewer
    component_common_qt -->|required by| component_kwin_thumbnailaside
    component_common_qt -->|required by| component_musicplayer
    component_dotfiles_qt -->|required by| component_musicplayer
    component_common_qt_qml -->|required by| component_musicplayer
    component_commonui_sdk -->|required by| component_musicplayer
    component_common_qt -->|required by| component_mymedia
    component_dotfiles_qt -->|required by| component_mymedia
    component_watchlistd -->|required by| component_mymedia
    component_common_qt -->|required by| component_osd_overlay
    component_common_qt -->|required by| component_pie_menu
    component_common_qt -->|required by| component_prompter
    component_dotfiles_qt -->|required by| component_prompter
    component_common_qt -->|required by| component_soundboard
    component_dotfiles_qt -->|required by| component_soundboard
    component_common_qt -->|required by| component_style_debugger
    component_design_tokens -->|required by| component_style_debugger
    component_dotfiles_qt -->|required by| component_style_debugger
    component_common_qt_qml -->|required by| component_style_debugger_rust
    component_design_tokens -->|required by| component_style_debugger_rust_slint
    component_design_tokens -->|required by| component_style_debugger_wails
    component_common_qt_wails -->|required by| component_style_debugger_wails
    component_design_tokens -->|required by| component_style_debugger_wails_fluidui
    component_go_common -->|required by| component_watchlistd
    component_omnitray -->|required by| component_watchlistd
    component_watchers_protocol -->|required by| component_watchers
    component_userscripts -->|required by| component_watchers
    component_go_common -->|required by| component_mytoolbox
    component_omnitray -->|required by| component_mytoolbox
    component_omnitray_plugin_api -->|required by| component_mytoolbox
    component_omnitray_rclone_plugin -->|required by| component_mytoolbox
    component_watchlistd -->|required by| component_mytoolbox
    component_common_qt_qml -->|required by| component_mytoolbox
    component_commonui_sdk -->|required by| component_mytoolbox
    component_watchers_protocol -->|required by| component_userscripts
    component_watchlist_api -->|required by| component_userscripts
    component_common_qt -->|required by| component_yek_prompt
    component_dotfiles_qt -->|required by| component_yek_prompt
    component_common_qt -->|required by| component_zettelkasten_app
    component_dotfiles_qt -->|required by| component_zettelkasten_app
    linkStyle default stroke:#818a99,stroke-width:1.5px
```
<!-- END GENERATED DEPENDENCY GRAPH -->

## Build API

From a standalone checkout, use the build API at the repository root:

```sh
make list
make build APP=mymedia
make run APP=mymedia
make test APP=mymedia
make test
make install-release APP=mymedia CPU=intel13
```

`APP=` and `CPU=` have Bash completion. Source the completion script from your
checkout in `~/.bashrc`:

```bash
source "/path/to/dotfiles/completions/dotfiles-make.bash"
```

Then type `make build APP=` and press Tab to complete component names. `CPU`
defaults to `native` for local builds; this is the portable x86-64 profile.
Other CPU profiles tune the output ISA for release targets and do not make the
compiler itself run faster. Build parallelism is selected by the build tool,
not by `CPU`.

`make test APP=<component>` runs one component's test target. Without `APP`,
`make test` runs every component's locally declared test target in sequence;
targets marked local-only are included here but do not gate release tests.
`build`, `test`, `release-build`, and `release-test` accept multiple
components in one `APP` value, separated by spaces or commas, for example
`make build APP="musicplayer mymedia"` or `make release-build APP=musicplayer,mymedia`.
Repeated `APP=` assignments do not accumulate because make keeps the last one.
`make release-build` builds the version-diff plan by default; passing `APP`
builds those components explicitly with release notice generation.

Each component build stages its binary assets under
`.build/artifacts/<cpu>/<component>/`. Staged names include both the component
and CPU target so artifacts from different matrix jobs cannot overwrite one
another.
Set `APP_ARTIFACTS_ROOT` to place staged files elsewhere; the release workflow
uses the runner's temporary directory so artifact upload does not rely on
hidden paths.

Run `make generate-all` to regenerate everything from its owning source without
bumping versions, and run `make check-generated` before submitting changes. It
checks every generated artifact: CMake source inventories, CommonQt and QML API
documents, the QML parity matrix, the watchlistd OpenAPI Go/C++/userscript
clients and C++ JSON field table, the contract revision, design tokens, and the generated release workflow
package/path blocks and dependency matrix.

`make run APP=mymedia CPU=native` builds the executable and any manifest-listed
binary runtime dependencies, then launches the staged executable. Arguments can
be passed with `ARGS='--help'`; the command preserves the caller's environment,
working directory, and XDG config/data paths, so the app reads the same local
configuration it would use after installation. Components that depend on the
shared `dotfiles-sync` checkout (`mymedia`, `watchlistd`, `watchers`, and
`mytoolbox`) run `scripts/dotfiles_sync_gate.py` before the executable; a failed
or timed-out sync blocks launch with the repository path and retry command.
`dotfiles-sync` is one live shared data set across the user's machines, not a
per-machine copy. See `docs/dotfiles-sync-readiness.md` for the readiness
contract, launch-path coverage, first-run requirements, and the documented
direct-binary gap. You can also launch a staged
binary directly, for example
`.build/artifacts/native/mymedia/mymedia-native-mymedia`. `run` supports
executable apps marked `install: binary`; plugins and userscript bundles need
their app-specific installation and host application.

On machines without the build toolchains, `make install-release` downloads the
published binary for the selected CPU target with GitHub CLI and installs its
declared binary dependencies and runtime assets. It does not compile source.
For example, `mymedia` also installs its `watchlistd` dependency. The default
release repository is `actions-bot-builder/dotfiles`; override it with
`RELEASE_REPO=owner/repo` when testing another repository. Set `INSTALL_DIR`
and `DATA_DIR` to change the binary and runtime-data destinations. This needs
Make, Python 3, GitHub CLI (`gh`), and the app's runtime system libraries; it
does not need C++, Go, or Rust toolchains.

## Development on Arch Linux

Work directly from this checkout. Local builds and widget links use your
working-tree files; they do not need an app release or a push to `main`. Install
the base tools and the dependency groups for the components you plan to work
on:

```sh
sudo pacman -S --needed base-devel git
```

See [`docs/build-dependencies.md`](docs/build-dependencies.md) for the Arch
package groups. Component READMEs list extra build, runtime, and configuration
requirements.

### Develop a Plasma widget

Link widgets from this checkout into your user Plasma data directory, then
restart Plasma Shell to load the edited QML:

```sh
make install-plasmoids
systemctl --user restart plasma-plasmashell.service
```

`make install-plasmoids SETUP_SYMLINKS_ARGS=--dry-run` previews the links.
The setup command replaces installer-managed widget links with checkout
sources, so edits under `plasmoids/` are available without rebuilding or
releasing an app. If you also changed the shared CommonUi QML module, install
its development build and refresh the widget links together:

```sh
./install-dev common-qt-qml plasmoids
```

### Develop C++, Rust, and Go apps

The root Make API builds each language from the checkout. Use `DEV=1` for the
development marker and local development features; `CPU=native` is the
portable default. These commands compile and run local artifacts, not release
downloads:

```sh
make build APP=musicplayer DEV=1  # C++
make build APP=watchers DEV=1     # Rust
make build APP=mytoolbox DEV=1    # Go
make run APP=musicplayer DEV=1
make test APP=musicplayer
```

To run an app from an isolated development build without installing over a
release binary, use `dev_run`:

```sh
./dev_run --list
./dev_run musicplayer
./dev_run watchers
```

`./install-dev <component>` installs a selected development binary or plugin
for the current user; `make clean-dev` removes recorded development installs
and development build trees.
See [`docs/dev-builds.md`](docs/dev-builds.md) for isolated build details,
CommonUi QML development, and cleanup behavior.

## Local RAM builds

Native builds default to the tmpfs build tree
`/tmp/ram-build/<user>-dotfiles` (override with `RAM_BUILD_ROOT`, or use
`RAM_BUILD=0` for an on-disk tree). The same root holds Go and compiler caches
under `/tmp/ram-cache/<user>-dotfiles`. CI always builds on disk.

On a developer machine, run these once from the public checkout:

```sh
make setup-ram-build-mounts
make install-symlinks
systemctl --user daemon-reload
systemctl --user enable --now ram-build-reaper.timer
```

`setup-ram-build-mounts` installs the no-swap `/tmp/ram-build` and
`/tmp/ram-cache` tmpfs mount units. `make install-symlinks` links the user
units (`dotfiles-build.slice`, its drop-in, and the reaper service/timer) and
`~/.local/bin/ram-build-reaper.sh`. Native `make` builds run through the shared
memory-capped `dotfiles-build.slice` by default and fall back to direct
execution when systemd or the unit is unavailable. Use `make clean-ram` to
remove the owned build tree.

## Runtime links

`make install-symlinks` links this checkout's app launchers, local icons,
systemd user units, and Plasma widgets from the central `plasmoids/` directory
into the user's XDG directories; `make install-plasmoids` limits it to widgets
and repairs `plasmoids/common-ui`. Both run `scripts/setup_symlinks.py`, which plans
every link before changing anything, refuses to overwrite non-symlinks or
foreign symlinks (unless `--replace-foreign-links` is passed), and removes dead
symlinks that still point into the checkout. Plasmoid links owned by the
CommonUI installer or an installed app bundle are refreshed from this checkout
automatically, including dirty checkout changes. `--dry-run` and `--check` report
without changing anything; the CommonUI Apps Installer exposes the Plasma
widget setup as **Install/update apps and plasmoids**. App-associated widgets
are also archived from this directory in their owning component release (`musicplayer`
and `mytoolbox`); installing an app extracts that versioned bundle under
`$XDG_DATA_HOME/commonui-apps-launcher/plasmoid-sources/<component>`, and the
installer links those installed bundles in preference to this checkout.

## Plasma Event Calendar

The standalone Event Calendar fork is in
`plasmoids/org.kde.plasma.eventcalendarfork/`. It follows the maintained
ALikesToCode Plasma 6 fork of Zren's original widget. Run
`make install-plasmoids` to link it from this checkout. Downloaded app widget
bundles use the CommonUi QML module installed by `commonui-sdk`; run
`make install-commonui-sdk` to build and install or repair that module from
this checkout on an Arch based system. This direct target requires `makepkg`
and uses the host's configured pacman authorization for dependencies and
installation. When the SDK version required by the payload is missing or out of
date, the CommonUI installer repairs that prebuilt package from its versioned
GitHub release. The Event Calendar package no longer carries a second copy of
shared theme files.
`make test-eventcalendar` runs the upstream JavaScript and Python regression
suites, while its theme contract is generated and checked with
`make check-design-tokens`. Its Python regression suite needs the packages listed in
`plasmoids/org.kde.plasma.eventcalendarfork/requirements-test.txt`; set
`EVENTCALENDAR_PYTHON` if those packages are installed in a separate virtual
environment.

## Design tokens

`libs/design-tokens` is the source for CommonUI's generated C++, Python, QML,
Rust, Slint, web, Zed, Chrome, and KDE theme outputs. Run
`make generate-tokens` to regenerate them and `make install-design-tokens` to
link the generated Zed theme into `~/.config/zed/themes/` and the generated KDE
schemes into `XDG_DATA_HOME`. The installer replaces the existing Zed file only
when its contents match the generated output. It does not activate a desktop
theme. `make install-plasmoids` links checkout widgets to the shared `CommonUi`
QML module, replacing installer-managed widget links with the working-tree
sources. Pass `SETUP_SYMLINKS_ARGS=--replace-foreign-links` if a widget link
points to a custom location instead. Downloaded app widget bundles carry a minimum SDK version marker,
and the CommonUI installer checks it before updating those widgets. Older
bundles that include their own module remain supported during upgrades.

### CommonQt app linkage

Keep downloaded C++ app releases statically linked to CommonQt. In a controlled
four-app comparison, a shared CommonQt build reduced aggregate PSS by only
3,363 KiB (about 3.3 MiB); private dirty memory rose by 264 KiB and the last
window became ready 134 ms later at the median. Single-app PSS was higher with
shared linkage. That small, workload-specific saving does not justify adding a
CommonQt runtime ABI and package dependency to release apps. See
[`libs/common-qt/benchmarks/README.md`](libs/common-qt/benchmarks/README.md) for
the measurements and reproduction command.

This decision is separate from sharing design tokens and the CommonUi QML
module. Those remain the source of visual parity between Qt Widgets and
plasmoids.

When moving links that still point into the private checkout, run
`make install-design-tokens SETUP_SYMLINKS_ARGS=--replace-foreign-links` once;
the normal command is sufficient after that migration.

## CommonUI installer

`installer-rs/` is the Rust systemd user daemon for app releases and self-updates.
Run it from a source checkout with:

```sh
make run-commonui-installer ARGS="status"
make run-commonui-installer ARGS="daemon"
```

On CachyOS/Arch, install its `commonui-installer` package with
`make install-commonui-installer`. On machines without a checkout, bootstrap
it with `install-self` as documented in [`installer-rs/README.md`](installer-rs/README.md);
the daemon self-updates from `commonui-installer-vX.Y.Z` GitHub releases and
installs updated app releases without a repository clone. Repository paths can
be passed through `DOTFILES_PRIVATE_REPO`, `DOTFILES_SYNC_REPO`, and
`ZETTELKASTEN_DIR` or saved with `save-paths`. Its `sync all` command and daemon
cycles install available app releases, repair damaged installed files and
payload assets, refresh desktop entries, and link payload Plasma widgets through
`scripts/setup_symlinks.py` with the same guards as `make install-plasmoids`. Launchers, services, and install targets for
`dotfiles-sync` consumers run the shared startup readiness gate before app
startup; configure the shared checkout before launching them and see
`docs/dotfiles-sync-readiness.md` for failure/retry behavior and the direct
launch gap.

Project Makefiles accept their usual compiler and dependency overrides. The
build helper passes the caller's environment through, so set `CC`, `CXX`,
`CFLAGS`, `CXXFLAGS`, `RUSTFLAGS`, `CGO_CFLAGS`, `PKG_CONFIG_PATH`,
`CMAKE_PREFIX_PATH`, and app-specific variables in the invoking shell as
needed. See each app's Makefile and README for its system development libraries;
runtime libraries are still supplied by the end user's Linux distribution.
Neither the release manifest nor CI contains app credentials. The build helper
passes the caller's environment through; expose build-time credentials only to
an app that explicitly documents them. Runtime credentials belong in that
app's documented environment variables or local configuration.

`CPU=native` selects the portable x86-64 target for C++ and Rust and
`GOAMD64=v1` for Go. The release matrix also includes three optimized targets
`intel13` (`raptorlake`), `intel11` (`tigerlake`) and `amd5700u` (`znver2`). Go
uses the compatible `GOAMD64=v3` level for those targets because Go does not
expose per-microarchitecture tuning. Run a binary only on a CPU that supports
its target ISA.

App and shared-component release versions use `v0.0.N`. From the repository
root, prefer `make version-auto`: it runs the full codegen pipeline, detects every
component reported by `make what-to-release`, bumps each one (and its
transitive dependents), refreshes manifest- and tree-derived outputs, and
verifies the snapshot inventory. To target a specific component, run
`make version APP=common-qt` to add one to its patch number and to every
transitive dependent that publishes an artifact; it runs the same pre- and
post-version codegen steps automatically and prints any remaining
`what-to-release` suggestions. Pass `SKIP_GEN=1` to either target to skip
codegen when you only want to bump versions. You can also pass an owned
artifact ID, such as `make version APP=userscript-imdb-watchlist` or a bundled
Plasma plugin ID such as `make version APP=org.commonui.musicplayer-control`;
the command bumps its release owner and that owner's dependents. Run
`make version` without `APP` to list every component accepted by `APP=` with
its current version.
Version bumps always advance within `v0.0.N`; manual `VERSION=` overrides are
not supported. Repeated `make version` commands in the same uncommitted change
advance each component at most once relative to `HEAD`, so a shared dependent
of several changed components is not bumped twice. Include the manifest and
updated version files in the same commit as the change you want to release.

The release planner rejects an incomplete cascade before starting any builds.
On a push to main, it compares the manifest before and after the push. It
runs tests for affected components and builds the three optimized variants
for selected releases. Ordinary source changes or a manifest edit without
any new versions produce no releases. The first push with the manifest
selects the full inventory once. CI publishes component tags at the commit
it built. A failed publication can be retried from that workflow run. Each
component build is isolated with `--keep-going`, so one app's compilation
failure does not stop other selected apps from building and publishing; a
component left unpublished is picked up automatically by the next push as a
recovery release.

```sh
make release-plan PLAN_FORMAT=json
make release-build CPU=intel13
make release-test CPU=native
```

`BASE` defaults to the checked-out commit (`HEAD`) and `HEAD` defaults to the
working tree (`WORKTREE`), so local planning includes uncommitted changes. Pass
`BASE=<base-ref>` to compare against another commit.

`release-components.json` is the reviewed dependency graph and build inventory.
The build API requires Python 3, Make and each selected app's compiler/toolchain.
Local `make build` and `make run` stage first-party license texts and runtime
assets without release notice tools. `make release-build` generates notices
from the selected Rust, Go, and Node production dependency graphs; local Rust
release builds require cargo-about 0.9.3. Install it with:

```sh
cargo install cargo-about --version 0.9.3 --locked --features cli
```

The workflow installs notice-generation tools only for selected components
and includes the resulting third-party notices with their binary assets.
Go helper modules are consumed through the sibling paths declared in the full
checkout; this API builds the app tree as a whole rather than publishing those
modules as separate Go releases.
[The build and runtime dependency matrix](docs/build-dependencies.md) maps each
component to its Arch/CachyOS package groups and links the app-specific notes.
The release workflow uses a shared package baseline for build and test jobs,
with additional packages for tests, but builds only the selected components
and their reverse dependencies. Native staged ELF artifacts were
checked for unresolved shared libraries on CachyOS; repeat the check for the
release CPU matrix before publication. See
[`.github/workflows/release.yml`](.github/workflows/release.yml) for the CI
package installation and build steps.

For a complete validation without creating releases, dispatch **App releases**
with `full_validation` enabled. It builds every release component for all CPU
targets and runs every selected native test. When workflow dispatch is
unavailable, push a commit whose message contains `[full-validation]`; it uses
the same complete plan and skips release publication.

To run the same full matrix and publish its binaries, use `[full-release]` in
the commit message. Publication requires only the release planner and
successful compilation for the component being published; tests, lint, smoke
checks, and other components' build failures never block it. Test results are
recorded independently on each release.

Changes to `.github/docker/common-qt/` rebuild the Common Qt toolchain image.
After that image build succeeds, it automatically starts **Common Qt extended
checks** for packaging, snapshots, sanitizers, Python bindings, and consumers.
Changes to `libs/common-qt/` also run those checks against the latest available
image.

Release publication is independent of tests, lint, and SDK smoke checks. Each
selected CPU build stages whatever compiled successfully, and each component
publishes from its complete staged assets; when a component's build or tests
fail, only that component's release is affected. Each GitHub release records
its component test result and links to the workflow run, which the CommonUI
Apps Installer shows for that exact app version. A failed component test is
shown in red as **Tests failed** and sorted first in the installer table.

Run the build API from this repository's root. Component Makefiles provide
additional local targets for development.
