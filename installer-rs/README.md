# CommonUI Apps Installer (Rust daemon)

Lightweight systemd user daemon for CommonUI app releases and self-updates (~a
few megabytes of resident memory). It watches GitHub for app releases and its
own `commonui-installer-vX.Y.Z` releases, sends login update notifications with
an **Update** action, manages desktop launchers/icons, systemd drop-ins, Plasma
widgets, private `.env` presence scaffolding, repairs damaged app installs and
payload assets, and atomically self-updates in place.

## Install on any machine (without a git checkout)

```sh
mkdir -p ~/.local/bin && \
curl -fsSL -o ~/.local/bin/commonui-installer \
  https://github.com/actions-bot-builder/dotfiles/releases/download/commonui-installer-latest/commonui-installer-x86_64-unknown-linux-gnu && \
chmod +x ~/.local/bin/commonui-installer && \
~/.local/bin/commonui-installer install-self
```

The rolling `commonui-installer-latest` release tag always points at the newest
`commonui-installer-vX.Y.Z` build. `install-self` requires `python3` and `tar`,
downloads and SHA-256-verifies `commonui-installer-payload.tar.gz` into
`~/.local/share/commonui-installer`, installs bash completion, `dotfiles-sync-gate`,
`plasma-crash-guard`, user systemd units, and enables+starts `commonui-installer.service`.
On a dev checkout you can also run `make -C installer-rs install-service`.

## Commands

- `commonui-installer install-self [--no-systemd] [--force]` — installs the binary,
  verified runtime payload, helper scripts, bash completion, and user systemd units
  with no repository checkout required.
- `commonui-installer daemon` (default) — runs the background watcher with Unix
  socket IPC (`$XDG_RUNTIME_DIR/commonui-apps-installer.sock`), ETag-cached
  polling, periodic self-heal of damaged apps, payload assets, desktop entries,
  and plasma widgets, and automatic self-update.
- `commonui-installer check-updates` — runs one headless login update check and
  exits.
- `commonui-installer sync all` — asks the running daemon to install available
  app releases and repair installed apps and Plasma widgets.
- `commonui-installer install <app>` — installs/updates one app and its binary
  dependencies via `scripts/app_release.py`.
- `commonui-installer reinstall-all` — reinstalls all apps with a verified
  release for the selected CPU target, then sets up Plasma widgets.
- `commonui-installer updates [--json] [--refresh] [--standalone]` — lists available app and installer updates against the currently installed versions.
- `commonui-installer status` — prints daemon status or local installed state.
- `commonui-installer refresh` — asks the running daemon to run self-heal and
  poll GitHub now.
- `commonui-installer sync-desktop` — regenerates canonical `.desktop` entries,
  wrappers (using `commonui-installer launch-app`), and icons.
- `commonui-installer setup-plasmoids [--dry-run] [--repair]` — inspects or
  links Plasma widgets via `scripts/setup_symlinks.py`.
- `commonui-installer save-paths --private ... --sync ... --zettelkasten ...` —
  saves `config.json` (`0600`) and reconciles systemd drop-ins.
- `commonui-installer set-login-check {on,off}` — manages the KDE autostart
  entry and `config.json`.
- `commonui-installer add-missing-env` — appends blank missing private `.env`
  keys (`0600`), refusing symlinks.
- `commonui-installer logs [--hours N | --all]` — reads `installer.log`.
- `commonui-installer self-update [--check-only] [--force] [--standalone]`
  (alias `update`) — checks GitHub for a newer `commonui-installer-vX.Y.Z`
  release, verifies its SHA-256 digest and `--version`, and atomically swaps the
  payload and binary; the daemon re-execs itself in place, while `--standalone`
  updates directly without requiring the daemon (and `--check-only` only
  reports).
- `commonui-installer sudo-password {set,status,clear}` — stores/checks/clears
  an optional wallet sudo password via `secret-tool` (used only for
  `commonui-sdk` package repair).
- `commonui-installer launch-app [OPTIONS] -- [ARGS...]` — native app launch
  wrapper applying configured repository paths and fail-closed
  `dotfiles-sync-gate` checks.

## CI and self-update versioning

`.github/workflows/installer-rs.yml` runs on pushes to `main` touching
`installer-rs/**` or shared runtime scripts. It tests, builds a portable
`x86_64-unknown-linux-gnu` release binary, auto-increments the patch version
above the latest published `commonui-installer-vX.Y.Z` tag whenever logic
files changed (skipping docs/tests-only commits), and publishes the binary,
payload archive, and their GitHub SHA-256 digests. It also refreshes the
rolling `commonui-installer-latest` bootstrap release.

The running daemon checks GitHub once per hour (or every 5 minutes while a release workflow is actively building) for new commits, app releases, and installer self-updates, verifies the published
`sha256:...` digests for both the binary and `commonui-installer-payload.tar.gz`,
executes `<staged> --version`, atomically swaps the payload and binary, drops its
lock/socket, and calls `exec()` in place so its PID stays intact under systemd.

## Tests

```sh
cd installer-rs
cargo test
```
