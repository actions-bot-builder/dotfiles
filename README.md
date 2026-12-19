# Apps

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

## Build API

From a standalone checkout, use the build API at the repository root:

```sh
make list
make build APP=mymedia CPU=native
make run APP=mymedia CPU=native
make test APP=mymedia CPU=native
make test CPU=native
make install-release APP=mymedia CPU=intel13
```

`make test APP=<component>` runs one component's test target. Without `APP`,
`make test` runs every component's locally declared test target in sequence;
targets marked local-only are included here but do not gate release tests.

Each build targets one component and stages its binary assets under
`.build/artifacts/<cpu>/<component>/`. Staged names include both the component
and CPU target so artifacts from different matrix jobs cannot overwrite one
another.
Set `APP_ARTIFACTS_ROOT` to place staged files elsewhere; the release workflow
uses the runner's temporary directory so artifact upload does not rely on
hidden paths.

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
symlinks that still point into the checkout. `--dry-run` and `--check` report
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
installation. The packaged CommonUI installer can bootstrap supported build
dependencies while it self-updates. The Event Calendar package no longer
carries a second copy of shared theme files.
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
QML module. Downloaded app widget bundles carry a minimum SDK version marker,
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

Run the PySide6 installer from a source checkout with:

```sh
make run-commonui-installer
```

On CachyOS/Arch, install its `commonui-installer` package with
`make install-commonui-installer`. The installer checks published releases,
tracks the selected CPU target, and writes per-user launchers. Its repository
paths can be entered in the UI or passed through `DOTFILES_PRIVATE_REPO`,
`DOTFILES_SYNC_REPO`, and `ZETTELKASTEN_DIR`. Launchers, services, and install
targets for `dotfiles-sync` consumers run the shared startup readiness gate
before app startup; configure the shared checkout before launching them and see
`docs/dotfiles-sync-readiness.md` for failure/retry behavior and the direct
launch gap. Its **Install/update apps and
plasmoids** action installs or updates available app releases, then links the
checkout's Plasma packages through `scripts/setup_symlinks.py` with the same
guards as `make install-plasmoids`.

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

`CPU=native` selects the portable x86-64 release for C++ and Rust and
`GOAMD64=v1` for Go. The release matrix also includes three optimized targets
`intel13` (`raptorlake`), `intel11` (`tigerlake`) and `amd5700u` (`znver2`). Go
uses the compatible `GOAMD64=v3` level for those targets because Go does not
expose per-microarchitecture tuning. Run a binary only on a CPU that supports
its target ISA.

App and shared-component release versions use `v0.0.N`. From the app root,
run `make version APP=common-qt` to add one to its patch number and to every
transitive dependent that publishes an artifact. Use `VERSION=v0.0.N` to
specify the initiating version explicitly. Include the manifest and updated
version files in the same commit as the change you want to release.

The release planner rejects an incomplete cascade before starting any builds.
On a push to main, it compares the manifest before and after the push. It
runs tests for affected components and builds the three optimized variants
for selected releases. Ordinary source changes or a manifest edit without
any new versions produce no releases. The first push with the manifest
selects the full inventory once. CI publishes component tags at the commit
it built. A failed publication can be retried from that workflow run.

```sh
make release-plan BASE=<base-ref> PLAN_FORMAT=json
make release-build BASE=<base-ref> CPU=intel13
make release-test BASE=<base-ref> CPU=native
```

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
the commit message. Publication still requires all checks and builds to pass;
native tests run independently, and their result is recorded on each release.

Changes to `.github/docker/common-qt/` rebuild the Common Qt toolchain image.
After that image build succeeds, it automatically starts **Common Qt extended
checks** for packaging, snapshots, sanitizers, Python bindings, and consumers.
Changes to `libs/common-qt/` also run those checks against the latest available
image.

Release publication requires the contract checks, selected CPU builds, and
selected component tests to succeed. When the release plan has no test
components, that job is skipped and does not block publication. Each GitHub
release records the final test result and links to the workflow run, which the
CommonUI Apps Installer shows for that exact app version.

Run the build API from this repository's root. Component Makefiles provide
additional local targets for development.
