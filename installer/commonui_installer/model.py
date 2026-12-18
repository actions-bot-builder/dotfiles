"""Configuration, release status, and desktop entry helpers.

This module intentionally handles only environment-variable presence. Secret
values from a private `.env` file are never returned to the caller.
"""

from __future__ import annotations

import base64
import fcntl
import hashlib
import importlib.util
import json
import os
import re
import shlex
import shutil
import subprocess
import stat
import sys
import tempfile
from string import Formatter
from pathlib import Path, PurePosixPath
from typing import Any, Iterable, Mapping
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
CONFIG_FILENAME = "config.json"
INSTALLED_FILENAME = "installed.json"
ENV_NAME_RE = re.compile(r"^[A-Z_][A-Z0-9_]*$")
DESKTOP_ENV_NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
COMPONENT_ID_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_-]*$")
REPO_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")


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


def load_config(path: Path) -> dict[str, str]:
    """Read the launcher's path-only config. Reject symlinks and extra fields."""
    path = Path(path)
    if not path.exists():
        return {name: "" for name in PATH_VARIABLES}
    if path.is_symlink() or not path.is_file():
        raise ValueError("launcher config must be a regular file")
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError("launcher config is unreadable or invalid") from error
    if not isinstance(payload, dict) or not set(payload).issubset(PATH_VARIABLES):
        raise ValueError("launcher config may contain only repository paths")
    if any(not isinstance(payload.get(name, ""), str) for name in PATH_VARIABLES):
        raise ValueError("launcher config has an invalid repository path")
    roots = validate_paths(
        payload.get(PRIVATE_REPO_VARIABLE, ""),
        payload.get(SYNC_REPO_VARIABLE, ""),
        payload.get(ZETTELKASTEN_DIRECTORY_VARIABLE, ""),
    )
    return dict(zip(PATH_VARIABLES, roots, strict=True))


def save_config(
    path: Path,
    private_repo: str,
    sync_repo: str = "",
    zettelkasten_dir: str = "",
) -> None:
    """Atomically store only the selected app data paths, with user-only permissions."""
    path = Path(path)
    private_repo, sync_repo, zettelkasten_dir = validate_paths(
        private_repo, sync_repo, zettelkasten_dir
    )
    path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
    if path.is_symlink():
        raise ValueError("launcher config must not be a symlink")
    payload = (
        json.dumps(
            {
                PRIVATE_REPO_VARIABLE: private_repo,
                SYNC_REPO_VARIABLE: sync_repo,
                ZETTELKASTEN_DIRECTORY_VARIABLE: zettelkasten_dir,
            },
            indent=2,
        )
        + "\n"
    ).encode()
    fd, temporary_name = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "wb") as stream:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        temporary.chmod(0o600)
        os.replace(temporary, path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def _parse_dotenv_value(raw: str) -> bool | None:
    """Return whether a dotenv assignment is nonempty, never its value."""
    value = raw.strip()
    if not value:
        return False
    quote = value[0]
    if quote in {"'", '"'}:
        if len(value) < 2 or value[-1] != quote:
            return None
        return bool(value[1:-1].strip())
    return True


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
    except (OSError, json.JSONDecodeError) as error:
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
        if "release" in component and not isinstance(component["release"], bool):
            raise ValueError(f"release manifest has invalid release metadata for {identifier}")
    return manifest


def github_manifest_url(repo: str) -> str:
    """Return the public GitHub Contents API URL for the release manifest."""
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    return f"https://api.github.com/repos/{owner}/{name}/contents/release-components.json"


def github_releases_url(repo: str, page: int = 1) -> str:
    """Return the paged public Releases API URL used to verify published assets."""
    if page < 1:
        raise ValueError("release page number must be positive")
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    return f"https://api.github.com/repos/{owner}/{name}/releases?per_page=100&page={page}"


def github_next_page_url(link_header: str) -> str | None:
    """Return GitHub's rel=next URL from an HTTP Link header, if present."""
    for entry in link_header.split(","):
        if 'rel="next"' not in entry and "rel=next" not in entry:
            continue
        start = entry.find("<")
        end = entry.find(">", start + 1)
        if start >= 0 and end > start + 1:
            candidate = entry[start + 1 : end]
            parsed = urlsplit(candidate)
            path_match = re.fullmatch(
                r"/repos/([A-Za-z0-9_.-]+)/([A-Za-z0-9_.-]+)/releases",
                parsed.path,
            )
            if (
                parsed.scheme == "https"
                and parsed.hostname == "api.github.com"
                and parsed.username is None
                and parsed.password is None
                and parsed.port is None
                and path_match is not None
                and not any(part in {".", ".."} for part in path_match.groups())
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


def expected_release_assets(component: Mapping[str, Any], cpu: str) -> set[str]:
    identifier = component.get("id")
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
        if asset.get("archive"):
            name = Path(str(asset.get("source", ""))).name
        else:
            name = Path(str(asset.get("install", ""))).as_posix().replace("/", "-")
        if name:
            names.add(f"{identifier}-{cpu}-runtime-{name}")
    if not names:
        raise ValueError(f"release manifest has no installable assets for {identifier}")
    return names


def decode_github_releases_response(
    payload: bytes, manifest: Mapping[str, Any]
) -> dict[str, set[str]]:
    """Return CPU targets whose manifest tag has all required binary/runtime assets."""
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
        by_tag[tag] = names

    available: dict[str, set[str]] = {}
    cpus = [cpu for cpu in manifest.get("cpu_targets", {}) if cpu != "native"]
    for component in installable_components(manifest):
        names = by_tag.get(release_tag(component, manifest), set())
        present = {
            cpu for cpu in cpus if expected_release_assets(component, cpu).issubset(names)
        }
        available[component["id"]] = present
    return available


def decode_github_release_test_statuses(
    payload: bytes, manifest: Mapping[str, Any], repo: str
) -> dict[str, dict[str, str]]:
    """Return CI results published with each component's exact release tag."""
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

    by_tag = {
        release["tag_name"]: release
        for release in releases
        if isinstance(release, dict)
        and release.get("draft") is not True
        and isinstance(release.get("tag_name"), str)
    }
    result: dict[str, dict[str, str]] = {}
    marker = re.compile(r"<!-- commonui-ci-tests:(.*?)-->", re.DOTALL)
    for component in installable_components(manifest):
        release = by_tag.get(release_tag(component, manifest))
        if not isinstance(release, dict) or not isinstance(release.get("body"), str):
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
            or metadata.get("version") != component.get("version")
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
        result[component["id"]] = {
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
            if component.get("release") and component.get("install") == "binary"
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
) -> list[dict[str, str]]:
    """Return missing requirement names/features across install dependencies."""
    components = component_index(manifest)
    presence = environment_presence(environ, dotenv_path)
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
    if not path.exists():
        return {}
    if path.is_symlink() or not path.is_file():
        raise ValueError("installed release state must be a regular file")
    try:
        state = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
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


def app_status(
    component: Mapping[str, Any],
    installed: Mapping[str, str] | None,
    selected_cpu: str,
    repo: str,
) -> str:
    if installed is None:
        return "Not installed"
    if installed["version"] != component.get("version"):
        return "Update available"
    if installed["cpu"] != selected_cpu:
        return f"Installed ({installed['cpu']})"
    if installed["repo"] != repo:
        return "Installed from another repo"
    return "Up to date"


def _safe_relative_path(value: str, label: str) -> PurePosixPath:
    path = PurePosixPath(value)
    if path.is_absolute() or ".." in path.parts or not path.parts:
        raise ValueError(f"unsafe {label} path in release manifest")
    return path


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
    index = 1 if tokens[0] == "env" else 0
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
            _, arguments, _ = _parse_desktop_exec(stripped[len("Exec=") :])
            exec_line = "Exec=" + _desktop_quote(str(wrapper))
            if arguments:
                exec_line += " " + " ".join(_desktop_exec_argument(argument) for argument in arguments)
            rewritten.append(exec_line)
            continue
        if group == "[Desktop Entry]" and stripped.startswith("TryExec="):
            rewritten.append("TryExec=" + _desktop_quote(str(wrapper)))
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
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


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
        lines = [
            "[Service]",
            f'Environment="{PRIVATE_REPO_VARIABLE}={_systemd_environment_value(private_repo)}"',
            f'Environment="{SYNC_REPO_VARIABLE}={_systemd_environment_value(sync_repo)}"',
        ]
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


def reconcile_user_services(
    config_home: Path,
    private_repo: str,
    sync_repo: str,
    userscripts_dir: Path | None = None,
    *,
    runner: Any = subprocess.run,
    systemctl: str | None = None,
) -> str:
    """Reload user systemd and restart only active units after changed paths."""
    changed = write_user_service_dropins(config_home, private_repo, sync_repo, userscripts_dir)
    if not changed:
        return "User service paths are already up to date."
    systemctl = shutil.which("systemctl") if systemctl is None else systemctl
    if not systemctl:
        return "Saved service path drop-ins; systemctl is unavailable, so reload is pending."

    reload_result = runner(
        [systemctl, "--user", "daemon-reload"],
        check=False,
        capture_output=True,
        text=True,
    )
    if reload_result.returncode != 0:
        return "Saved service path drop-ins, but user systemd could not reload them."

    restarted: list[str] = []
    for unit in USER_SERVICE_UNITS:
        active = runner(
            [systemctl, "--user", "is-active", "--quiet", unit],
            check=False,
            capture_output=True,
            text=True,
        )
        if active.returncode != 0:
            continue
        restart = runner(
            [systemctl, "--user", "restart", unit],
            check=False,
            capture_output=True,
            text=True,
        )
        if restart.returncode == 0:
            restarted.append(unit)
        else:
            return f"Reloaded service paths, but could not restart {unit}."
    if restarted:
        return "Reloaded user systemd and restarted active service(s): " + ", ".join(restarted)
    return "Reloaded user systemd; neither service was active."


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
    ordered: list[str] = []
    seen: set[str] = set()
    for identifier in identifiers:
        for component_id in install_order(identifier, manifest):
            if component_id not in seen:
                seen.add(component_id)
                ordered.append(component_id)
    units = [SERVICE_COMPONENTS[item] for item in ordered if item in SERVICE_COMPONENTS]
    if not units:
        return "No app services need restarting."
    systemctl = shutil.which("systemctl") if systemctl is None else systemctl
    if not systemctl:
        return "Installed binaries; systemctl is unavailable, so active services were not restarted."
    reload_result = runner(
        [systemctl, "--user", "daemon-reload"],
        check=False,
        capture_output=True,
        text=True,
    )
    if reload_result.returncode != 0:
        return "Installed binaries, but user systemd could not reload units."
    restarted: list[str] = []
    for unit in units:
        active = runner(
            [systemctl, "--user", "is-active", "--quiet", unit],
            check=False,
            capture_output=True,
            text=True,
        )
        if active.returncode != 0:
            continue
        result = runner(
            [systemctl, "--user", "restart", unit],
            check=False,
            capture_output=True,
            text=True,
        )
        if result.returncode != 0:
            return f"Installed binaries, but could not restart {unit}."
        restarted.append(unit)
    if restarted:
        return "Restarted active app service(s): " + ", ".join(restarted)
    return "Installed binaries; no affected app service was active."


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


def _plasmoid_source_roots(apps_root: Path, data_home: Path) -> list[Path]:
    roots: list[Path] = []
    manifest_path = Path(apps_root) / "release-components.json"
    if manifest_path.is_file():
        try:
            manifest = load_manifest(manifest_path)
            installed = read_installed_state(installed_state_path(Path(data_home)))
        except (OSError, ValueError):
            manifest = None
            installed = {}
        if manifest is not None:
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

    def __new__(cls, message: str, *, updated: bool) -> PlasmoidSetupResult:
        result = super().__new__(cls, message)
        result.updated = updated
        return result


PLASMOID_FINGERPRINTS_FILENAME = "plasmoid-fingerprints.json"


def _read_plasmoid_fingerprints(data_home: Path) -> dict[str, str]:
    path = Path(data_home) / CONFIG_DIRECTORY / PLASMOID_FINGERPRINTS_FILENAME
    if path.is_symlink() or not path.is_file():
        return {}
    try:
        state = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeDecodeError, json.JSONDecodeError):
        return {}
    if not isinstance(state, dict) or state.get("schema_version") != 1:
        return {}
    fingerprints = state.get("plasmoids")
    if not isinstance(fingerprints, dict):
        return {}
    return {
        name: fingerprint
        for name, fingerprint in fingerprints.items()
        if isinstance(name, str)
        and isinstance(fingerprint, str)
        and re.fullmatch(r"[0-9a-f]{64}", fingerprint)
    }


def _plasmoid_fingerprint(source: Path) -> str:
    """Hash package paths and contents without following symlinks."""
    root = Path(source)
    digest = hashlib.sha256()
    entries = sorted(root.rglob("*"), key=lambda path: path.relative_to(root).as_posix())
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
            with path.open("rb") as stream:
                for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                    size += len(chunk)
                    file_digest.update(chunk)
            digest.update(size.to_bytes(8, "big"))
            digest.update(file_digest.digest())
        elif path.is_dir():
            continue
    return digest.hexdigest()


def _current_plasmoid_fingerprints(
    module: Any, source_roots: Iterable[Path]
) -> dict[str, str]:
    fingerprints: dict[str, str] = {}
    for root in source_roots:
        for package in module.discover_plasmoid_packages(root):
            if package.name in fingerprints or package.has_installer:
                continue
            fingerprints[package.name] = _plasmoid_fingerprint(package.source)
    return fingerprints


def setup_plasmoids(
    *,
    apps_root: Path,
    data_home: Path,
    config_home: Path | None = None,
    dry_run: bool = False,
    replace_foreign_roots: Iterable[Path] = (),
) -> PlasmoidSetupResult:
    """Link bundled widget versions first, then packages from the checkout."""
    module = _load_setup_symlinks_module(Path(apps_root))
    source_roots = _plasmoid_source_roots(Path(apps_root), Path(data_home))
    for root in replace_foreign_roots:
        repo_root = Path(root)
        if (repo_root / "plasmoids").is_dir() and repo_root not in source_roots:
            source_roots.append(repo_root)
    previous_fingerprints = _read_plasmoid_fingerprints(Path(data_home))
    fingerprints = _current_plasmoid_fingerprints(module, source_roots)
    changed_fingerprints = {
        name
        for name, fingerprint in fingerprints.items()
        if previous_fingerprints.get(name) != fingerprint
    }
    changed_fingerprints.update(previous_fingerprints.keys() - fingerprints.keys())
    report = module.setup_symlinks_for_roots(
        source_roots,
        data_home=Path(data_home),
        config_home=xdg_config_home() if config_home is None else Path(config_home),
        kinds=("plasmoids",),
        dry_run=dry_run,
        replace_foreign_roots=tuple(Path(root) for root in replace_foreign_roots),
    )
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
    changed_link_names = {
        outcome.destination.name
        for outcome in changed_outcomes
        if outcome.kind == "plasmoid"
    }
    content_updates = changed_fingerprints - changed_link_names
    updated = len(changed_outcomes) + len(content_updates)
    unchanged = sum(outcome.status == "unchanged" for outcome in outcomes)
    unchanged -= sum(
        outcome.kind == "plasmoid"
        and outcome.status == "unchanged"
        and outcome.destination.name in changed_fingerprints
        for outcome in outcomes
    )
    if not dry_run:
        fingerprint_path = (
            Path(data_home) / CONFIG_DIRECTORY / PLASMOID_FINGERPRINTS_FILENAME
        )
        state = {"schema_version": 1, "plasmoids": fingerprints}
        try:
            _atomic_write(
                fingerprint_path,
                (json.dumps(state, indent=2, sort_keys=True) + "\n").encode("utf-8"),
                0o600,
            )
        except OSError as error:
            warnings.append(f"could not save Plasma widget fingerprints: {error}")
    if updated and dry_run:
        message = f"Plasma widgets: {updated} would update, {unchanged} unchanged."
    elif updated:
        message = f"Plasma widgets: {updated} updated, {unchanged} unchanged."
    else:
        message = f"Plasma widgets are up to date ({unchanged} unchanged)."
    if warnings:
        message += " " + "; ".join(warnings)
    return PlasmoidSetupResult(message, updated=bool(updated and not dry_run))


def write_app_wrapper(
    path: Path,
    *,
    app_id: str,
    binary: Path,
    launcher: Path,
    data_home: Path,
    runtime_env: list[tuple[str, Path]],
    desktop_env: list[str],
) -> None:
    command = [
        "/usr/bin/env",
        f"XDG_DATA_HOME={Path(data_home).expanduser().resolve(strict=False)}",
        "python3",
        str(launcher),
        "--app",
        app_id,
        "--binary",
        str(binary),
    ]
    for name, value in runtime_env:
        command.extend(("--runtime-env", f"{name}={value}"))
    for assignment in desktop_env:
        command.extend(("--environment", assignment))
    quoted = " ".join(shlex.quote(part) for part in command)
    _atomic_write(path, f"#!/bin/sh\nexec {quoted} -- \"$@\"\n".encode(), 0o755)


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


def _copy_matching_icon(component_dir: Path, icon_name: str | None, data_home: Path) -> None:
    if not icon_name:
        return
    for suffix, destination_folder in ((".svg", "scalable"), (".png", "256x256")):
        matches = sorted(component_dir.rglob(icon_name + suffix))
        if not matches:
            continue
        source = matches[0]
        if source.is_symlink() or not source.is_file():
            return
        target = data_home / "icons" / "hicolor" / destination_folder / "apps" / source.name
        _atomic_write(target, source.read_bytes(), 0o644)
        return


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
    desktop_dir = data_home / "applications"
    wrapper_dir = data_home / CONFIG_DIRECTORY / "wrappers"
    components = component_index(manifest)
    outputs: list[Path] = []

    for app_id in sorted(installed):
        component = components.get(app_id)
        if not component or component.get("install") != "binary":
            continue
        component_path = _safe_relative_path(component.get("path", ""), "component")
        component_dir = apps_root.joinpath(*component_path.parts)
        if not component_dir.is_dir():
            continue
        for template in sorted(component_dir.glob("*.desktop")):
            if template.is_symlink() or not template.is_file():
                continue
            contents = template.read_text(encoding="utf-8")
            exec_value = next(
                (
                    line.strip()[len("Exec=") :]
                    for line in contents.splitlines()
                    if line.strip().startswith("Exec=")
                ),
                None,
            )
            if exec_value is None:
                continue
            executable, desktop_args, desktop_env = _parse_desktop_exec(exec_value)
            del desktop_args
            binary = install_dir / _binary_name(component, executable)
            if not binary.is_file() or binary.is_symlink():
                continue
            wrapper_name = f"{app_id}-{template.stem}"
            wrapper = wrapper_dir / wrapper_name
            write_app_wrapper(
                wrapper,
                app_id=app_id,
                binary=binary,
                launcher=launcher,
                data_home=data_home,
                runtime_env=runtime_environment(component, data_home),
                desktop_env=desktop_env,
            )
            icon_name = _desktop_icon_name(contents)
            _copy_matching_icon(component_dir, icon_name, data_home)
            rendered = _rewrite_desktop(contents, wrapper, app_id, template.name)
            desktop_output = desktop_dir / f"commonui-{app_id}-{template.name}"
            # KDE's launcher authorization check requires a desktop file outside
            # its recognized XDG application locations to be executable. Mark
            # generated user launchers executable as well so custom XDG_DATA_HOME
            # values and pinned launchers continue to work after install/update.
            _atomic_write(desktop_output, rendered.encode(), 0o755)
            outputs.append(desktop_output)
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
) -> list[str]:
    """Build the public CLI command without invoking a shell."""
    return [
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

    def command(self, app_id: str, cpu: str) -> list[str]:
        return install_command(app_id=app_id, cpu=cpu, **self.options)

    def install(self, app_id: str, cpu: str, runner: Any) -> Any:
        """Run the exact public CLI command through an injectable process runner."""
        return runner(self.command(app_id, cpu), check=True)
