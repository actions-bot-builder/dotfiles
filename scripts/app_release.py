#!/usr/bin/env python3
"""Download and atomically install versioned app binaries.

This is the client-side install tool. To publish an update, edit the component
sources and run ``make version APP=<component>``; the build tool applies the
required dependent-version cascade. Preview with ``make release-plan`` (BASE
defaults to the checked-out commit and HEAD to the working tree). The GitHub
Actions release workflow builds, tests, and
publishes artifacts from the resulting versioned commit on main.
"""

from __future__ import annotations

import argparse
import fcntl
import hashlib
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path, PurePosixPath
from typing import Any


SCRIPT_ROOT = Path(__file__).resolve().parent
APPS_ROOT = next(
    (
        candidate
        for candidate in (SCRIPT_ROOT.parent, SCRIPT_ROOT.parent.parent / "apps")
        if (candidate / "release-components.json").is_file()
    ),
    None,
)
if APPS_ROOT is None:
    raise RuntimeError("could not find release-components.json beside the app release script")
APP_BUILD_SCRIPT = APPS_ROOT / "scripts" / "app_build.py"
SPEC = importlib.util.spec_from_file_location("app_build", APP_BUILD_SCRIPT)
if SPEC is None or SPEC.loader is None:
    raise RuntimeError(f"cannot load app build helpers from {APP_BUILD_SCRIPT}")
APP_BUILD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(APP_BUILD)

DATA_REVISION_KEY = "data_revision"
INSTALLED_DATA_REVISION = 1
MAX_DATA_REVISION = sys.maxsize
SERVICE_COMPONENTS = {
    "watchlistd": "watchlistd.service",
    "watchers": "watchers.service",
    "mytoolbox": "mytoolbox.service",
}
GATE_HELPER_NAME = "dotfiles-sync-gate"
GH_METADATA_TIMEOUT_SECONDS = 60
GH_DOWNLOAD_TIMEOUT_SECONDS = 900
SYSTEMCTL_TIMEOUT_SECONDS = 60
GITHUB_API_ROOT = "https://api.github.com"


def _github_headers() -> dict[str, str]:
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": "commonui-app-release",
    }
    token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
    if token:
        headers["Authorization"] = f"Bearer {token}"
    return headers


def _public_release_metadata(repo: str, tag: str) -> dict[str, Any]:
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repo):
        raise ValueError(f"invalid GitHub repository {repo!r}")
    url = (
        f"{GITHUB_API_ROOT}/repos/{repo}/releases/tags/"
        f"{urllib.parse.quote(tag, safe='')}"
    )
    request = urllib.request.Request(url, headers=_github_headers())
    try:
        with urllib.request.urlopen(request, timeout=GH_METADATA_TIMEOUT_SECONDS) as response:
            payload = json.loads(response.read())
    except (urllib.error.URLError, TimeoutError, OSError, json.JSONDecodeError) as error:
        raise ValueError(f"could not read GitHub release metadata for {tag}: {error}") from error
    if not isinstance(payload, dict) or not isinstance(payload.get("assets"), list):
        raise ValueError(f"GitHub returned invalid release metadata for {tag}")
    return payload


def _fsync_dir(path: Path) -> None:
    """Persist directory-entry changes made by atomic installs."""
    directory_fd = os.open(path, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
    try:
        os.fsync(directory_fd)
    finally:
        os.close(directory_fd)


def load_manifest(path: Path) -> dict[str, Any]:
    manifest = json.loads(path.read_text(encoding="utf-8"))
    APP_BUILD.validate_manifest(manifest)
    return manifest


def require_release_target(
    identifier: str, cpu: str, manifest: dict[str, Any]
) -> dict[str, Any]:
    components = APP_BUILD._index(manifest)
    try:
        component = components[identifier]
    except KeyError as error:
        raise ValueError(f"unknown app {identifier!r}") from error
    if not component.get("release"):
        raise ValueError(f"{identifier} has no published release")
    if cpu not in manifest["cpu_targets"]:
        targets = ", ".join(manifest["cpu_targets"])
        raise ValueError(f"unknown release CPU {cpu!r}; choose from {targets}")
    return component


def release_tag(component: dict[str, Any], manifest: dict[str, Any]) -> str:
    return APP_BUILD.release_tag(component, manifest)


def manifest_for_release_version(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    release_version: str | None,
) -> dict[str, Any]:
    """Select a published app version and the runtime assets it introduced."""
    component = require_release_target(identifier, cpu, manifest)
    if release_version is None or release_version == component["version"]:
        return manifest
    try:
        selected_sequence = APP_BUILD.version_sequence(release_version)
    except ValueError as error:
        raise ValueError(f"invalid release version {release_version!r}") from error
    if selected_sequence > APP_BUILD.version_sequence(component["version"]):
        raise ValueError(
            f"release version {release_version} is newer than the manifest version {component['version']}"
        )

    selected_component = dict(component)
    selected_component["version"] = release_version
    selected_component["runtime_assets"] = [
        asset
        for asset in component.get("runtime_assets", [])
        if "introduced_in" not in asset
        or APP_BUILD.version_sequence(asset["introduced_in"]) <= selected_sequence
    ]
    selected_manifest = dict(manifest)
    selected_manifest["components"] = [
        selected_component if item["id"] == identifier else item
        for item in manifest["components"]
    ]
    return selected_manifest


def _data_revision(document: dict[str, Any]) -> int:
    if DATA_REVISION_KEY not in document:
        return 0
    value = document[DATA_REVISION_KEY]
    if isinstance(value, bool) or not isinstance(value, int) or value < 0:
        return MAX_DATA_REVISION
    return value


def _release_asset_digests(
    repo: str, tag: str, expected_assets: set[str]
) -> dict[str, str]:
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repo):
        raise ValueError(f"invalid GitHub repository {repo!r}")
    release: dict[str, Any] | None = None
    if shutil.which("gh") is not None:
        try:
            result = subprocess.run(
                ["gh", "api", f"repos/{repo}/releases/tags/{tag}"],
                check=True,
                capture_output=True,
                text=True,
                timeout=GH_METADATA_TIMEOUT_SECONDS,
            )
            candidate = json.loads(result.stdout)
            if isinstance(candidate, dict) and isinstance(candidate.get("assets"), list):
                release = candidate
        except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired, json.JSONDecodeError):
            # Public releases remain installable without an authenticated gh session.
            release = None
    if release is None:
        release = _public_release_metadata(repo, tag)
    digests: dict[str, str] = {}
    for asset in release["assets"]:
        if not isinstance(asset, dict) or asset.get("name") not in expected_assets:
            continue
        name = asset["name"]
        digest = asset.get("digest")
        if not isinstance(digest, str) or re.fullmatch(r"sha256:[0-9a-f]{64}", digest) is None:
            raise ValueError(f"release asset has no valid SHA-256 digest: {name}")
        if name in digests:
            raise ValueError(f"release metadata repeats asset {name}")
        digests[name] = digest.removeprefix("sha256:")
    missing = expected_assets - digests.keys()
    if missing:
        raise ValueError("release metadata is missing assets: " + ", ".join(sorted(missing)))
    return digests


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _check_no_symlink_parents(destination: Path, base_dir: Path | None) -> None:
    if base_dir is None:
        return
    # XDG roots and install roots may be user-configured symlinks; app-owned
    # directories beneath them must still be real directories.
    try:
        relative = destination.relative_to(base_dir)
    except ValueError:
        return
    current = base_dir
    for part in relative.parts[:-1]:
        current = current / part
        if current.is_symlink():
            raise ValueError(f"refusing to write through symlinked directory: {current}")


def _files_equal(first: Path, second: Path) -> bool:
    if first.stat().st_size != second.stat().st_size:
        return False
    with first.open("rb") as left, second.open("rb") as right:
        while True:
            a = left.read(65536)
            b = right.read(65536)
            if a != b:
                return False
            if not a:
                return True


def download_release(
    component: dict[str, Any],
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
) -> Path:
    identifier = component["id"]
    destination = downloads_root / cpu / identifier
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_symlink() or (destination.exists() and not destination.is_dir()):
        raise ValueError(f"download cache is not a regular directory: {destination}")
    lock_path = destination.parent / f".{identifier}.download.lock"
    if lock_path.is_symlink():
        raise ValueError(f"download cache lock must not be a symlink: {lock_path}")
    lock_fd = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        if destination.is_symlink() or (
            destination.exists() and not destination.is_dir()
        ):
            raise ValueError(f"download cache is not a regular directory: {destination}")
        return _download_release_locked(
            component, cpu, manifest, repo, downloads_root
        )
    finally:
        fcntl.flock(lock_fd, fcntl.LOCK_UN)
        os.close(lock_fd)


def _download_release_locked(
    component: dict[str, Any],
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
) -> Path:
    identifier = component["id"]
    destination = downloads_root / cpu / identifier
    staging = Path(tempfile.mkdtemp(prefix=f".{identifier}-", dir=destination.parent))
    backup = destination.parent / f".{identifier}-previous-{os.getpid()}"
    try:
        expected_assets = APP_BUILD.expected_public_assets(component, (cpu,))
        download_pattern = (
            APP_BUILD.source_bundle_asset_name(identifier)
            if component.get("source_build")
            else f"{identifier}-{cpu}-*"
        )
        gh_downloaded = False
        if shutil.which("gh") is not None:
            try:
                subprocess.run(
                    [
                        "gh",
                        "release",
                        "download",
                        release_tag(component, manifest),
                        "--repo",
                        repo,
                        "--pattern",
                        download_pattern,
                        "--dir",
                        str(staging),
                    ],
                    check=True,
                    timeout=GH_DOWNLOAD_TIMEOUT_SECONDS,
                )
                gh_downloaded = True
            except (OSError, subprocess.CalledProcessError, subprocess.TimeoutExpired):
                # Retry through the public Releases API below when gh has no usable auth.
                gh_downloaded = False
        if not gh_downloaded:
            # A failed or timed-out gh invocation may leave partial files in the
            # staging directory; clear them before the exclusive public fallback.
            shutil.rmtree(staging)
            staging.mkdir(mode=0o700)
            release = _public_release_metadata(repo, release_tag(component, manifest))
            assets_by_name = {
                asset.get("name"): asset
                for asset in release["assets"]
                if isinstance(asset, dict) and isinstance(asset.get("name"), str)
            }
            for asset_name in expected_assets:
                asset = assets_by_name.get(asset_name)
                url = asset.get("browser_download_url") if asset else None
                expected_prefix = (
                    f"https://github.com/{repo}/releases/download/"
                )
                if not isinstance(url, str) or not url.startswith(expected_prefix):
                    raise ValueError(f"release asset has no valid public download URL: {asset_name}")
                request = urllib.request.Request(url, headers=_github_headers())
                try:
                    with urllib.request.urlopen(
                        request, timeout=GH_DOWNLOAD_TIMEOUT_SECONDS
                    ) as response, (staging / asset_name).open("xb") as destination_file:
                        shutil.copyfileobj(response, destination_file)
                except (urllib.error.URLError, TimeoutError, OSError) as error:
                    raise ValueError(
                        f"could not download public release asset {asset_name}: {error}"
                    ) from error
        for asset_name in expected_assets:
            asset = staging / asset_name
            if asset.is_symlink() or not asset.is_file():
                raise ValueError(f"release asset is missing or not a regular file: {asset}")
        digests = _release_asset_digests(
            repo, release_tag(component, manifest), expected_assets
        )
        for asset_name, expected_digest in digests.items():
            asset_path = staging / asset_name
            if _sha256_file(asset_path) != expected_digest:
                raise ValueError(f"release asset SHA-256 digest mismatch: {asset_name}")

        if backup.exists():
            shutil.rmtree(backup)
        if destination.exists():
            os.replace(destination, backup)
        try:
            os.replace(staging, destination)
        except BaseException:
            if backup.exists() and not destination.exists():
                os.replace(backup, destination)
            raise
        if backup.exists():
            shutil.rmtree(backup)
    finally:
        if staging.exists():
            shutil.rmtree(staging)
    return destination


def binary_asset_names(component: dict[str, Any], cpu: str) -> list[str]:
    values = component.get("artifacts") or [component.get("artifact")]
    names = [str(value).split("/")[-1] for value in values if value]
    if not names or any(not name or Path(name).name != name for name in names):
        raise ValueError(f"{component['id']} has invalid binary artifact paths")
    return [APP_BUILD.staged_artifact_name(component["id"], cpu, Path(name)) for name in names]


def _artifact_install_targets(
    component: dict[str, Any], cpu: str, install_dir: Path
) -> dict[str, Path]:
    names = binary_asset_names(component, cpu)
    component_id = component["id"]
    if component.get("install") != "plugin":
        return {
            name: install_dir / name.removeprefix(f"{component_id}-{cpu}-")
            for name in names
        }
    plugin_files: dict[str, str] = {}
    for item in component.get("plugin_files", []):
        if (
            isinstance(item, dict)
            and isinstance(item.get("artifact"), str)
            and isinstance(item.get("install"), str)
        ):
            plugin_files[item["artifact"]] = item["install"]
    targets: dict[str, Path] = {}
    for name in names:
        artifact = name.removeprefix(f"{component_id}-{cpu}-")
        relative = plugin_files.get(artifact)
        if relative is None:
            raise ValueError(f"{component_id} has no install path for artifact {artifact}")
        path = PurePosixPath(relative)
        if path.is_absolute() or ".." in path.parts or not path.parts:
            raise ValueError(
                f"{component_id} has an unsafe plugin install path {relative!r}"
            )
        targets[name] = install_dir.parent.joinpath(*path.parts)
    return targets


def _install_target_base(target: Path, install_dir: Path, data_dir: Path) -> Path:
    if target.is_relative_to(data_dir):
        return data_dir
    if target.is_relative_to(install_dir):
        return install_dir
    if target.is_relative_to(install_dir.parent):
        return install_dir.parent
    return data_dir


def install_file(
    source: Path,
    destination: Path,
    *,
    mode: int = 0o755,
    base_dir: Path | None = None,
) -> bool:
    if source.is_symlink() or not source.is_file():
        raise ValueError(f"release asset is missing or not a regular file: {source}")
    _check_no_symlink_parents(destination, base_dir)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_symlink() and destination.is_file() and destination.stat().st_mode & 0o777 == mode:
        if _files_equal(source, destination):
            return False

    fd, temporary_name = tempfile.mkstemp(
        prefix=f".{destination.name}.", dir=destination.parent
    )
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "wb") as target, source.open("rb") as asset:
            shutil.copyfileobj(asset, target)
            target.flush()
            os.fsync(target.fileno())
        temporary.chmod(mode)
        os.replace(temporary, destination)
        directory_fd = os.open(destination.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise
    return True


def install_bytes(
    contents: bytes,
    destination: Path,
    *,
    mode: int = 0o644,
    base_dir: Path | None = None,
) -> bool:
    _check_no_symlink_parents(destination, base_dir)
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_symlink() and destination.is_file() and destination.stat().st_mode & 0o777 == mode:
        if destination.read_bytes() == contents:
            return False
    fd, temporary_name = tempfile.mkstemp(
        prefix=f".{destination.name}.", dir=destination.parent
    )
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "wb") as target:
            target.write(contents)
            target.flush()
            os.fsync(target.fileno())
        temporary.chmod(mode)
        os.replace(temporary, destination)
        directory_fd = os.open(destination.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise
    return True


def install_runtime_tree(
    entries: list[tuple[Path, bytes]],
    destination: Path,
    *,
    allow_managed_common_ui_link: bool = False,
    base_dir: Path | None = None,
) -> bool:
    destination = Path(destination)
    _check_no_symlink_parents(destination / ".runtime-tree", base_dir)
    if destination.is_symlink():
        raise ValueError(f"runtime bundle destination must not be a symlink: {destination}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    lock_path = destination.parent / f".{destination.name}.runtime-tree.lock"
    if lock_path.is_symlink():
        raise ValueError(f"runtime bundle lock must not be a symlink: {lock_path}")
    lock_fd = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        return _install_runtime_tree_entries(
            entries,
            destination,
            allow_managed_common_ui_link=allow_managed_common_ui_link,
            base_dir=base_dir,
        )
    finally:
        fcntl.flock(lock_fd, fcntl.LOCK_UN)
        os.close(lock_fd)


def _install_runtime_tree_entries(
    entries: list[tuple[Path, bytes]],
    destination: Path,
    *,
    allow_managed_common_ui_link: bool = False,
    base_dir: Path | None = None,
) -> bool:
    """Replace an app-owned runtime tree atomically, removing obsolete files.

    Plasmoid setup adds one relative ``plasmoids/common-ui`` link into the
    release bundle. That managed link is safe to retain while comparing or
    replacing a bundle; all other symlinks remain rejected.
    """
    _check_no_symlink_parents(destination / ".runtime-tree", base_dir)
    if destination.is_symlink():
        raise ValueError(f"runtime bundle destination must not be a symlink: {destination}")
    if os.path.lexists(destination) and not destination.is_dir():
        raise ValueError(f"runtime bundle destination is not a directory: {destination}")

    expected: dict[Path, bytes] = {}
    for relative, contents in entries:
        if (
            not relative.parts
            or relative.is_absolute()
            or any(part in {"", ".", ".."} for part in relative.parts)
        ):
            raise ValueError("runtime bundle contains an unsafe destination path")
        if relative in expected:
            raise ValueError("runtime bundle contains a duplicate destination path")
        expected[relative] = contents

    if destination.is_dir():
        actual_files: dict[Path, Path] = {}
        actual_directories: set[Path] = set()
        for path in destination.rglob("*"):
            if path.is_symlink():
                if allow_managed_common_ui_link and _is_managed_common_ui_link(
                    path, destination
                ):
                    continue
                raise ValueError(
                    f"runtime bundle destination contains a symlink: {path}"
                )
            relative = path.relative_to(destination)
            if path.is_dir():
                actual_directories.add(relative)
            elif path.is_file():
                actual_files[relative] = path
            else:
                raise ValueError(
                    f"runtime bundle destination contains a special file: {path}"
                )

        expected_directories = {
            parent
            for relative in expected
            for parent in relative.parents
            if parent != Path(".")
        }
        if set(actual_files) == set(expected) and actual_directories == expected_directories:
            if all(
                path.stat().st_mode & 0o777 == 0o644
                and path.read_bytes() == expected[relative]
                for relative, path in actual_files.items()
            ):
                return False

    return _install_runtime_tree(
        entries,
        destination,
        allow_managed_common_ui_link=allow_managed_common_ui_link,
    )


def _is_managed_common_ui_link(path: Path, destination: Path) -> bool:
    if path.relative_to(destination).parts[-2:] != ("plasmoids", "common-ui"):
        return False
    expected_module = destination / "libs" / "common-qt-qml" / "CommonUi"
    if not expected_module.is_dir() or expected_module.is_symlink():
        return False
    return path.resolve(strict=False) == expected_module.resolve(strict=False)


def _install_runtime_tree(
    entries: list[tuple[Path, bytes]],
    destination: Path,
    *,
    allow_managed_common_ui_link: bool = False,
) -> bool:
    destination.parent.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix=f".{destination.name}-", dir=destination.parent))
    backup_container: Path | None = None
    backup: Path | None = None
    try:
        for relative, contents in entries:
            target = staging / relative
            install_bytes(contents, target, base_dir=staging)

        if allow_managed_common_ui_link and not (staging / "commonui-sdk.required").is_file():
            relative_names = [relative for relative, _contents in entries]
            module_relative = Path("libs/common-qt-qml/CommonUi")
            if module_relative / "qmldir" not in relative_names:
                raise ValueError("plasmoid bundle is missing the CommonUi QML module")
            plasmoids_roots = {
                Path(*relative.parts[: index + 1])
                for relative in relative_names
                for index, part in enumerate(relative.parts)
                if part == "plasmoids"
            }
            for plasmoids_root in plasmoids_roots:
                link = staging / plasmoids_root / "common-ui"
                link.parent.mkdir(parents=True, exist_ok=True)
                target = os.path.relpath(staging / module_relative, link.parent)
                os.symlink(target, link, target_is_directory=True)

        if os.path.lexists(destination):
            if destination.is_symlink() or not destination.is_dir():
                raise ValueError(f"runtime bundle destination changed during install: {destination}")
            backup_container = Path(
                tempfile.mkdtemp(prefix=f".{destination.name}-backup-", dir=destination.parent)
            )
            backup = backup_container / destination.name
            os.replace(destination, backup)
            try:
                os.replace(staging, destination)
                _fsync_dir(destination.parent)
            except BaseException:
                # If fsync failed after the new tree was renamed into place,
                # vacate the non-empty destination before restoring backup.
                if os.path.lexists(destination):
                    os.replace(destination, staging)
                if os.path.lexists(backup):
                    os.replace(backup, destination)
                    _fsync_dir(destination.parent)
                raise
            shutil.rmtree(backup_container, ignore_errors=True)
            backup_container = None
        else:
            os.replace(staging, destination)
            try:
                _fsync_dir(destination.parent)
            except BaseException:
                if os.path.lexists(destination):
                    os.replace(destination, staging)
                raise
        return True
    finally:
        if staging.exists():
            shutil.rmtree(staging, ignore_errors=True)
        if backup_container is not None:
            if backup is not None and os.path.lexists(backup) and not os.path.lexists(destination):
                try:
                    os.replace(backup, destination)
                except OSError:
                    # Preserve the old tree in its backup container if another
                    # writer recreated the destination during rollback.
                    pass
            if backup is None or not os.path.lexists(backup):
                shutil.rmtree(backup_container, ignore_errors=True)


def install_state_path(data_home: Path) -> Path:
    return data_home / "commonui-apps-launcher" / "installed.json"


def record_installed_components(
    identifiers: list[str], manifest: dict[str, Any], cpu: str, repo: str, data_home: Path
) -> None:
    state_path = install_state_path(data_home)
    _check_no_symlink_parents(state_path, Path(data_home))
    state_path.parent.mkdir(parents=True, exist_ok=True)
    if state_path.parent.is_symlink():
        raise ValueError(f"install state directory must not be a symlink: {state_path.parent}")
    lock_path = state_path.with_name(state_path.name + ".lock")
    lock_fd = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        if state_path.is_symlink():
            raise ValueError(f"install state must not be a symlink: {state_path}")
        if state_path.exists():
            try:
                state_fd = os.open(state_path, os.O_RDONLY | getattr(os, "O_NOFOLLOW", 0))
                with os.fdopen(state_fd, "r", encoding="utf-8") as state_file:
                    current = json.load(state_file)
            except (OSError, UnicodeError, json.JSONDecodeError) as error:
                raise ValueError(f"invalid install state JSON: {state_path}") from error
            if not isinstance(current, dict):
                raise ValueError(f"install state must contain an object: {state_path}")
        else:
            current = {}
        if _data_revision(current) > INSTALLED_DATA_REVISION:
            raise ValueError(f"install state has a newer data revision: {state_path}")

        components = APP_BUILD._index(manifest)
        updated = dict(current)
        updated[DATA_REVISION_KEY] = INSTALLED_DATA_REVISION
        for identifier in identifiers:
            try:
                component = components[identifier]
            except KeyError as error:
                raise ValueError(f"unknown component {identifier!r}") from error
            existing = updated.get(identifier, {})
            if not isinstance(existing, dict):
                raise ValueError(f"install state entry must contain an object: {identifier}")
            entry = dict(existing)
            entry.update({
                "version": component["version"],
                "cpu": cpu,
                "repo": repo,
            })
            updated[identifier] = entry
        if updated == current:
            return

        payload = (json.dumps(updated, indent=2, sort_keys=True) + "\n").encode("utf-8")
        fd, temporary_name = tempfile.mkstemp(
            prefix=f".{state_path.name}.", dir=state_path.parent
        )
        temporary = Path(temporary_name)
        try:
            with os.fdopen(fd, "wb") as target:
                target.write(payload)
                target.flush()
                os.fsync(target.fileno())
            temporary.chmod(0o644)
            os.replace(temporary, state_path)
            directory_fd = os.open(state_path.parent, os.O_RDONLY | os.O_DIRECTORY)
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


def download_app(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
    release_version: str | None = None,
) -> None:
    manifest = manifest_for_release_version(identifier, cpu, manifest, release_version)
    component = require_release_target(identifier, cpu, manifest)
    destination = download_release(component, cpu, manifest, repo, downloads_root)
    print(f"Downloaded {release_tag(component, manifest)} ({cpu}) to {destination}")


def _include_installer_common_ui(
    entries: list[tuple[Path, bytes]],
) -> list[tuple[Path, bytes]]:
    """Fill CommonUi into legacy widget bundles using this installer payload."""
    module_relative = Path("libs/common-qt-qml/CommonUi")
    module_manifest = module_relative / "qmldir"
    by_path = {Path(relative): contents for relative, contents in entries}
    marker = Path("commonui-sdk.required")
    if marker in by_path:
        if any(path.is_relative_to(module_relative) for path in by_path):
            raise ValueError("SDK-based bundle cannot contain a private CommonUi module")
        try:
            result = subprocess.run(
                [sys.executable, str(SCRIPT_ROOT / "check_commonui_sdk.py"),
                 by_path[marker].decode("ascii").strip()],
                capture_output=True, text=True, timeout=30, check=False,
            )
        except subprocess.TimeoutExpired as error:
            raise ValueError("CommonUI SDK probe timed out") from error
        if result.returncode:
            raise ValueError(result.stderr.strip() or "CommonUI SDK probe failed")
        return entries
    if module_manifest in by_path:
        return entries

    module_root = APPS_ROOT / module_relative
    if not module_root.exists() and (APPS_ROOT / "commonui-sdk.required").is_file():
        module_root = Path("/usr/lib/qt6/qml/CommonUi")
    if module_root.is_symlink() or not module_root.is_dir():
        raise ValueError("installer payload is missing the CommonUi QML module")
    for path in sorted(module_root.rglob("*")):
        relative_inside = path.relative_to(module_root)
        if relative_inside.parts[0] in {"Helpers", "ThemeBridge"}:
            continue
        if "tests" in relative_inside.parts or "__pycache__" in relative_inside.parts:
            continue
        if path.is_symlink():
            raise ValueError(f"installer CommonUi QML module contains a symlink: {path}")
        if path.is_file():
            by_path.setdefault(module_relative / relative_inside, path.read_bytes())
    if module_manifest not in by_path:
        raise ValueError("installer payload is missing the CommonUi QML module manifest")
    return list(by_path.items())


def install_app(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
    install_dir: Path,
    data_dir: Path,
    release_version: str | None = None,
) -> None:
    manifest = manifest_for_release_version(identifier, cpu, manifest, release_version)
    data_dir = Path(data_dir)
    lock_dir = data_dir / "commonui-apps-launcher"
    lock_dir.mkdir(parents=True, exist_ok=True)
    if lock_dir.is_symlink():
        raise ValueError(f"install transaction directory must not be a symlink: {lock_dir}")
    lock_path = lock_dir / "install.lock"
    if lock_path.is_symlink():
        raise ValueError(f"install transaction lock must not be a symlink: {lock_path}")
    lock_fd = os.open(lock_path, os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0), 0o600)
    try:
        fcntl.flock(lock_fd, fcntl.LOCK_EX)
        _install_app_locked(
            identifier, cpu, manifest, repo, downloads_root, install_dir, data_dir
        )
    finally:
        fcntl.flock(lock_fd, fcntl.LOCK_UN)
        os.close(lock_fd)


def _snapshot_install_path(path: Path) -> tuple[str, str | Path | None]:
    if path.is_symlink():
        return "symlink", os.readlink(path)
    if not os.path.lexists(path):
        return "missing", None
    if path.is_file():
        descriptor, name = tempfile.mkstemp(prefix=f".{path.name}.rollback-", dir=path.parent)
        os.close(descriptor)
        backup = Path(name)
        shutil.copy2(path, backup)
        return "file", backup
    if path.is_dir():
        backup = Path(tempfile.mkdtemp(prefix=f".{path.name}.rollback-", dir=path.parent))
        backup.rmdir()
        shutil.copytree(path, backup, symlinks=True)
        return "directory", backup
    raise ValueError(f"cannot preserve unsupported install destination: {path}")


def _restore_install_path(path: Path, snapshot: tuple[str, str | Path | None]) -> None:
    kind, saved = snapshot
    if path.is_symlink() or path.is_file():
        path.unlink()
    elif path.is_dir():
        shutil.rmtree(path)
    elif os.path.lexists(path):
        path.unlink()
    if kind == "missing":
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    if kind == "symlink":
        assert isinstance(saved, str)
        os.symlink(saved, path)
    else:
        assert isinstance(saved, Path)
        os.replace(saved, path)


def _remove_install_snapshot(snapshot: tuple[str, str | Path | None]) -> None:
    saved = snapshot[1]
    if not isinstance(saved, Path) or not os.path.lexists(saved):
        return
    if saved.is_dir() and not saved.is_symlink():
        shutil.rmtree(saved, ignore_errors=True)
    else:
        saved.unlink(missing_ok=True)


def _build_source_plugin(
    component: dict[str, Any],
    source_archive: Path,
    install_dir: Path,
    workspace: Path,
) -> tuple[dict[str, Path], list[tuple[dict[str, Any], Path]]]:
    """Extract a verified source bundle and build plugin outputs against host libraries."""
    component_id = component["id"]
    spec = component["source_build"]
    source_root = workspace / "src"
    build_root = workspace / "build"
    for relative, content in APP_BUILD.read_runtime_archive(source_archive):
        target = source_root / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content)
        target.chmod(0o644)

    source_dir = source_root / spec["source_dir"]
    if not source_dir.is_dir():
        raise ValueError(f"{component_id} source archive is missing {spec['source_dir']}")

    cmake = shutil.which("cmake")
    if cmake is None:
        raise ValueError(
            f"{component_id} must be built locally, but cmake is not installed"
        )
    configure_cmd = [cmake, "-S", str(source_dir), "-B", str(build_root)]
    if shutil.which("ninja") is not None:
        configure_cmd.extend(["-G", "Ninja"])
    configure_cmd.extend([
        "-DCMAKE_BUILD_TYPE=Release",
        "-DBUILD_TESTING=OFF",
        f"-DCMAKE_INSTALL_PREFIX={install_dir.parent}",
        "-DKDE_INSTALL_LIBDIR=lib",
    ])
    try:
        subprocess.run(configure_cmd, check=True)
        subprocess.run(
            [cmake, "--build", str(build_root), "--parallel", str(os.cpu_count() or 2)],
            check=True,
        )
    except (OSError, subprocess.CalledProcessError) as error:
        raise ValueError(f"local build failed for {component_id}: {error}") from error

    built_artifacts: dict[str, Path] = {}
    for raw_artifact in component.get("artifacts") or [component.get("artifact")]:
        if not isinstance(raw_artifact, str) or not raw_artifact:
            continue
        expanded = raw_artifact.replace("{build}", str(build_root))
        artifact_path = Path(expanded)
        if artifact_path.is_symlink() or not artifact_path.is_file():
            raise ValueError(
                f"local build for {component_id} did not produce expected file: {artifact_path}"
            )
        built_artifacts[artifact_path.name] = artifact_path

    runtime_sources: list[tuple[dict[str, Any], Path]] = []
    for asset in component.get("runtime_assets", []):
        source_path = source_dir / asset["source"]
        if source_path.is_symlink() or not source_path.is_file():
            raise ValueError(
                f"{component_id} source archive is missing runtime asset: {asset['source']}"
            )
        runtime_sources.append((asset, source_path))
    return built_artifacts, runtime_sources


def _install_app_locked(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
    install_dir: Path,
    data_dir: Path,
) -> None:
    order = APP_BUILD.binary_install_order(identifier, manifest)
    snapshots: list[tuple[Path, tuple[str, str | Path | None]]] = []
    snapped_targets: set[Path] = set()
    current_component_id = identifier
    prepared: list[
        tuple[
            dict[str, Any],
            Path,
            Path | None,
            list[str],
            list[tuple[dict[str, Any], str, list[tuple[Path, bytes]] | None]],
            list[tuple[Path, bytes]] | None,
        ]
    ] = []
    for component_id in order:
        component = require_release_target(component_id, cpu, manifest)
        source_dir = download_release(component, cpu, manifest, repo, downloads_root)
        source_archive: Path | None = None
        asset_names: list[str] = []
        runtime_assets: list[
            tuple[dict[str, Any], str, list[tuple[Path, bytes]] | None]
        ] = []
        bundle_entries: list[tuple[Path, bytes]] | None = None
        if component.get("source_build"):
            candidate = source_dir / APP_BUILD.source_bundle_asset_name(component_id)
            if candidate.is_symlink() or not candidate.is_file():
                raise ValueError(f"release asset is missing or not a regular file: {candidate}")
            source_archive = candidate
        else:
            asset_names = binary_asset_names(component, cpu)
            for asset_name in asset_names:
                source = source_dir / asset_name
                if source.is_symlink() or not source.is_file():
                    raise ValueError(f"release asset is missing or not a regular file: {source}")
            for asset in component.get("runtime_assets", []):
                asset_name = APP_BUILD.runtime_asset_name(component_id, cpu, asset)
                source = source_dir / asset_name
                if source.is_symlink() or not source.is_file():
                    raise ValueError(f"release asset is missing or not a regular file: {source}")
                archive_entries = APP_BUILD.read_runtime_archive(source) if asset.get("archive") else None
                runtime_assets.append((asset, asset_name, archive_entries))
            if component.get("plasmoid_bundle"):
                candidate = source_dir / APP_BUILD.plasmoid_bundle_asset_name(component_id, cpu)
                if candidate.is_symlink() or not candidate.is_file():
                    raise ValueError(
                        f"release asset is missing or not a regular file: {candidate}"
                    )
                bundle_entries = APP_BUILD.read_runtime_archive(candidate)
                bundle_entries = _include_installer_common_ui(bundle_entries)
        prepared.append((component, source_dir, source_archive, asset_names, runtime_assets, bundle_entries))

    for component, source_dir, source_archive, asset_names, runtime_assets, bundle_entries in prepared:
        component_id = component["id"]
        artifact_targets = _artifact_install_targets(component, cpu, install_dir)
        artifact_base_dir = (
            install_dir.parent if component.get("install") == "plugin" else install_dir
        )
        targets = list(artifact_targets.values())
        if source_archive is not None:
            targets.extend(data_dir / asset["install"] for asset in component.get("runtime_assets", []))
        else:
            targets.extend(data_dir / asset["install"] for asset, _name, _entries in runtime_assets)
        if bundle_entries is not None:
            targets.append(data_dir / component["plasmoid_bundle"]["install"])
        build_info_path = (
            install_dir / f"{component_id}.commonui-build-info.json"
            if component_id in {"mytoolbox", "watchlistd"}
            else None
        )
        if build_info_path is not None:
            targets.append(build_info_path)
        gate_source: Path | None = None
        if APP_BUILD.component_requires_sync_repo(component):
            gate_source = APPS_ROOT / "scripts" / "dotfiles_sync_gate.py"
            if gate_source.is_symlink() or not gate_source.is_file():
                raise ValueError(f"dotfiles-sync gate helper is missing: {gate_source}")
            targets.append(install_dir / GATE_HELPER_NAME)
        targets.append(install_state_path(data_dir))
        unique_targets = list(dict.fromkeys(targets))
        for target in unique_targets:
            _check_no_symlink_parents(
                target, _install_target_base(target, install_dir, data_dir)
            )
        current_component_id = component_id
        try:
            for target in unique_targets:
                if target not in snapped_targets:
                    snapshot = _snapshot_install_path(target)
                    snapshots.append((target, snapshot))
                    snapped_targets.add(target)
            if source_archive is not None:
                with tempfile.TemporaryDirectory(prefix=f".{component_id}-build-") as tmp_build:
                    built_artifacts, built_runtime = _build_source_plugin(
                        component, source_archive, install_dir, Path(tmp_build)
                    )
                    for asset_name, target in artifact_targets.items():
                        artifact_key = asset_name.removeprefix(f"{component_id}-{cpu}-")
                        built_source = built_artifacts[artifact_key]
                        if install_file(built_source, target, base_dir=artifact_base_dir):
                            print(f"{component_id}: built and installed {target}")
                        else:
                            print(f"{component_id}: {target.name} unchanged")
                    for asset, built_source in built_runtime:
                        target = data_dir / asset["install"]
                        if install_file(built_source, target, mode=0o644, base_dir=data_dir):
                            print(f"{component_id}: installed runtime asset {target}")
                        else:
                            print(f"{component_id}: runtime asset {target.name} unchanged")
            else:
                for asset_name in asset_names:
                    source = source_dir / asset_name
                    target = artifact_targets[asset_name]
                    if install_file(source, target, base_dir=artifact_base_dir):
                        print(f"{component_id}: installed {target}")
                    else:
                        print(f"{component_id}: {target.name} unchanged")
                for asset, asset_name, archive_entries in runtime_assets:
                    source = source_dir / asset_name
                    if archive_entries is not None:
                        target_dir = data_dir / asset["install"]
                        changed = install_runtime_tree(
                            archive_entries, target_dir, base_dir=data_dir
                        )
                        message = "installed" if changed else "unchanged"
                        print(f"{component_id}: runtime archive {message} under {target_dir}")
                    else:
                        target = data_dir / asset["install"]
                        if install_file(source, target, mode=0o644, base_dir=data_dir):
                            print(f"{component_id}: installed runtime asset {target}")
                        else:
                            print(f"{component_id}: runtime asset {target.name} unchanged")
            if bundle_entries is not None:
                target_dir = data_dir / component["plasmoid_bundle"]["install"]
                changed = install_runtime_tree(
                    bundle_entries,
                    target_dir,
                    allow_managed_common_ui_link=True,
                    base_dir=data_dir,
                )
                message = "installed" if changed else "unchanged"
                print(f"{component_id}: plasmoid bundle {message} under {target_dir}")
            if build_info_path is not None and os.path.lexists(build_info_path):
                build_info_path.unlink()
            if gate_source is not None:
                target = install_dir / GATE_HELPER_NAME
                if install_file(gate_source, target, base_dir=install_dir):
                    print(f"{component_id}: installed {target}")
                else:
                    print(f"{component_id}: {target.name} unchanged")
            record_installed_components([component_id], manifest, cpu, repo, data_dir)
        except BaseException as error:
            rollback_errors: list[str] = []
            for target, snapshot in reversed(snapshots):
                try:
                    _restore_install_path(target, snapshot)
                except Exception as rollback_error:
                    detail = f"{target}: {rollback_error}"
                    saved = snapshot[1]
                    if isinstance(saved, Path) and os.path.lexists(saved):
                        detail += f" (recovery backup retained at {saved})"
                    rollback_errors.append(detail)
                else:
                    _remove_install_snapshot(snapshot)
            if rollback_errors:
                raise ValueError(
                    f"install of {current_component_id} failed ({error}); rollback also failed: "
                    + "; ".join(rollback_errors)
                ) from error
            raise
    for _target, snapshot in snapshots:
        _remove_install_snapshot(snapshot)


def restart_active_services(identifiers: list[str]) -> list[str]:
    """Restart affected user services that are currently active."""
    units = list(dict.fromkeys(
        SERVICE_COMPONENTS[identifier]
        for identifier in identifiers
        if identifier in SERVICE_COMPONENTS
    ))
    if not units:
        return []
    systemctl = shutil.which("systemctl")
    if systemctl is None:
        raise ValueError("systemctl is unavailable; restart affected user services manually")
    active = [
        unit
        for unit in units
        if subprocess.run(
            [systemctl, "--user", "is-active", "--quiet", unit],
            check=False,
            timeout=SYSTEMCTL_TIMEOUT_SECONDS,
        ).returncode == 0
    ]
    if not active:
        return []
    subprocess.run(
        [systemctl, "--user", "daemon-reload"],
        check=True,
        timeout=SYSTEMCTL_TIMEOUT_SECONDS,
    )
    for unit in active:
        subprocess.run(
            [systemctl, "--user", "restart", unit],
            check=True,
            timeout=SYSTEMCTL_TIMEOUT_SECONDS,
        )
    return active


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--manifest", type=Path, default=APPS_ROOT / "release-components.json"
    )
    parser.add_argument("--repo", default="actions-bot-builder/dotfiles")
    parser.add_argument("--downloads-root", type=Path, default=APPS_ROOT / ".build/downloads")
    subparsers = parser.add_subparsers(dest="command", required=True)
    for command in ("download", "install"):
        child = subparsers.add_parser(command)
        child.add_argument("--app", required=True)
        child.add_argument("--cpu", required=True)
        child.add_argument(
            "--release-version",
            help="install an earlier complete published version when the manifest version is not available",
        )
    subparsers.choices["install"].add_argument(
        "--install-dir", type=Path, default=Path.home() / ".local/bin"
    )
    subparsers.choices["install"].add_argument(
        "--data-dir",
        type=Path,
        default=Path(os.environ.get("XDG_DATA_HOME", str(Path.home() / ".local/share"))),
    )
    subparsers.choices["install"].add_argument(
        "--restart-services",
        action="store_true",
        help="restart affected active systemd user services after installation",
    )

    args = parser.parse_args(argv)
    try:
        manifest = load_manifest(args.manifest)
        if args.command == "download":
            download_app(
                args.app,
                args.cpu,
                manifest,
                args.repo,
                args.downloads_root.expanduser(),
                args.release_version,
            )
        else:
            order = APP_BUILD.binary_install_order(args.app, manifest)
            install_app(
                args.app,
                args.cpu,
                manifest,
                args.repo,
                args.downloads_root.expanduser(),
                args.install_dir.expanduser(),
                args.data_dir.expanduser(),
                args.release_version,
            )
            affected_services = [
                component_id for component_id in order if component_id in SERVICE_COMPONENTS
            ]
            if args.restart_services:
                restarted = restart_active_services(order)
                if restarted:
                    print("Restarted active user services: " + ", ".join(restarted))
                elif affected_services:
                    print("No affected user service was active")
            elif affected_services:
                units = ", ".join(SERVICE_COMPONENTS[item] for item in affected_services)
                print(
                    "Restart affected user services if they are running: " + units,
                    file=sys.stderr,
                )
    except (
        OSError, ValueError, subprocess.CalledProcessError, subprocess.TimeoutExpired,
        json.JSONDecodeError,
    ) as error:
        print(f"app-release: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
