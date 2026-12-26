# CommonUI Apps Installer (Rust daemon)

Lightweight systemd user daemon replacing the PySide6 tray installer (~90 MB PSS
reduced to a few megabytes of resident memory). It watches GitHub for app
releases and its own `commonui-installer-vX.Y.Z` releases, sends desktop
notifications with an **Update** action, manages desktop launchers/icons,
systemd drop-ins, Plasma widgets, private `.env` presence scaffolding, and
atomically self-updates in place.

## Install and run as a systemd user service

```sh
cd installer-rs
make install-service
```

That installs `~/.local/bin/commonui-installer` (user-writable so self-update
needs no sudo/polkit) and enables `~/.config/systemd/user/commonui-installer.service`.

## Commands

- `commonui-installer daemon` (default) — runs the background watcher with Unix
  socket IPC (`$XDG_RUNTIME_DIR/commonui-apps-installer.sock`), ETag-cached
  polling, desktop notifications, plasmoid auto-heal, and automatic self-update.
- `commonui-installer check-updates` (or `--check-updates-after-login`) — runs
  one headless login update check and exits.
- `commonui-installer install-updates` (or `--install-updates`) — forwards to
  the running daemon or executes the bulk app and Plasma widget update directly.
- `commonui-installer install <app>` — installs/updates one app and its binary
  dependencies via `scripts/app_release.py`.
- `commonui-installer reinstall-all` — reinstalls all apps with a verified
  release for the selected CPU target, then sets up Plasma widgets.
- `commonui-installer status` — prints daemon status or local installed state.
- `commonui-installer refresh` — asks the running daemon to poll GitHub now.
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
- `commonui-installer self-update [--check-only] [--force] [--no-restart]` —
  checks GitHub for a newer `commonui-installer-vX.Y.Z` release, verifies its
  SHA-256 digest and `--version`, atomically swaps the binary, and re-execs.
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
files changed (skipping docs/tests-only commits), and publishes the binary with
its GitHub SHA-256 digest.

The running daemon periodically polls GitHub Releases, verifies the published
`sha256:...` digest, executes `<staged> --version` to verify the candidate,
atomically swaps its binary via `rename(2)`, drops its lock/socket, and calls
`exec()` in place so its PID stays intact under systemd.

## Tests

```sh
cd installer-rs
cargo test
```
