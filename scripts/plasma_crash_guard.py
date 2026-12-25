#!/usr/bin/env python3
"""Guard the Plasma session against repeated plasmashell crashes.

The plasmashell user unit calls this helper from ExecStartPre and ExecStopPost:

* ``stopped`` records an abnormal service exit (a plasmoid crash takes down
  plasmashell because applets run in-process).
* ``pre-start`` clears crash records once they age out of the loop window.  If
  three crashes happen within 90 seconds, it moves the applet layout aside to a
  timestamped backup beside the original so plasmashell can start with defaults
  instead of crash-looping and disabling its systemd unit.

Every failure in the guard is reported and swallowed so the guard can never
prevent plasmashell from starting.
"""

from __future__ import annotations

import argparse
import os
import stat
import sys
import time
from pathlib import Path
from typing import Mapping

CRASH_WINDOW_MS = 90_000
CRASH_LIMIT = 3
QUARANTINE_COOLDOWN_MS = 10 * 60_000
APPLETSRC_NAME = "plasma-org.kde.plasma.desktop-appletsrc"


def _home(env: Mapping[str, str]) -> Path:
    value = env.get("HOME")
    return Path(value) if value else Path.home()


def config_home(env: Mapping[str, str] | None = None) -> Path:
    values = os.environ if env is None else env
    value = values.get("XDG_CONFIG_HOME")
    return Path(value) if value else _home(values) / ".config"


def state_home(env: Mapping[str, str] | None = None) -> Path:
    values = os.environ if env is None else env
    value = values.get("XDG_STATE_HOME")
    return Path(value) if value else _home(values) / ".local" / "state"


def guard_state_dir(env: Mapping[str, str] | None = None) -> Path:
    return state_home(env) / "plasma-crash-guard"


def appletsrc_path(config_home_path: Path) -> Path:
    return Path(config_home_path) / APPLETSRC_NAME


def is_crash_outcome(env: Mapping[str, str]) -> bool:
    """Decide whether an ExecStopPost environment describes a crash."""
    result = (env.get("SERVICE_RESULT") or "").strip().lower()
    if result:
        # A clean stop or an explicit systemctl stop/restart reports success.
        return result != "success"
    exit_code = (env.get("EXIT_CODE") or "").strip().lower()
    exit_status = (env.get("EXIT_STATUS") or "").strip()
    if exit_code == "dumped":
        return True
    if exit_code == "killed":
        return False
    if exit_code == "exited":
        return exit_status not in {"", "0"}
    return False


def _ensure_state_dir(directory: Path) -> None:
    if directory.is_symlink():
        raise OSError(f"refusing symlinked guard state directory {directory}")
    directory.mkdir(parents=True, exist_ok=True, mode=0o700)


def _recorded_timestamps(directory: Path, prefix: str) -> list[tuple[int, Path]]:
    entries: list[tuple[int, Path]] = []
    for entry in directory.iterdir():
        if not entry.name.startswith(prefix) or entry.is_symlink():
            continue
        stamp = entry.name[len(prefix) :].split("-", 1)[0]
        if stamp.isdigit():
            entries.append((int(stamp), entry))
    return entries


def _prune_records(directory: Path, prefix: str, now_ms: int, max_age_ms: int) -> list[Path]:
    active: list[Path] = []
    for stamp, entry in _recorded_timestamps(directory, prefix):
        if now_ms - stamp <= max_age_ms:
            active.append(entry)
            continue
        try:
            entry.unlink()
        except OSError:
            pass
    return sorted(active, key=lambda path: path.name)


def record_crash(state_dir: Path, now_ms: int | None = None) -> Path:
    directory = Path(state_dir)
    _ensure_state_dir(directory)
    stamp = int(time.time() * 1000) if now_ms is None else int(now_ms)
    _prune_records(directory, "crash-", stamp, CRASH_WINDOW_MS)
    for index in range(1000):
        path = directory / f"crash-{stamp}-{os.getpid()}-{index}"
        try:
            descriptor = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        except FileExistsError:
            continue
        os.close(descriptor)
        return path
    raise OSError(f"could not allocate a crash record in {directory}")


def _recent_quarantine(directory: Path, now_ms: int) -> bool:
    markers = _recorded_timestamps(directory, "quarantine-")
    return any(now_ms - stamp < QUARANTINE_COOLDOWN_MS for stamp, _entry in markers)


def _sync_directory(directory: Path) -> None:
    descriptor = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(descriptor)
    finally:
        os.close(descriptor)


def _unique_backup(path: Path, timestamp: str) -> Path:
    backup = path.with_name(f"{path.name}.crash-backup-{timestamp}")
    suffix = 1
    while os.path.lexists(backup):
        backup = path.with_name(f"{path.name}.crash-backup-{timestamp}-{suffix}")
        suffix += 1
    return backup


def prepare_start(
    config_home_path: Path, state_dir: Path, now_ms: int | None = None
) -> Path | None:
    """Quarantine the applet layout after a crash loop; return the backup path."""
    stamp = int(time.time() * 1000) if now_ms is None else int(now_ms)
    directory = Path(state_dir)
    if directory.is_symlink():
        print(
            f"plasma-crash-guard: refusing symlinked guard state directory {directory}",
            file=sys.stderr,
            flush=True,
        )
        return None
    if not directory.exists():
        return None
    if not directory.is_dir():
        print(
            f"plasma-crash-guard: guard state path is not a directory: {directory}",
            file=sys.stderr,
            flush=True,
        )
        return None
    crashes = _prune_records(directory, "crash-", stamp, CRASH_WINDOW_MS)
    if len(crashes) < CRASH_LIMIT:
        return None
    if _recent_quarantine(directory, stamp):
        print(
            "plasma-crash-guard: repeated plasmashell crashes during quarantine "
            "cooldown; keeping the current applet layout",
            flush=True,
        )
        return None

    config = appletsrc_path(config_home_path)
    if not os.path.lexists(config):
        _clear_crashes(crashes)
        return None
    if config.is_symlink() or not config.is_file():
        print(
            f"plasma-crash-guard: refusing to move non-regular applet layout {config}",
            flush=True,
        )
        return None

    mode = config.stat().st_mode
    if not stat.S_ISREG(mode):
        return None
    timestamp = time.strftime("%Y%m%d-%H%M%S", time.gmtime(stamp / 1000))
    backup = _unique_backup(config, timestamp)
    try:
        os.replace(config, backup)
        _sync_directory(config.parent)
    except OSError as error:
        print(
            f"plasma-crash-guard: could not move {config} aside: {error}",
            file=sys.stderr,
            flush=True,
        )
        return None

    _clear_crashes(crashes)
    try:
        marker = directory / f"quarantine-{stamp}-{os.getpid()}"
        descriptor = os.open(marker, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
        os.close(descriptor)
    except OSError:
        pass
    print(
        f"plasma-crash-guard: plasmashell crashed {len(crashes)} times within "
        f"{CRASH_WINDOW_MS // 1000}s; moved {config} to {backup}",
        flush=True,
    )
    return backup


def _clear_crashes(crashes: list[Path]) -> None:
    for path in crashes:
        try:
            path.unlink()
        except OSError:
            pass


def run(action: str, env: Mapping[str, str], now_ms: int | None = None) -> None:
    directory = guard_state_dir(env)
    if action == "stopped":
        if is_crash_outcome(env):
            record_crash(directory, now_ms)
        return
    prepare_start(config_home(env), directory, now_ms)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("pre-start", "stopped"))
    args = parser.parse_args(argv)
    try:
        run(args.action, os.environ)
    except Exception as error:  # noqa: BLE001 - the guard must never block Plasma
        print(f"plasma-crash-guard: {error}", file=sys.stderr, flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
