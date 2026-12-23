# Development builds

Every development-build indicator is opt-in and defaults to **OFF** so CI,
`commonui-sdk`, release binaries, and snapshot baselines stay untouched.

## Build flags

| Toolchain | Opt-in | Default |
|---|---|---|
| Make (C++/QML/Rust/Go) | `make ... DEV=1` | `DEV=0` |
| CMake (native C++ / QML) | `-DDOTFILES_DEV_BUILD=ON` / `-DCOMMONUI_DEV_BUILD=ON` | `OFF` |
| Go | `go build -tags dev` | no tag |
| Rust | Cargo feature `dev-build` | feature off |
| Wails / Vite | `make -C style-debugger-wails build DEV=1` (no `production` Go tag, `--mode development`) | `build` script + `production` tag |

`DEV=1` is forwarded by `scripts/app_build.py --dev` into each component
Makefile. The superbuild always passes `-DDOTFILES_DEV_BUILD=...` explicitly
so a cached CMake tree cannot keep a stale value.

## Window title markers

- C++ apps: the client-drawn title bar displays
  `CommonUi::formatDevWindowTitle(windowTitle, CommonUi::isDevelopmentBuild())`
  (`" (DEVELOPMENT)"` suffix). `QWidget::windowTitle()` itself stays plain.
- QML / plasmoids: `CommonUi.Theme.formatDevTitle(title)` appends the suffix
  when `CommonUi.Theme.isDevelopment` is true, using the
  `COMMONUI_DEV_BUILD`-built ThemeBridge. `Header` and `ClientWindowChrome`
  apply it automatically; raw titles such as the media plasmoid call it
  directly.
- Rust/Slint, Wails/Svelte, and Python tools carry the same marker when built
  or detected as development builds.

## Daemon startup notifications

Development daemons replace one critical notification instead of stacking new
ones on every restart:

```sh
notify-send -a <app> -u critical -r <id> "<app> (DEVELOPMENT)" "Running development build"
```

| Replace ID | Service / App |
|---:|---|
| `910001` | `watchlistd` |
| `910002` | `mytoolbox` |
| `910003` | `watchers` |
| `910004` | `everything-search-hdd-indexer` (reserved) |
| `910005` | `soundboard` headless mode (reserved) |

`-p` prints the assigned notification ID. That ID is persisted under
`$XDG_RUNTIME_DIR/<app>-dev-notify.id` and reused as `-r` on the next start,
because Plasma can allocate a fresh ID after a notification is dismissed.
Production builds, tests (`.test` binaries / `DOTFILES_SKIP_DEV_NOTIFY`), and
one-shot CLI subcommands skip the toast.

## Dev install tracking and cleanup

`DEV=1` installs are recorded in
`$XDG_STATE_HOME/dotfiles-dev/manifest` (`~/.local/state/dotfiles-dev/manifest`
by default) through `scripts/dev_manifest.py`. This is how `make clean-dev`
knows exactly which binaries, symlinks, and directories to remove while leaving
`commonui-sdk` and unrelated release installs untouched.

```sh
make build APP=mymedia DEV=1
make -C mymedia install DEV=1        # or another component install target
make install-commonui-installer      # unchanged release install
```

## Run a development build without installing

```sh
./dev_run mymedia
./dev_run musicplayer -- --help
./dev_run dolphin
./dev_run --list
```

`dev_run` builds the selected component and its runtime dependencies with
`DEV=1` in an isolated development build tree (`<RAM build root>/dev`,
artifacts under `.build/dev-artifacts`; override with `DEV_BUILD_ROOT` and
`DEV_ARTIFACTS_ROOT`) and launches the staged executable with its declared
runtime assets and `dotfiles-sync` gate. It does not install or replace
binaries, widgets, or systemd units in `~/.local`.

`dev_run dolphin` builds `dolphin-omnitray-rclone-plugin` with `DEV=1` and
launches Dolphin with the staged plugin on `QT_PLUGIN_PATH` and its emblems on
`XDG_DATA_DIRS`. Close a running Dolphin first so it loads the development
plugin. `make install-symlinks` links `dev_run` and `install-dev` into
`~/.local/bin` for plain command names; `./dev_run` works from the checkout
directly.

## Selective development installs

```sh
./install-dev --list
./install-dev mymedia watchlistd
./install-dev common-qt-qml
./install-dev all
```

`install-dev --list` prints accepted targets generated from
`release-components.json`: the user-installable binaries, the Dolphin plugin
(`dolphin` alias), `common-qt-qml` for the development CommonUi QML runtime,
`plasmoids` to refresh Plasma widget links, and `all` for every user-installable
component plus the QML runtime and plasmoids. Multiple targets may be space- or
comma-separated.

Each selected binary is installed with `make -C <path> install DEV=1` (the
Dolphin plugin uses `install-user`), so its installed paths are recorded in the
dev manifest and `make clean-dev` can remove them. Installing `common-qt-qml`
builds and installs the development QML runtime, saves the current systemd
user `QML_IMPORT_PATH` once under the dev state directory, and points the
active user manager at the runtime. Components with bundled plasmoids refresh
Plasma widget links automatically. `install-dev` restarts
`plasma-plasmashell.service` when the QML runtime or widgets changed; daemon
install targets reconcile their own units.

## QML runtime workflow

Use `install-dev common-qt-qml`, or run the manual workflow:

```sh
./install-dev common-qt-qml
make install-dev-plasmoid-libs
systemctl --user set-environment QML_IMPORT_PATH="$HOME/.local/lib/qt6/qml${QML_IMPORT_PATH:+:$QML_IMPORT_PATH}"
systemctl --user restart plasma-plasmashell.service
```

`install-dev-plasmoid-libs` builds the native plugins in a separate dev tree
with `COMMONUI_DEV_BUILD=ON`, installs into the user QML prefix, writes
`~/.config/environment.d/99-commonui-dev.conf`, and records the installed
module directories in the dev manifest.

## Clean up

```sh
make clean-dev
systemctl --user restart plasma-plasmashell.service
systemctl --user restart watchlistd.service mytoolbox.service watchers.service
```

`clean-dev` removes the user-prefix QML plugins and environment override,
restores the saved systemd user `QML_IMPORT_PATH`, clears the development build
and artifact trees and temporary QML native build directories, runs
`clean-ram`, deletes only manifest-recorded dev installs, and reloads the
systemd user manager.
