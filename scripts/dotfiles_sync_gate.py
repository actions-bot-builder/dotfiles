#!/usr/bin/env python3
"""Startup readiness gate for the shared dotfiles-sync checkout.

Every data-consuming app launch calls this helper before entering normal
operation.  It serializes concurrent launches with a host-local coordination
lock, reuses a readiness result from the same boot/session/repository, and
otherwise runs the canonical dotfiles-sync update protocol under the shared
``.git/dotfiles-sync.lock`` writer lock.  Successful completion is recorded
only after the repository has no active Git operation, conflict, or
unpushed/unpulled state.
"""

from __future__ import annotations

import argparse
import contextlib
import errno
import fcntl
import json
import os
import re
import shlex
import signal
import socket
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any, Iterator


SCHEMA_VERSION = 1
STATE_DIRECTORY = "commonui-apps-launcher"
MARKER_FILENAME = "dotfiles-sync-ready.json"
COORDINATION_LOCK_FILENAME = "dotfiles-sync-coordination.lock"
LOG_FILENAME = "dotfiles-sync-gate.log"
REBASE_LOG_FILENAME = "dotfiles-sync-rebase.log"
REPO_LOCK_FILENAME = "dotfiles-sync.lock"
REBASE_MARKER_FILENAME = "dotfiles-sync.rebase"
WATCHLIST_LOG_DIRECTORY = Path(".config/mymedia")
WATCHLIST_LOGS_DIRECTORY = WATCHLIST_LOG_DIRECTORY / "events"
WATCHLIST_LOCK_FILENAME = ".watchlist.lock"

DEFAULT_TIMEOUT = 120.0
DEFAULT_NETWORK_TIMEOUT = 60.0
EXIT_CONFLICT_ERROR = 65
EXIT_AUTH_ERROR = 77
EXIT_CONFIG_ERROR = 78
STALE_INDEX_LOCK_AGE = 60.0
MAX_PUSH_ATTEMPTS = 3
GIT_SSH_COMMAND = (
    "ssh -o ControlPath=none -o BatchMode=yes -o ConnectTimeout=10 "
    "-o ServerAliveInterval=10 -o ServerAliveCountMax=3"
)
GIT_SSH_ENV = "GIT_SSH_COMMAND=" + GIT_SSH_COMMAND
REVISION_RE = re.compile(r"^[0-9a-f]{40}$")
KNOWN_MARKER_KEYS = frozenset(
    {
        "schema_version",
        "repo",
        "boot_id",
        "session_id",
        "app",
        "attempt_started_ns",
        "completed_ns",
        "result",
        "revision",
        "branch",
        "error",
        "retry_command",
    }
)


class GateError(Exception):
    """A recoverable synchronization or readiness failure."""


def _exit_code_for_error(error: BaseException) -> int:
    """Classify permanent failures so systemd does not restart-loop them."""
    message = (str(error) or error.__class__.__name__).lower()
    if any(token in message for token in (
        "authentication failed",
        "permission denied",
        "could not read from remote repository",
        "could not read username",
        "publickey",
        "authorization failed",
        "host key verification failed",
        "access denied",
        "http 401",
        "http 403",
    )):
        return EXIT_AUTH_ERROR
    if any(token in message for token in (
        "rebase in progress",
        "unresolved merge conflicts",
        "unresolved conflicts",
        "merge in progress",
        "cherry-pick in progress",
        "revert in progress",
        "detached head",
        "bisect in progress",
        "conflict",
        "refusing to sync",
    )):
        return EXIT_CONFLICT_ERROR
    if any(token in message for token in (
        "dotfiles_sync_repo",
        "xdg_state_home must be",
        "must be an absolute path",
        "contains an invalid character",
        "does not exist",
        "is not a directory",
        "is not a git worktree",
        "could not locate the git directory",
        "empty command",
    )):
        return EXIT_CONFIG_ERROR
    return 1


class GateInterrupted(GateError):
    """The gate was interrupted by a termination signal."""

    def __init__(self, signum: int) -> None:
        super().__init__(f"interrupted by signal {signum}")
        self.signum = signum


class GitResult:
    __slots__ = ("returncode", "stdout", "stderr")

    def __init__(self, returncode: int, stdout: str, stderr: str) -> None:
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr


def _state_directory(environ: dict[str, str]) -> Path:
    raw = environ.get("XDG_STATE_HOME", "").strip()
    if raw:
        path = Path(raw).expanduser()
        if not path.is_absolute():
            raise GateError("XDG_STATE_HOME must be an absolute path")
        return path / STATE_DIRECTORY
    return Path.home() / ".local" / "state" / STATE_DIRECTORY


def _boot_id(environ: dict[str, str]) -> str:
    try:
        value = Path("/proc/sys/kernel/random/boot_id").read_text(encoding="ascii").strip()
        if value:
            return value
    except OSError:
        pass
    return environ.get("DOTFILES_SYNC_BOOT_ID", "").strip() or "unknown"


def _session_id(environ: dict[str, str]) -> str:
    return environ.get("XDG_SESSION_ID", "").strip()


def _data_revision(document: dict[str, Any]) -> int:
    if "schema_version" not in document:
        return 0
    value = document["schema_version"]
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        return sys.maxsize
    return value


def _append_log(path: Path, line: str) -> None:
    try:
        path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        flags = os.O_CREAT | os.O_WRONLY | os.O_APPEND | getattr(os, "O_NOFOLLOW", 0)
        descriptor = os.open(path, flags, 0o600)
        try:
            os.write(descriptor, (line + "\n").encode("utf-8", errors="replace"))
            os.fsync(descriptor)
        finally:
            os.close(descriptor)
    except OSError:
        pass


def _utc_timestamp() -> str:
    return time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())


def _retry_command(app: str, repo: Path | str | None, script: Path | None = None) -> str:
    executable = "dotfiles-sync-gate"
    if script is not None and script.is_file():
        executable = str(script)
    parts = [executable]
    if app:
        parts.extend(["--app", app])
    if repo and str(repo).strip():
        parts.extend(["--repo", str(repo)])
    return " ".join(shlex.quote(part) for part in parts)


def _report_failure(
    state_dir: Path,
    *,
    app: str,
    repo: str | Path | None,
    error: str,
    retry: str,
    missing_repo: bool = False,
) -> None:
    repo_display = str(repo) if repo and str(repo).strip() else "(not configured)"
    if missing_repo:
        headline = (
            "dotfiles-sync-gate: DOTFILES_SYNC_REPO is not configured"
            + (f" for {app}" if app else "")
            + "; configure the shared dotfiles-sync checkout in CommonUI Apps Installer"
            " (or pass --repo) and retry."
        )
    else:
        headline = (
            "dotfiles-sync-gate: synchronization failed"
            + (f" for {app}" if app else "")
            + f": {error}"
        )
    print(headline, file=sys.stderr)
    print(f"Repository: {repo_display}", file=sys.stderr)
    print(f"Retry: {retry}", file=sys.stderr)
    _append_log(
        state_dir / LOG_FILENAME,
        f"{_utc_timestamp()} app={app or '-'} repo={repo_display} "
        f"result=failure error={error!r}",
    )


def _log_success(state_dir: Path, *, app: str, repo: Path, revision: str, branch: str) -> None:
    _append_log(
        state_dir / LOG_FILENAME,
        f"{_utc_timestamp()} app={app or '-'} repo={repo} result=success "
        f"branch={branch} revision={revision}",
    )


def _acquire_file_lock(
    path: Path,
    timeout: float,
    *,
    label: str,
    create_parent: bool = False,
) -> int:
    if path.is_symlink():
        raise GateError(f"{label} must not be a symlink: {path}")
    if create_parent:
        try:
            path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        except OSError as error:
            raise GateError(f"cannot create directory for {label} {path}: {error}") from error
    try:
        descriptor = os.open(
            path,
            os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
            0o600,
        )
    except OSError as error:
        raise GateError(f"cannot open {label} {path}: {error}") from error
    deadline = time.monotonic() + max(0.0, timeout)
    try:
        while True:
            try:
                fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
                return descriptor
            except OSError as error:
                if error.errno not in (errno.EWOULDBLOCK, errno.EAGAIN):
                    raise GateError(f"cannot acquire {label} {path}: {error}") from error
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise GateError(f"timed out waiting for {label}: {path}") from error
                time.sleep(min(0.05, remaining))
    except BaseException:
        os.close(descriptor)
        raise


@contextlib.contextmanager
def _file_lock(
    path: Path,
    timeout: float,
    *,
    label: str,
    create_parent: bool = False,
) -> Iterator[None]:
    descriptor = _acquire_file_lock(
        path, timeout, label=label, create_parent=create_parent
    )
    try:
        yield
    finally:
        try:
            fcntl.flock(descriptor, fcntl.LOCK_UN)
        finally:
            os.close(descriptor)


def _read_marker(path: Path) -> tuple[str, dict[str, Any] | None]:
    if path.is_symlink():
        return "invalid", None
    if not path.exists():
        return "missing", None
    if not path.is_file():
        return "invalid", None
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError):
        return "invalid", None
    if not isinstance(document, dict):
        return "invalid", None
    revision = _data_revision(document)
    if revision > SCHEMA_VERSION:
        return "future", document
    if revision != SCHEMA_VERSION:
        return "invalid", None
    return "valid", document


def _write_marker(path: Path, document: dict[str, Any]) -> None:
    if path.is_symlink() or path.is_dir():
        raise GateError(f"readiness marker must be a regular file: {path}")
    status, existing = _read_marker(path)
    if status == "future":
        raise GateError(
            f"readiness marker {path} uses a newer schema_version; refusing to "
            "overwrite or downgrade it. Update the dotfiles-sync gate helper."
        )
    if status == "invalid":
        if os.path.lexists(path):
            quarantine = path.with_name(f"{path.name}.invalid-{time.time_ns()}")
            try:
                os.replace(path, quarantine)
            except OSError as error:
                raise GateError(
                    f"cannot quarantine invalid readiness marker {path}: {error}"
                ) from error
        base: dict[str, Any] = {}
    elif status == "valid" and existing is not None:
        base = dict(existing)
    else:
        base = {}
    for key in KNOWN_MARKER_KEYS:
        base.pop(key, None)
    merged = dict(base)
    merged.update(document)
    merged["schema_version"] = SCHEMA_VERSION
    try:
        path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
        descriptor, temporary_name = tempfile.mkstemp(
            prefix=f".{path.name}.", dir=path.parent
        )
        temporary = Path(temporary_name)
        try:
            payload = (json.dumps(merged, indent=2, sort_keys=True) + "\n").encode("utf-8")
            with os.fdopen(descriptor, "wb") as stream:
                stream.write(payload)
                stream.flush()
                os.fsync(stream.fileno())
            os.chmod(temporary, 0o600)
            os.replace(temporary, path)
            directory_descriptor = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(directory_descriptor)
            finally:
                os.close(directory_descriptor)
        except BaseException:
            temporary.unlink(missing_ok=True)
            raise
    except OSError as error:
        raise GateError(f"cannot write readiness marker {path}: {error}") from error


def _marker_reusable(
    document: dict[str, Any] | None,
    *,
    repo: Path,
    boot_id: str,
    session_id: str,
    request_started_ns: int,
) -> bool:
    if not document:
        return False
    if document.get("result") not in {"success", "failure"}:
        return False
    if document.get("repo") != str(repo):
        return False
    if document.get("boot_id") != boot_id:
        return False
    if document.get("session_id") != session_id:
        return False
    for field in ("attempt_started_ns", "completed_ns"):
        value = document.get(field)
        if isinstance(value, bool) or not isinstance(value, int) or value < 0:
            return False
    if int(document["completed_ns"]) < request_started_ns:
        return False
    if document["result"] == "success":
        revision = document.get("revision")
        branch = document.get("branch")
        if not isinstance(revision, str) or not REVISION_RE.fullmatch(revision):
            return False
        if not isinstance(branch, str) or not branch.strip():
            return False
    else:
        error = document.get("error")
        if not isinstance(error, str) or not error.strip():
            return False
    return True


def _boot_success_marker(
    document: dict[str, Any] | None, *, repo: Path, boot_id: str
) -> bool:
    if not document or document.get("result") != "success":
        return False
    if document.get("repo") != str(repo):
        return False
    if document.get("boot_id") != boot_id:
        return False
    revision = document.get("revision")
    branch = document.get("branch")
    if not isinstance(revision, str) or not REVISION_RE.fullmatch(revision):
        return False
    if not isinstance(branch, str) or not branch.strip():
        return False
    for field in ("attempt_started_ns", "completed_ns"):
        value = document.get(field)
        if isinstance(value, bool) or not isinstance(value, int) or value < 0:
            return False
    return int(document["completed_ns"]) >= int(document["attempt_started_ns"])


def _terminate_process(process: subprocess.Popen[str]) -> None:
    if process.poll() is not None:
        return
    try:
        os.killpg(process.pid, signal.SIGTERM)
    except (ProcessLookupError, PermissionError):
        try:
            process.terminate()
        except OSError:
            pass
    try:
        process.communicate(timeout=3)
        return
    except subprocess.TimeoutExpired:
        pass
    except BaseException:
        pass
    try:
        os.killpg(process.pid, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        try:
            process.kill()
        except OSError:
            pass
    try:
        process.communicate(timeout=3)
    except BaseException:
        pass


def _git_environment(environ: dict[str, str], *, read_only: bool = False) -> dict[str, str]:
    environment = dict(environ)
    environment["GIT_TERMINAL_PROMPT"] = "0"
    environment["GIT_SSH_COMMAND"] = GIT_SSH_COMMAND
    if read_only:
        environment["GIT_OPTIONAL_LOCKS"] = "0"
    return environment


def _run_git(
    repo: Path,
    arguments: list[str],
    *,
    deadline: float,
    environ: dict[str, str],
    timeout: float | None = None,
    read_only: bool = False,
    description: str | None = None,
) -> GitResult:
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise GateError("dotfiles-sync gate timed out before running git")
    limit = remaining if timeout is None else min(timeout, remaining)
    if limit <= 0:
        raise GateError("dotfiles-sync gate timed out before running git")
    command = ["git", "-C", str(repo), *arguments]
    try:
        process = subprocess.Popen(
            command,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
            env=_git_environment(environ, read_only=read_only),
            start_new_session=True,
        )
    except OSError as error:
        raise GateError(f"cannot start git: {error}") from error
    try:
        stdout, stderr = process.communicate(timeout=limit)
    except subprocess.TimeoutExpired as error:
        _terminate_process(process)
        label = description or f"git {arguments[0] if arguments else ''}".strip()
        raise GateError(
            f"{label} timed out after {limit:.1f}s (check network/authentication)"
        ) from error
    except BaseException:
        _terminate_process(process)
        raise
    return GitResult(process.returncode, stdout or "", stderr or "")


def _git_summary(result: GitResult) -> str:
    combined = "\n".join(
        part.strip() for part in (result.stderr, result.stdout) if part.strip()
    )
    lines = [line.strip() for line in combined.splitlines() if line.strip()]
    keywords = (
        "authentication failed",
        "could not read username",
        "permission denied",
        "could not resolve host",
        "connection timed out",
        "operation timed out",
        "network is unreachable",
        "no route to host",
        "repository not found",
        "[rejected]",
        "non-fast-forward",
        "fetch first",
        "conflict",
        "fatal:",
        "error:",
    )
    for keyword in keywords:
        for line in lines:
            if keyword in line.lower():
                return line[:500]
    if lines:
        return lines[0][:500]
    return f"git exited with status {result.returncode}"


def _run_git_or_fail(
    repo: Path,
    arguments: list[str],
    *,
    deadline: float,
    environ: dict[str, str],
    description: str,
    timeout: float | None = None,
    read_only: bool = False,
) -> GitResult:
    result = _run_git(
        repo,
        arguments,
        deadline=deadline,
        environ=environ,
        timeout=timeout,
        read_only=read_only,
        description=description,
    )
    if result.returncode != 0:
        raise GateError(f"{description} failed: {_git_summary(result)}")
    return result


def _resolve_repo(raw_repo: str | None, environ: dict[str, str]) -> Path | None:
    raw = raw_repo if raw_repo is not None else environ.get("DOTFILES_SYNC_REPO", "")
    value = raw.strip() if isinstance(raw, str) else ""
    if not value:
        return None
    if any(character in value for character in ("\n", "\r", "\0")):
        raise GateError("DOTFILES_SYNC_REPO contains an invalid character")
    path = Path(value).expanduser()
    if not path.is_absolute():
        raise GateError("DOTFILES_SYNC_REPO must be an absolute path")
    return path.resolve(strict=False)


def _repository_git_dir(
    repo: Path, *, deadline: float, environ: dict[str, str]
) -> Path:
    if not repo.exists():
        raise GateError(f"dotfiles-sync repository does not exist: {repo}")
    if not repo.is_dir():
        raise GateError(f"dotfiles-sync repository is not a directory: {repo}")
    worktree = _run_git(
        repo,
        ["rev-parse", "--is-inside-work-tree"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git rev-parse --is-inside-work-tree",
    )
    if worktree.returncode != 0 or worktree.stdout.strip() != "true":
        raise GateError(f"dotfiles-sync repository is not a Git worktree: {repo}")
    git_dir_result = _run_git_or_fail(
        repo,
        ["rev-parse", "--absolute-git-dir"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git rev-parse --absolute-git-dir",
    )
    git_dir = Path(git_dir_result.stdout.strip())
    if not git_dir.is_absolute() or not git_dir.is_dir():
        raise GateError(f"could not locate the Git directory for {repo}")
    return git_dir


def _has_active_git_process(repo: Path) -> bool:
    """Return true when any live git process is working in this repository."""
    proc_root = Path("/proc")
    if not proc_root.is_dir():
        return True
    repository = str(repo.resolve(strict=False))
    own_pid = os.getpid()
    try:
        entries = os.listdir(proc_root)
    except OSError:
        return True
    for entry in entries:
        if not entry.isdigit() or int(entry) == own_pid:
            continue
        try:
            comm = (proc_root / entry / "comm").read_text(encoding="ascii").strip()
        except OSError as error:
            if error.errno in (errno.ENOENT, errno.ESRCH):
                continue
            return True
        if comm != "git":
            continue
        try:
            cwd = os.readlink(proc_root / entry / "cwd")
        except OSError as error:
            if error.errno in (errno.ENOENT, errno.ESRCH):
                continue
            return True
        if cwd == repository or cwd.startswith(repository + os.sep):
            return True
    return False


def _clear_stale_index_lock(
    repo: Path, git_dir: Path
) -> None:
    lock = git_dir / "index.lock"
    if not os.path.lexists(lock):
        return
    if lock.is_symlink() or not lock.is_file():
        raise GateError(f"git index lock is not a regular file: {lock}")
    try:
        age = time.time() - lock.stat().st_mtime
    except OSError as error:
        raise GateError(f"cannot inspect git index lock {lock}: {error}") from error
    if age < STALE_INDEX_LOCK_AGE or _has_active_git_process(repo):
        raise GateError("git index locked (another git process running)")
    try:
        lock.unlink()
    except OSError as error:
        raise GateError(f"cannot remove stale git index lock {lock}: {error}") from error


def _has_unmerged_paths(
    repo: Path, *, deadline: float, environ: dict[str, str]
) -> bool:
    result = _run_git_or_fail(
        repo,
        ["diff", "--name-only", "--diff-filter=U"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git diff --diff-filter=U",
    )
    return bool(result.stdout.strip())


def _recover_interrupted_rebase(
    repo: Path,
    git_dir: Path,
    *,
    deadline: float,
    environ: dict[str, str],
) -> None:
    marker = git_dir / REBASE_MARKER_FILENAME
    rebase_directories = [
        name
        for name in ("rebase-merge", "rebase-apply")
        if (git_dir / name).is_dir()
    ]
    if not rebase_directories:
        try:
            marker.unlink(missing_ok=True)
        except OSError:
            pass
        return
    if marker.is_symlink() or not marker.exists():
        raise GateError(
            "rebase in progress (not started by dotfiles-sync gate); "
            "finish or abort it manually"
        )
    abort = _run_git(
        repo,
        ["rebase", "--abort"],
        deadline=deadline,
        environ=environ,
        description="git rebase --abort",
    )
    if abort.returncode == 0:
        try:
            marker.unlink(missing_ok=True)
        except OSError:
            pass
        return
    if _has_unmerged_paths(repo, deadline=deadline, environ=environ):
        raise GateError(
            "rebase in progress with unresolved conflicts; resolve them manually"
        )
    raise GateError(
        "rebase in progress and could not be aborted: " + _git_summary(abort)
    )


def _check_repository_operation(
    repo: Path,
    git_dir: Path,
    *,
    deadline: float,
    environ: dict[str, str],
) -> tuple[str, str]:
    if (git_dir / "rebase-merge").is_dir() or (git_dir / "rebase-apply").is_dir():
        raise GateError("rebase in progress")
    for filename, message in (
        ("MERGE_HEAD", "merge in progress"),
        ("CHERRY_PICK_HEAD", "cherry-pick in progress"),
        ("REVERT_HEAD", "revert in progress"),
    ):
        if os.path.lexists(git_dir / filename):
            raise GateError(message)
    if _has_unmerged_paths(repo, deadline=deadline, environ=environ):
        raise GateError("unresolved merge conflicts remain in the working tree")

    head = _run_git(
        repo,
        ["symbolic-ref", "-q", "HEAD"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git symbolic-ref -q HEAD",
    )
    if head.returncode == 1 or (head.returncode == 0 and not head.stdout.strip()):
        raise GateError("detached HEAD: refusing to sync until a branch is checked out")
    if head.returncode != 0:
        raise GateError(f"git symbolic-ref failed: {_git_summary(head)}")

    bisect = _run_git(
        repo,
        ["bisect", "log"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git bisect log",
    )
    if bisect.returncode == 0 and bisect.stdout.strip():
        raise GateError("bisect in progress")

    upstream = _run_git(
        repo,
        ["rev-parse", "--abbrev-ref", "--symbolic-full-name", "@{u}"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git rev-parse @{u}",
    )
    if upstream.returncode != 0 or not upstream.stdout.strip():
        raise GateError(
            f"no upstream tracking branch is configured for {repo}: "
            + _git_summary(upstream)
        )
    return str(repo), upstream.stdout.strip()


def _locally_usable_state(
    repo: Path,
    git_dir: Path,
    *,
    deadline: float,
    environ: dict[str, str],
) -> tuple[str, str]:
    _clear_stale_index_lock(repo, git_dir)
    _check_repository_operation(repo, git_dir, deadline=deadline, environ=environ)
    revision_result = _run_git_or_fail(
        repo,
        ["rev-parse", "--verify", "HEAD"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git rev-parse HEAD",
    )
    revision = revision_result.stdout.strip().lower()
    if not REVISION_RE.fullmatch(revision):
        raise GateError(f"repository HEAD is not a known commit: {revision_result.stdout.strip()!r}")
    branch_result = _run_git_or_fail(
        repo,
        ["symbolic-ref", "--short", "HEAD"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git symbolic-ref --short HEAD",
    )
    branch = branch_result.stdout.strip()
    if not branch:
        raise GateError("detached HEAD: refusing to mark the repository ready")
    return revision, branch


def _verify_ready_state(
    repo: Path,
    git_dir: Path,
    *,
    deadline: float,
    environ: dict[str, str],
    expected_revision: str | None = None,
) -> tuple[str, str]:
    revision, branch = _locally_usable_state(
        repo, git_dir, deadline=deadline, environ=environ
    )
    if expected_revision is not None and revision != expected_revision.lower():
        raise GateError(
            f"readiness marker revision {expected_revision} does not match HEAD {revision}"
        )
    status = _run_git_or_fail(
        repo,
        ["status", "--porcelain=v2", "--branch", "--ahead-behind"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git status",
    )
    ahead_behind: tuple[int, int] | None = None
    for line in status.stdout.splitlines():
        if line.startswith("# branch.ab "):
            fields = line.split()
            if len(fields) >= 4 and fields[2].startswith("+") and fields[3].startswith("-"):
                try:
                    ahead_behind = (int(fields[2][1:]), int(fields[3][1:]))
                except ValueError as error:
                    raise GateError(f"could not parse git branch status: {line}") from error
            break
        if line.startswith("# branch.head ") and line.split()[-1] == "(detached)":
            raise GateError("detached HEAD: refusing to mark the repository ready")
    if ahead_behind is None:
        raise GateError("could not determine whether the branch matches its upstream")
    ahead, behind = ahead_behind
    if ahead or behind:
        raise GateError(
            f"repository is not synchronized with upstream (ahead {ahead}, behind {behind})"
        )
    return revision, branch


def _write_rebase_log(state_dir: Path, content: str) -> None:
    try:
        state_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
        path = state_dir / REBASE_LOG_FILENAME
        flags = os.O_CREAT | os.O_WRONLY | os.O_TRUNC | getattr(os, "O_NOFOLLOW", 0)
        descriptor = os.open(path, flags, 0o600)
        try:
            os.write(descriptor, content.encode("utf-8", errors="replace"))
            os.fsync(descriptor)
        finally:
            os.close(descriptor)
    except OSError:
        pass


def _lock_watchlist_files(
    repo: Path, *, deadline: float
) -> contextlib.AbstractContextManager[None]:
    base = repo / WATCHLIST_LOG_DIRECTORY
    events = repo / WATCHLIST_LOGS_DIRECTORY
    if not base.is_dir():
        return contextlib.nullcontext()

    @contextlib.contextmanager
    def _hold() -> Iterator[None]:
        with contextlib.ExitStack() as stack:
            for directory in (base, events):
                if not directory.is_dir():
                    continue
                lock_path = directory / WATCHLIST_LOCK_FILENAME
                remaining = max(0.0, deadline - time.monotonic())
                stack.enter_context(
                    _file_lock(
                        lock_path,
                        remaining,
                        label="watchlist storage lock",
                    )
                )
            yield

    return _hold()


def _staged_conflict_markers(
    repo: Path, *, deadline: float, environ: dict[str, str]
) -> list[str]:
    result = _run_git_or_fail(
        repo,
        ["diff", "--cached", "--name-only", "-z", "--diff-filter=AM"],
        deadline=deadline,
        environ=environ,
        description="git diff --cached",
    )
    markers: list[str] = []
    for relative in result.stdout.split("\0"):
        if not relative:
            continue
        path = repo / relative
        try:
            data = path.read_bytes()
        except OSError:
            continue
        if b"\0" in data:
            continue
        text = data.decode("utf-8", errors="replace")
        if any(
            line.startswith("<<<<<<< ") or line.startswith(">>>>>>> ")
            for line in text.splitlines()
        ):
            markers.append(relative)
    return markers


def _write_rebase_marker(git_dir: Path) -> None:
    marker = git_dir / REBASE_MARKER_FILENAME
    if marker.is_symlink() or marker.is_dir():
        raise GateError(f"rebase marker must be a regular file: {marker}")
    try:
        descriptor = os.open(
            marker,
            os.O_CREAT | os.O_WRONLY | os.O_TRUNC | getattr(os, "O_NOFOLLOW", 0),
            0o600,
        )
        try:
            os.fsync(descriptor)
        finally:
            os.close(descriptor)
    except OSError as error:
        raise GateError(f"could not record the rebase in progress: {error}") from error


def _clear_rebase_marker(git_dir: Path) -> None:
    try:
        (git_dir / REBASE_MARKER_FILENAME).unlink(missing_ok=True)
    except OSError:
        pass


def _commit_and_rebase(
    repo: Path,
    git_dir: Path,
    *,
    deadline: float,
    environ: dict[str, str],
    network_timeout: float,
    state_dir: Path,
) -> None:
    fetch_timeout = max(0.0, min(network_timeout, deadline - time.monotonic()))
    if fetch_timeout <= 0:
        raise GateError("dotfiles-sync gate timed out before git fetch")
    fetch = _run_git(
        repo,
        ["fetch"],
        deadline=deadline,
        environ=environ,
        timeout=fetch_timeout,
        description="git fetch",
    )
    if fetch.returncode != 0:
        raise GateError(
            "git fetch failed (check network/authentication): " + _git_summary(fetch)
        )

    with _lock_watchlist_files(repo, deadline=deadline):
        _run_git_or_fail(
            repo,
            ["add", "-A"],
            deadline=deadline,
            environ=environ,
            description="git add",
        )
        markers = _staged_conflict_markers(repo, deadline=deadline, environ=environ)
        if markers:
            raise GateError(
                "merge conflict: conflict markers in " + ", ".join(markers)
            )
        status = _run_git_or_fail(
            repo,
            ["status", "--porcelain=v2"],
            deadline=deadline,
            environ=environ,
            read_only=True,
            description="git status",
        )
        if status.stdout.strip():
            hostname = socket.gethostname() or "unknown"
            _run_git_or_fail(
                repo,
                ["commit", "-m", f"Auto-sync from {hostname}"],
                deadline=deadline,
                environ=environ,
                description="git commit",
            )

        _write_rebase_marker(git_dir)
        rebase = _run_git(
            repo,
            ["rebase", "@{u}"],
            deadline=deadline,
            environ=environ,
            description="git rebase @{u}",
        )
        log_content = rebase.stdout
        if rebase.stderr:
            log_content += ("\n" if log_content and not log_content.endswith("\n") else "") + rebase.stderr
        if rebase.returncode != 0:
            log_content += "\nError: git rebase failed"
        if rebase.returncode != 0 or log_content.strip():
            _write_rebase_log(state_dir, log_content)
        if rebase.returncode == 0:
            _clear_rebase_marker(git_dir)
            return

        lower = log_content.lower()
        conflict = "conflict" in lower or _has_unmerged_paths(
            repo, deadline=deadline, environ=environ
        )
        abort_deadline = min(deadline, time.monotonic() + 15.0)
        abort = _run_git(
            repo,
            ["rebase", "--abort"],
            deadline=max(abort_deadline, time.monotonic() + 0.1),
            environ=environ,
            description="git rebase --abort",
        )
        if abort.returncode == 0:
            _clear_rebase_marker(git_dir)
            if conflict:
                raise GateError(
                    "merge conflict while rebasing onto upstream; rebase aborted and "
                    "local changes preserved: "
                    + _git_summary(rebase)
                )
            raise GateError(
                "git rebase failed; rebase aborted and local changes preserved: "
                + _git_summary(rebase)
            )
        if conflict:
            raise GateError(
                "merge conflict while rebasing onto upstream; automatic abort failed, "
                "retry the gate or resolve the rebase manually: "
                + _git_summary(rebase)
            )
        raise GateError(
            "git rebase failed and could not be aborted; retry the gate or resolve "
            "manually: "
            + _git_summary(rebase)
        )


def _push_result_is_rejected(result: GitResult) -> bool:
    output = (result.stdout + "\n" + result.stderr).lower()
    return (
        "[rejected]" in output
        or "non-fast-forward" in output
        or "fetch first" in output
        or "failed to push some refs" in output
    )


def _push_ahead_commits(
    repo: Path,
    *,
    deadline: float,
    environ: dict[str, str],
    network_timeout: float,
) -> GitResult | None:
    pending = _run_git_or_fail(
        repo,
        ["log", "@{u}..HEAD", "--oneline"],
        deadline=deadline,
        environ=environ,
        read_only=True,
        description="git log @{u}..HEAD",
    )
    if not pending.stdout.strip():
        return None
    push_timeout = max(0.0, min(network_timeout, deadline - time.monotonic()))
    if push_timeout <= 0:
        raise GateError("dotfiles-sync gate timed out before git push")
    return _run_git(
        repo,
        ["push"],
        deadline=deadline,
        environ=environ,
        timeout=push_timeout,
        description="git push",
    )


def _sync_repository(
    repo: Path,
    git_dir: Path,
    *,
    deadline: float,
    environ: dict[str, str],
    network_timeout: float,
    state_dir: Path,
) -> None:
    _clear_stale_index_lock(repo, git_dir)
    _recover_interrupted_rebase(repo, git_dir, deadline=deadline, environ=environ)
    _check_repository_operation(repo, git_dir, deadline=deadline, environ=environ)

    for attempt in range(1, MAX_PUSH_ATTEMPTS + 1):
        _commit_and_rebase(
            repo,
            git_dir,
            deadline=deadline,
            environ=environ,
            network_timeout=network_timeout,
            state_dir=state_dir,
        )
        push = _push_ahead_commits(
            repo,
            deadline=deadline,
            environ=environ,
            network_timeout=network_timeout,
        )
        if push is None or push.returncode == 0:
            return
        if not _push_result_is_rejected(push) or attempt == MAX_PUSH_ATTEMPTS:
            raise GateError("git push failed: " + _git_summary(push))
        _write_rebase_log(
            state_dir,
            f"push rejected on attempt {attempt}; refetching and retrying\n"
            + push.stdout
            + push.stderr,
        )
    raise GateError("git push failed after retries")


def _marker_document(
    *,
    app: str,
    repo: Path,
    boot_id: str,
    session_id: str,
    attempt_started_ns: int,
    result: str,
    revision: str | None,
    branch: str | None,
    error: str | None,
    retry: str,
) -> dict[str, Any]:
    return {
        "repo": str(repo),
        "boot_id": boot_id,
        "session_id": session_id,
        "app": app,
        "attempt_started_ns": attempt_started_ns,
        "completed_ns": time.time_ns() if result != "running" else None,
        "result": result,
        "revision": revision,
        "branch": branch,
        "error": error,
        "retry_command": retry,
    }


def _record_failure_marker(
    marker_path: Path,
    *,
    original_error: str,
    app: str,
    repo: Path,
    boot_id: str,
    session_id: str,
    attempt_started_ns: int,
    revision: str | None,
    branch: str | None,
    retry: str,
) -> str:
    try:
        _write_marker(
            marker_path,
            _marker_document(
                app=app,
                repo=repo,
                boot_id=boot_id,
                session_id=session_id,
                attempt_started_ns=attempt_started_ns,
                result="failure",
                revision=revision,
                branch=branch,
                error=original_error,
                retry=retry,
            ),
        )
    except GateError as marker_error:
        return f"{original_error} (readiness marker not updated: {marker_error})"
    return original_error


def run_gate(
    *,
    app: str = "",
    repo_argument: str | None = None,
    timeout: float = DEFAULT_TIMEOUT,
    network_timeout: float = DEFAULT_NETWORK_TIMEOUT,
    environ: dict[str, str] | None = None,
    script_path: Path | None = None,
) -> int:
    """Run one readiness check; return zero only after a verified sync."""
    if timeout <= 0 or network_timeout <= 0:
        _report_failure(
            Path.cwd(),
            app=app,
            repo=repo_argument,
            error="timeout values must be positive",
            retry=_retry_command(app, repo_argument, script_path),
        )
        return 2
    environment = os.environ if environ is None else environ
    try:
        state_dir = _state_directory(environment)
    except GateError as error:
        print(f"dotfiles-sync-gate: {error}", file=sys.stderr)
        return 1
    request_started_ns = time.time_ns()
    boot_id = _boot_id(environment)
    session_id = _session_id(environment)
    retry = _retry_command(app, repo_argument or environment.get("DOTFILES_SYNC_REPO", ""), script_path)

    try:
        repo = _resolve_repo(repo_argument, environment)
    except GateError as error:
        _report_failure(
            state_dir, app=app, repo=repo_argument, error=str(error), retry=retry
        )
        return 1
    if repo is None:
        retry = _retry_command(app, None, script_path)
        _report_failure(
            state_dir,
            app=app,
            repo=None,
            error="DOTFILES_SYNC_REPO is not configured",
            retry=retry,
            missing_repo=True,
        )
        return 1
    retry = _retry_command(app, repo, script_path)
    marker_path = state_dir / MARKER_FILENAME
    coordination_path = state_dir / COORDINATION_LOCK_FILENAME
    deadline = time.monotonic() + timeout
    attempt_started_ns = time.time_ns()
    revision: str | None = None
    branch: str | None = None
    preserve_boot_success = False

    try:
        with _file_lock(
            coordination_path,
            max(0.0, deadline - time.monotonic()),
            label="dotfiles-sync coordination lock",
            create_parent=True,
        ):
            marker_status, marker_document = _read_marker(marker_path)
            if marker_status == "future":
                error = (
                    f"readiness marker {marker_path} uses a newer schema_version; "
                    "refusing to overwrite or downgrade it. Update the dotfiles-sync gate helper."
                )
                _report_failure(
                    state_dir, app=app, repo=repo, error=error, retry=retry
                )
                return 1

            preserve_boot_success = _boot_success_marker(
                marker_document, repo=repo, boot_id=boot_id
            )
            if preserve_boot_success:
                try:
                    git_dir = _repository_git_dir(
                        repo, deadline=deadline, environ=environment
                    )
                    with _file_lock(
                        git_dir / REPO_LOCK_FILENAME,
                        max(0.0, deadline - time.monotonic()),
                        label="dotfiles-sync repository lock",
                    ):
                        revision, branch = _locally_usable_state(
                            repo,
                            git_dir,
                            deadline=deadline,
                            environ=environment,
                        )
                except GateError:
                    pass
                else:
                    _log_success(
                        state_dir,
                        app=app,
                        repo=repo,
                        revision=revision,
                        branch=branch,
                    )
                    return 0

            if _marker_reusable(
                marker_document,
                repo=repo,
                boot_id=boot_id,
                session_id=session_id,
                request_started_ns=request_started_ns,
            ):
                assert marker_document is not None
                if marker_document["result"] == "failure":
                    error = str(marker_document["error"])
                    _report_failure(
                        state_dir, app=app, repo=repo, error=error, retry=retry
                    )
                    return 1
                try:
                    git_dir = _repository_git_dir(
                        repo, deadline=deadline, environ=environment
                    )
                    with _file_lock(
                        git_dir / REPO_LOCK_FILENAME,
                        max(0.0, deadline - time.monotonic()),
                        label="dotfiles-sync repository lock",
                    ):
                        try:
                            revision, branch = _verify_ready_state(
                                repo,
                                git_dir,
                                deadline=deadline,
                                environ=environment,
                                expected_revision=str(marker_document["revision"]),
                            )
                        except GateError:
                            pass
                        else:
                            _log_success(
                                state_dir,
                                app=app,
                                repo=repo,
                                revision=revision,
                                branch=branch,
                            )
                            return 0
                except GateError as error:
                    if not preserve_boot_success:
                        error_text = _record_failure_marker(
                            marker_path,
                            original_error=str(error),
                            app=app,
                            repo=repo,
                            boot_id=boot_id,
                            session_id=session_id,
                            attempt_started_ns=attempt_started_ns,
                            revision=None,
                            branch=None,
                            retry=retry,
                        )
                        _report_failure(
                            state_dir,
                            app=app,
                            repo=repo,
                            error=error_text,
                            retry=retry,
                        )
                        return 1

            attempt_started_ns = time.time_ns()
            try:
                git_dir = _repository_git_dir(
                    repo, deadline=deadline, environ=environment
                )
                if not preserve_boot_success:
                    _write_marker(
                        marker_path,
                        _marker_document(
                            app=app,
                            repo=repo,
                            boot_id=boot_id,
                            session_id=session_id,
                            attempt_started_ns=attempt_started_ns,
                            result="running",
                            revision=None,
                            branch=None,
                            error=None,
                            retry=retry,
                        ),
                    )
                with _file_lock(
                    git_dir / REPO_LOCK_FILENAME,
                    max(0.0, deadline - time.monotonic()),
                    label="dotfiles-sync repository lock",
                ):
                    _sync_repository(
                        repo,
                        git_dir,
                        deadline=deadline,
                        environ=environment,
                        network_timeout=network_timeout,
                        state_dir=state_dir,
                    )
                    revision, branch = _verify_ready_state(
                        repo, git_dir, deadline=deadline, environ=environment
                    )
                    _write_marker(
                        marker_path,
                        _marker_document(
                            app=app,
                            repo=repo,
                            boot_id=boot_id,
                            session_id=session_id,
                            attempt_started_ns=attempt_started_ns,
                            result="success",
                            revision=revision,
                            branch=branch,
                            error=None,
                            retry=retry,
                        ),
                    )
                    _log_success(
                        state_dir,
                        app=app,
                        repo=repo,
                        revision=revision,
                        branch=branch,
                    )
                    return 0
            except GateInterrupted:
                raise
            except BaseException as error:
                message = str(error) or error.__class__.__name__
                fallback_state: tuple[str, str] | None = None
                if preserve_boot_success:
                    fallback_deadline = time.monotonic() + min(5.0, max(1.0, timeout))
                    try:
                        fallback_git_dir = _repository_git_dir(
                            repo, deadline=fallback_deadline, environ=environment
                        )
                        with _file_lock(
                            fallback_git_dir / REPO_LOCK_FILENAME,
                            max(0.0, fallback_deadline - time.monotonic()),
                            label="dotfiles-sync repository lock",
                        ):
                            fallback_state = _locally_usable_state(
                                repo,
                                fallback_git_dir,
                                deadline=fallback_deadline,
                                environ=environment,
                            )
                    except GateError:
                        fallback_state = None
                if fallback_state is not None:
                    fallback_revision, fallback_branch = fallback_state
                    _append_log(
                        state_dir / LOG_FILENAME,
                        f"{_utc_timestamp()} app={app or '-'} repo={repo} "
                        f"result=success fallback=boot-ready error={message!r}",
                    )
                    _log_success(
                        state_dir,
                        app=app,
                        repo=repo,
                        revision=fallback_revision,
                        branch=fallback_branch,
                    )
                    return 0
                if preserve_boot_success:
                    _report_failure(
                        state_dir, app=app, repo=repo, error=message, retry=retry
                    )
                    return _exit_code_for_error(error)
                message = _record_failure_marker(
                    marker_path,
                    original_error=message,
                    app=app,
                    repo=repo,
                    boot_id=boot_id,
                    session_id=session_id,
                    attempt_started_ns=attempt_started_ns,
                    revision=revision,
                    branch=branch,
                    retry=retry,
                )
                _report_failure(
                    state_dir, app=app, repo=repo, error=message, retry=retry
                )
                return _exit_code_for_error(error)
    except GateInterrupted as interrupted:
        message = str(interrupted)
        try:
            if not preserve_boot_success and not marker_path.is_symlink():
                _record_failure_marker(
                    marker_path,
                    original_error=message,
                    app=app,
                    repo=repo,
                    boot_id=boot_id,
                    session_id=session_id,
                    attempt_started_ns=attempt_started_ns,
                    revision=revision,
                    branch=branch,
                    retry=retry,
                )
        except BaseException:
            pass
        _report_failure(state_dir, app=app, repo=repo, error=message, retry=retry)
        return 128 + interrupted.signum
    except GateError as error:
        _report_failure(
            state_dir, app=app, repo=repo, error=str(error), retry=retry
        )
        return _exit_code_for_error(error)


def _parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Gate app startup on a successful dotfiles-sync update."
    )
    parser.add_argument("--app", default="", help="Application identifier for diagnostics")
    parser.add_argument("--repo", help="Shared dotfiles-sync checkout (defaults to DOTFILES_SYNC_REPO)")
    parser.add_argument(
        "--timeout",
        type=float,
        default=DEFAULT_TIMEOUT,
        help=f"Overall gate timeout in seconds (default: {DEFAULT_TIMEOUT:g})",
    )
    parser.add_argument(
        "--network-timeout",
        type=float,
        default=DEFAULT_NETWORK_TIMEOUT,
        help=f"Bound for fetch/push in seconds (default: {DEFAULT_NETWORK_TIMEOUT:g})",
    )
    parser.add_argument(
        "command",
        nargs=argparse.REMAINDER,
        help="Optional command to exec after a successful sync, preceded by --",
    )
    args = parser.parse_args(argv)
    if args.command and args.command[0] == "--":
        args.command = args.command[1:]
    return args


def main(argv: list[str] | None = None) -> int:
    arguments = _parse_args(sys.argv[1:] if argv is None else argv)
    if arguments.command and not arguments.command[0]:
        print("dotfiles-sync-gate: empty command after --", file=sys.stderr)
        return 2
    previous_handlers: dict[int, Any] = {}
    for signal_number in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
        try:
            previous_handlers[signal_number] = signal.signal(
                signal_number, lambda signum, _frame: (_ for _ in ()).throw(GateInterrupted(signum))
            )
        except (ValueError, OSError):
            pass
    try:
        status = run_gate(
            app=arguments.app,
            repo_argument=arguments.repo,
            timeout=arguments.timeout,
            network_timeout=arguments.network_timeout,
            script_path=Path(__file__).resolve(),
        )
    finally:
        for signal_number, handler in previous_handlers.items():
            try:
                signal.signal(signal_number, handler)
            except (ValueError, OSError):
                pass
    if status != 0:
        return status
    if arguments.command:
        try:
            os.execvpe(arguments.command[0], arguments.command, os.environ.copy())
        except OSError as error:
            print(
                f"dotfiles-sync-gate: could not start {arguments.command[0]}: {error}",
                file=sys.stderr,
            )
            return 127
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
