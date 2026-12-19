# CommonUI Apps Installer

This PySide6 installer downloads optimized app releases from
`actions-bot-builder/dotfiles`, shows the selected CPU target and the installed
version, and creates per-user desktop entries and launch wrappers. It uses the
public `scripts/app_release.py` contract and reads
`${XDG_DATA_HOME:-~/.local/share}/commonui-apps-launcher/installed.json` for
installed version and CPU state.

## Run from the development checkout

From the dotfiles checkout:

```sh
PYTHONPATH=installer python3 -m commonui_installer.main
```

The installer needs PySide6 and GitHub CLI (`gh`). Its default install
directory is `~/.local/bin`; override it with `--install-dir`. The repository
can be changed with `--repo` or `COMMONUI_APPS_REPO`, which is useful when
testing a fork. `--data-home` can point at a temporary XDG data directory for
isolated development. `--skip-release-check` opens the UI without contacting
GitHub; versions remain unverified and install/update stays disabled.

Choose the private repo, sync repo, and Zettelkasten directory in the UI.
`dotfiles` holds credentials in `.env`, while `dotfiles-sync` holds
app data/configuration. The launcher keeps only these three paths in
`commonui-apps-launcher/config.json` with mode `0600`; it never copies or stores
values from `.env`. Generated wrappers pass configured values for
`DOTFILES_PRIVATE_REPO`, `DOTFILES_SYNC_REPO`, and `ZETTELKASTEN_DIR` to
installed apps. Empty installer fields leave values from the desktop session
intact. The private
repo and sync repo must be different.

`dotfiles-sync` is the same live shared data checkout on every machine; the
installer never copies it into per-machine app data. Generated launchers for
sync consumers (`mymedia`, `watchlistd`, `watchers`, `mytoolbox`) run
`dotfiles_sync_gate.py` before exec'ing the app and fail closed on timeout,
network/authentication errors, conflicts, or lock failures. The helper uses
the existing `.git/dotfiles-sync.lock` protocol, coalesces concurrent launches,
and writes its host-local marker/log under
`${XDG_STATE_HOME:-~/.local/state}/commonui-apps-launcher/`. Configure an
existing absolute Git checkout with an upstream branch and non-interactive
credentials before launching these apps; the error reports the repository path
and a `dotfiles-sync-gate` retry command. Unrelated apps are not gated. See
`docs/dotfiles-sync-readiness.md` for the complete contract, launch-path
inventory, and the documented direct-binary gap. `.env` is parsed as data, not shell code,
and only variable names and nonempty/empty status are used in the UI. A
symlinked `.env` is ignored.

## Diagnostics

The **Logs** button shows the complete installer log, including captured
stdout and stderr from app installs and installer self-updates. The same lines
are written to stdout when the installer is launched from a terminal. The
persistent log is `${XDG_DATA_HOME:-~/.local/share}/commonui-apps-launcher/installer.log`
and is kept private to the current user.

The global environment banner stays at **Environment not ready** until all
three values name existing directories. App rows still show **Ready** when an
app has no missing variables of its own. Opening with `--skip-release-check`
shows releases as unverified and keeps install/update actions disabled.

Saving paths also writes user-only (`0600`) systemd drop-ins for
`watchlistd.service`, `watchers.service`, and `mytoolbox.service` with only the
private and sync roots. Those units run `dotfiles-sync-gate --app <id>` as an
`ExecStartPre` before starting the service; update/reinstall the gated app or
run `make install-symlinks` so `~/.local/bin/dotfiles-sync-gate` is installed.
The packaged installer also ships `/usr/bin/dotfiles-sync-gate` as a fallback
for system-provided units. The installer reloads the user manager and restarts a
service when it is active or failed (clearing a failed state first), using
background processes with a timeout so the UI stays responsive. An isolated
`--data-home` run does not write or restart the real user services. Empty path values are omitted from drop-ins so earlier
systemd settings remain available. Plasma widget links stay under the
isolated data home, Plasma Shell is not restarted, and the system installer is
not self-updated. `ZETTELKASTEN_DIR` is passed to the Zettelkasten desktop
launcher and is not added to service environments or `.env`.

**Add missing variables** appends blank assignments for private `.env`
requirements declared in the release manifest. Installer-managed repository
paths are excluded. It preserves all existing `.env` bytes and values, does not
duplicate existing names, refuses a symlinked `.env`, and writes the file with
mode `0600`. The assignments remain blank until you add values yourself.

Optional environment requirements come from `env_requirements` in
`release-components.json`. They are aggregated through `install_requires`:
for example, MyMedia also shows missing optional Watchlistd keys. A warning
means the named feature is unavailable; the app can still be installed and
run. Runtime asset variables such as `MYMEDIA_NEXT_EPISODE_SCRIPT` are
generated from the release manifest in the launch wrapper and are separate
from private secret requirements.

Each generated desktop entry is namespaced `commonui-<app>-<desktop>.desktop`
under `${XDG_DATA_HOME:-~/.local/share}/applications`. Its wrapper launches
the release binary from `~/.local/bin`, supplies manifest runtime assets, and
loads configured repository roots from the installer's data directory without
changing the app's `XDG_DATA_HOME`. Sync consumers also run the installed
`dotfiles-sync-gate` helper before the binary; a missing helper or failed sync
blocks startup with error, repository path, and retry details. Namespacing lets
the public release entry coexist with any existing development entry.

## Tests

The tests are hermetic and do not call GitHub or `gh`:

```sh
PYTHONPATH=installer python3 -m unittest discover -s installer/tests -v
```

They cover XDG/config handling, dotenv presence parsing, dependency warnings,
installed state, fake release-runner command construction, transactional
multi-component rollback, self-update revision/SDK validation, build
heartbeats and timeouts, desktop wrapper generation, and guarded Plasma widget
linking. For a GUI construction smoke check without network access:

```sh
QT_QPA_PLATFORM=offscreen PYTHONPATH=installer python3 - <<'PY'
import tempfile
from pathlib import Path
from PySide6.QtWidgets import QApplication
from commonui_installer.main import InstallerWindow

app = QApplication([])
with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    window = InstallerWindow(
        apps_root=Path(".").resolve(), data_home=root / "data",
        install_dir=root / "bin", repo="actions-bot-builder/dotfiles",
        check_remote=False,
    )
    assert window.table.rowCount() == len(window.applications)
    window.close()
PY
```

## Install on Arch Linux

You can build and install the launcher locally without an AUR account:

```sh
make install-commonui-installer
```

The PKGBUILD fetches the public `actions-bot-builder/dotfiles` main branch,
installs the Python release manager and desktop templates, and derives its
package version from the checked out commit. It also stores that full commit
revision and the PKGBUILD for the installer's self-update. The Make target
uses the same installer and SDK build path as self-update. It resolves the
current public commit and builds in `$XDG_CACHE_HOME/commonui-installer`
(or `~/.cache/commonui-installer`), keeping generated files out of the repository.
Commit and push local source changes before using this remote-source package
build. The installer regenerates the per-user desktop entries and copies their
matching SVG icons on startup and after a successful install. The manager reads
the latest component versions and verifies that each selected CPU release has
its required assets before enabling Install or Update.

When this packaged GUI starts, it checks the canonical public `main` revision.
If the package is behind or its native QML modules are missing, it builds the
checked commit in the user's cache. The updater builds and installs the SDK
first if its version or QML files need repair. It uses Polkit to authorize
pacman, then restarts the GUI. The existing window stays open if the check or
update fails. The SDK is an optional package dependency so an older installer
can update itself even when the SDK package is absent or below the required
version; the updated installer bootstraps the SDK before replacing SDK-backed
widgets. If an older updater cannot complete that update, run
`make install-commonui-installer` once.
This supports x86-64 Arch based systems with `pacman`, `pkexec`, and an active
Polkit authorization agent. The updater can install `base-devel`, `fakeroot`,
and `git` when they are missing (including when `makepkg` is present but the C/C++
toolchain is not), then uses `makepkg` to resolve the SDK's declared build
dependencies. It validates that the fetched installer commit matches the
requested revision, that the target SDK `PKGBUILD` and `VERSION` files agree,
and that the selected SDK tag matches its recipe before building. Installed SDK
packages are checked again after installation, including the required QML
runtime files, before the installer build proceeds. Network metadata and
download steps have bounded timeouts; long builds emit periodic `STATUS:`
heartbeats, and terminal cancellation or the GUI **Cancel update** button stops a build
cleanly while allowing an active pacman transaction to finish rather than
interrupting it mid-write. It
cannot bootstrap `pacman` or `pkexec`; if authorization is denied or a package
operation fails, the current installer stays open and reports the failure.
A failed SDK installation leaves the existing installer and widgets untouched.
The `--skip-release-check` option skips both the release check and the
installer update check. Running from a development checkout does not trigger a
package update.

**Install/update apps and plasmoids** installs missing apps, updates installed
apps whose release version, repository, or CPU differs from the selection,
then sets up all Plasma widgets. Bulk operations run one app at a time, report
failures by app, and restart affected services once after the queue finishes.
An installed app that is otherwise current has a per-app **Reinstall** action
to download its current release again without changing its version.
New apps and apps with an available update appear above apps that are already
current. The installer uses a per-user single-instance lock; launching it again
brings the existing window to the front. Its desktop entry and window share the
`commonui-installer` icon.

Plasma setup links installed app release plasmoid bundles from
`${XDG_DATA_HOME:-~/.local/share}/commonui-apps-launcher/plasmoid-sources/`
into `${XDG_DATA_HOME:-~/.local/share}/plasma/plasmoids`; it also links other
packages from the checkout's central `plasmoids/` directory, preferring the
installed bundle when the same widget ID is present. Their `common-ui` links
are repaired. It uses the same
guarded `scripts/setup_symlinks.py` API as `make install-plasmoids` and replaces
existing symlinks for managed widget IDs while refusing to overwrite regular
files or directories. Widget package contents are fingerprinted, so replacing
files behind an unchanged system package symlink is reported as an update and
restarts Plasma Shell. These widgets use the SDK's
`Watchers.Native` service plugin and lightweight `CommonUi.ThemeBridge` plugin,
which are not part of an app's plasmoid bundle. `make install-commonui-installer`
installs the host-built `commonui-sdk` package first, including on a fresh
system. SDK-marked bundles are checked against the installed package and active
QML import path before a bundle is replaced. A stale local module that would
shadow the SDK stops the update with a diagnostic and leaves the current widget
bundle in place. To install or repair only the SDK, run
`make install-commonui-sdk`.
