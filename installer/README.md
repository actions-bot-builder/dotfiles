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

The installer needs PySide6. GitHub CLI (`gh`) is optional and can provide
authenticated GitHub access; public release downloads work without it. Its
default install directory is `~/.local/bin`; override it with `--install-dir`.
The repository can be changed with `--repo` or `COMMONUI_APPS_REPO`, which is
useful when testing a fork. `--data-home` can point at a temporary XDG data
directory for isolated development. `--skip-release-check` opens the UI without
contacting GitHub; versions remain unverified and install/update stays disabled.
`--install-updates` runs the app update and Plasma widget setup once releases
verify; a second launch forwards the request to the already running window
instead of opening another one.
The installer checks its own published revision and applies verified updates
automatically in the background. After a successful self-update it restarts
in the system tray without showing a window; it does not automatically start an
app/widget bulk update. The window's close button hides it in the tray.
Left-clicking the tray icon opens it, and the right-click menu provides
**Update all** and **Quit**. `--start-hidden` starts directly in the tray when
available (for example, `make run-commonui-installer ARGS=--start-hidden`);
when no tray is available, it opens the window instead.

Choose the private repo, sync repo, and Zettelkasten directory in the UI.
`dotfiles` holds credentials in `.env`, while `dotfiles-sync` holds
app data/configuration. The launcher keeps these three paths and installer
preferences in `commonui-apps-launcher/config.json` with mode `0600`; it never
copies or stores values from `.env`. Generated wrappers pass configured values for
`DOTFILES_PRIVATE_REPO`, `DOTFILES_SYNC_REPO`, and `ZETTELKASTEN_DIR` to
installed apps. Empty installer fields leave values from the desktop session
intact. The private
repo and sync repo must be different.

**Check for updates after login** sits to the right of **Logs**. When enabled,
the installer manages
`${XDG_CONFIG_HOME:-~/.config}/autostart/commonui-installer-update-check.desktop`
(`OnlyShowIn=KDE;`) so Plasma runs `commonui-installer
--check-updates-after-login` once after login. The headless check downloads the
latest release manifest and published release list, compares them with
`installed.json`, and sends one critical desktop notification when an installed
app has a newer published release or a new installable application has appeared
since the previous check. The notification carries an **Update** action: clicking
it opens the installer (or activates the already running window) and runs the
app and Plasma widget update automatically. The seen-apps state is written
before the notification is shown, so waiting for the click cannot lose it.
First-run check seeds the seen-app list without reporting every existing app as
new. Seen apps are stored in the versioned, atomically
written `login-update-check.json`; disabling the checkbox removes only the
installer-managed autostart entry.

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

The **Logs** button defaults to showing the last 12 hours of installer logs
(adjustable with the **Show last** hours filter), including captured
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

Each generated desktop entry uses the app's canonical `<desktop>.desktop` name
under `${XDG_DATA_HOME:-~/.local/share}/applications`, replacing a development
symlink at the same path in place. This keeps pinned KDE taskbar launchers,
Wayland `app_id`, and X11 `WM_CLASS` identity aligned after installs and
updates. Its wrapper launches the release binary from `~/.local/bin`, supplies
manifest runtime assets, and loads configured repository roots from the
installer's data directory without changing the app's `XDG_DATA_HOME`. Sync
consumers also run the installed `dotfiles-sync-gate` helper before the binary;
a missing helper or failed sync blocks startup with error, repository path, and
retry details. `make install-symlinks` preserves installer-owned desktop files
instead of replacing them with dev symlinks.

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
If the package is behind, it **never installs itself automatically**: a Polkit
password prompt interrupting whatever you are doing is unacceptable. Instead it
waits for explicit consent. CI tests and lint do not gate installer updates.
When the required prebuilt CommonUI SDK release is published (or the installed
SDK needs a repair), the window shows an **Update installer** button in the
status bar and sends one critical desktop notification with an **Update**
action. Both paths start the same self-update, and the restarted installer
continues with `--install-updates`, which runs the app update and Plasma widget
setup automatically once releases verify. While the release build is still
publishing the required SDK release asset, app install/update actions are
disabled and the status label explains why. When the update is approved, it
builds the checked installer commit in the user's cache, downloads the matching
prebuilt SDK package from the SDK GitHub release and checks its SHA-256 digest
before installation, authorizes pacman, and restarts the GUI. The existing
window stays open if the check or update fails.

### Unattended authorization

Installer updates are the only step that needs root, and the **Remember sudo
password…** button removes even that prompt. A hash cannot be used here —
hashing is one-way, so nothing could ever turn the stored hash back into the
password sudo needs — so the password is stored in the desktop's Secret Service
wallet (KDE Wallet through `secret-tool`), which keeps it encrypted and salted
at rest. The installer validates the password with `sudo -S` before storing it,
never writes it to installer files or logs, and uses it only for package
installs: the self-update passes `--use-stored-sudo` and runs `sudo -A` with an
askpass helper that reads the wallet at call time. A rejected or missing password
falls back to the normal Polkit prompt. Remember that any process running as
your user can read the wallet, so this trades a per-update password prompt for
the same trust you already place in your desktop session; click the button again
to forget the stored password. `libsecret` provides `secret-tool`.
The SDK is an optional package dependency so an older installer can update
itself even when the SDK package is absent or below the required version. If an
older updater cannot complete that update, run `make install-commonui-installer`
once. The SDK package uses public Qt APIs with CI Qt/KF6 minimums (so newer Qt 6
releases remain compatible) and caps Python, PySide6, and Shiboken6 to the
same minor ABI; pacman rejects it if the host runtime is older or uses an
incompatible minor ABI.
In that case, `make install-commonui-sdk` builds the SDK against the host.
This supports x86-64 Arch based systems with `pacman`, `pkexec`, and an active
Polkit authorization agent. The updater can install `base-devel` and `git`
when they are missing, or just `fakeroot` when it needs that package tool. It
packages the small Python installer locally; it does not compile the CommonUI
SDK on the user's machine.
It validates that the fetched installer commit matches the requested revision
and that the target SDK `PKGBUILD` and `VERSION` agree. Installed SDK packages
are checked after installation, including the required QML runtime files,
before the installer update proceeds. Network metadata and downloads have
bounded timeouts. The GUI **Cancel update** button stops an active download or
installer packaging step and lets a running pacman transaction finish. It cannot
bootstrap `pacman` or `pkexec`; if authorization is denied or a package
operation fails, the current installer stays open and reports the failure. A
failed SDK installation leaves the existing installer and widgets untouched.
The `--skip-release-check` option skips both the release check and the
installer update check. Running from a development checkout does not trigger a
package update.

The installer also manages release plugins declared with `install: "plugin"`,
such as the Dolphin OmniTray rclone plugin. Their artifacts install into the
`lib/qt6/plugins` tree beside the configured bin directory (normally
`~/.local/lib/qt6/plugins`) and their runtime assets into the selected data
directory. Make sure `QT_PLUGIN_PATH` includes that plugin root so the host
application loads the installed version.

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
managed links to release bundles or matching widget packages in a development
checkout. Both packages must declare the same widget ID. The installer leaves
custom links to unrelated locations and nonmatching files or directories under
the existing conflict and backup rules. Widget package contents are fingerprinted, so replacing
files behind an unchanged system package symlink is reported as an update and
restarts Plasma Shell. These widgets use the SDK's
`Watchers.Native` service plugin and lightweight `CommonUi.ThemeBridge` plugin,
which are not part of an app's plasmoid bundle. `make install-commonui-installer`
installs `commonui-sdk` first, including on a fresh system. Installer
self-updates use the CI-built SDK release package. SDK-marked bundles are checked
against the installed package and active
QML import path before a bundle is replaced. A stale local module that would
shadow the SDK stops the update with a diagnostic and leaves the current widget
bundle in place. To install or repair only the SDK, run
`make install-commonui-sdk`.
