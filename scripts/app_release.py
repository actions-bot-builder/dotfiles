#!/usr/bin/env python3
"""Download and atomically install versioned app binaries.

This is the client-side install tool. To publish an update, edit the component
sources and run ``make version APP=<component>``; the build tool applies the
required dependent-version cascade. Preview with ``make release-plan
BASE=<git-ref>``. The GitHub Actions release workflow builds, tests, and
publishes artifacts from the resulting versioned commit on main.
"""

from __future__ import annotations

import argparse
import fcntl
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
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
    if cpu not in manifest["cpu_targets"] or cpu == "native":
        targets = ", ".join(name for name in manifest["cpu_targets"] if name != "native")
        raise ValueError(f"unknown release CPU {cpu!r}; choose from {targets}")
    return component


def release_tag(component: dict[str, Any], manifest: dict[str, Any]) -> str:
    version = component["version"]
    return manifest["tag_format"].format(
        component=component["id"],
        version=version,
        sequence=version.removeprefix("v0.0."),
    )


def download_release(
    component: dict[str, Any],
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
) -> Path:
    if shutil.which("gh") is None:
        raise ValueError("GitHub CLI (gh) is required to download app releases")
    identifier = component["id"]
    destination = downloads_root / cpu / identifier
    destination.parent.mkdir(parents=True, exist_ok=True)
    if destination.is_symlink() or (destination.exists() and not destination.is_dir()):
        raise ValueError(f"download cache is not a regular directory: {destination}")
    staging = Path(tempfile.mkdtemp(prefix=f".{identifier}-", dir=destination.parent))
    backup = destination.parent / f".{identifier}-previous-{os.getpid()}"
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
                f"{identifier}-{cpu}-*",
                "--dir",
                str(staging),
            ],
            check=True,
        )
        expected_assets = binary_asset_names(component, cpu) + [
            APP_BUILD.runtime_asset_name(identifier, cpu, asset)
            for asset in component.get("runtime_assets", [])
        ]
        for asset_name in expected_assets:
            asset = staging / asset_name
            if asset.is_symlink() or not asset.is_file():
                raise ValueError(f"release asset is missing or not a regular file: {asset}")
        if component.get("plasmoid_bundle"):
            bundle_asset = staging / APP_BUILD.plasmoid_bundle_asset_name(identifier, cpu)
            if os.path.lexists(bundle_asset) and (
                bundle_asset.is_symlink() or not bundle_asset.is_file()
            ):
                raise ValueError(
                    f"release asset is missing or not a regular file: {bundle_asset}"
                )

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
    return [f"{component['id']}-{cpu}-{name}" for name in names]


def install_file(source: Path, destination: Path, *, mode: int = 0o755) -> bool:
    if source.is_symlink() or not source.is_file():
        raise ValueError(f"release asset is missing or not a regular file: {source}")
    destination.parent.mkdir(parents=True, exist_ok=True)
    if not destination.is_symlink() and destination.is_file() and destination.stat().st_mode & 0o777 == mode:
        if source.read_bytes() == destination.read_bytes():
            return False

    fd, temporary_name = tempfile.mkstemp(
        prefix=f".{destination.name}.", dir=destination.parent
    )
    temporary = Path(temporary_name)
    try:
        with os.fdopen(fd, "wb") as target, source.open("rb") as asset:
            shutil.copyfileobj(asset, target)
        temporary.chmod(mode)
        os.replace(temporary, destination)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise
    return True


def install_bytes(contents: bytes, destination: Path, *, mode: int = 0o644) -> bool:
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
        temporary.chmod(mode)
        os.replace(temporary, destination)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise
    return True


def install_runtime_tree(
    entries: list[tuple[Path, bytes]],
    destination: Path,
    *,
    allow_managed_common_ui_link: bool = False,
) -> bool:
    """Replace an app-owned runtime tree atomically, removing obsolete files.

    Plasmoid setup adds one relative ``plasmoids/common-ui`` link into the
    release bundle. That managed link is safe to retain while comparing or
    replacing a bundle; all other symlinks remain rejected.
    """
    destination = Path(destination)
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

    return _install_runtime_tree(entries, destination)


def _is_managed_common_ui_link(path: Path, destination: Path) -> bool:
    if path.relative_to(destination).parts[-2:] != ("plasmoids", "common-ui"):
        return False
    expected_module = destination / "libs" / "common-qt-qml" / "CommonUi"
    if not expected_module.is_dir() or expected_module.is_symlink():
        return False
    return path.resolve(strict=False) == expected_module.resolve(strict=False)


def _install_runtime_tree(entries: list[tuple[Path, bytes]], destination: Path) -> bool:
    destination.parent.mkdir(parents=True, exist_ok=True)
    staging = Path(tempfile.mkdtemp(prefix=f".{destination.name}-", dir=destination.parent))
    backup_container: Path | None = None
    backup: Path | None = None
    try:
        for relative, contents in entries:
            target = staging / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(contents)
            target.chmod(0o644)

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
            except BaseException:
                os.replace(backup, destination)
                raise
            shutil.rmtree(backup_container, ignore_errors=True)
            backup_container = None
        else:
            os.replace(staging, destination)
        return True
    finally:
        if staging.exists():
            shutil.rmtree(staging, ignore_errors=True)
        if backup_container is not None:
            if backup is not None and os.path.lexists(backup) and not os.path.lexists(destination):
                os.replace(backup, destination)
            shutil.rmtree(backup_container, ignore_errors=True)


def install_state_path(data_home: Path) -> Path:
    return data_home / "commonui-apps-launcher" / "installed.json"


def record_installed_components(
    identifiers: list[str], manifest: dict[str, Any], cpu: str, repo: str, data_home: Path
) -> None:
    state_path = install_state_path(data_home)
    state_path.parent.mkdir(parents=True, exist_ok=True)
    lock_path = state_path.with_name(state_path.name + ".lock")
    with lock_path.open("a+b") as lock_file:
        fcntl.flock(lock_file.fileno(), fcntl.LOCK_EX)
        if state_path.is_symlink():
            raise ValueError(f"install state must not be a symlink: {state_path}")
        if state_path.exists():
            try:
                current = json.loads(state_path.read_text(encoding="utf-8"))
            except json.JSONDecodeError as error:
                raise ValueError(f"invalid install state JSON: {state_path}") from error
            if not isinstance(current, dict):
                raise ValueError(f"install state must contain an object: {state_path}")
        else:
            current = {}

        components = APP_BUILD._index(manifest)
        updated = dict(current)
        for identifier in identifiers:
            try:
                component = components[identifier]
            except KeyError as error:
                raise ValueError(f"unknown component {identifier!r}") from error
            updated[identifier] = {
                "version": component["version"],
                "cpu": cpu,
                "repo": repo,
            }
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


def download_app(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
) -> None:
    component = require_release_target(identifier, cpu, manifest)
    destination = download_release(component, cpu, manifest, repo, downloads_root)
    print(f"Downloaded {release_tag(component, manifest)} ({cpu}) to {destination}")


def install_app(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    repo: str,
    downloads_root: Path,
    install_dir: Path,
    data_dir: Path,
) -> None:
    order = APP_BUILD.binary_install_order(identifier, manifest)
    prepared: list[
        tuple[
            dict[str, Any],
            Path,
            list[str],
            list[tuple[dict[str, Any], str, list[tuple[Path, bytes]] | None]],
            list[tuple[Path, bytes]] | None,
        ]
    ] = []
    for component_id in order:
        component = require_release_target(component_id, cpu, manifest)
        source_dir = download_release(component, cpu, manifest, repo, downloads_root)
        asset_names = binary_asset_names(component, cpu)
        for asset_name in asset_names:
            source = source_dir / asset_name
            if source.is_symlink() or not source.is_file():
                raise ValueError(f"release asset is missing or not a regular file: {source}")
        runtime_assets: list[
            tuple[dict[str, Any], str, list[tuple[Path, bytes]] | None]
        ] = []
        for asset in component.get("runtime_assets", []):
            asset_name = APP_BUILD.runtime_asset_name(component_id, cpu, asset)
            source = source_dir / asset_name
            if source.is_symlink() or not source.is_file():
                raise ValueError(f"release asset is missing or not a regular file: {source}")
            archive_entries = APP_BUILD.read_runtime_archive(source) if asset.get("archive") else None
            runtime_assets.append((asset, asset_name, archive_entries))
        bundle_entries: list[tuple[Path, bytes]] | None = None
        if component.get("plasmoid_bundle"):
            candidate = source_dir / APP_BUILD.plasmoid_bundle_asset_name(component_id, cpu)
            if os.path.lexists(candidate):
                if candidate.is_symlink() or not candidate.is_file():
                    raise ValueError(
                        f"release asset is missing or not a regular file: {candidate}"
                    )
                bundle_entries = APP_BUILD.read_runtime_archive(candidate)
        prepared.append((component, source_dir, asset_names, runtime_assets, bundle_entries))

    for component, source_dir, asset_names, runtime_assets, bundle_entries in prepared:
        component_id = component["id"]
        for asset_name in asset_names:
            source = source_dir / asset_name
            target = install_dir / asset_name.removeprefix(f"{component_id}-{cpu}-")
            if install_file(source, target):
                print(f"{component_id}: installed {target}")
            else:
                print(f"{component_id}: {target.name} unchanged")
        for asset, asset_name, archive_entries in runtime_assets:
            source = source_dir / asset_name
            if archive_entries is not None:
                target_dir = data_dir / asset["install"]
                changed = install_runtime_tree(archive_entries, target_dir)
                message = "installed" if changed else "unchanged"
                print(f"{component_id}: runtime archive {message} under {target_dir}")
            else:
                target = data_dir / asset["install"]
                if install_file(source, target, mode=0o644):
                    print(f"{component_id}: installed runtime asset {target}")
                else:
                    print(f"{component_id}: runtime asset {target.name} unchanged")
        if bundle_entries is not None:
            target_dir = data_dir / component["plasmoid_bundle"]["install"]
            changed = install_runtime_tree(
                bundle_entries,
                target_dir,
                allow_managed_common_ui_link=True,
            )
            message = "installed" if changed else "unchanged"
            print(f"{component_id}: plasmoid bundle {message} under {target_dir}")
    record_installed_components(order, manifest, cpu, repo, data_dir)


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
    subparsers.choices["install"].add_argument(
        "--install-dir", type=Path, default=Path.home() / ".local/bin"
    )
    subparsers.choices["install"].add_argument(
        "--data-dir",
        type=Path,
        default=Path(os.environ.get("XDG_DATA_HOME", str(Path.home() / ".local/share"))),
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
            )
        else:
            install_app(
                args.app,
                args.cpu,
                manifest,
                args.repo,
                args.downloads_root.expanduser(),
                args.install_dir.expanduser(),
                args.data_dir.expanduser(),
            )
    except (OSError, ValueError, subprocess.CalledProcessError, json.JSONDecodeError) as error:
        print(f"app-release: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
