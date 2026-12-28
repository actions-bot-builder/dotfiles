#!/usr/bin/env python3
"""Check `commonui-installer status` and publish a WatcherData export."""

from __future__ import annotations

import fcntl
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any

EXPORT_NAME = "installer-health.json"
LOCK_NAME = ".installer-health.lock"
FAILURE_STATUS_MARKERS = (
    "failed",
    "still damaged",
    "blocked:",
    "not user-writable",
    "could not restart",
)


def default_runtime_dir() -> Path:
    return Path(f"/tmp/watchers-{os.getuid()}")


def find_installer_executable() -> str | None:
    candidates: list[Path] = []
    which_path = shutil.which("commonui-installer")
    if which_path:
        candidates.append(Path(which_path))
    home = Path.home()
    candidates.append(home / ".local/bin/commonui-installer")
    candidates.append(Path("/usr/bin/commonui-installer"))
    for candidate in candidates:
        try:
            if candidate.is_file() and os.access(candidate, os.X_OK):
                return str(candidate)
        except OSError:
            continue
    return None


def systemd_service_state(unit: str = "commonui-installer.service") -> str:
    systemctl = shutil.which("systemctl")
    if not systemctl:
        return ""
    try:
        proc = subprocess.run(
            [systemctl, "--user", "is-active", unit],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=5,
        )
    except (OSError, subprocess.SubprocessError):
        return ""
    lines = [line.strip().lower() for line in proc.stdout.splitlines() if line.strip()]
    return lines[-1] if lines else ""


def evaluate_status(
    returncode: int,
    stdout: str,
    stderr: str,
    service_state: str = "",
) -> list[str]:
    if returncode != 0:
        detail = (stderr or "").strip() or (stdout or "").strip()
        if service_state == "failed":
            return ["commonui-installer.service failed (daemon is not running)"]
        if detail:
            return [detail]
        return [f"commonui-installer status exited with code {returncode}"]

    try:
        payload = json.loads(stdout)
    except (TypeError, ValueError):
        return ["commonui-installer status returned invalid JSON"]
    if not isinstance(payload, dict):
        return ["commonui-installer status returned an unexpected payload"]

    problems: list[str] = []
    if payload.get("ok") is False:
        err = str(payload.get("error") or "commonui-installer reported an error").strip()
        if err:
            problems.append(err)

    last_error = str(payload.get("last_error") or "").strip()
    if last_error and last_error not in problems:
        problems.append(last_error)

    failed_backoff = payload.get("failed_backoff")
    if isinstance(failed_backoff, list):
        items = [str(item).strip() for item in failed_backoff if str(item).strip()]
        if items:
            problems.append(f"Failed apps (backing off): {', '.join(items)}")

    last_status = str(payload.get("last_status") or "").strip()
    if last_status:
        lower = last_status.lower()
        if any(marker in lower for marker in FAILURE_STATUS_MARKERS):
            if (not last_error or last_error not in last_status) and last_status not in problems:
                problems.append(last_status)

    return problems


def check_installer() -> list[str]:
    exe = find_installer_executable()
    if not exe:
        return ["commonui-installer executable was not found"]
    try:
        proc = subprocess.run(
            [exe, "status"],
            stdin=subprocess.DEVNULL,
            capture_output=True,
            text=True,
            timeout=20,
        )
    except subprocess.TimeoutExpired:
        return ["commonui-installer status timed out"]
    except OSError as exc:
        return [f"Could not run commonui-installer status: {exc}"]

    service_state = systemd_service_state() if proc.returncode != 0 else ""
    return evaluate_status(proc.returncode, proc.stdout, proc.stderr, service_state)


def _ensure_private_dir(runtime_dir: Path) -> None:
    uid = os.getuid()
    try:
        st = os.lstat(runtime_dir)
    except FileNotFoundError:
        os.makedirs(runtime_dir, mode=0o700, exist_ok=True)
        st = os.lstat(runtime_dir)
    if stat.S_ISLNK(st.st_mode) or not stat.S_ISDIR(st.st_mode):
        raise RuntimeError(f"{runtime_dir} is not a real directory")
    if st.st_uid != uid:
        raise RuntimeError(f"{runtime_dir} is owned by uid {st.st_uid}, expected {uid}")
    if (st.st_mode & 0o777) != 0o700:
        os.chmod(runtime_dir, 0o700)


def _read_previous_generation(path: Path) -> int:
    uid = os.getuid()
    try:
        st = os.lstat(path)
    except FileNotFoundError:
        return 0
    if stat.S_ISLNK(st.st_mode) or not stat.S_ISREG(st.st_mode) or st.st_uid != uid:
        raise RuntimeError(f"{path} is not a safe regular file")
    try:
        doc = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return 0
    if isinstance(doc, dict) and isinstance(doc.get("generation"), int):
        return max(0, doc["generation"])
    return 0


def write_watcher_export(
    runtime_dir: Path,
    messages: list[str],
    request_started_at_ms: int,
    now_ms: int | None = None,
) -> dict[str, Any]:
    _ensure_private_dir(runtime_dir)
    lock_path = runtime_dir / LOCK_NAME
    if lock_path.is_symlink():
        raise RuntimeError(f"{lock_path} must not be a symlink")

    lock_fd = os.open(lock_path, os.O_CREAT | os.O_RDWR | os.O_NOFOLLOW, 0o600)
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        dest_path = runtime_dir / EXPORT_NAME
        prev_gen = _read_previous_generation(dest_path)
        timestamp = now_ms if now_ms is not None else int(time.time() * 1000)
        envelope: dict[str, Any] = {
            "schema_version": 1,
            "generation": prev_gen + 1,
            "updated_at_ms": timestamp,
            "last_success_at_ms": timestamp,
            "status": "ok",
            "error": None,
            "data": {
                "request_started_at_ms": request_started_at_ms,
                "checked_at_ms": timestamp,
                "alert": bool(messages),
                "messages": list(messages),
            },
        }
        encoded = json.dumps(envelope, separators=(",", ":")) + "\n"
        tmp_fd, tmp_name = tempfile.mkstemp(
            prefix=".installer-health.",
            suffix=".tmp",
            dir=runtime_dir,
        )
        tmp_path = Path(tmp_name)
        try:
            with os.fdopen(tmp_fd, "w", encoding="utf-8") as handle:
                handle.write(encoded)
                handle.flush()
                os.fsync(handle.fileno())
            os.chmod(tmp_path, 0o600)
            if dest_path.is_symlink():
                raise RuntimeError(f"{dest_path} must not be a symlink")
            os.replace(tmp_path, dest_path)
        except Exception:
            try:
                tmp_path.unlink(missing_ok=True)
            except OSError:
                pass
            raise
        return envelope
    finally:
        try:
            fcntl.flock(lock_fd, fcntl.LOCK_UN)
        finally:
            os.close(lock_fd)


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    now_ms = int(time.time() * 1000)
    try:
        started_at = int(args[0]) if args else now_ms
    except ValueError:
        started_at = now_ms
    messages = check_installer()
    write_watcher_export(default_runtime_dir(), messages, started_at, now_ms=int(time.time() * 1000))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
