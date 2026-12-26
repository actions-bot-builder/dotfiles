"""Configuration, release status, and desktop entry helpers.

This module intentionally handles only environment-variable presence. Secret
values from a private `.env` file are never returned to the caller.
"""

from __future__ import annotations

import base64
from dataclasses import dataclass
import fcntl
import hashlib
import importlib.util
import json
import os
import platform
import re
import shlex
import shutil
import subprocess
import stat
import sys
import tempfile
import time
import urllib.error
import urllib.request
from string import Formatter
from pathlib import Path, PurePosixPath
from typing import Any, Callable, Iterable, Mapping
from urllib.parse import urlsplit


DEFAULT_REPO = "actions-bot-builder/dotfiles"
PRIVATE_REPO_VARIABLE = "DOTFILES_PRIVATE_REPO"
SYNC_REPO_VARIABLE = "DOTFILES_SYNC_REPO"
ZETTELKASTEN_DIRECTORY_VARIABLE = "ZETTELKASTEN_DIR"
PATH_VARIABLES = (
    PRIVATE_REPO_VARIABLE,
    SYNC_REPO_VARIABLE,
    ZETTELKASTEN_DIRECTORY_VARIABLE,
)
CONFIG_DIRECTORY = "commonui-apps-launcher"
GATE_SCRIPT_FILENAME = "dotfiles_sync_gate.py"
SYNC_DEPENDENT_COMPONENT_IDS = frozenset({"watchlistd"})
CONFIG_FILENAME = "config.json"
INSTALLED_FILENAME = "installed.json"
LOGIN_UPDATE_CHECK_FIELD = "check_updates_after_login"
LOGIN_UPDATE_STATE_FILENAME = "login-update-check.json"
AUTOSTART_FILENAME = "commonui-installer-update-check.desktop"
AUTOSTART_MARKER_KEY = "X-CommonUI-Installer-Autostart"
LOGIN_UPDATE_CHECK_TIMEOUT_SECONDS = 60.0
# Secret Service (KDE Wallet) attributes for the remembered sudo password.
# A hash cannot authorize sudo later, so the password is stored in the
# desktop wallet instead, which keeps it encrypted and salted at rest.
SUDO_SECRET_SCHEMA = ("x-commonui-installer", "sudo")
SUDO_SECRET_LABEL = "CommonUI installer sudo password"
DEVELOPMENT_BUILD_INFO_APPS = ("mytoolbox", "watchlistd")
CONFIG_DATA_REVISION = 2
ENV_NAME_RE = re.compile(r"^[A-Z_][A-Z0-9_]*$")
DESKTOP_ENV_NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
COMPONENT_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_-]*$")
INSTALLABLE_KINDS = frozenset({"binary", "plugin"})
REPO_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")


def detect_cpu_target(
    cpu_targets: Mapping[str, Any],
    *,
    cpu_brand: str | None = None,
    machine: str | None = None,
) -> str:
    """Choose a compatible optimized target or the generic x86-64 fallback."""
    available = list(cpu_targets)
    if not available:
        return ""
    machine = (machine or platform.machine()).lower()
    if machine not in {"x86_64", "amd64"}:
        return ""
    if cpu_brand is None:
        cpu_brand = platform.processor()
        if not re.search(r"intel|amd|ryzen|\bi[3579]-", cpu_brand, re.IGNORECASE):
            try:
                cpuinfo = Path("/proc/cpuinfo").read_text(encoding="utf-8", errors="replace")
            except OSError:
                cpuinfo = ""
            match = re.search(r"(?im)^model name\s*:\s*(.+)$", cpuinfo)
            cpu_brand = match.group(1).strip() if match else ""
    brand = cpu_brand.lower()

    optimized: str | None = None
    if "amd" in brand or "ryzen" in brand:
        if re.search(r"\b5700u\b", brand):
            optimized = "amd5700u"
    elif "intel" in brand or re.search(r"\bi[3579]-", brand):
        if "13th gen" in brand or re.search(r"\bi[3579]-13\d{2,3}[a-z0-9]*\b", brand):
            optimized = "intel13"
        elif "11th gen" in brand or re.search(r"\bi[3579]-11\d{2,3}[a-z0-9]*\b", brand):
            optimized = "intel11"

    # All published app binaries currently target x86-64. An unknown x86-64
    # CPU can safely use the baseline native release; known models use the
    # matching optimized profile when that profile is present.
    if optimized in cpu_targets:
        return optimized
    if "native" in cpu_targets:
        return "native"
    return ""


def xdg_data_home(
    environ: Mapping[str, str] | None = None, home: Path | None = None
) -> Path:
    """Return the XDG data directory, requiring XDG_DATA_HOME to be absolute."""
    environ = os.environ if environ is None else environ
    home = Path.home() if home is None else Path(home)
    configured = environ.get("XDG_DATA_HOME", "").strip()
    if configured:
        path = Path(configured).expanduser()
        if not path.is_absolute():
            raise ValueError("XDG_DATA_HOME must be an absolute path")
        return path
    return home / ".local" / "share"


def config_path(data_home: Path) -> Path:
    return Path(data_home) / CONFIG_DIRECTORY / CONFIG_FILENAME


def installed_state_path(data_home: Path) -> Path:
    return Path(data_home) / CONFIG_DIRECTORY / INSTALLED_FILENAME


def xdg_config_home(
    environ: Mapping[str, str] | None = None, home: Path | None = None
) -> Path:
    environ = os.environ if environ is None else environ
    home = Path.home() if home is None else Path(home)
    configured = environ.get("XDG_CONFIG_HOME", "").strip()
    if configured:
        path = Path(configured).expanduser()
        if not path.is_absolute():
            raise ValueError("XDG_CONFIG_HOME must be an absolute path")
        return path
    return home / ".config"


def _canonical(path: Path) -> Path:
    return path.expanduser().resolve(strict=False)


def _validate_repo_path(value: str, variable: str) -> str:
    raw = value.strip()
    if not raw:
        return ""
    if any(character in raw for character in ("\n", "\r", "\0")):
        raise ValueError(f"{variable} cannot contain line breaks or NUL characters")
    if raw.endswith("/.env") or raw == ".env":
        raise ValueError(f"enter the {variable} repository directory, not its .env file")
    path = Path(raw).expanduser()
    if not path.is_absolute():
        raise ValueError(f"{variable} must be an absolute repository path")
    return str(_canonical(path))


def validate_private_repo_path(value: str) -> str:
    """Validate the credential repository root without opening its secrets."""
    path = _validate_repo_path(value, PRIVATE_REPO_VARIABLE)
    if path and Path(path).name == "dotfiles-sync":
        raise ValueError("DOTFILES_PRIVATE_REPO must not point to dotfiles-sync")
    return path


def private_checkout_roots(value: str) -> tuple[Path, ...]:
    """Return existing roots where legacy app-owned links may be sourced."""
    if not value.strip():
        return ()
    repository = Path(validate_private_repo_path(value))
    return tuple(
        candidate.resolve()
        for candidate in (repository, repository / "apps")
        if candidate.is_dir()
    )


def validate_sync_repo_path(value: str) -> str:
    """Validate the synced app-data repository root."""
    return _validate_repo_path(value, SYNC_REPO_VARIABLE)


def validate_zettelkasten_dir(value: str) -> str:
    """Validate the user-selected notes repository path."""
    return _validate_repo_path(value, ZETTELKASTEN_DIRECTORY_VARIABLE)


def validate_paths(private_repo: str, sync_repo: str, zettelkasten_dir: str) -> tuple[str, str, str]:
    private_path = validate_private_repo_path(private_repo)
    sync_path = validate_sync_repo_path(sync_repo)
    notes_path = validate_zettelkasten_dir(zettelkasten_dir)
    if private_path and sync_path and _canonical(Path(private_path)) == _canonical(Path(sync_path)):
        raise ValueError("DOTFILES_PRIVATE_REPO and DOTFILES_SYNC_REPO must be different paths")
    return private_path, sync_path, notes_path


def _read_config_object(path: Path) -> dict[str, Any]:
    path = Path(path)
    if path.is_symlink():
        raise ValueError("launcher config must be a regular file")
    if not path.exists():
        return {}
    if not path.is_file():
        raise ValueError("launcher config must be a regular file")
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("launcher config is unreadable or invalid") from error
    if not isinstance(payload, dict):
        raise ValueError("launcher config must contain an object")
    return payload


def load_config_fields(path: Path) -> dict[str, str]:
    """Read raw path fields for UI recovery without following symlinks."""
    payload = _read_config_object(path)
    if any(not isinstance(payload.get(name, ""), str) for name in PATH_VARIABLES):
        raise ValueError("launcher config has an invalid repository path")
    return {name: payload.get(name, "") for name in PATH_VARIABLES}


def load_config_login_update_check(path: Path) -> bool:
    """Read the login update-check preference, defaulting to off when absent."""
    payload = _read_config_object(path)
    value = payload.get(LOGIN_UPDATE_CHECK_FIELD, False)
    if not isinstance(value, bool):
        raise ValueError("launcher config has an invalid login update check setting")
    return value


def load_config(path: Path) -> dict[str, str]:
    """Read and validate the launcher's path-only config."""
    payload = load_config_fields(path)
    roots = validate_paths(
        payload.get(PRIVATE_REPO_VARIABLE, ""),
        payload.get(SYNC_REPO_VARIABLE, ""),
        payload.get(ZETTELKASTEN_DIRECTORY_VARIABLE, ""),
    )
    return dict(zip(PATH_VARIABLES, roots, strict=True))


def _write_config_locked(
    path: Path,
    updater: Callable[[dict[str, Any]], dict[str, Any]],
) -> None:
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    path.parent.chmod(0o700)
    lock_path = path.with_name(path.name + ".lock")
    if lock_path.is_symlink():
        raise ValueError("launcher config lock must not be a symlink")
    lock_fd = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        current = _read_config_object(path)
        revision = data_revision(current, "data_revision")
        if revision > CONFIG_DATA_REVISION:
            raise ValueError("launcher config has a newer data revision")
        updated = updater(dict(current))
        payload = (json.dumps(updated, indent=2, sort_keys=True) + "\n").encode()
        fd, temporary_name = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
        temporary = Path(temporary_name)
        try:
            with os.fdopen(fd, "wb") as stream:
                stream.write(payload)
                stream.flush()
                os.fsync(stream.fileno())
            temporary.chmod(0o600)
            os.replace(temporary, path)
            directory_fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(directory_fd)
            finally:
                os.close(directory_fd)
        except BaseException:
            temporary.unlink(missing_ok=True)
            raise
    finally:
        fcntl.flock(lock_fd, fcntl.LOCK_UN)
        os.close(lock_fd)


def save_config(
    path: Path,
    private_repo: str,
    sync_repo: str = "",
    zettelkasten_dir: str = "",
    *,
    check_updates_after_login: bool | None = None,
) -> None:
    """Atomically store app data paths and installer preferences."""
    private_repo, sync_repo, zettelkasten_dir = validate_paths(
        private_repo, sync_repo, zettelkasten_dir
    )
    if check_updates_after_login is not None and not isinstance(
        check_updates_after_login, bool
    ):
        raise ValueError("login update check setting must be a boolean")

    def update(current: dict[str, Any]) -> dict[str, Any]:
        updated = dict(current)
        if check_updates_after_login is None:
            setting = updated.get(LOGIN_UPDATE_CHECK_FIELD, False)
            if not isinstance(setting, bool):
                raise ValueError("launcher config has an invalid login update check setting")
        else:
            setting = check_updates_after_login
        updated.update(
            {
                "data_revision": CONFIG_DATA_REVISION,
                PRIVATE_REPO_VARIABLE: private_repo,
                SYNC_REPO_VARIABLE: sync_repo,
                ZETTELKASTEN_DIRECTORY_VARIABLE: zettelkasten_dir,
                LOGIN_UPDATE_CHECK_FIELD: setting,
            }
        )
        return updated

    _write_config_locked(path, update)


def save_login_update_check(path: Path, enabled: bool) -> None:
    """Overlay only the login update-check setting and preserve unknown fields."""
    if not isinstance(enabled, bool):
        raise ValueError("login update check setting must be a boolean")

    def update(current: dict[str, Any]) -> dict[str, Any]:
        updated = dict(current)
        updated.update(
            {
                "data_revision": CONFIG_DATA_REVISION,
                LOGIN_UPDATE_CHECK_FIELD: enabled,
            }
        )
        return updated

    _write_config_locked(path, update)


def data_revision(document: Mapping[str, Any], key: str = "data_revision") -> int:
    """Return a conservative revision, treating corrupt markers as future data."""
    if key not in document:
        return 0
    value = document[key]
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        return sys.maxsize
    return value


def login_update_autostart_path(config_home: Path) -> Path:
    return Path(config_home) / "autostart" / AUTOSTART_FILENAME


def login_update_state_path(data_home: Path) -> Path:
    return Path(data_home) / CONFIG_DIRECTORY / LOGIN_UPDATE_STATE_FILENAME


def default_login_update_check_command() -> list[str]:
    """Return the command KDE should run once after login."""
    installed = shutil.which("commonui-installer")
    if installed:
        executable = Path(installed).resolve(strict=False)
        return [str(executable), "--check-updates-after-login"]
    packaged = Path("/usr/bin/commonui-installer")
    if packaged.is_file() and os.access(packaged, os.X_OK):
        return [str(packaged), "--check-updates-after-login"]
    package_root = Path(__file__).resolve().parents[1]
    return [
        "/usr/bin/env",
        f"PYTHONPATH={package_root}",
        sys.executable,
        "-m",
        "commonui_installer.model",
        "--check-updates-after-login",
    ]


def default_installer_gui_command() -> list[str]:
    """Return the command that opens the installed or development installer GUI."""
    installed = shutil.which("commonui-installer")
    if installed:
        executable = Path(installed).resolve(strict=False)
        return [str(executable)]
    packaged = Path("/usr/bin/commonui-installer")
    if packaged.is_file() and os.access(packaged, os.X_OK):
        return [str(packaged)]
    package_root = Path(__file__).resolve().parents[1]
    return [
        "/usr/bin/env",
        f"PYTHONPATH={package_root}",
        sys.executable,
        "-m",
        "commonui_installer.main",
    ]


def installer_update_action_command(
    *,
    repo: str | None = None,
    data_home: str | Path | None = None,
) -> list[str]:
    """Command that opens the installer and runs the app and widget update."""
    command = [*default_installer_gui_command(), "--install-updates"]
    if repo and repo != DEFAULT_REPO:
        command += ["--repo", repo]
    if data_home:
        resolved = Path(data_home).expanduser()
        if resolved.is_absolute():
            try:
                default_home = Path(xdg_data_home()).expanduser()
            except (OSError, RuntimeError):
                default_home = None
            if default_home is None or resolved != default_home:
                command += ["--data-home", str(resolved)]
    return command


def _autostart_desktop_argument(value: str) -> str:
    escaped = (
        value.replace("%", "%%")
        .replace("\\", "\\\\")
        .replace('"', '\\"')
        .replace("`", "\\`")
        .replace("$", "\\$")
    )
    return f'"{escaped}"'


def login_update_autostart_contents(command: Iterable[str]) -> str:
    arguments = [str(item) for item in command]
    if not arguments or any(
        not item or any(character in item for character in ("\n", "\r", "\0"))
        for item in arguments
    ):
        raise ValueError("login update check command is invalid")
    exec_line = " ".join(_autostart_desktop_argument(item) for item in arguments)
    lines = (
        "[Desktop Entry]",
        "Type=Application",
        "Name=CommonUI Apps Update Check",
        "Comment=Check for CommonUI app updates once after login",
        f"Exec={exec_line}",
        "Icon=commonui-installer",
        "Terminal=false",
        "StartupNotify=false",
        "OnlyShowIn=KDE;",
        "X-GNOME-Autostart-enabled=true",
        f"{AUTOSTART_MARKER_KEY}=1",
    )
    return "\n".join(lines) + "\n"


def _autostart_is_managed(path: Path) -> bool:
    try:
        if path.is_symlink() or not path.is_file():
            return False
        group = ""
        for line in path.read_text(encoding="utf-8").splitlines():
            stripped = line.strip()
            if stripped.startswith("[") and stripped.endswith("]"):
                group = stripped
            elif group == "[Desktop Entry]":
                key, separator, value = stripped.partition("=")
                if separator and key.strip() == AUTOSTART_MARKER_KEY:
                    return value.strip() == "1"
    except (OSError, UnicodeError):
        return False
    return False


def write_login_update_autostart(path: Path, command: Iterable[str]) -> Path:
    """Install or refresh the managed KDE login autostart entry."""
    path = Path(path)
    contents = login_update_autostart_contents(command).encode("utf-8")
    path.parent.mkdir(parents=True, exist_ok=True)
    lock_path = path.with_name(path.name + ".lock")
    if lock_path.is_symlink():
        raise ValueError("autostart lock must not be a symlink")
    lock_fd = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        if path.is_symlink():
            raise ValueError("autostart entry must not be a symlink")
        if path.exists():
            if not path.is_file():
                raise ValueError("autostart entry must be a regular file")
            if not _autostart_is_managed(path):
                raise ValueError(
                    f"{path} already exists and is not managed by CommonUI Apps Installer"
                )
        _atomic_write(path, contents, 0o644)
    finally:
        fcntl.flock(lock_fd, fcntl.LOCK_UN)
        os.close(lock_fd)
    return path


def remove_login_update_autostart(path: Path) -> bool:
    """Remove the managed autostart entry without touching foreign files."""
    path = Path(path)
    if not os.path.lexists(path) or path.is_symlink() or not path.is_file():
        return False
    lock_path = path.with_name(path.name + ".lock")
    if lock_path.is_symlink():
        return False
    lock_fd = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        if path.is_symlink() or not path.is_file() or not _autostart_is_managed(path):
            return False
        path.unlink()
        directory_fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
        return True
    finally:
        fcntl.flock(lock_fd, fcntl.LOCK_UN)
        os.close(lock_fd)


def _release_version_number(version: Any) -> int | None:
    if not isinstance(version, str):
        return None
    if re.fullmatch(r"v0\.0\.(0|[1-9][0-9]*)", version) is None:
        return None
    return int(version.removeprefix("v0.0."))


def login_update_check_result(
    manifest: Mapping[str, Any],
    releases_payload: bytes,
    installed: Mapping[str, Mapping[str, str]],
    selected_cpu: str,
    known_apps: Mapping[str, str] | None,
) -> dict[str, Any]:
    """Compare published releases with installed apps and previously seen apps."""
    versions = decode_github_release_versions(releases_payload, manifest)
    available = {
        identifier: cpu_versions[selected_cpu]
        for identifier, cpu_versions in versions.items()
        if selected_cpu in cpu_versions
    }
    updates: list[dict[str, str]] = []
    for identifier in sorted(available):
        entry = installed.get(identifier)
        if not isinstance(entry, Mapping):
            continue
        installed_version = entry.get("version")
        installed_number = _release_version_number(installed_version)
        published = available[identifier]
        published_number = _release_version_number(published)
        if (
            installed_number is not None
            and published_number is not None
            and published_number > installed_number
        ):
            updates.append(
                {
                    "id": identifier,
                    "installed": str(installed_version),
                    "available": published,
                }
            )
    new_apps: list[dict[str, str]] = []
    if known_apps is not None:
        for identifier in sorted(available):
            if identifier not in known_apps:
                new_apps.append({"id": identifier, "version": available[identifier]})
    return {
        "available": available,
        "updates": updates,
        "new_apps": new_apps,
        "selected_cpu": selected_cpu,
    }


def login_update_notification_body(result: Mapping[str, Any]) -> str:
    lines: list[str] = []
    updates = result.get("updates")
    if isinstance(updates, list) and updates:
        details = ", ".join(
            f"{item['id']} {item['available']} (installed {item['installed']})"
            for item in updates
        )
        lines.append("App updates available: " + details)
    new_apps = result.get("new_apps")
    if isinstance(new_apps, list) and new_apps:
        details = ", ".join(
            f"{item['id']} {item['version']}" for item in new_apps
        )
        lines.append("New applications released: " + details)
    return "\n".join(lines)


def _github_login_fetch(url: str) -> tuple[bytes, str]:
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": "commonui-apps-installer",
    }
    token = os.environ.get("GITHUB_TOKEN", "").strip()
    if token and all(character not in token for character in ("\r", "\n", "\0")):
        headers["Authorization"] = f"Bearer {token}"
    request = urllib.request.Request(url, headers=headers)
    try:
        with urllib.request.urlopen(request, timeout=20) as response:
            return response.read(), response.headers.get("Link", "") or ""
    except (urllib.error.URLError, TimeoutError, OSError) as error:
        raise ValueError(f"GitHub request failed: {error}") from error


def fetch_github_login_update_inputs(
    repo: str,
    *,
    fetch: Callable[[str], tuple[bytes, str]] | None = None,
) -> tuple[dict[str, Any], bytes]:
    """Fetch the latest manifest and every published release page."""
    deadline = time.monotonic() + LOGIN_UPDATE_CHECK_TIMEOUT_SECONDS
    fetcher = _github_login_fetch if fetch is None else fetch
    manifest_payload, _link = fetcher(github_manifest_url(repo))
    manifest = decode_github_manifest_response(manifest_payload)
    pages: list[dict[str, Any]] = []
    url = github_releases_url(repo)
    visited = {url}
    while url:
        if time.monotonic() >= deadline:
            raise ValueError("login update check timed out")
        payload, link = fetcher(url)
        try:
            page = json.loads(payload.decode("utf-8"))
        except (UnicodeError, json.JSONDecodeError) as error:
            raise ValueError("could not decode the published release list") from error
        if not isinstance(page, list) or not all(isinstance(item, dict) for item in page):
            raise ValueError("GitHub returned an invalid release list")
        pages.extend(page)
        next_page = github_next_page_url(link or "", repo)
        if not next_page:
            break
        if next_page in visited:
            raise ValueError("GitHub returned a repeated release page")
        if len(visited) >= 100:
            raise ValueError("GitHub returned too many release pages")
        visited.add(next_page)
        url = next_page
    return manifest, json.dumps(pages).encode("utf-8")


def _read_login_update_state(path: Path) -> tuple[dict[str, str] | None, bool]:
    document, value, writable = _read_versioned_registry(path, "known_apps")
    if not writable:
        return None, False
    if not document or "known_apps" not in document:
        return None, True
    if not isinstance(value, dict):
        return None, False
    known = {
        key: version
        for key, version in value.items()
        if isinstance(key, str)
        and isinstance(version, str)
        and _release_version_number(version) is not None
    }
    return known, True


def secret_tool_executable(
    which: Callable[[str], str | None] | None = None,
) -> str | None:
    """Return the secret-tool path, or None without a Secret Service helper."""
    finder = shutil.which if which is None else which
    return finder("secret-tool")


def store_sudo_password(
    password: str,
    *,
    runner: Callable[..., Any] | None = None,
    which: Callable[[str], str | None] | None = None,
) -> bool:
    """Store the sudo password in the desktop wallet; never write it to disk."""
    if not password:
        return False
    secret_tool = secret_tool_executable(which)
    if not secret_tool:
        return False
    run = subprocess.run if runner is None else runner
    try:
        completed = run(
            [
                secret_tool,
                "store",
                f"--label={SUDO_SECRET_LABEL}",
                *SUDO_SECRET_SCHEMA,
            ],
            input=password,
            capture_output=True,
            text=True,
            check=False,
            timeout=30,
        )
    except (OSError, subprocess.SubprocessError):
        return False
    return completed.returncode == 0


def stored_sudo_password(
    *,
    runner: Callable[..., Any] | None = None,
    which: Callable[[str], str | None] | None = None,
) -> str | None:
    """Return the remembered sudo password, or None when the wallet has none."""
    secret_tool = secret_tool_executable(which)
    if not secret_tool:
        return None
    run = subprocess.run if runner is None else runner
    try:
        completed = run(
            [secret_tool, "lookup", *SUDO_SECRET_SCHEMA],
            capture_output=True,
            text=True,
            check=False,
            timeout=30,
        )
    except (OSError, subprocess.SubprocessError):
        return None
    if completed.returncode != 0:
        return None
    value = completed.stdout or ""
    if value.endswith("\n"):
        value = value[:-1]
    return value or None


def clear_stored_sudo_password(
    *,
    runner: Callable[..., Any] | None = None,
    which: Callable[[str], str | None] | None = None,
) -> bool:
    """Remove the remembered sudo password from the desktop wallet."""
    secret_tool = secret_tool_executable(which)
    if not secret_tool:
        return False
    run = subprocess.run if runner is None else runner
    try:
        completed = run(
            [secret_tool, "clear", *SUDO_SECRET_SCHEMA],
            capture_output=True,
            text=True,
            check=False,
            timeout=30,
        )
    except (OSError, subprocess.SubprocessError):
        return False
    return completed.returncode == 0


def validate_sudo_password(
    password: str,
    *,
    runner: Callable[..., Any] | None = None,
    which: Callable[[str], str | None] | None = None,
) -> tuple[bool, str]:
    """Check the password with sudo over stdin without storing or logging it."""
    if not password:
        return False, "empty password"
    finder = shutil.which if which is None else which
    sudo = finder("sudo")
    if not sudo:
        return False, "sudo is not installed"
    run = subprocess.run if runner is None else runner
    try:
        completed = run(
            [sudo, "-S", "-k", "-p", "", "--", "/bin/true"],
            input=password + "\n",
            capture_output=True,
            text=True,
            check=False,
            timeout=30,
        )
    except (OSError, subprocess.SubprocessError) as error:
        return False, f"sudo check failed: {error}"
    if completed.returncode == 0:
        return True, ""
    lines = [line for line in (completed.stderr or "").splitlines() if line.strip()]
    return False, lines[-1] if lines else "sudo rejected the password"


def _launch_installer_command(command: Iterable[str]) -> None:
    """Start the installer detached after a desktop notification Update click."""
    try:
        subprocess.Popen(
            [str(item) for item in command],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=subprocess.DEVNULL,
            start_new_session=True,
        )
    except OSError as error:
        print(
            f"commonui-installer: could not start the installer: {error}",
            file=sys.stderr,
        )


def send_login_update_notification(
    body: str, *, launch_command: list[str] | None = None
) -> bool:
    if not body.strip():
        return False
    notify_send = shutil.which("notify-send")
    if notify_send:
        arguments = [
            notify_send,
            "-u",
            "critical",
            "-a",
            "commonui-installer",
            "-i",
            "commonui-installer",
            "CommonUI Apps",
            body,
        ]
        try:
            if launch_command:
                # The Update action blocks until the user reacts, then the
                # installer opens and runs the pending app and widget updates.
                completed = subprocess.run(
                    [*arguments, "-A", "Update=Update", "--wait"],
                    capture_output=True,
                    text=True,
                )
            else:
                completed = subprocess.run(arguments, check=False, timeout=10)
            if completed.returncode == 0:
                if (
                    launch_command
                    and (completed.stdout or "").strip() == "Update"
                ):
                    _launch_installer_command(launch_command)
                return True
        except (OSError, subprocess.SubprocessError):
            pass
    kdialog = shutil.which("kdialog")
    if kdialog:
        try:
            completed = subprocess.run(
                [
                    kdialog,
                    "--title",
                    "CommonUI Apps",
                    "--passivepopup",
                    body,
                    "10",
                ],
                check=False,
                timeout=10,
            )
            if completed.returncode == 0:
                return True
        except (OSError, subprocess.SubprocessError):
            pass
    return False


def run_login_update_check(
    *,
    repo: str,
    data_home: Path,
    selected_cpu: str | None = None,
    fetch: Callable[[str], tuple[bytes, str]] | None = None,
    notifier: Callable[[str], None] | None = None,
) -> dict[str, Any]:
    """Run one login update check, notify once, and remember seen apps."""
    manifest, releases_payload = fetch_github_login_update_inputs(repo, fetch=fetch)
    installed = read_installed_state(installed_state_path(Path(data_home)))
    cpu = selected_cpu or detect_cpu_target(manifest.get("cpu_targets", {}))
    if not cpu:
        raise ValueError("could not determine a supported CPU target")
    state_path = login_update_state_path(Path(data_home))
    known_apps, state_writable = _read_login_update_state(state_path)
    result = login_update_check_result(
        manifest,
        releases_payload,
        installed,
        cpu,
        known_apps,
    )
    body = login_update_notification_body(result)
    result["notification"] = body
    result["known_was_missing"] = known_apps is None
    result["state_writable"] = state_writable
    result["notified"] = False
    if state_writable:
        # Persist the seen-apps state before a notification that can wait for
        # the user to click its Update action.
        _write_versioned_registry(state_path, "known_apps", result["available"])
    if body:
        if notifier is None:
            result["notified"] = send_login_update_notification(
                body,
                launch_command=installer_update_action_command(
                    repo=repo, data_home=data_home
                ),
            )
        else:
            notifier(body)
            result["notified"] = True
    return result


def _parse_dotenv_value(raw: str) -> bool | None:
    """Return whether a dotenv assignment is nonempty, never its value."""
    value = raw.strip()
    if not value:
        return False
    quote = value[0]
    if quote in {"'", '"'}:
        escaped = False
        closing = -1
        for index in range(1, len(value)):
            character = value[index]
            if quote == '"' and escaped:
                escaped = False
                continue
            if quote == '"' and character == "\\":
                escaped = True
                continue
            if character == quote:
                closing = index
                break
        if closing < 0:
            return None
        trailing = value[closing + 1 :].strip()
        if trailing and not trailing.startswith("#"):
            return None
        return bool(value[1:closing].strip())
    # In dotenv, an inline comment starts at a whitespace-delimited #. A #
    # embedded in an unquoted value is part of that value.
    if value.startswith("#"):
        return False
    value = re.split(r"\s+#", value, maxsplit=1)[0].strip()
    return bool(value)


def parse_dotenv_presence(contents: str) -> dict[str, bool]:
    """Parse the privateenv-compatible dotenv subset into names and presence."""
    result: dict[str, bool] = {}
    for raw_line in contents.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("export "):
            line = line[len("export ") :].strip()
        key, separator, raw_value = line.partition("=")
        key = key.strip()
        if not separator or not ENV_NAME_RE.fullmatch(key):
            continue
        present = _parse_dotenv_value(raw_value)
        if present is not None:
            result[key] = present
    return result


def dotenv_presence(path: Path | None) -> dict[str, bool]:
    """Read only whether keys have nonempty values; ignore unsafe/unreadable files."""
    if path is None:
        return {}
    path = Path(path)
    try:
        if path.is_symlink() or not path.is_file():
            return {}
        return parse_dotenv_presence(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError):
        return {}


def env_requirement_names(manifest: Mapping[str, Any]) -> list[str]:
    """List private `.env` names, excluding installer-managed app paths."""
    names: set[str] = set()
    for component in manifest["components"]:
        for requirement in component.get("env_requirements", []):
            if not isinstance(requirement, dict):
                raise ValueError(f"{component['id']} has invalid environment metadata")
            source = requirement.get("source", "private-env")
            if source not in {"private-env", "installer"}:
                raise ValueError(f"{component['id']} has an invalid environment requirement source")
            if source == "installer":
                continue
            name = requirement.get("name")
            if not isinstance(name, str) or not ENV_NAME_RE.fullmatch(name):
                raise ValueError(f"{component['id']} has an invalid environment variable name")
            names.add(name)
    return sorted(names)


def _dotenv_assignment_names(contents: str) -> set[str]:
    names: set[str] = set()
    for raw_line in contents.splitlines():
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue
        if line.startswith("export "):
            line = line[len("export ") :].strip()
        key, separator, _ = line.partition("=")
        key = key.strip()
        if separator and ENV_NAME_RE.fullmatch(key):
            names.add(key)
    return names


def add_missing_env_assignments(env_path: Path, names: list[str]) -> list[str]:
    """Append blank missing assignments, preserving every existing byte/value.

    The private `.env` must be a regular file or absent. A symlink is refused.
    Only the added variable names are returned; existing values are never
    returned, logged, or included in an exception message.
    """
    env_path = Path(env_path)
    requested = sorted(set(names))
    if any(not ENV_NAME_RE.fullmatch(name) for name in requested):
        raise ValueError("environment scaffolding received an invalid variable name")
    directory = env_path.parent
    if not directory.is_dir():
        raise ValueError("private repository directory does not exist")
    directory_fd = os.open(directory, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
    try:
        fcntl.flock(directory_fd, fcntl.LOCK_EX)
        try:
            info = env_path.lstat()
        except FileNotFoundError:
            raw = b""
            existing_names: set[str] = set()
        else:
            if stat.S_ISLNK(info.st_mode):
                raise ValueError("private .env must not be a symlink")
            if not stat.S_ISREG(info.st_mode):
                raise ValueError("private .env must be a regular file")
            try:
                raw = env_path.read_bytes()
                contents = raw.decode("utf-8")
            except (OSError, UnicodeError) as error:
                raise ValueError("private .env is unreadable or is not UTF-8") from error
            existing_names = _dotenv_assignment_names(contents)

        missing = [name for name in requested if name not in existing_names]
        if not missing:
            if env_path.is_file() and env_path.stat().st_mode & 0o777 != 0o600:
                _atomic_write(env_path, raw, 0o600)
            return []
        separator = b"\n" if raw and not raw.endswith((b"\n", b"\r")) else b""
        additions = b"".join(f"{name}=\n".encode("ascii") for name in missing)
        _atomic_write(env_path, raw + separator + additions, 0o600)
        return missing
    finally:
        fcntl.flock(directory_fd, fcntl.LOCK_UN)
        os.close(directory_fd)


def environment_presence(
    environ: Mapping[str, str], dotenv_path: Path | None
) -> dict[str, bool]:
    """Combine `.env` presence with process-env override semantics."""
    result = dotenv_presence(dotenv_path)
    for name, value in environ.items():
        if ENV_NAME_RE.fullmatch(name):
            result[name] = bool(value.strip())
    return result


def load_manifest(path: Path) -> dict[str, Any]:
    try:
        manifest = json.loads(Path(path).read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("release manifest is unreadable or invalid") from error
    return validate_manifest_shape(manifest)


def validate_manifest_shape(manifest: Any) -> dict[str, Any]:
    if not isinstance(manifest, dict) or manifest.get("schema_version") != 1:
        raise ValueError("release manifest has an unsupported schema")
    if (
        not isinstance(manifest.get("components"), list)
        or not manifest["components"]
        or not isinstance(manifest.get("cpu_targets"), dict)
        or not manifest["cpu_targets"]
    ):
        raise ValueError("release manifest must contain components and cpu_targets")
    tag_format = manifest.get("tag_format")
    if not isinstance(tag_format, str):
        raise ValueError("release manifest must contain a tag format")
    try:
        tag_fields = {
            field_name
            for _, field_name, _, _ in Formatter().parse(tag_format)
            if field_name is not None
        }
    except ValueError as error:
        raise ValueError("release manifest tag_format has invalid braces") from error
    if not {"component", "sequence"} <= tag_fields:
        raise ValueError("release manifest tag_format must include {component} and {sequence}")
    if tag_fields - {"component", "version", "sequence"}:
        raise ValueError("release manifest tag_format has unsupported placeholders")
    ids: set[str] = set()
    for component in manifest["components"]:
        if not isinstance(component, dict):
            raise ValueError("release manifest components must be objects")
        identifier = component.get("id")
        if not isinstance(identifier, str) or not COMPONENT_ID_RE.fullmatch(identifier):
            raise ValueError("release manifest contains an invalid component id")
        if identifier in ids:
            raise ValueError(f"release manifest repeats component {identifier}")
        ids.add(identifier)
        version = component.get("version")
        if not isinstance(version, str) or not re.fullmatch(r"v0\.0\.(0|[1-9][0-9]*)", version):
            raise ValueError(f"release manifest has an invalid version for {identifier}")
        runtime_assets = component.get("runtime_assets", [])
        if isinstance(runtime_assets, list):
            component_sequence = int(version.removeprefix("v0.0."))
            for asset in runtime_assets:
                if not isinstance(asset, dict) or "introduced_in" not in asset:
                    continue
                introduced_in = asset.get("introduced_in")
                if (
                    not isinstance(introduced_in, str)
                    or not re.fullmatch(r"v0\.0\.(0|[1-9][0-9]*)", introduced_in)
                    or int(introduced_in.removeprefix("v0.0.")) > component_sequence
                ):
                    raise ValueError(
                        f"release manifest has an invalid runtime asset introduction version for {identifier}"
                    )
        if "release" in component and not isinstance(component["release"], bool):
            raise ValueError(f"release manifest has invalid release metadata for {identifier}")
    return manifest


def github_repo_url(repo: str) -> str:
    """Return the public GitHub web URL for the configured repository."""
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    return f"https://github.com/{owner}/{name}"


def github_manifest_url(repo: str) -> str:
    """Return the public GitHub Contents API URL for the release manifest."""
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    return f"https://api.github.com/repos/{owner}/{name}/contents/release-components.json"


def github_head_commit_url(repo: str) -> str:
    """Return the public GitHub Commits API URL for the main branch head."""
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    return f"https://api.github.com/repos/{owner}/{name}/commits/main"


def github_releases_url(repo: str, page: int = 1) -> str:
    """Return the paged public Releases API URL used to verify published assets."""
    if page < 1:
        raise ValueError("release page number must be positive")
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    return f"https://api.github.com/repos/{owner}/{name}/releases?per_page=100&page={page}"


def github_release_workflow_runs_url(repo: str) -> str:
    """Return the public App Releases workflow runs API URL."""
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    return (
        f"https://api.github.com/repos/{owner}/{name}/actions/workflows/"
        "release.yml/runs?branch=main&per_page=20"
    )


def github_release_run_jobs_url(repo: str, run_id: int) -> str:
    """Return one validated public workflow run's jobs API URL."""
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    if isinstance(run_id, bool) or not isinstance(run_id, int) or run_id < 1:
        raise ValueError("workflow run id must be a positive integer")
    owner, name = repo.split("/", 1)
    return f"https://api.github.com/repos/{owner}/{name}/actions/runs/{run_id}/jobs?per_page=100"


def decode_active_release_run_ids(payload: bytes) -> list[int]:
    """Return active main-branch push runs for the app release workflow."""
    try:
        document = json.loads(payload.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("could not decode App Releases workflow runs") from error
    runs = document.get("workflow_runs") if isinstance(document, dict) else None
    if not isinstance(runs, list):
        raise ValueError("GitHub returned an invalid App Releases workflow run list")
    active_statuses = {"queued", "in_progress", "waiting", "pending", "requested"}
    result: list[int] = []
    for run in runs:
        if (
            not isinstance(run, dict)
            or run.get("event") != "push"
            or run.get("head_branch") != "main"
            or run.get("status") not in active_statuses
        ):
            continue
        run_id = run.get("id")
        if isinstance(run_id, int) and not isinstance(run_id, bool) and run_id > 0:
            if run_id not in result:
                result.append(run_id)
        if len(result) >= 10:
            break
    return result


def decode_latest_release_run(
    payload: bytes, repo: str
) -> dict[str, Any] | None:
    """Return the latest main-branch push App Releases workflow run."""
    try:
        document = json.loads(payload.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("could not decode App Releases workflow runs") from error
    runs = document.get("workflow_runs") if isinstance(document, dict) else None
    if not isinstance(runs, list):
        raise ValueError("GitHub returned an invalid App Releases workflow run list")
    if not REPO_RE.fullmatch(repo) or any(
        part in {".", ".."} for part in repo.split("/", 1)
    ):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    for run in runs:
        if not isinstance(run, dict):
            continue
        if run.get("event") != "push" or run.get("head_branch") != "main":
            continue
        run_id = run.get("id")
        if isinstance(run_id, bool) or not isinstance(run_id, int) or run_id < 1:
            continue
        status = run.get("status")
        if not isinstance(status, str) or not status:
            continue
        conclusion = run.get("conclusion")
        if conclusion is not None and not isinstance(conclusion, str):
            continue
        url = run.get("html_url")
        if not isinstance(url, str):
            continue
        try:
            parsed = urlsplit(url)
            port = parsed.port
        except ValueError:
            continue
        expected_path = f"/{owner}/{name}/actions/runs/{run_id}"
        if (
            parsed.scheme != "https"
            or parsed.hostname != "github.com"
            or parsed.username is not None
            or parsed.password is not None
            or port is not None
            or parsed.path != expected_path
            or parsed.query
            or parsed.fragment
        ):
            continue
        head_sha = run.get("head_sha")
        return {
            "id": run_id,
            "status": status,
            "conclusion": conclusion,
            "url": url,
            "head_sha": head_sha if isinstance(head_sha, str) else "",
        }
    return None


def release_run_failure_message(run: Mapping[str, Any] | None) -> str | None:
    """Return a warning when a completed release workflow run did not succeed."""
    if not isinstance(run, Mapping) or run.get("status") != "completed":
        return None
    conclusion = run.get("conclusion")
    if not isinstance(conclusion, str):
        return None
    if conclusion in {"success", "skipped", "neutral"}:
        return None
    labels = {
        "failure": "failed",
        "cancelled": "was cancelled",
        "timed_out": "timed out",
        "startup_failure": "failed to start",
        "action_required": "requires action",
        "stale": "became stale",
    }
    label = labels.get(conclusion, f"ended with {conclusion.replace('_', ' ')}")
    return f"Latest release workflow run {label}"


def decode_active_release_job_versions(
    payload: bytes,
    pending_versions: Mapping[str, str],
) -> dict[str, str]:
    """Map pending component versions named by active release workflow jobs."""
    try:
        document = json.loads(payload.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("could not decode App Releases workflow jobs") from error
    jobs = document.get("jobs") if isinstance(document, dict) else None
    if not isinstance(jobs, list):
        raise ValueError("GitHub returned an invalid App Releases job list")
    markers: dict[str, re.Pattern[str]] = {}
    for component_id, version in pending_versions.items():
        if (
            not isinstance(component_id, str)
            or not COMPONENT_ID_RE.fullmatch(component_id)
            or not isinstance(version, str)
            or re.fullmatch(r"v0\.0\.(0|[1-9][0-9]*)", version) is None
        ):
            continue
        marker = f"{component_id}@{version.removeprefix('v0.0.')}"
        published_marker = f"{component_id}@{version}"
        markers[component_id] = re.compile(
            rf"(?<![A-Za-z0-9_.-])(?:{re.escape(marker)}|"
            rf"{re.escape(published_marker)})(?![A-Za-z0-9])"
        )
    active_statuses = {"queued", "in_progress", "waiting", "pending", "requested"}
    result: dict[str, str] = {}
    for job in jobs:
        if (
            not isinstance(job, dict)
            or job.get("status") not in active_statuses
            or not isinstance(job.get("name"), str)
        ):
            continue
        for component_id, pattern in markers.items():
            if pattern.search(job["name"]):
                result[component_id] = pending_versions[component_id]
    return result


def github_next_page_url(link_header: str, repo: str | None = None) -> str | None:
    """Return GitHub's rel=next URL from an HTTP Link header, if present."""
    for entry in link_header.split(","):
        parts = entry.split(";")
        if not parts:
            continue
        url_part = parts[0].strip()
        if not url_part.startswith("<"):
            continue
        end = url_part.find(">")
        if end < 2:
            continue
        candidate = url_part[1:end]
        relations: set[str] = set()
        for attribute in parts[1:]:
            name, separator, value = attribute.strip().partition("=")
            if separator and name.strip().lower() == "rel":
                relations.update(value.strip().strip('"').split())
        if "next" not in relations:
            continue
        try:
            parsed = urlsplit(candidate)
            port = parsed.port
        except ValueError:
            return None
        repo_match = re.fullmatch(
            r"/repos/([A-Za-z0-9_.-]+)/([A-Za-z0-9_.-]+)/releases",
            parsed.path,
        )
        repo_id_match = re.fullmatch(
            r"/repositories/([1-9][0-9]*)/releases",
            parsed.path,
        )
        if repo_match is not None and any(
            part in {".", ".."} for part in repo_match.groups()
        ):
            return None
        expected_repo = tuple(repo.split("/", 1)) if repo is not None else None
        if (
            expected_repo is not None
            and repo_match is not None
            and tuple(part.casefold() for part in repo_match.groups())
            != tuple(part.casefold() for part in expected_repo)
        ):
            raise ValueError("GitHub returned a release page for a different repository")
        path_valid = repo_match is not None or repo_id_match is not None
        if (
            parsed.scheme == "https"
            and parsed.hostname == "api.github.com"
            and parsed.username is None
            and parsed.password is None
            and port is None
            and path_valid
            and not parsed.fragment
        ):
            return candidate
        return None
    return None


def decode_github_manifest_response(payload: bytes) -> dict[str, Any]:
    """Decode the public Contents API response and validate its manifest."""
    try:
        response = json.loads(payload.decode("utf-8"))
        if not isinstance(response, dict) or response.get("encoding") != "base64":
            raise ValueError("GitHub returned no base64 release manifest")
        encoded = response.get("content")
        if not isinstance(encoded, str):
            raise ValueError("GitHub returned no release manifest content")
        contents = base64.b64decode("".join(encoded.split()), validate=True)
        manifest = json.loads(contents.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError, ValueError) as error:
        raise ValueError("could not decode the latest release manifest") from error
    return validate_manifest_shape(manifest)


def release_tag(component: Mapping[str, Any], manifest: Mapping[str, Any]) -> str:
    version = component.get("version")
    if not isinstance(version, str) or not re.fullmatch(r"v0\.0\.(0|[1-9][0-9]*)", version):
        raise ValueError(f"release manifest has an invalid version for {component.get('id', 'app')}")
    try:
        return str(manifest["tag_format"]).format(
            component=component["id"],
            version=version,
            sequence=version.removeprefix("v0.0."),
        )
    except (IndexError, KeyError, ValueError, AttributeError) as error:
        raise ValueError("release manifest has an invalid tag format") from error


def expected_release_assets(
    component: Mapping[str, Any], cpu: str, version: str | None = None
) -> set[str]:
    identifier = component.get("id")
    selected_version = component.get("version") if version is None else version
    if not isinstance(selected_version, str) or not re.fullmatch(
        r"v0\.0\.(0|[1-9][0-9]*)", selected_version
    ):
        raise ValueError(f"release manifest has an invalid version for {identifier}")
    selected_sequence = int(selected_version.removeprefix("v0.0."))
    artifact_values = component.get("artifacts") or [component.get("artifact")]
    names = {
        f"{identifier}-{cpu}-{Path(value).name}"
        for value in artifact_values
        if isinstance(value, str) and value
    }
    runtime_assets = component.get("runtime_assets", [])
    if not isinstance(runtime_assets, list):
        raise ValueError(f"release manifest has invalid runtime assets for {identifier}")
    for asset in runtime_assets:
        if not isinstance(asset, dict):
            continue
        introduced_in = asset.get("introduced_in")
        if isinstance(introduced_in, str) and selected_sequence < int(
            introduced_in.removeprefix("v0.0.")
        ):
            continue
        if asset.get("archive"):
            source = asset.get("source")
            name = Path(source).name if isinstance(source, str) and source else ""
        else:
            install = asset.get("install")
            name = (
                Path(install).as_posix().replace("/", "-")
                if isinstance(install, str) and install
                else ""
            )
        if name:
            names.add(f"{identifier}-{cpu}-runtime-{name}")
    plasmoid_bundle = component.get("plasmoid_bundle")
    if plasmoid_bundle is not None:
        if not isinstance(plasmoid_bundle, dict):
            raise ValueError(f"release manifest has an invalid plasmoid bundle for {identifier}")
        names.add(f"{identifier}-{cpu}-runtime-plasmoids.zip")
    if not names:
        raise ValueError(f"release manifest has no installable assets for {identifier}")
    return names


def _release_version_from_tag(
    tag: str, component: Mapping[str, Any], manifest: Mapping[str, Any]
) -> str | None:
    """Map a component tag to its v0.0.N version, bounded by the manifest."""
    current_version = component.get("version")
    if not isinstance(current_version, str) or not re.fullmatch(
        r"v0\.0\.(0|[1-9][0-9]*)", current_version
    ):
        raise ValueError(f"release manifest has an invalid version for {component.get('id', 'app')}")
    current_sequence = int(current_version.removeprefix("v0.0."))
    for raw_sequence in re.findall(r"[0-9]+", tag):
        if len(raw_sequence) > 20:
            continue
        sequence = int(raw_sequence)
        if sequence > current_sequence:
            continue
        candidate = f"v0.0.{sequence}"
        if release_tag(dict(component, version=candidate), manifest) == tag:
            return candidate
    return None


def decode_github_release_versions(
    payload: bytes, manifest: Mapping[str, Any]
) -> dict[str, dict[str, str]]:
    """Return each app's newest complete published release version per CPU."""
    try:
        releases = json.loads(payload.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("could not decode the published release list") from error
    if not isinstance(releases, list):
        raise ValueError("GitHub returned an invalid release list")
    by_tag: dict[str, set[str]] = {}
    for release in releases:
        if not isinstance(release, dict) or release.get("draft") is True:
            continue
        tag = release.get("tag_name")
        assets = release.get("assets")
        if not isinstance(tag, str) or not isinstance(assets, list):
            continue
        names = {
            asset["name"]
            for asset in assets
            if isinstance(asset, dict)
            and isinstance(asset.get("name"), str)
            and asset.get("state", "uploaded") == "uploaded"
        }
        by_tag.setdefault(tag, set()).update(names)

    available: dict[str, dict[str, str]] = {}
    cpus = list(manifest.get("cpu_targets", {}))
    for component in installable_components(manifest):
        present: dict[str, str] = {}
        for tag, names in by_tag.items():
            version = _release_version_from_tag(tag, component, manifest)
            if version is None:
                continue
            for cpu in cpus:
                if not expected_release_assets(component, cpu, version).issubset(names):
                    continue
                previous = present.get(cpu)
                if previous is None or int(version.removeprefix("v0.0.")) > int(
                    previous.removeprefix("v0.0.")
                ):
                    present[cpu] = version
        available[component["id"]] = present
    return available


def decode_github_releases_response(
    payload: bytes, manifest: Mapping[str, Any]
) -> dict[str, set[str]]:
    """Return CPU targets with a complete release at or below manifest version."""
    versions = decode_github_release_versions(payload, manifest)
    return {identifier: set(cpu_versions) for identifier, cpu_versions in versions.items()}


def decode_github_release_test_statuses(
    payload: bytes, manifest: Mapping[str, Any], repo: str
) -> dict[str, dict[str, str]]:
    """Return CI results published with each component's manifest release tag."""
    versions = decode_github_release_test_statuses_by_version(payload, manifest, repo)
    return {
        component["id"]: versions[component["id"]][component["version"]]
        for component in installable_components(manifest)
        if component["version"] in versions.get(component["id"], {})
    }


def decode_github_release_test_statuses_by_version(
    payload: bytes, manifest: Mapping[str, Any], repo: str
) -> dict[str, dict[str, dict[str, str]]]:
    """Return validated CI results keyed by app and published release version."""
    try:
        releases = json.loads(payload.decode("utf-8"))
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("could not decode the published release list") from error
    if not isinstance(releases, list):
        raise ValueError("GitHub returned an invalid release list")
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    expected_path_prefix = f"/{owner}/{name}/actions/runs/"

    by_tag: dict[str, dict[str, Any]] = {}
    for release in releases:
        if (
            isinstance(release, dict)
            and release.get("draft") is not True
            and isinstance(release.get("tag_name"), str)
        ):
            by_tag.setdefault(release["tag_name"], release)
    result: dict[str, dict[str, dict[str, str]]] = {}
    marker = re.compile(r"<!-- commonui-ci-tests:(.*?)-->", re.DOTALL)
    for component in installable_components(manifest):
        for tag, release in by_tag.items():
            version = _release_version_from_tag(tag, component, manifest)
            if version is None or not isinstance(release.get("body"), str):
                continue
            match = marker.search(release["body"])
            if not match:
                continue
            try:
                metadata = json.loads(match.group(1).strip())
            except json.JSONDecodeError:
                continue
            if (
                not isinstance(metadata, dict)
                or metadata.get("schema_version") != 1
                or metadata.get("component") != component["id"]
                or metadata.get("version") != version
                or metadata.get("result") not in {"pending", "success", "failure", "skipped"}
                or not isinstance(metadata.get("url"), str)
            ):
                continue
            url = urlsplit(metadata["url"])
            if (
                url.scheme != "https"
                or url.hostname != "github.com"
                or url.username is not None
                or url.password is not None
                or url.port is not None
                or not url.path.startswith(expected_path_prefix)
                or re.fullmatch(r"[0-9]+", url.path[len(expected_path_prefix) :]) is None
                or url.query
                or url.fragment
            ):
                continue
            result.setdefault(component["id"], {})[version] = {
                "result": metadata["result"],
                "url": metadata["url"],
            }
    return result


def write_manifest_cache(data_home: Path, manifest: Mapping[str, Any]) -> Path:
    path = Path(data_home) / CONFIG_DIRECTORY / "release-components.json"
    payload = (json.dumps(manifest, indent=2, sort_keys=True) + "\n").encode("utf-8")
    _atomic_write(path, payload, 0o644)
    return path


def component_index(manifest: Mapping[str, Any]) -> dict[str, dict[str, Any]]:
    return {component["id"]: component for component in manifest["components"]}


def installable_components(manifest: Mapping[str, Any]) -> list[dict[str, Any]]:
    return sorted(
        (
            component
            for component in manifest["components"]
            if component.get("release")
            and component.get("install") in INSTALLABLE_KINDS
        ),
        key=lambda component: component["id"].casefold(),
    )


def install_order(identifier: str, manifest: Mapping[str, Any]) -> list[str]:
    components = component_index(manifest)
    if identifier not in components:
        raise ValueError(f"unknown component {identifier!r}")
    ordered: list[str] = []
    visiting: set[str] = set()

    def visit(current: str) -> None:
        if current in visiting:
            raise ValueError(f"install dependency cycle includes {current}")
        if current in ordered:
            return
        visiting.add(current)
        for dependency in components[current].get("install_requires", []):
            if dependency not in components:
                raise ValueError(f"{current} requires unknown component {dependency}")
            visit(dependency)
        visiting.remove(current)
        ordered.append(current)

    visit(identifier)
    return ordered


def missing_requirements(
    identifier: str,
    manifest: Mapping[str, Any],
    environ: Mapping[str, str],
    dotenv_path: Path | None,
    configured_roots: Mapping[str, str] | None = None,
    presence: Mapping[str, bool] | None = None,
) -> list[dict[str, str]]:
    """Return missing requirement names/features across install dependencies."""
    components = component_index(manifest)
    presence = (
        environment_presence(environ, dotenv_path)
        if presence is None
        else presence
    )
    configured_roots = configured_roots or {}
    missing: list[dict[str, str]] = []
    seen: set[tuple[str, str, str]] = set()
    for component_id in install_order(identifier, manifest):
        component = components[component_id]
        requirements = component.get("env_requirements", [])
        if not isinstance(requirements, list):
            raise ValueError(f"{component_id} env_requirements must be a list")
        for requirement in requirements:
            if not isinstance(requirement, dict):
                raise ValueError(f"{component_id} has invalid environment metadata")
            name, feature = requirement.get("name"), requirement.get("feature")
            if not isinstance(name, str) or not ENV_NAME_RE.fullmatch(name):
                raise ValueError(f"{component_id} has an invalid environment variable name")
            if not isinstance(feature, str) or not feature:
                raise ValueError(f"{component_id} has an invalid environment feature description")
            source = requirement.get("source", "private-env")
            if source not in {"private-env", "installer"}:
                raise ValueError(f"{component_id} has an invalid environment requirement source")
            available = (
                bool(configured_roots.get(name, "").strip())
                if source == "installer"
                else presence.get(name, False)
            )
            key = (name, feature, component_id)
            if key not in seen and not available:
                missing.append({"name": name, "feature": feature, "component": component_id})
                seen.add(key)
    return missing


def read_installed_state(path: Path) -> dict[str, dict[str, str]]:
    """Read release-helper state without accepting symlinks or malformed entries."""
    path = Path(path)
    if path.is_symlink():
        raise ValueError("installed release state must be a regular file")
    if not path.exists():
        return {}
    if not path.is_file():
        raise ValueError("installed release state must be a regular file")
    try:
        state = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("installed release state is unreadable or invalid") from error
    if not isinstance(state, dict):
        raise ValueError("installed release state must be an object")
    result: dict[str, dict[str, str]] = {}
    for identifier, entry in state.items():
        if not isinstance(identifier, str) or not isinstance(entry, dict):
            continue
        if all(isinstance(entry.get(key), str) for key in ("version", "cpu", "repo")):
            result[identifier] = {key: entry[key] for key in ("version", "cpu", "repo")}
    return result


def read_development_builds(install_dir: Path) -> dict[str, dict[str, Any]]:
    """Read installer-written build provenance without executing installed apps."""
    result: dict[str, dict[str, Any]] = {}
    for identifier in DEVELOPMENT_BUILD_INFO_APPS:
        metadata_path = Path(install_dir) / f"{identifier}.commonui-build-info.json"
        descriptor = -1
        try:
            descriptor = os.open(
                metadata_path,
                os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0),
            )
            with os.fdopen(descriptor, "r", encoding="utf-8") as source:
                descriptor = -1
                if not stat.S_ISREG(os.fstat(source.fileno()).st_mode):
                    continue
                raw_info = source.read(8193)
            if len(raw_info) > 8192:
                continue
            info = json.loads(raw_info)
        except OSError:
            continue
        except (UnicodeError, json.JSONDecodeError, ValueError):
            continue
        finally:
            if descriptor >= 0:
                os.close(descriptor)
        if (
            not isinstance(info, dict)
            or info.get("app_id") != identifier
            or info.get("channel") != "development"
            or not isinstance(info.get("commit"), str)
            or not info.get("commit")
            or len(info["commit"]) > 80
            or not isinstance(info.get("branch"), str)
            or len(info["branch"]) > 120
            or not isinstance(info.get("dirty"), bool)
        ):
            continue
        result[identifier] = {
            "commit": info["commit"],
            "branch": info["branch"],
            "dirty": info["dirty"],
        }
    return result


def development_build_tooltip(info: Mapping[str, Any]) -> str:
    branch = info.get("branch") if isinstance(info.get("branch"), str) else "unknown branch"
    commit = info.get("commit") if isinstance(info.get("commit"), str) else "unknown commit"
    branch = " ".join(branch.split()) or "unknown branch"
    dirty = info.get("dirty") is True
    commit = commit.removesuffix("-dirty")
    short_commit = commit[:12] if commit else "unknown commit"
    tree = "dirty working tree" if dirty else "clean source tree"
    return f"Development build from {branch} ({short_commit}, {tree}). Published releases are checked separately."


def app_status(
    component: Mapping[str, Any],
    installed: Mapping[str, str] | None,
    selected_cpu: str,
    repo: str,
    *,
    development_build: Mapping[str, Any] | None = None,
) -> str:
    if development_build is not None:
        return "Development build"
    if installed is None:
        return "Not installed"
    if installed["version"] != component.get("version"):
        return "Update available"
    if installed["cpu"] != selected_cpu:
        return f"Installed ({installed['cpu']})"
    if installed["repo"] != repo:
        return "Installed from another repo"
    return "Up to date"


def pending_release_message(
    component: Mapping[str, Any],
    published_version: str | None,
    selected_cpu: str,
    *,
    build_in_progress: bool = False,
) -> str | None:
    """Describe a manifest release that is not yet complete in published assets."""
    declared = component.get("version")
    if (
        not isinstance(declared, str)
        or re.fullmatch(r"v0\.0\.(0|[1-9][0-9]*)", declared) is None
    ):
        return None
    declared_sequence = int(declared.removeprefix("v0.0."))
    if published_version is None:
        if build_in_progress:
            return (
                f"Release build in progress: {declared} is being prepared, but no "
                f"complete published release is available for the {selected_cpu} CPU target yet."
            )
        return (
            f"Release not published: {declared} is declared, but no complete published "
            f"release is available for the {selected_cpu} CPU target yet."
        )
    if re.fullmatch(r"v0\.0\.(0|[1-9][0-9]*)", published_version) is None:
        return None
    published_sequence = int(published_version.removeprefix("v0.0."))
    if declared_sequence <= published_sequence:
        return None
    if build_in_progress:
        return (
            f"Release build in progress: {declared} is being prepared; the latest "
            f"complete published release for the {selected_cpu} CPU target is "
            f"{published_version}."
        )
    return (
        f"New release pending: {declared} is declared; the latest complete published "
        f"release for the {selected_cpu} CPU target is {published_version}. The newer release "
        "is not available to install yet."
    )


def _safe_relative_path(value: str, label: str) -> PurePosixPath:
    path = PurePosixPath(value)
    if path.is_absolute() or ".." in path.parts or not path.parts:
        raise ValueError(f"unsafe {label} path in release manifest")
    return path


def component_requires_sync_repo(component: Mapping[str, Any]) -> bool:
    """Return whether launching this component must pass the dotfiles-sync gate."""
    if component.get("id") in SYNC_DEPENDENT_COMPONENT_IDS:
        return True
    requirements = component.get("env_requirements", [])
    if not isinstance(requirements, list):
        return False
    return any(
        isinstance(requirement, Mapping)
        and requirement.get("name") == SYNC_REPO_VARIABLE
        for requirement in requirements
    )


def runtime_environment(component: Mapping[str, Any], data_home: Path) -> list[tuple[str, Path]]:
    values: list[tuple[str, Path]] = []
    for asset in component.get("runtime_assets", []):
        name = asset.get("env")
        if not name:
            continue
        if not isinstance(name, str) or not ENV_NAME_RE.fullmatch(name):
            raise ValueError(f"{component['id']} has an invalid runtime environment variable")
        relative = _safe_relative_path(asset.get("install", ""), "runtime asset")
        path = Path(data_home).joinpath(*relative.parts)
        values.append((name, path))
    return values


def _desktop_quote(value: str) -> str:
    escaped = value.replace("\\", "\\\\").replace('"', '\\"').replace("`", "\\`").replace("$", "\\$")
    return f'"{escaped}"'


def _desktop_exec_argument(value: str) -> str:
    # Freedesktop field codes are special Exec tokens and must remain outside
    # quoted arguments for the desktop shell to expand them reliably.
    if value in {"%f", "%F", "%u", "%U", "%i", "%c", "%k"}:
        return value
    return _desktop_quote(value)


def _parse_desktop_exec(value: str) -> tuple[str, list[str], list[str]]:
    try:
        tokens = shlex.split(value, posix=True)
    except ValueError as error:
        raise ValueError("desktop entry has an invalid Exec line") from error
    if not tokens:
        raise ValueError("desktop entry has an empty Exec line")
    index = 1 if Path(tokens[0]).name == "env" else 0
    environment: list[str] = []
    while index < len(tokens) and "=" in tokens[index] and not tokens[index].startswith("/"):
        name, _, item = tokens[index].partition("=")
        if not DESKTOP_ENV_NAME_RE.fullmatch(name):
            break
        environment.append(f"{name}={item}")
        index += 1
    if index >= len(tokens):
        raise ValueError("desktop entry Exec line has no executable")
    return tokens[index], tokens[index + 1 :], environment


def _desktop_command(value: str) -> tuple[str, list[str], list[str]]:
    executable, arguments, environment = _parse_desktop_exec(value)
    if Path(executable).name == "dotfiles-sync-gate":
        if len(arguments) < 4 or arguments[0] != "--app" or arguments[2] != "--":
            raise ValueError("desktop entry has an invalid dotfiles-sync-gate command")
        return arguments[3], arguments[4:], environment
    return executable, arguments, environment


def _sync_gate_source(launcher_source: Path, apps_root: Path) -> Path | None:
    launcher = Path(launcher_source).resolve(strict=False)
    model_file = Path(__file__).resolve(strict=False)

    def parent(path: Path, depth: int) -> Path | None:
        parents = path.parents
        return parents[depth] if len(parents) > depth else None

    candidates: list[Path] = [
        launcher.parent / GATE_SCRIPT_FILENAME,
        Path(apps_root) / "scripts" / GATE_SCRIPT_FILENAME,
    ]
    for source, depths in ((launcher, (1, 2)), (model_file, (1, 2))):
        for depth in depths:
            base = parent(source, depth)
            if base is not None:
                candidates.append(base / "scripts" / GATE_SCRIPT_FILENAME)
    for candidate in candidates:
        try:
            if not candidate.is_symlink() and candidate.is_file():
                return candidate
        except OSError:
            continue
    return None


def _binary_name(component: Mapping[str, Any], executable: str) -> str:
    artifact_values = component.get("artifacts") or [component.get("artifact")]
    names = [Path(value).name for value in artifact_values if isinstance(value, str) and value]
    preferred = component.get("run_artifact")
    executable_name = Path(executable).name
    if preferred:
        return str(preferred)
    if executable_name in names:
        return executable_name
    if len(names) == 1:
        return names[0]
    raise ValueError(f"cannot match desktop command for {component['id']} to a release binary")


def _rewrite_desktop(
    contents: str,
    wrapper: Path,
    component_id: str,
    desktop_name: str,
    icon_name: str | None = None,
) -> str:
    lines = contents.splitlines()
    group = ""
    rewritten: list[str] = []
    exec_line: str | None = None
    for line in lines:
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            group = stripped
        if group == "[Desktop Entry]" and stripped.startswith("Exec="):
            _, arguments, _ = _desktop_command(stripped[len("Exec=") :])
            exec_line = "Exec=" + _desktop_quote(str(wrapper))
            if arguments:
                exec_line += " " + " ".join(_desktop_exec_argument(argument) for argument in arguments)
            rewritten.append(exec_line)
            continue
        if group == "[Desktop Entry]" and stripped.startswith("TryExec="):
            rewritten.append("TryExec=" + _desktop_quote(str(wrapper)))
            continue
        if (
            icon_name
            and group == "[Desktop Entry]"
            and stripped.startswith("Icon=")
        ):
            rewritten.append("Icon=" + icon_name)
            continue
        rewritten.append(line)
    if exec_line is None:
        raise ValueError(f"{desktop_name} has no Exec key in Desktop Entry")

    result: list[str] = []
    group = ""
    marker_added = False
    for line in rewritten:
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            if group == "[Desktop Entry]" and not marker_added:
                result.append(f"X-CommonUI-Apps-Launcher={component_id}")
                marker_added = True
            group = stripped
        result.append(line)
    if group == "[Desktop Entry]" and not marker_added:
        result.append(f"X-CommonUI-Apps-Launcher={component_id}")
    return "\n".join(result).rstrip() + "\n"


def _atomic_write(path: Path, contents: bytes, mode: int) -> None:
    path = Path(path)
    if (
        not path.is_symlink()
        and path.is_file()
        and path.stat().st_mode & 0o777 == mode
    ):
        try:
            if path.read_bytes() == contents:
                return
        except OSError:
            pass
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, temporary_name = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(contents)
            stream.flush()
            os.fsync(stream.fileno())
        temporary.chmod(mode)
        os.replace(temporary, path)
        directory_fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def _read_versioned_registry(
    path: Path, field: str
) -> tuple[dict[str, Any], Any, bool]:
    """Read a small state registry without making future or damaged data writable."""
    path = Path(path)
    if path.is_symlink():
        return {}, None, False
    if not path.exists():
        return {}, None, True
    if not path.is_file():
        return {}, None, False
    try:
        document = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError):
        return {}, None, False
    if not isinstance(document, dict):
        return {}, None, False
    revision = data_revision(document, "schema_version")
    value = document.get(field)
    return document, value, revision <= 1


def _write_versioned_registry(
    path: Path,
    field: str,
    value: Any,
    *,
    mode: int = 0o600,
) -> bool:
    """Overlay one known registry field while preserving unknown future fields."""
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    lock_path = path.with_name(path.name + ".lock")
    if lock_path.is_symlink():
        return False
    lock_fd = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        document, current, writable = _read_versioned_registry(path, field)
        if not writable:
            return False
        if field in document and type(current) is not type(value):
            return False
        if isinstance(current, dict) and isinstance(value, dict):
            value = {**current, **value}
        updated = dict(document)
        updated.update({"schema_version": 1, field: value})
        if updated == document:
            return True
        _atomic_write(
            path,
            (json.dumps(updated, indent=2, sort_keys=True) + "\n").encode("utf-8"),
            mode,
        )
        return True
    finally:
        fcntl.flock(lock_fd, fcntl.LOCK_UN)
        os.close(lock_fd)


SYSTEMCTL_TIMEOUT_SECONDS = 30
USER_SERVICE_UNITS = (
    "watchlistd.service",
    "watchers.service",
    "mytoolbox.service",
)
SERVICE_COMPONENTS = {
    "watchlistd": "watchlistd.service",
    "watchers": "watchers.service",
    "mytoolbox": "mytoolbox.service",
}
SERVICE_DROPIN_NAME = "99-commonui-apps-launcher.conf"


def _systemd_environment_value(value: str) -> str:
    if any(character in value for character in ("\n", "\r", "\0")):
        raise ValueError("repository paths cannot contain line breaks or NUL characters")
    return value.replace("\\", "\\\\").replace('"', '\\"').replace("%", "%%")


def write_user_service_dropins(
    config_home: Path,
    private_repo: str,
    sync_repo: str,
    userscripts_dir: Path | None = None,
) -> list[Path]:
    """Write idempotent user-service overrides containing only configured paths."""
    private_repo, sync_repo, _ = validate_paths(private_repo, sync_repo, "")
    userscripts_value = ""
    if userscripts_dir is not None:
        userscripts_dir = Path(userscripts_dir).expanduser()
        if not userscripts_dir.is_absolute():
            raise ValueError("WATCHERS_USERSCRIPTS_DIR must be an absolute path")
        userscripts_value = str(userscripts_dir)
    changed: list[Path] = []
    for unit in USER_SERVICE_UNITS:
        lines = ["[Service]"]
        if private_repo:
            lines.append(
                f'Environment="{PRIVATE_REPO_VARIABLE}={_systemd_environment_value(private_repo)}"'
            )
        if sync_repo:
            lines.append(
                f'Environment="{SYNC_REPO_VARIABLE}={_systemd_environment_value(sync_repo)}"'
            )
        if unit == "watchers.service" and userscripts_value:
            lines.append(
                f'Environment="WATCHERS_USERSCRIPTS_DIR={_systemd_environment_value(userscripts_value)}"'
            )
        contents = ("\n".join(lines) + "\n").encode("utf-8")
        path = Path(config_home) / "systemd" / "user" / f"{unit}.d" / SERVICE_DROPIN_NAME
        if not path.is_symlink() and path.is_file():
            try:
                if path.read_bytes() == contents and path.stat().st_mode & 0o777 == 0o600:
                    continue
            except OSError:
                pass
        _atomic_write(path, contents, 0o600)
        changed.append(path)
    return changed


def _service_state(result: Any) -> str:
    output = getattr(result, "stdout", "") or ""
    if isinstance(output, bytes):
        output = output.decode("utf-8", errors="replace")
    lines = [line.strip() for line in str(output).splitlines() if line.strip()]
    return lines[-1].lower() if lines else ""


def _service_needs_restart(result: Any) -> tuple[bool, bool, bool]:
    """Return (restart, was_failed, failed_to_inspect) for an is-active result."""
    state = _service_state(result)
    returncode = getattr(result, "returncode", 1)
    if returncode == 0 or state == "active":
        return True, False, False
    if state == "failed":
        return True, True, False
    if returncode in {3, 4}:
        return False, False, False
    return False, False, True


def _run_systemctl(runner: Any, command: list[str]) -> Any:
    try:
        return runner(
            command,
            check=False,
            capture_output=True,
            text=True,
            timeout=SYSTEMCTL_TIMEOUT_SECONDS,
        )
    except (OSError, subprocess.SubprocessError):
        return subprocess.CompletedProcess(command, 127, stdout="", stderr="")


def _restart_service(
    runner: Any, systemctl: str, unit: str, *, was_failed: bool = False
) -> bool:
    if was_failed:
        _run_systemctl(runner, [systemctl, "--user", "reset-failed", unit])
    restart = _run_systemctl(runner, [systemctl, "--user", "restart", unit])
    return restart.returncode == 0


def reconcile_user_services(
    config_home: Path,
    private_repo: str,
    sync_repo: str,
    userscripts_dir: Path | None = None,
    *,
    runner: Any = subprocess.run,
    systemctl: str | None = None,
) -> str:
    """Reload user systemd and restart active or failed units after changed paths."""
    changed = write_user_service_dropins(config_home, private_repo, sync_repo, userscripts_dir)
    if not changed:
        return "Service paths are already up to date."
    systemctl = shutil.which("systemctl") if systemctl is None else systemctl
    if not systemctl:
        return "Service drop-ins saved; systemctl unavailable."

    reload_result = _run_systemctl(runner, [systemctl, "--user", "daemon-reload"])
    if reload_result.returncode != 0:
        return "Service drop-ins saved; systemd reload failed."

    restarted: list[str] = []
    failed: list[str] = []
    for unit in USER_SERVICE_UNITS:
        active = _run_systemctl(runner, [systemctl, "--user", "is-active", unit])
        should_restart, was_failed, inspect_failed = _service_needs_restart(active)
        if inspect_failed:
            failed.append(unit)
            continue
        if not should_restart:
            continue
        if _restart_service(runner, systemctl, unit, was_failed=was_failed):
            restarted.append(unit)
        else:
            failed.append(unit)
    if failed:
        details = "Could not restart: " + ", ".join(failed) + "."
        if restarted:
            return "Restarted: " + ", ".join(restarted) + ". " + details
        return "Service paths reloaded. " + details
    if restarted:
        return "Systemd reloaded; restarted: " + ", ".join(restarted) + "."
    return "Systemd reloaded; no managed service active."


def service_units_for_installs(
    identifiers: Iterable[str], manifest: Mapping[str, Any]
) -> list[str]:
    """Return affected user service units in dependency installation order."""
    ordered: list[str] = []
    seen: set[str] = set()
    for identifier in identifiers:
        for component_id in install_order(identifier, manifest):
            if component_id not in seen:
                seen.add(component_id)
                ordered.append(component_id)
    return [SERVICE_COMPONENTS[item] for item in ordered if item in SERVICE_COMPONENTS]


def restart_services_for_install(
    identifier: str,
    manifest: Mapping[str, Any],
    *,
    runner: Any = subprocess.run,
    systemctl: str | None = None,
) -> str:
    """Restart active services for the installed app and its binary dependencies."""
    return restart_services_for_installs(
        [identifier], manifest, runner=runner, systemctl=systemctl
    )


def restart_services_for_installs(
    identifiers: Iterable[str],
    manifest: Mapping[str, Any],
    *,
    runner: Any = subprocess.run,
    systemctl: str | None = None,
) -> str:
    """Restart each active service affected by one or more installed apps once."""
    units = service_units_for_installs(identifiers, manifest)
    if not units:
        return "No app services need restarting."
    systemctl = shutil.which("systemctl") if systemctl is None else systemctl
    if not systemctl:
        return "Installed; systemctl unavailable, services not restarted."
    reload_result = _run_systemctl(runner, [systemctl, "--user", "daemon-reload"])
    if reload_result.returncode != 0:
        return "Installed; systemd reload failed."
    restarted: list[str] = []
    failed: list[str] = []
    for unit in units:
        active = _run_systemctl(runner, [systemctl, "--user", "is-active", unit])
        should_restart, was_failed, inspect_failed = _service_needs_restart(active)
        if inspect_failed:
            failed.append(unit)
            continue
        if not should_restart:
            continue
        if _restart_service(runner, systemctl, unit, was_failed=was_failed):
            restarted.append(unit)
        else:
            failed.append(unit)
    if failed:
        details = "Could not restart: " + ", ".join(failed) + "."
        if restarted:
            return "Restarted: " + ", ".join(restarted) + ". " + details
        return "Installed. " + details
    if restarted:
        return "Restarted: " + ", ".join(restarted) + "."
    return "Installed; no affected service was active."


def _load_setup_symlinks_module(apps_root: Path):
    script = Path(apps_root) / "scripts" / "setup_symlinks.py"
    if not script.is_file():
        raise ValueError("setup-symlinks helper is missing from the app checkout")
    spec = importlib.util.spec_from_file_location(
        "commonui_installer_setup_symlinks", script
    )
    if spec is None or spec.loader is None:
        raise ValueError("setup-symlinks helper could not be loaded")
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    try:
        spec.loader.exec_module(module)
    except BaseException:
        sys.modules.pop(spec.name, None)
        raise
    return module


def _plasmoid_source_roots(
    apps_root: Path,
    data_home: Path,
    manifest: Mapping[str, Any] | None = None,
) -> list[Path]:
    roots: list[Path] = []
    manifest_paths = (
        [
            Path(data_home) / CONFIG_DIRECTORY / "release-components.json",
            Path(apps_root) / "release-components.json",
        ]
        if manifest is None
        else []
    )
    if manifest is None:
        for manifest_path in manifest_paths:
            if not manifest_path.is_file() or manifest_path.is_symlink():
                continue
            try:
                manifest = load_manifest(manifest_path)
                break
            except (OSError, ValueError):
                continue
    if manifest is not None:
        try:
            installed = read_installed_state(installed_state_path(Path(data_home)))
        except (OSError, ValueError):
            installed = {}
        components = component_index(manifest)
        for identifier in sorted(installed):
            bundle = components.get(identifier, {}).get("plasmoid_bundle")
            if not isinstance(bundle, dict):
                continue
            install = bundle.get("install")
            if not isinstance(install, str) or not install:
                continue
            try:
                relative = _safe_relative_path(install, "plasmoid bundle")
            except ValueError:
                continue
            root = Path(data_home).joinpath(*relative.parts)
            if root.is_dir() and not root.is_symlink() and root not in roots:
                roots.append(root)
    checkout_root = Path(apps_root)
    if checkout_root.is_dir() and checkout_root not in roots:
        roots.append(checkout_root)
    return roots


class PlasmoidSetupResult(str):
    """Summary text and whether widget links changed during setup."""

    updated: bool
    migration_needs_plasmashell_stop: bool

    def __new__(
        cls,
        message: str,
        *,
        updated: bool,
        migration_needs_plasmashell_stop: bool = False,
    ) -> PlasmoidSetupResult:
        result = super().__new__(cls, message)
        result.updated = updated
        result.migration_needs_plasmashell_stop = migration_needs_plasmashell_stop
        return result


PLASMOID_FINGERPRINTS_FILENAME = "plasmoid-fingerprints.json"


def _read_plasmoid_fingerprints(
    data_home: Path,
) -> tuple[dict[str, str], dict[str, Any], bool]:
    path = Path(data_home) / CONFIG_DIRECTORY / PLASMOID_FINGERPRINTS_FILENAME
    state, fingerprints, writable = _read_versioned_registry(path, "plasmoids")
    if not isinstance(fingerprints, dict):
        return {}, state, writable and not state
    return (
        {
            name: fingerprint
            for name, fingerprint in fingerprints.items()
            if isinstance(name, str)
            and isinstance(fingerprint, str)
            and re.fullmatch(r"[0-9a-f]{64}", fingerprint)
        },
        state,
        writable,
    )


def _plasmoid_fingerprint(source: Path) -> str:
    """Hash package paths and contents without following symlinks."""
    root = Path(source)
    digest = hashlib.sha256()
    ignored_directories = {"__pycache__", ".git", "build", "target", "tests"}
    entries = sorted(
        (
            path
            for path in root.rglob("*")
            if not ignored_directories.intersection(path.relative_to(root).parts)
            and path.suffix.lower() not in {".pyc", ".pyo", ".tmp", ".swp"}
            and not path.name.endswith("~")
        ),
        key=lambda path: path.relative_to(root).as_posix(),
    )
    for path in entries:
        relative = path.relative_to(root).as_posix().encode("utf-8", errors="surrogateescape")
        if path.is_symlink():
            kind = b"L"
            payload = os.readlink(path).encode("utf-8", errors="surrogateescape")
            digest.update(kind)
            digest.update(len(relative).to_bytes(8, "big"))
            digest.update(relative)
            digest.update(len(payload).to_bytes(8, "big"))
            digest.update(payload)
        elif path.is_file():
            digest.update(b"F")
            digest.update(len(relative).to_bytes(8, "big"))
            digest.update(relative)
            file_digest = hashlib.sha256()
            size = 0
            try:
                with path.open("rb") as stream:
                    for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                        size += len(chunk)
                        file_digest.update(chunk)
            except OSError as error:
                raise OSError(f"could not fingerprint Plasma widget file {path}") from error
            digest.update(size.to_bytes(8, "big"))
            digest.update(file_digest.digest())
        elif path.is_dir():
            continue
    return digest.hexdigest()


@dataclass(frozen=True)
class PlasmoidStatus:
    healthy: bool
    auto_fixable: bool
    missing: tuple[str, ...]
    broken: tuple[str, ...]
    stale_links: tuple[str, ...]
    content_changed: tuple[str, ...]
    conflicts: tuple[str, ...]
    foreign_package_roots: tuple[Path, ...]
    warnings: tuple[str, ...]
    summary: str


def _discovered_plasmoid_packages(
    module: Any, source_roots: Iterable[Path]
) -> dict[str, Any]:
    packages: dict[str, Any] = {}
    for root in source_roots:
        for package in module.discover_plasmoid_packages(Path(root)):
            if package.name in packages or package.has_installer:
                continue
            packages[package.name] = package
    return packages


def _plasmoid_metadata_id(package_dir: Path) -> str | None:
    metadata = package_dir / "metadata.json"
    if metadata.is_symlink() or not metadata.is_file():
        return None
    try:
        payload = json.loads(metadata.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError):
        return None
    plugin = payload.get("KPlugin") if isinstance(payload, dict) else None
    plugin_id = plugin.get("Id") if isinstance(plugin, dict) else None
    return plugin_id if isinstance(plugin_id, str) and plugin_id else None


def _resolved_plasmoid_source_roots(
    apps_root: Path,
    data_home: Path,
    *,
    replace_foreign_roots: Iterable[Path] = (),
    manifest: Mapping[str, Any] | None = None,
) -> list[Path]:
    source_roots = _plasmoid_source_roots(
        Path(apps_root), Path(data_home), manifest=manifest
    )
    for root in replace_foreign_roots:
        repo_root = Path(root)
        if (repo_root / "plasmoids").is_dir() and repo_root not in source_roots:
            source_roots.append(repo_root)
    return source_roots


def _current_plasmoid_fingerprints(
    module: Any, source_roots: Iterable[Path]
) -> dict[str, str]:
    roots = [Path(root) for root in source_roots]
    sdk_requirements: set[bytes] = set()
    for root in roots:
        marker = root / "commonui-sdk.required"
        if marker.is_symlink():
            raise ValueError(f"invalid CommonUI SDK marker: {marker}")
        if marker.is_file():
            sdk_requirements.add(marker.read_bytes().strip())

    fingerprints: dict[str, str] = {}
    for name, package in _discovered_plasmoid_packages(module, roots).items():
        fingerprint = _plasmoid_fingerprint(package.source)
        if sdk_requirements:
            digest = hashlib.sha256(bytes.fromhex(fingerprint))
            digest.update(b"\0commonui-sdk.required\0")
            for requirement in sorted(sdk_requirements):
                digest.update(len(requirement).to_bytes(8, "big"))
                digest.update(requirement)
            fingerprint = digest.hexdigest()
        fingerprints[name] = fingerprint
    return fingerprints


def inspect_plasmoids(
    *,
    apps_root: Path,
    data_home: Path,
    config_home: Path | None = None,
    replace_foreign_roots: Iterable[Path] = (),
    manifest: Mapping[str, Any] | None = None,
) -> PlasmoidStatus:
    """Inspect widget links and content fingerprints without modifying disk."""
    module = _load_setup_symlinks_module(Path(apps_root))
    data_dir = Path(data_home)
    resolved_config = xdg_config_home() if config_home is None else Path(config_home)
    source_roots = _resolved_plasmoid_source_roots(
        Path(apps_root),
        data_dir,
        replace_foreign_roots=replace_foreign_roots,
        manifest=manifest,
    )
    previous_fingerprints, _fingerprint_state, fingerprints_writable = (
        _read_plasmoid_fingerprints(data_dir)
    )
    fingerprints = _current_plasmoid_fingerprints(module, source_roots)
    packages = _discovered_plasmoid_packages(module, source_roots)
    report = module.setup_symlinks_for_roots(
        source_roots,
        data_home=data_dir,
        config_home=resolved_config,
        kinds=("plasmoids",),
        dry_run=True,
        replace_foreign_roots=tuple(Path(root) for root in replace_foreign_roots),
        report_conflicts=True,
    )
    outcomes_by_dest = {outcome.destination: outcome for outcome in report.outcomes}
    plasmoids_dir = data_dir / "plasma" / "plasmoids"
    missing: list[str] = []
    broken: list[str] = []
    stale_links: list[str] = []
    content_changed: list[str] = []
    conflicts: list[str] = []
    foreign_roots: list[Path] = []

    for name, package in sorted(packages.items()):
        dest = plasmoids_dir / name
        if not os.path.lexists(dest):
            missing.append(name)
            continue
        if dest.is_symlink() and not dest.exists():
            broken.append(name)
            continue
        if not dest.is_symlink():
            conflicts.append(name)
            continue
        resolved_dest = dest.resolve()
        resolved_source = package.source.resolve()
        if resolved_dest != resolved_source:
            outcome = outcomes_by_dest.get(dest)
            if outcome is not None and outcome.status in {"would-relink", "would-migrate"}:
                stale_links.append(name)
            else:
                conflicts.append(name)
                if _plasmoid_metadata_id(resolved_dest) == name:
                    root_candidate = (
                        resolved_dest.parent.parent
                        if resolved_dest.parent.name == "plasmoids"
                        else resolved_dest.parent
                    )
                    if root_candidate not in foreign_roots:
                        foreign_roots.append(root_candidate)
            continue
        if previous_fingerprints.get(name) != fingerprints.get(name):
            content_changed.append(name)

    other_updates = False
    changed_statuses = {
        "linked",
        "relinked",
        "migrated",
        "installed",
        "would-link",
        "would-relink",
        "would-migrate",
        "would-install",
    }
    for outcome in report.outcomes:
        if outcome.kind == "plasmoid":
            continue
        if outcome.status in changed_statuses:
            other_updates = True
        elif outcome.status == "conflict":
            name = outcome.destination.name
            if name not in conflicts:
                conflicts.append(name)

    warnings = [
        warning
        for warning in report.warnings
        if "package installer skipped" not in warning
    ]
    for outcome in report.outcomes:
        if outcome.detail and "package installer skipped" not in outcome.detail:
            warnings.append(outcome.detail)

    auto_fixable = bool(
        missing or broken or stale_links or content_changed or other_updates
    )
    healthy = (
        not auto_fixable
        and not conflicts
        and not warnings
        and fingerprints_writable
    )
    parts: list[str] = []
    if missing:
        parts.append("missing: " + ", ".join(missing))
    if broken:
        parts.append("broken links: " + ", ".join(broken))
    outdated = [*stale_links, *content_changed]
    if outdated:
        parts.append("out of date: " + ", ".join(outdated))
    elif other_updates:
        parts.append("shared QML links need updating")
    if conflicts:
        parts.append("conflicts: " + ", ".join(conflicts))
    if not fingerprints_writable:
        parts.append("plasmoid fingerprint registry is unreadable or newer")
    if warnings and not conflicts:
        parts.append("; ".join(dict.fromkeys(warnings)))
    summary = (
        "Plasma widgets are up to date."
        if healthy
        else "Plasma widgets need attention — " + "; ".join(parts) + "."
    )
    return PlasmoidStatus(
        healthy=healthy,
        auto_fixable=auto_fixable,
        missing=tuple(missing),
        broken=tuple(broken),
        stale_links=tuple(stale_links),
        content_changed=tuple(content_changed),
        conflicts=tuple(conflicts),
        foreign_package_roots=tuple(foreign_roots),
        warnings=tuple(dict.fromkeys(warnings)),
        summary=summary,
    )


def setup_plasmoids(
    *,
    apps_root: Path,
    data_home: Path,
    config_home: Path | None = None,
    dry_run: bool = False,
    replace_foreign_roots: Iterable[Path] = (),
    manifest: Mapping[str, Any] | None = None,
) -> PlasmoidSetupResult:
    """Link bundled widget versions first, then packages from the checkout."""
    module = _load_setup_symlinks_module(Path(apps_root))
    data_dir = Path(data_home)
    source_roots = _resolved_plasmoid_source_roots(
        Path(apps_root),
        data_dir,
        replace_foreign_roots=replace_foreign_roots,
        manifest=manifest,
    )
    previous_fingerprints, _fingerprint_state, fingerprints_writable = (
        _read_plasmoid_fingerprints(data_dir)
    )
    fingerprints = _current_plasmoid_fingerprints(module, source_roots)
    changed_fingerprints = {
        name
        for name, fingerprint in fingerprints.items()
        if previous_fingerprints.get(name) != fingerprint
    }
    broken_healed: list[str] = []
    if not dry_run:
        plasmoids_dir = data_dir / "plasma" / "plasmoids"
        for name in _discovered_plasmoid_packages(module, source_roots):
            dest = plasmoids_dir / name
            if dest.is_symlink() and not dest.exists():
                dest.unlink()
                broken_healed.append(name)
    try:
        report = module.setup_symlinks_for_roots(
            source_roots,
            data_home=data_dir,
            config_home=xdg_config_home() if config_home is None else Path(config_home),
            kinds=("plasmoids",),
            dry_run=dry_run,
            replace_foreign_roots=tuple(Path(root) for root in replace_foreign_roots),
        )
    except module.SetupSymlinkError as error:
        if not str(error).startswith("refusing to change runtime links:"):
            raise
        return PlasmoidSetupResult(f"Plasma widgets blocked: {error}", updated=False)
    reports = [report]
    outcomes = [outcome for report in reports for outcome in report.outcomes]
    warnings = [warning for report in reports for warning in report.warnings]
    warnings.extend(outcome.detail for outcome in outcomes if outcome.detail)
    changed_statuses = {
        "linked",
        "relinked",
        "migrated",
        "installed",
        "would-link",
        "would-relink",
        "would-migrate",
        "would-install",
    }
    changed_outcomes = [outcome for outcome in outcomes if outcome.status in changed_statuses]
    unchanged_names = {
        outcome.destination.name
        for outcome in outcomes
        if outcome.kind == "plasmoid" and outcome.status == "unchanged"
    }
    content_updates = changed_fingerprints & unchanged_names
    updated = len(changed_outcomes) + len(content_updates)
    unchanged = sum(
        (outcome.kind != "plasmoid" and outcome.status == "unchanged")
        or (
            outcome.kind == "plasmoid"
            and outcome.status == "unchanged"
            and outcome.destination.name not in content_updates
        )
        for outcome in outcomes
    )
    migration_needs_plasmashell_stop = any(
        outcome.status == "skipped-plasmashell-running" for outcome in outcomes
    )
    non_blocking_details = {
        outcome.detail
        for outcome in outcomes
        if outcome.kind == "plasma-config"
        and outcome.status == "skipped-symlink"
        and outcome.detail
    }
    blocking_warnings = [
        warning
        for warning in warnings
        if "package installer skipped" not in warning
        and warning not in non_blocking_details
    ]
    if not dry_run and not blocking_warnings and fingerprints_writable:
        fingerprint_path = (
            data_dir / CONFIG_DIRECTORY / PLASMOID_FINGERPRINTS_FILENAME
        )
        try:
            written = _write_versioned_registry(
                fingerprint_path,
                "plasmoids",
                fingerprints,
            )
            if not written:
                warnings.append("newer fingerprints preserved")
        except OSError as error:
            warnings.append(f"could not save widget fingerprints: {error}")
    elif not dry_run and not fingerprints_writable:
        warnings.append("newer or damaged fingerprints preserved")
    if updated and dry_run:
        message = f"Plasma widgets: {updated} would update, {unchanged} unchanged."
    elif updated:
        message = f"Plasma widgets: {updated} updated, {unchanged} unchanged."
    else:
        message = f"Plasma widgets up to date ({unchanged} unchanged)."
    if broken_healed:
        message += f" Repaired broken links: {', '.join(sorted(broken_healed))}."
    if warnings:
        message += " " + "; ".join(warnings)
    return PlasmoidSetupResult(
        message,
        updated=bool(updated and not dry_run),
        migration_needs_plasmashell_stop=migration_needs_plasmashell_stop,
    )


def write_app_wrapper(
    path: Path,
    *,
    app_id: str,
    binary: Path,
    launcher: Path,
    data_home: Path,
    runtime_env: list[tuple[str, Path]],
    desktop_env: list[str],
    require_sync: bool = False,
) -> None:
    command = [
        "/usr/bin/env",
        "/usr/bin/python3",
        str(launcher),
    ]
    if require_sync:
        command.append("--require-sync")
    command.extend(
        [
            "--data-home",
            str(Path(data_home).expanduser().resolve(strict=False)),
            "--app",
            app_id,
            "--binary",
            str(binary),
        ]
    )
    for name, value in runtime_env:
        command.extend(("--runtime-env", f"{name}={value}"))
    for assignment in desktop_env:
        command.extend(("--environment", assignment))
    quoted = " ".join(shlex.quote(part) for part in command)
    wrapper = (
        f"#!/bin/sh\n# commonui-app-launcher: {app_id}\nexec {quoted} -- \"$@\"\n"
    )
    _atomic_write(path, wrapper.encode(), 0o755)


def _desktop_icon_name(contents: str) -> str | None:
    in_entry = False
    for line in contents.splitlines():
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            in_entry = stripped == "[Desktop Entry]"
        elif in_entry and stripped.startswith("Icon="):
            value = stripped[len("Icon=") :].strip()
            return value if value and not Path(value).is_absolute() else None
    return None


def _desktop_entry_marker(path: Path) -> str | None:
    try:
        if path.is_symlink() or not path.is_file():
            return None
        group = ""
        for line in path.read_text(encoding="utf-8").splitlines():
            stripped = line.strip()
            if stripped.startswith("[") and stripped.endswith("]"):
                group = stripped
            elif group == "[Desktop Entry]" and stripped.startswith(
                "X-CommonUI-Apps-Launcher="
            ):
                marker = stripped.split("=", 1)[1].strip()
                return marker if COMPONENT_ID_RE.fullmatch(marker) else None
    except (OSError, UnicodeError):
        return None
    return None


def _desktop_destination_replaceable(
    destination: Path,
    *,
    app_id: str,
    template: Path,
) -> bool:
    if not os.path.lexists(destination):
        return True
    if destination.is_symlink():
        try:
            target = destination.resolve(strict=False)
            if target == template.resolve(strict=False):
                return True
            # Older monorepo checkouts exposed app templates at
            # <checkout>/apps/<app-id>/<desktop-name>.desktop. When that
            # checkout is removed, the canonical XDG entry becomes a broken
            # symlink and cannot carry our ownership marker. Recognize this
            # exact legacy template layout so the release installer can
            # replace it with its generated, launcher-managed desktop file.
            if (
                target.name == template.name
                and target.parent.name == app_id
                and target.parent.parent.name == "apps"
            ):
                return True
            return _desktop_entry_marker(target) == app_id
        except OSError:
            return False
    return _desktop_entry_marker(destination) == app_id


def _copy_matching_icon(
    component_dir: Path,
    icon_name: str | None,
    data_home: Path,
    app_id: str,
) -> tuple[str | None, Path | None, bool]:
    if not icon_name or Path(icon_name).name != icon_name:
        return None, None, False
    matches = sorted(
        (
            path
            for path in component_dir.rglob("*")
            if path.stem == icon_name
            and path.suffix.lower() in {".svg", ".png"}
            and not path.is_symlink()
            and path.is_file()
        ),
        key=lambda path: (path.suffix.lower() != ".svg", path.as_posix()),
    )
    had_error = False
    for source in matches:
        destination_folder = "scalable" if source.suffix.lower() == ".svg" else "256x256"
        target = (
            Path(data_home)
            / "icons"
            / "hicolor"
            / destination_folder
            / "apps"
            / f"commonui-{app_id}-{source.name}"
        )
        try:
            _atomic_write(target, source.read_bytes(), 0o644)
        except OSError:
            had_error = True
            continue
        return str(target), target, had_error
    return None, None, had_error


def _desktop_icon_registry(
    path: Path,
) -> tuple[set[str], dict[str, Any], bool]:
    state, icons, writable = _read_versioned_registry(path, "icons")
    if not isinstance(icons, list):
        return set(), state, writable and not state
    result: set[str] = set()
    for value in icons:
        if not isinstance(value, str):
            continue
        relative = PurePosixPath(value)
        if (
            not relative.is_absolute()
            and ".." not in relative.parts
            and relative.parts[:2] == ("icons", "hicolor")
        ):
            result.add(relative.as_posix())
    return result, state, writable


def sync_desktop_entries(
    *,
    manifest: Mapping[str, Any],
    apps_root: Path,
    data_home: Path,
    install_dir: Path,
    installed: Mapping[str, Mapping[str, str]],
    launcher_source: Path,
) -> list[Path]:
    """Generate per-user wrappers and desktop entries for installed apps."""
    apps_root, data_home, install_dir = map(Path, (apps_root, data_home, install_dir))
    launcher = data_home / CONFIG_DIRECTORY / "launch_app.py"
    _atomic_write(launcher, Path(launcher_source).read_bytes(), 0o755)
    gate_source = _sync_gate_source(launcher_source, apps_root)
    if gate_source is not None:
        _atomic_write(
            data_home / CONFIG_DIRECTORY / GATE_SCRIPT_FILENAME,
            gate_source.read_bytes(),
            0o755,
        )
    else:
        components_for_gate = component_index(manifest)
        if any(
            app_id in components_for_gate
            and components_for_gate[app_id].get("install") == "binary"
            and component_requires_sync_repo(components_for_gate[app_id])
            for app_id in installed
        ):
            raise ValueError("dotfiles-sync gate helper is missing from the app checkout")
    desktop_dir = data_home / "applications"
    wrapper_dir = data_home / CONFIG_DIRECTORY / "wrappers"
    icon_registry_path = data_home / CONFIG_DIRECTORY / "desktop-icons.json"
    previous_icons, _icon_registry_state, icon_registry_writable = (
        _desktop_icon_registry(icon_registry_path)
    )
    current_icons: set[str] = set()
    components = component_index(manifest)
    outputs: list[Path] = []
    expected_desktops: set[Path] = set()
    expected_wrappers: set[Path] = set()
    failed_app_ids: set[str] = set()
    icon_failed_app_ids: set[str] = set()

    for app_id in sorted(installed):
        component = components.get(app_id)
        if not component or component.get("install") != "binary":
            continue
        component_path = _safe_relative_path(component.get("path", ""), "component")
        component_dir = apps_root.joinpath(*component_path.parts)
        if not component_dir.is_dir():
            failed_app_ids.add(app_id)
            continue
        for template in sorted(component_dir.glob("*.desktop")):
            if template.is_symlink() or not template.is_file():
                failed_app_ids.add(app_id)
                continue
            try:
                contents = template.read_text(encoding="utf-8")
                in_entry = False
                exec_value: str | None = None
                for line in contents.splitlines():
                    stripped = line.strip()
                    if stripped.startswith("[") and stripped.endswith("]"):
                        in_entry = stripped == "[Desktop Entry]"
                    elif in_entry and stripped.startswith("Exec="):
                        exec_value = stripped[len("Exec=") :]
                        break
                if exec_value is None:
                    failed_app_ids.add(app_id)
                    continue
                executable, _desktop_args, desktop_env = _desktop_command(exec_value)
                template_uses_gate = Path(_parse_desktop_exec(exec_value)[0]).name == "dotfiles-sync-gate"
                release_repo = installed[app_id].get("repo", "")
                repo_parts = release_repo.split("/", 1)
                if (
                    REPO_RE.fullmatch(release_repo)
                    and len(repo_parts) == 2
                    and all(part not in {".", ".."} for part in repo_parts)
                ):
                    desktop_env = [
                        assignment
                        for assignment in desktop_env
                        if not assignment.startswith("DOTFILES_RELEASE_REPO=")
                    ]
                    desktop_env.append(f"DOTFILES_RELEASE_REPO={release_repo}")
                binary = install_dir / _binary_name(component, executable)
                if not binary.is_file() or binary.is_symlink():
                    failed_app_ids.add(app_id)
                    continue
                desktop_output = desktop_dir / template.name
                # Use the app's own canonical desktop ID. KDE matches Wayland
                # app_id/X11 WM_CLASS against this filename; a namespaced copy
                # splits a pinned launcher from its window into two icons.
                if not _desktop_destination_replaceable(
                    desktop_output, app_id=app_id, template=template
                ):
                    failed_app_ids.add(app_id)
                    continue
                wrapper_name = f"{app_id}-{template.stem}"
                wrapper = wrapper_dir / wrapper_name
                icon_name, icon_path, icon_failed = _copy_matching_icon(
                    component_dir, _desktop_icon_name(contents), data_home, app_id
                )
                if icon_failed:
                    icon_failed_app_ids.add(app_id)
                if icon_path is not None:
                    current_icons.add(icon_path.relative_to(data_home).as_posix())
                rendered = _rewrite_desktop(
                    contents, wrapper, app_id, template.name, icon_name
                )
                write_app_wrapper(
                    wrapper,
                    app_id=app_id,
                    binary=binary,
                    launcher=launcher,
                    data_home=data_home,
                    runtime_env=runtime_environment(component, data_home),
                    desktop_env=desktop_env,
                    require_sync=(
                        component_requires_sync_repo(component) or template_uses_gate
                    ),
                )
                # KDE's launcher authorization check requires a desktop file outside
                # its recognized XDG application locations to be executable. Mark
                # generated user launchers executable as well so custom XDG_DATA_HOME
                # values and pinned launchers continue to work after install/update.
                _atomic_write(desktop_output, rendered.encode(), 0o755)
                outputs.append(desktop_output)
                expected_desktops.add(desktop_output)
                expected_wrappers.add(wrapper)
            except (OSError, UnicodeError, ValueError):
                failed_app_ids.add(app_id)
                continue

    # Older installers may see app ids written by a newer release manifest.
    # Keep their launchers and wrappers until a build that knows the component
    # can reconcile them.
    managed_ids = set(components)
    for app_id in managed_ids:
        if app_id in failed_app_ids:
            continue
        for stale in desktop_dir.glob(f"commonui-{app_id}-*.desktop"):
            if stale not in expected_desktops and not stale.is_symlink() and stale.is_file():
                stale.unlink()
        for stale in wrapper_dir.glob(f"{app_id}-*"):
            if stale not in expected_wrappers and not stale.is_symlink() and stale.is_file():
                stale.unlink()
    if desktop_dir.is_dir() and not desktop_dir.is_symlink():
        for stale in desktop_dir.glob("*.desktop"):
            if stale in expected_desktops or stale.is_symlink() or not stale.is_file():
                continue
            marker = _desktop_entry_marker(stale)
            if (
                marker
                and marker not in failed_app_ids
                and marker in components
            ):
                stale.unlink()

    if wrapper_dir.is_dir() and not wrapper_dir.is_symlink():
        for stale in wrapper_dir.iterdir():
            if stale in expected_wrappers or stale.is_symlink() or not stale.is_file():
                continue
            try:
                lines = stale.read_text(encoding="utf-8").splitlines()[:2]
            except (OSError, UnicodeDecodeError):
                continue
            marker = next(
                (
                    line.partition(":")[2].strip()
                    for line in lines
                    if line.startswith("# commonui-app-launcher:")
                ),
                "",
            )
            if (
                marker
                and marker not in failed_app_ids
                and marker in components
                and COMPONENT_ID_RE.fullmatch(marker)
            ):
                stale.unlink()

    preserved_icon_ids = failed_app_ids | icon_failed_app_ids
    retained_icons = {
        icon
        for icon in previous_icons
        if any(
            Path(icon).name.startswith(f"commonui-{app_id}-")
            for app_id in preserved_icon_ids
        )
        or not any(
            Path(icon).name.startswith(f"commonui-{app_id}-")
            for app_id in components
        )
    }
    if icon_registry_writable:
        for stale_icon in previous_icons - current_icons - retained_icons:
            target = data_home / Path(stale_icon)
            if not target.is_symlink() and target.is_file():
                target.unlink()
        _write_versioned_registry(
            icon_registry_path,
            "icons",
            sorted(current_icons | retained_icons),
        )
    return outputs


def install_command(
    *,
    python: str,
    release_script: Path,
    manifest_path: Path,
    repo: str,
    downloads_root: Path,
    install_dir: Path,
    data_home: Path,
    app_id: str,
    cpu: str,
    release_version: str | None = None,
) -> list[str]:
    """Build the public CLI command without invoking a shell."""
    command = [
        python,
        str(release_script),
        "--manifest",
        str(manifest_path),
        "--repo",
        repo,
        "--downloads-root",
        str(downloads_root),
        "install",
        "--app",
        app_id,
        "--cpu",
        cpu,
        "--install-dir",
        str(install_dir),
        "--data-dir",
        str(data_home),
    ]
    if release_version is not None:
        command.extend(("--release-version", release_version))
    return command


class ReleaseBackend:
    """Thin injectable boundary around the public release installer command."""

    def __init__(
        self,
        *,
        python: str,
        release_script: Path,
        manifest_path: Path,
        repo: str,
        downloads_root: Path,
        install_dir: Path,
        data_home: Path,
    ) -> None:
        self.options = {
            "python": python,
            "release_script": Path(release_script),
            "manifest_path": Path(manifest_path),
            "repo": repo,
            "downloads_root": Path(downloads_root),
            "install_dir": Path(install_dir),
            "data_home": Path(data_home),
        }

    def command(
        self, app_id: str, cpu: str, release_version: str | None = None
    ) -> list[str]:
        return install_command(
            app_id=app_id, cpu=cpu, release_version=release_version, **self.options
        )

    def install(
        self,
        app_id: str,
        cpu: str,
        runner: Any,
        release_version: str | None = None,
    ) -> Any:
        """Run the exact public CLI command through an injectable process runner."""
        return runner(self.command(app_id, cpu, release_version), check=True)


def execute_login_update_check(
    *,
    repo: str,
    data_home: str | Path | None = None,
) -> int:
    """Run the headless login update check and return a process exit code."""
    try:
        if data_home:
            resolved_data_home = Path(data_home).expanduser()
            if not resolved_data_home.is_absolute():
                raise ValueError("--data-home must be an absolute path")
        else:
            resolved_data_home = xdg_data_home()
        result = run_login_update_check(repo=repo, data_home=resolved_data_home)
    except (OSError, ValueError) as error:
        print(
            f"commonui-installer: login update check failed: {error}",
            file=sys.stderr,
        )
        return 1
    if result.get("notification") and not result.get("notified"):
        print(
            "commonui-installer: could not show the update notification",
            file=sys.stderr,
        )
    return 0


def login_check_main(argv: list[str] | None = None) -> int:
    """Stdlib-only CLI entry point for --check-updates-after-login."""
    import argparse

    parser = argparse.ArgumentParser(
        description="Check published CommonUI releases once and exit"
    )
    parser.add_argument(
        "--repo", default=os.environ.get("COMMONUI_APPS_REPO", DEFAULT_REPO)
    )
    parser.add_argument("--data-home", help="Override XDG_DATA_HOME for this check")
    parser.add_argument(
        "--check-updates-after-login",
        action="store_true",
        help="Check published releases once, notify about updates, and exit",
    )
    args = parser.parse_args(argv)
    return execute_login_update_check(repo=args.repo, data_home=args.data_home)


if __name__ == "__main__":
    raise SystemExit(login_check_main())
