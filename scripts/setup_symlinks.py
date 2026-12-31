#!/usr/bin/env python3
"""Install app-owned runtime symlinks and Plasma widget packages.

This standalone app-tree helper performs these actions:

* link app launchers, locally shipped icons, and systemd user units from this
  checkout into the user's XDG directories (including the RAM-build slice and
  its drop-ins, plus a link to the RAM-build reaper helper);
* link metadata-only Plasma widgets into
  ``$XDG_DATA_HOME/plasma/plasmoids/<package>`` and repair writable
  ``plasmoids/common-ui`` links to ``libs/common-qt-qml/CommonUi``;
* link generated CommonUI KDE schemes and Zed theme into their XDG
  data/config directories, and copy the generated Winc theme (Winc ignores
  symlinked theme files), without changing which desktop theme is active;
* migrate legacy Musicplayer widget IDs in Plasma's applet config;
* remove dead symlinks in the managed runtime directories that pointed into
  this checkout.

Guards:

* installation is planned before anything is changed, so a conflict leaves all
  managed links untouched;
* existing custom regular files and directories are never overwritten or
  deleted; the generated Zed theme may replace a regular file only when its
  contents already match the generated theme exactly, and the generated Winc
  copy is updated only when it still matches its managed content hash;
* symlinks pointing outside this checkout are treated as conflicts unless
  they are matching plasmoid links from a CommonUI checkout or links owned by
  the installer, or ``--replace-foreign-links`` is passed;
* an already-correct link is left alone, preserving its timestamp and inode;
* ``--dry-run`` and ``--check`` never mutate the filesystem.

The module is importable so the CommonUI Apps Installer can use the same API.
CLI exit codes: 0 success, 1 a conflict or ``--check`` mismatch, 2 invalid
arguments.
"""

from __future__ import annotations

import argparse
import fcntl
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from dataclasses import dataclass, field
from pathlib import Path
from typing import Iterable, Mapping, Sequence


SCRIPT_ROOT = Path(__file__).resolve().parent
APPS_ROOT = next(
    (
        candidate
        for candidate in (SCRIPT_ROOT.parent, SCRIPT_ROOT.parent.parent)
        if (candidate / "release-components.json").is_file()
    ),
    SCRIPT_ROOT.parent,
)
ALL_KINDS = ("plasmoids", "launchers", "services", "themes")
COMMONUI_INSTALLER_ROOT = Path("/usr/lib/commonui-installer")
SAFE_NAME_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9._-]*$")
LEGACY_MUSICPLAYER_PLUGIN_RE = re.compile(
    rb"^plugin=[^\r\n]*\.musicplayer-(control|taskbar)[ \t]*$", re.MULTILINE
)
IGNORED_TREES = {"build", "target", ".git", ".cache", "__pycache__"}


class SetupSymlinkError(ValueError):
    """A guarded setup action cannot proceed safely."""


@dataclass(frozen=True)
class PlasmoidPackage:
    name: str
    source: Path
    has_installer: bool


@dataclass(frozen=True)
class LinkSpec:
    kind: str
    source: Path
    destination: Path
    relative_target: bool = False
    replace_identical_file: bool = False
    copy_file: bool = False


@dataclass(frozen=True)
class LinkOutcome:
    kind: str
    source: Path | None
    destination: Path
    status: str
    detail: str = ""


@dataclass
class SetupReport:
    outcomes: list[LinkOutcome] = field(default_factory=list)
    warnings: list[str] = field(default_factory=list)

    @property
    def changed(self) -> list[LinkOutcome]:
        return [outcome for outcome in self.outcomes if outcome.status != "unchanged"]


def _xdg_directory(
    variable: str,
    fallback: Path,
    environ: Mapping[str, str] | None = None,
) -> Path:
    environ = os.environ if environ is None else environ
    configured = environ.get(variable, "").strip()
    if configured:
        path = Path(configured).expanduser()
        if not path.is_absolute():
            raise SetupSymlinkError(f"{variable} must be an absolute path")
        return path
    return Path.home() / fallback


def default_data_home(environ: Mapping[str, str] | None = None) -> Path:
    return _xdg_directory("XDG_DATA_HOME", Path(".local/share"), environ)


def default_config_home(environ: Mapping[str, str] | None = None) -> Path:
    return _xdg_directory("XDG_CONFIG_HOME", Path(".config"), environ)


def _is_within(path: Path, root: Path, *, follow_symlinks: bool = True) -> bool:
    try:
        candidate = Path(path)
        if follow_symlinks:
            candidate = candidate.resolve(strict=False)
        else:
            # A managed symlink's location belongs to its parent directory even
            # when its current target points outside every managed checkout.
            candidate = candidate.parent.resolve(strict=False) / candidate.name
        candidate.relative_to(Path(root).resolve(strict=False))
        return True
    except (OSError, RuntimeError, ValueError):
        return False


def _validate_name(name: str, *, kind: str) -> None:
    if not SAFE_NAME_RE.fullmatch(name):
        raise SetupSymlinkError(f"{kind} name is not a safe single path component: {name!r}")


def _is_plasmoid_package_dir(path: Path) -> bool:
    if path.name in {"common", "common-ui"} or path.name.startswith("."):
        return False
    if path.is_symlink() or not path.is_dir():
        return False
    return any(
        candidate.is_file() and not candidate.is_symlink()
        for candidate in (path / "metadata.json", path / "install.sh")
    )


def _is_plasmoid_root(path: Path) -> bool:
    return (
        path.is_dir()
        and not path.is_symlink()
        and (
            (path / "common-ui").is_symlink()
            or any(_is_plasmoid_package_dir(child) for child in path.iterdir())
        )
    )


def plasmoid_roots(apps_root: Path) -> list[Path]:
    root = Path(apps_root)
    candidates = [
        path
        for path in root.glob("*/plasmoids")
        if _is_plasmoid_root(path)
    ]
    direct = root / "plasmoids"
    if _is_plasmoid_root(direct):
        candidates.append(direct)
    return sorted(set(candidates))


def discover_plasmoid_packages(apps_root: Path) -> list[PlasmoidPackage]:
    packages: list[PlasmoidPackage] = []
    for plasmoid_root in plasmoid_roots(apps_root):
        for package_dir in sorted(plasmoid_root.iterdir()):
            if package_dir.name in {"common", "common-ui"} or package_dir.name.startswith("."):
                continue
            if package_dir.is_symlink() or not package_dir.is_dir():
                continue
            metadata_path = package_dir / "metadata.json"
            installer_path = package_dir / "install.sh"
            has_metadata = metadata_path.is_file() and not metadata_path.is_symlink()
            has_installer = installer_path.is_file() and not installer_path.is_symlink()
            if not has_metadata and not has_installer:
                continue
            _validate_name(package_dir.name, kind="plasmoid")
            if has_metadata:
                try:
                    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
                except (OSError, json.JSONDecodeError) as error:
                    raise SetupSymlinkError(
                        f"invalid Plasma widget metadata: {metadata_path}"
                    ) from error
                if not isinstance(metadata, dict):
                    raise SetupSymlinkError(
                        f"Plasma widget metadata must be an object: {metadata_path}"
                    )
                plugin = metadata.get("KPlugin")
                plugin_id = plugin.get("Id") if isinstance(plugin, dict) else None
                if isinstance(plugin_id, str) and plugin_id and plugin_id != package_dir.name:
                    raise SetupSymlinkError(
                        f"Plasma widget directory {package_dir.name!r} does not match "
                        f"metadata KPlugin.Id {plugin_id!r}"
                    )
            packages.append(
                PlasmoidPackage(
                    name=package_dir.name,
                    source=package_dir,
                    has_installer=has_installer,
                )
            )
    return packages


def _iter_app_directories(apps_root: Path) -> Iterable[Path]:
    root = Path(apps_root)
    for path in sorted(root.iterdir()):
        if path.is_symlink() or not path.is_dir():
            continue
        if path.name.startswith(".") or path.name in IGNORED_TREES:
            continue
        yield path


def discover_desktop_entries(apps_root: Path) -> list[Path]:
    entries: list[Path] = []
    for component in _iter_app_directories(apps_root):
        for desktop in sorted(component.glob("*.desktop")):
            if desktop.name == "metadata.desktop" or desktop.is_symlink() or not desktop.is_file():
                continue
            _validate_name(desktop.name, kind="desktop entry")
            entries.append(desktop)
    return entries


def _installer_desktop_marker(path: Path) -> str | None:
    """Return the owning app id when the release installer owns this desktop entry."""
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
                return stripped.split("=", 1)[1].strip() or None
    except (OSError, UnicodeError):
        return None
    return None


def _desktop_icon_name(desktop: Path) -> str | None:
    group = ""
    for line in desktop.read_text(encoding="utf-8").splitlines():
        stripped = line.strip()
        if stripped.startswith("[") and stripped.endswith("]"):
            group = stripped
            continue
        if group == "[Desktop Entry]" and stripped.startswith("Icon="):
            value = stripped[len("Icon=") :].strip()
            if value and not Path(value).is_absolute():
                return value
            return None
    return None


def _local_icon(apps_root: Path, component: Path, icon_name: str) -> Path | None:
    if not SAFE_NAME_RE.fullmatch(icon_name):
        return None
    for suffix in (".svg", ".png"):
        direct = component / f"{icon_name}{suffix}"
        if direct.is_file() and not direct.is_symlink():
            return direct
    for suffix in (".svg", ".png"):
        matches = sorted(
            path
            for path in Path(apps_root).glob(f"*/{icon_name}{suffix}")
            if path.is_file() and not path.is_symlink()
        )
        if matches:
            return matches[0]
    return None


def discover_systemd_units(apps_root: Path) -> list[Path]:
    root = Path(apps_root)
    units: set[Path] = set()
    patterns = (
        "*/*.service",
        "*/*.timer",
        "*/*/*.service",
        "*/*/*.timer",
        "*/*/*.slice",
        "*/*/*.slice.d/*.conf",
        "*/*/*.service.d/*.conf",
    )
    for pattern in patterns:
        for path in root.glob(pattern):
            relative = path.relative_to(root)
            if any(part in IGNORED_TREES or part.startswith(".") for part in relative.parts):
                continue
            if "tests" in relative.parts:
                continue
            if relative.parts[:2] == ("systemd", "system"):
                continue
            if path.is_symlink() or not path.is_file():
                continue
            _validate_name(path.name, kind="systemd unit")
            units.add(path)
    return sorted(units)


def _add_spec(specs: dict[Path, LinkSpec], spec: LinkSpec) -> None:
    existing = specs.get(spec.destination)
    if existing is None:
        specs[spec.destination] = spec
        return
    if existing.source.resolve(strict=False) != spec.source.resolve(strict=False):
        raise SetupSymlinkError(
            f"two sources claim the same destination {spec.destination}: "
            f"{existing.source} and {spec.source}"
        )


def build_link_specs(
    apps_root: Path,
    *,
    data_home: Path,
    config_home: Path,
    kinds: Sequence[str],
    common_ui_module: Path | None = None,
    include_plasmoid_packages: bool = True,
    home_dir: Path | None = None,
) -> list[LinkSpec]:
    apps_root = Path(apps_root)
    data_home = Path(data_home)
    config_home = Path(config_home)
    specs: dict[Path, LinkSpec] = {}

    if "plasmoids" in kinds and not (apps_root / "commonui-sdk.required").exists():
        module_dir = apps_root / "libs" / "common-qt-qml" / "CommonUi"
        if not module_dir.is_dir() and common_ui_module is not None:
            module_dir = Path(common_ui_module)
        if module_dir.is_dir():
            for plasmoid_root in plasmoid_roots(apps_root):
                # Installed package trees under /usr/lib are read-only. Their
                # common-ui link is prepared by the package build; setup only
                # repairs links in writable source checkouts and release bundles.
                if not os.access(plasmoid_root, os.W_OK):
                    continue
                _add_spec(
                    specs,
                    LinkSpec(
                        kind="common-ui",
                        source=module_dir,
                        destination=plasmoid_root / "common-ui",
                        relative_target=True,
                    ),
                )
        if include_plasmoid_packages:
            for package in discover_plasmoid_packages(apps_root):
                if package.has_installer:
                    continue
                _add_spec(
                    specs,
                    LinkSpec(
                        kind="plasmoid",
                        source=package.source,
                        destination=data_home / "plasma" / "plasmoids" / package.name,
                    ),
                )

    if "launchers" in kinds:
        for desktop in discover_desktop_entries(apps_root):
            destination = data_home / "applications" / desktop.name
            # Installed releases own the canonical desktop entry so KDE keeps
            # matching pinned launchers to their windows. Leave it in place;
            # a dev symlink would replace it and split the app identity again.
            if _installer_desktop_marker(destination) is None:
                _add_spec(
                    specs,
                    LinkSpec(
                        kind="desktop",
                        source=desktop,
                        destination=destination,
                    ),
                )
            icon_name = _desktop_icon_name(desktop)
            if not icon_name:
                continue
            icon = _local_icon(apps_root, desktop.parent, icon_name)
            if icon is None:
                continue
            _add_spec(
                specs,
                LinkSpec(
                    kind="icon",
                    source=icon,
                    destination=data_home / "icons" / "hicolor" / "scalable" / "apps" / icon.name,
                ),
            )

    if "services" in kinds:
        for unit in discover_systemd_units(apps_root):
            relative = unit.relative_to(apps_root)
            if relative.parts[:2] == ("systemd", "user"):
                destination = config_home / "systemd" / "user" / Path(*relative.parts[2:])
            else:
                destination = config_home / "systemd" / "user" / unit.name
            _add_spec(
                specs,
                LinkSpec(
                    kind="unit",
                    source=unit,
                    destination=destination,
                ),
            )

    if "themes" in kinds:
        generated = apps_root / "libs" / "design-tokens" / "generated"
        theme_files = (
            (
                generated / "kde" / "color-schemes" / "CommonUiKanagawaWave.colors",
                data_home / "color-schemes" / "CommonUiKanagawaWave.colors",
            ),
            (
                generated / "kde" / "plasma" / "desktoptheme" / "CommonUiKanagawaWave",
                data_home / "plasma" / "desktoptheme" / "CommonUiKanagawaWave",
            ),
            (
                generated / "kde" / "konsole" / "CommonUiKanagawaWave.colorscheme",
                data_home / "konsole" / "CommonUiKanagawaWave.colorscheme",
            ),
        )
        for source, destination in theme_files:
            if source.exists():
                _add_spec(
                    specs,
                    LinkSpec(kind="design-theme", source=source, destination=destination),
                )
        zed_theme = generated / "zed" / "commonui-kanagawa-wave.json"
        if zed_theme.is_file():
            _add_spec(
                specs,
                LinkSpec(
                    kind="zed-theme",
                    source=zed_theme,
                    destination=config_home / "zed" / "themes" / zed_theme.name,
                    replace_identical_file=True,
                ),
            )
        winc_theme = generated / "winc" / "commonui-kanagawa-wave.json"
        if winc_theme.is_file():
            _add_spec(
                specs,
                LinkSpec(
                    kind="winc-theme",
                    source=winc_theme,
                    destination=config_home / "winc" / "themes" / winc_theme.name,
                    copy_file=True,
                ),
            )
        vscode_theme = generated / "vscode"
        if vscode_theme.is_dir() and (vscode_theme / "package.json").is_file():
            resolved_home = Path.home() if home_dir is None else Path(home_dir)
            for editor_dir in (".vscode", ".vscode-insiders"):
                editor_root = resolved_home / editor_dir
                if editor_root.is_dir():
                    _add_spec(
                        specs,
                        LinkSpec(
                            kind="vscode-theme",
                            source=vscode_theme,
                            destination=editor_root / "extensions" / "commonui-kanagawa-wave-theme",
                        ),
                    )

    return list(specs.values())


def _expected_target(spec: LinkSpec) -> str:
    source = os.path.abspath(spec.source)
    if spec.relative_target:
        return os.path.relpath(source, os.path.abspath(spec.destination.parent))
    return source


def _managed_copy_marker(destination: Path) -> Path:
    return destination.with_name(f".{destination.name}.commonui-sha256")


def _sha256_hex(contents: bytes) -> str:
    return hashlib.sha256(contents).hexdigest()


def _plasmoid_metadata_id(package_dir: Path) -> str | None:
    metadata_path = package_dir / "metadata.json"
    if metadata_path.is_symlink() or not metadata_path.is_file():
        return None
    try:
        metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None
    plugin = metadata.get("KPlugin") if isinstance(metadata, dict) else None
    identifier = plugin.get("Id") if isinstance(plugin, dict) else None
    return identifier if isinstance(identifier, str) and identifier else None


def _managed_plasmoid_roots(destination: Path) -> tuple[Path, ...]:
    roots = [COMMONUI_INSTALLER_ROOT]
    if len(destination.parents) >= 3:
        data_home = destination.parents[2]
        roots.append(data_home / "commonui-installer")
        roots.append(data_home / "commonui-apps-launcher" / "plasmoid-sources")
    return tuple(roots)


def _is_managed_plasmoid_link(
    spec: LinkSpec, destination: Path, current_target: Path
) -> bool:
    if spec.kind != "plasmoid":
        return False
    target = current_target.resolve(strict=False)
    if target.name != destination.name or target.parent.name != "plasmoids":
        return False
    if any(_is_within(target, root) for root in _managed_plasmoid_roots(destination)):
        return True

    # Development installs link the checkout's top-level plasmoids directly.
    # Recognize the same package in a standalone checkout even when the
    # installed installer has no checkout root in its source selection.
    checkout = target.parent.parent
    return (
        (checkout / ".git").exists()
        and (checkout / "release-components.json").is_file()
        and (checkout / "libs/common-qt-qml/CommonUi/qmldir").is_file()
        and _plasmoid_metadata_id(target) == destination.name
        and _plasmoid_metadata_id(Path(spec.source)) == destination.name
    )


def _is_managed_theme_link(
    spec: LinkSpec,
    destination: Path,
    current_target: Path,
    *,
    data_home: Path | None = None,
) -> bool:
    if spec.kind not in {"design-theme", "zed-theme", "winc-theme", "vscode-theme"}:
        return False
    target = current_target.resolve(strict=False)
    marker = ("libs", "design-tokens", "generated")
    target_parts = target.parts
    source_parts = Path(spec.source).resolve(strict=False).parts

    def relative_under_generated(parts: tuple[str, ...]) -> tuple[str, ...] | None:
        for idx in range(len(parts) - len(marker)):
            if parts[idx : idx + len(marker)] == marker:
                return parts[idx + len(marker) :]
        return None

    target_rel = relative_under_generated(target_parts)
    source_rel = relative_under_generated(source_parts)
    if not target_rel or target_rel != source_rel:
        return False
    if data_home is not None and _is_within(target, Path(data_home) / "commonui-themes"):
        return True
    for parent in target.parents:
        if (
            (parent / "libs" / "design-tokens" / "generated").is_dir()
            and (parent / "release-components.json").is_file()
            and (parent / ".git").exists()
        ):
            return True
    return False


def register_vscode_theme_extension(
    spec: LinkSpec,
    *,
    dry_run: bool = False,
) -> tuple[LinkOutcome | None, str | None]:
    package_path = Path(spec.source) / "package.json"
    try:
        manifest = json.loads(package_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError):
        return None, f"could not read VS Code theme manifest: {package_path}"
    publisher = manifest.get("publisher")
    name = manifest.get("name")
    version = manifest.get("version")
    if not all(isinstance(v, str) and v for v in (publisher, name, version)):
        return None, f"invalid VS Code theme manifest: {package_path}"
    ext_id = f"{publisher}.{name}"
    registry = spec.destination.parent / "extensions.json"
    if registry.is_symlink():
        return None, f"refusing to modify symlinked VS Code extensions registry: {registry}"
    if os.path.lexists(registry) and not registry.is_file():
        return None, f"refusing to modify non-regular VS Code extensions registry: {registry}"

    entries: list[object] = []
    if registry.is_file():
        try:
            parsed = json.loads(registry.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError):
            return None, f"could not parse VS Code extensions registry: {registry}"
        if not isinstance(parsed, list):
            return None, f"unexpected VS Code extensions registry format: {registry}"
        entries = parsed

    desired_path = os.path.abspath(spec.destination)
    desired_rel = spec.destination.name
    updated = False
    found = False
    new_entries: list[object] = []
    for item in entries:
        ident = item.get("identifier") if isinstance(item, dict) else None
        if isinstance(ident, dict) and ident.get("id") == ext_id:
            found = True
            loc = item.get("location")
            if (
                item.get("version") == version
                and isinstance(loc, dict)
                and loc.get("$mid") == 1
                and loc.get("path") == desired_path
                and loc.get("scheme") == "file"
                and item.get("relativeLocation") == desired_rel
            ):
                new_entries.append(item)
            else:
                merged = dict(item)
                merged["identifier"] = {"id": ext_id}
                merged["version"] = version
                merged["location"] = {"$mid": 1, "path": desired_path, "scheme": "file"}
                merged["relativeLocation"] = desired_rel
                new_entries.append(merged)
                updated = True
        else:
            new_entries.append(item)
    if not found:
        new_entries.append(
            {
                "identifier": {"id": ext_id},
                "version": version,
                "location": {"$mid": 1, "path": desired_path, "scheme": "file"},
                "relativeLocation": desired_rel,
            }
        )
        updated = True

    if not updated:
        return LinkOutcome("vscode-extensions-registry", spec.source, registry, "unchanged"), None
    if dry_run:
        return LinkOutcome("vscode-extensions-registry", spec.source, registry, "would-update-generated-copy"), None
    registry.parent.mkdir(parents=True, exist_ok=True)
    _atomic_write_bytes(
        registry,
        (json.dumps(new_entries, separators=(",", ":")) + "\n").encode("utf-8"),
        0o644,
    )
    return LinkOutcome("vscode-extensions-registry", spec.source, registry, "updated-generated-copy"), None


def _is_matching_installed_plasmoid(source: Path, destination: Path) -> bool:
    identifier = destination.name
    return (
        source.is_dir()
        and not source.is_symlink()
        and destination.is_dir()
        and not destination.is_symlink()
        and _plasmoid_metadata_id(source) == identifier
        and _plasmoid_metadata_id(destination) == identifier
    )


def _atomic_symlink(
    target: str,
    destination: Path,
    *,
    identical_file_source: Path | None = None,
) -> None:
    destination.parent.mkdir(parents=True, exist_ok=True)
    if os.path.lexists(destination) and not destination.is_symlink():
        identical = (
            identical_file_source is not None
            and destination.is_file()
            and destination.read_bytes() == identical_file_source.read_bytes()
        )
        if not identical:
            raise SetupSymlinkError(
                f"refusing to overwrite existing non-symlink at {destination}"
            )
    descriptor, temporary_name = tempfile.mkstemp(
        prefix=f".{destination.name}.", dir=destination.parent
    )
    os.close(descriptor)
    temporary = Path(temporary_name)
    temporary.unlink()
    try:
        os.symlink(target, temporary)
        if os.path.lexists(destination) and not destination.is_symlink():
            identical = (
                identical_file_source is not None
                and destination.is_file()
                and destination.read_bytes() == identical_file_source.read_bytes()
            )
            if not identical:
                raise SetupSymlinkError(
                    f"refusing to overwrite existing non-symlink at {destination}"
                )
        os.replace(temporary, destination)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def _replace_installed_plasmoid_directory(spec: LinkSpec, target: str) -> Path:
    destination = spec.destination
    backup_root = destination.parents[2] / "commonui-apps-launcher" / "backups" / "plasmoids"
    timestamp = time.time_ns()
    backup = backup_root / f"{destination.name}-{timestamp}"
    while os.path.lexists(backup):
        timestamp += 1
        backup = backup_root / f"{destination.name}-{timestamp}"

    backup_root.mkdir(parents=True, exist_ok=True)
    try:
        shutil.copytree(destination, backup, symlinks=True)
    except BaseException:
        shutil.rmtree(backup, ignore_errors=True)
        raise
    displaced = destination.with_name(f".{destination.name}.commonui-migration-{timestamp}")
    try:
        os.replace(destination, displaced)
        _atomic_symlink(target, destination)
    except BaseException:
        if os.path.lexists(displaced) and not os.path.lexists(destination):
            os.replace(displaced, destination)
        shutil.rmtree(backup, ignore_errors=True)
        raise
    shutil.rmtree(displaced, ignore_errors=True)
    return backup


def _snapshot_link_destination(path: Path) -> tuple[str, str | Path | None]:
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
    raise SetupSymlinkError(f"cannot preserve unsupported destination type at {path}")


def _restore_link_destination(path: Path, snapshot: tuple[str, str | Path | None]) -> None:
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


def apply_link_specs(
    specs: Sequence[LinkSpec],
    apps_root: Path | Sequence[Path],
    *,
    replace_foreign: bool = False,
    replace_foreign_roots: Sequence[Path] = (),
    dry_run: bool = False,
    report_conflicts: bool = False,
    data_home: Path | None = None,
) -> list[LinkOutcome]:
    """Validate every link first, then apply them atomically.

    With `dry_run` and `report_conflicts`, conflicting destinations are returned as
    `conflict` outcomes instead of raising, so callers can inspect every link in one pass.
    """
    if isinstance(apps_root, (str, os.PathLike)):
        allowed_roots = (Path(apps_root),)
    else:
        allowed_roots = tuple(Path(root) for root in apps_root)
    legacy_roots = tuple(Path(root) for root in replace_foreign_roots)
    plans: list[tuple[LinkSpec, str, str]] = []
    conflicts: list[str] = []
    conflict_outcomes: list[LinkOutcome] = []
    collect_conflicts = dry_run and report_conflicts

    def record_conflict(spec: LinkSpec, message: str) -> None:
        conflicts.append(message)
        if collect_conflicts:
            conflict_outcomes.append(
                LinkOutcome(spec.kind, spec.source, spec.destination, "conflict", "")
            )

    for spec in specs:
        source = Path(spec.source)
        if not source.exists():
            record_conflict(spec, f"missing source for {spec.kind}: {source}")
            continue
        if not any(_is_within(source, root) for root in allowed_roots):
            record_conflict(spec, f"source is outside the app checkout: {source}")
            continue
        _validate_name(spec.destination.name, kind=spec.kind)
        expected = _expected_target(spec)
        destination = Path(spec.destination)

        if spec.copy_file:
            marker = _managed_copy_marker(destination)
            if destination.is_symlink():
                current = os.readlink(destination)
                current_target = Path(current)
                if not current_target.is_absolute():
                    current_target = destination.parent / current_target
                if (
                    destination.resolve(strict=False) == source.resolve()
                    or any(_is_within(current_target, root) for root in allowed_roots)
                    or _is_managed_theme_link(spec, destination, current_target, data_home=data_home)
                    or replace_foreign
                    or any(_is_within(destination, root) for root in legacy_roots)
                ):
                    plans.append((spec, "copy", expected))
                else:
                    record_conflict(
                        spec,
                        f"foreign symlink at {destination} -> {current} "
                        "(use --replace-foreign-links to replace it)",
                    )
            elif os.path.lexists(destination):
                if not destination.is_file():
                    kind = "directory" if destination.is_dir() else "non-regular file"
                    record_conflict(
                        spec,
                        f"existing {kind} at {destination}; refusing to overwrite",
                    )
                else:
                    try:
                        existing_bytes = destination.read_bytes()
                        source_bytes = source.read_bytes()
                        marker_matches = (
                            marker.is_file()
                            and marker.read_text(encoding="ascii").strip()
                            == _sha256_hex(existing_bytes)
                        )
                    except (OSError, UnicodeError):
                        record_conflict(
                            spec,
                            f"existing unreadable file at {destination}; refusing to overwrite",
                        )
                    else:
                        if existing_bytes == source_bytes:
                            if marker_matches:
                                plans.append((spec, "unchanged", expected))
                            else:
                                plans.append((spec, "adopt-copy", expected))
                        elif marker_matches:
                            plans.append((spec, "update-copy", expected))
                        else:
                            record_conflict(
                                spec,
                                f"existing regular file at {destination}; refusing to overwrite",
                            )
            else:
                plans.append((spec, "copy", expected))
            continue

        if destination.is_symlink():
            current = os.readlink(destination)
            same_target = current == expected or destination.resolve(strict=False) == source.resolve()
            current_target = Path(current)
            if not current_target.is_absolute():
                current_target = destination.parent / current_target
            if same_target:
                plans.append((spec, "unchanged", expected))
            elif (
                any(
                    _is_within(destination, root, follow_symlinks=False)
                    for root in allowed_roots
                )
                or any(_is_within(current_target, root) for root in allowed_roots)
                or _is_managed_plasmoid_link(spec, destination, current_target)
                or _is_managed_theme_link(spec, destination, current_target, data_home=data_home)
                or replace_foreign
                or any(_is_within(destination, root) for root in legacy_roots)
            ):
                plans.append((spec, "relink", expected))
            else:
                record_conflict(
                    spec,
                    f"foreign symlink at {destination} -> {current} "
                    "(use --replace-foreign-links to replace it)",
                )
        elif os.path.lexists(destination):
            if spec.kind == "plasmoid" and _is_matching_installed_plasmoid(
                source, destination
            ):
                plans.append((spec, "replace-plasmoid-directory", expected))
                continue
            kind = "directory" if destination.is_dir() else "regular file"
            identical = False
            if spec.replace_identical_file and destination.is_file() and not destination.is_symlink():
                try:
                    identical = destination.read_bytes() == source.read_bytes()
                except OSError:
                    identical = False
            if identical:
                plans.append((spec, "relink-identical", expected))
            else:
                record_conflict(
                    spec,
                    f"existing {kind} at {destination}; refusing to overwrite",
                )
        else:
            plans.append((spec, "link", expected))

    if conflicts and not collect_conflicts:
        raise SetupSymlinkError(
            "refusing to change runtime links:\n  " + "\n  ".join(conflicts)
        )

    outcomes: list[LinkOutcome] = list(conflict_outcomes)
    rollback: list[tuple[Path, tuple[str, str | Path | None], Path | None]] = []
    copy_actions = {"copy", "update-copy", "adopt-copy"}
    try:
        for spec, action, target in plans:
            if action == "unchanged":
                status = "unchanged"
                detail = ""
            elif dry_run:
                status = {
                    "link": "would-link",
                    "relink": "would-relink",
                    "relink-identical": "would-relink-identical-copy",
                    "replace-plasmoid-directory": "would-migrate",
                    "copy": "would-copy",
                    "update-copy": "would-update-generated-copy",
                    "adopt-copy": "would-adopt-generated-copy",
                }[action]
                detail = ""
            else:
                snapshot = _snapshot_link_destination(spec.destination)
                marker = (
                    _managed_copy_marker(spec.destination)
                    if action in copy_actions
                    else None
                )
                marker_snapshot = (
                    _snapshot_link_destination(marker) if marker is not None else None
                )
                migration_backup: Path | None = None
                try:
                    if action == "replace-plasmoid-directory":
                        migration_backup = _replace_installed_plasmoid_directory(spec, target)
                        status = "migrated"
                        detail = f"preserved the previous widget files at {migration_backup}"
                    elif action in copy_actions:
                        assert marker is not None
                        spec.destination.parent.mkdir(parents=True, exist_ok=True)
                        source_bytes = spec.source.read_bytes()
                        if action == "copy":
                            _atomic_write_bytes(
                                spec.destination,
                                source_bytes,
                                spec.source.stat().st_mode & 0o777,
                            )
                            status = "copied"
                        elif action == "update-copy":
                            _atomic_write_bytes(
                                spec.destination,
                                source_bytes,
                                spec.source.stat().st_mode & 0o777,
                            )
                            status = "updated-generated-copy"
                        else:
                            status = "adopted-generated-copy"
                        _atomic_write_bytes(
                            marker,
                            (_sha256_hex(source_bytes) + "\n").encode("ascii"),
                            0o644,
                        )
                        detail = ""
                    else:
                        _atomic_symlink(
                            target,
                            spec.destination,
                            identical_file_source=spec.source if action == "relink-identical" else None,
                        )
                        status = "linked" if action == "link" else (
                            "relinked-identical-copy" if action == "relink-identical" else "relinked"
                        )
                        detail = ""
                except BaseException:
                    # Let the batch rollback restore this destination along with
                    # earlier links; preserving the snapshot here also gives the
                    # caller one consistent place to report rollback failures.
                    rollback.append((spec.destination, snapshot, migration_backup))
                    if marker is not None and marker_snapshot is not None:
                        rollback.append((marker, marker_snapshot, None))
                    raise
                rollback.append((spec.destination, snapshot, migration_backup))
                if marker is not None and marker_snapshot is not None:
                    rollback.append((marker, marker_snapshot, None))
            outcomes.append(
                LinkOutcome(spec.kind, spec.source, spec.destination, status, detail)
            )
    except BaseException as error:
        rollback_errors: list[str] = []
        for destination, snapshot, migration_backup in reversed(rollback):
            try:
                _restore_link_destination(destination, snapshot)
                if migration_backup is not None:
                    shutil.rmtree(migration_backup, ignore_errors=True)
                if isinstance(snapshot[1], Path):
                    if snapshot[1].is_dir():
                        shutil.rmtree(snapshot[1], ignore_errors=True)
                    else:
                        snapshot[1].unlink(missing_ok=True)
            except OSError as rollback_error:
                rollback_errors.append(f"{destination}: {rollback_error}")
        if rollback_errors:
            raise SetupSymlinkError(
                f"link batch failed ({error}); rollback also failed: "
                + "; ".join(rollback_errors)
            ) from error
        raise
    else:
        for _destination, snapshot, _migration_backup in rollback:
            if isinstance(snapshot[1], Path):
                if snapshot[1].is_dir():
                    shutil.rmtree(snapshot[1], ignore_errors=True)
                else:
                    snapshot[1].unlink(missing_ok=True)
    return outcomes


def _atomic_write_bytes(path: Path, contents: bytes, mode: int) -> None:
    descriptor, temporary_name = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
    temporary = Path(temporary_name)
    try:
        with os.fdopen(descriptor, "wb") as stream:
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


def _unique_backup(path: Path) -> Path:
    stamp = time.strftime("%Y%m%d-%H%M%S", time.gmtime())
    backup = path.with_name(f"{path.name}.bak-{stamp}")
    suffix = 1
    while backup.exists():
        backup = path.with_name(f"{path.name}.bak-{stamp}-{suffix}")
        suffix += 1
    return backup


def _prune_musicplayer_config_backups(path: Path, *, keep: int = 10) -> None:
    pattern = re.compile(re.escape(path.name) + r"\.bak-[0-9]{8}-[0-9]{6}(?:-[0-9]+)?$")
    backups = sorted(
        (
            candidate
            for candidate in path.parent.iterdir()
            if pattern.fullmatch(candidate.name)
            and candidate.is_file()
            and not candidate.is_symlink()
        ),
        key=lambda candidate: (candidate.stat().st_mtime_ns, candidate.name),
        reverse=True,
    )
    for stale in backups[keep:]:
        stale.unlink()


def _plasmashell_is_running() -> bool:
    process_root = Path("/proc")
    try:
        processes = list(process_root.iterdir())
    except OSError:
        return False
    current_uid = os.getuid()
    for process in processes:
        if not process.name.isdecimal():
            continue
        try:
            if process.stat().st_uid != current_uid:
                continue
            if (process / "comm").read_text(encoding="utf-8").strip() == "plasmashell":
                return True
        except OSError:
            continue
    return False


def migrate_musicplayer_plasmoid_ids(
    config_home: Path, *, dry_run: bool = False
) -> LinkOutcome | None:
    config = Path(config_home) / "plasma-org.kde.plasma.desktop-appletsrc"
    if not os.path.lexists(config):
        return None
    if config.is_symlink():
        return LinkOutcome(
            "plasma-config",
            config,
            config,
            "skipped-symlink",
            "left the symlink target untouched; migrate the owning synced config explicitly",
        )
    if not config.is_file():
        return None
    try:
        original = config.read_bytes()
    except OSError:
        return None
    updated = LEGACY_MUSICPLAYER_PLUGIN_RE.sub(
        lambda match: b"plugin=org.commonui.musicplayer-" + match.group(1),
        original,
    )
    if updated == original:
        return None
    if dry_run:
        return LinkOutcome("plasma-config", config, config, "would-migrate")
    if _plasmashell_is_running():
        return LinkOutcome(
            "plasma-config",
            config,
            config,
            "skipped-plasmashell-running",
            "close Plasma Shell and run setup-symlinks again to migrate applet IDs safely",
        )

    lock_path = config.with_name(config.name + ".lock")
    try:
        lock_fd = os.open(
            lock_path,
            os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
            0o600,
        )
        try:
            fcntl.flock(lock_fd, fcntl.LOCK_EX)
            if config.is_symlink() or not config.is_file():
                return None
            original = config.read_bytes()
            updated = LEGACY_MUSICPLAYER_PLUGIN_RE.sub(
                lambda match: b"plugin=org.commonui.musicplayer-" + match.group(1),
                original,
            )
            if updated == original:
                return None
            backup = _unique_backup(config)
            shutil.copy2(config, backup)
            with backup.open("rb") as backup_file:
                os.fsync(backup_file.fileno())
            backup_directory_fd = os.open(
                backup.parent, os.O_RDONLY | os.O_DIRECTORY
            )
            try:
                os.fsync(backup_directory_fd)
            finally:
                os.close(backup_directory_fd)
            _atomic_write_bytes(config, updated, config.stat().st_mode & 0o777)
            _prune_musicplayer_config_backups(config)
            return LinkOutcome("plasma-config", config, config, "migrated")
        finally:
            fcntl.flock(lock_fd, fcntl.LOCK_UN)
            os.close(lock_fd)
    except OSError:
        return None


def retire_stale_links(
    apps_root: Path,
    *,
    data_home: Path,
    config_home: Path,
    kinds: Sequence[str],
    dry_run: bool = False,
    bin_home: Path | None = None,
    home_dir: Path | None = None,
) -> list[LinkOutcome]:
    directories: list[Path] = []
    if "plasmoids" in kinds:
        directories.append(Path(data_home) / "plasma" / "plasmoids")
    if "launchers" in kinds:
        directories.extend(
            (
                Path(data_home) / "applications",
                Path(data_home) / "icons" / "hicolor" / "scalable" / "apps",
                Path(data_home) / "icons" / "hicolor" / "48x48" / "apps",
                Path(data_home) / "pie_menu",
            )
        )
    if "services" in kinds:
        directories.append(Path(config_home) / "systemd" / "user")
        if bin_home is not None:
            directories.append(Path(bin_home))
    if "themes" in kinds:
        resolved_home = Path.home() if home_dir is None else Path(home_dir)
        directories.extend(
            (
                Path(data_home) / "color-schemes",
                Path(data_home) / "plasma" / "desktoptheme",
                Path(data_home) / "konsole",
                Path(config_home) / "zed" / "themes",
                resolved_home / ".vscode" / "extensions",
                resolved_home / ".vscode-insiders" / "extensions",
            )
        )

    outcomes: list[LinkOutcome] = []
    for directory in directories:
        if directory.is_symlink() or not directory.is_dir():
            continue
        candidates: list[Path] = []
        for path in directory.rglob("*"):
            relative = path.relative_to(directory)
            if len(relative.parts) > 2:
                continue
            if path.is_symlink():
                candidates.append(path)
        for link in sorted(candidates):
            if link.exists():
                continue
            resolved = Path(os.path.realpath(link))
            if not _is_within(resolved, apps_root):
                continue
            if not dry_run:
                try:
                    link.unlink()
                except OSError:
                    continue
                parent = link.parent
                if parent != directory:
                    try:
                        parent.rmdir()
                    except OSError:
                        pass
            outcomes.append(
                LinkOutcome(
                    "stale",
                    resolved,
                    link,
                    "would-remove" if dry_run else "removed",
                )
            )
    return outcomes


def _setup_lock(data_home: Path):
    directory = data_home / "commonui-apps-launcher"
    directory.mkdir(parents=True, exist_ok=True, mode=0o700)
    lock_path = directory / "setup-symlinks.lock"
    if lock_path.is_symlink():
        raise SetupSymlinkError(f"setup lock must not be a symlink: {lock_path}")
    descriptor = os.open(
        lock_path,
        os.O_CREAT | os.O_RDWR | getattr(os, "O_NOFOLLOW", 0),
        0o600,
    )
    try:
        fcntl.flock(descriptor, fcntl.LOCK_EX)
    except BaseException:
        os.close(descriptor)
        raise
    return descriptor


def _release_setup_lock(descriptor: int) -> None:
    try:
        fcntl.flock(descriptor, fcntl.LOCK_UN)
    finally:
        os.close(descriptor)


def setup_symlinks_for_roots(
    apps_roots: Sequence[Path | str],
    *,
    data_home: Path | str | None = None,
    config_home: Path | str | None = None,
    kinds: Sequence[str] | None = None,
    dry_run: bool = False,
    replace_foreign: bool = False,
    replace_foreign_roots: Sequence[Path | str] = (),
    run_package_installers: bool = False,
    bin_home: Path | str | None = None,
    home_dir: Path | str | None = None,
    report_conflicts: bool = False,
    check_sdk: bool = True,
) -> SetupReport:
    """Plan links from several app roots together, then apply them once."""
    roots = tuple(dict.fromkeys(Path(root) for root in apps_roots))
    if not roots:
        raise SetupSymlinkError("at least one app checkout root is required")
    if dry_run:
        return _setup_symlinks_for_roots_locked(
            apps_roots,
            data_home=data_home,
            config_home=config_home,
            kinds=kinds,
            dry_run=True,
            replace_foreign=replace_foreign,
            replace_foreign_roots=replace_foreign_roots,
            run_package_installers=run_package_installers,
            bin_home=bin_home,
            home_dir=home_dir,
            report_conflicts=report_conflicts,
            check_sdk=check_sdk,
        )
    resolved_data_home = default_data_home() if data_home is None else Path(data_home)
    if not resolved_data_home.is_absolute():
        raise SetupSymlinkError("data_home must be an absolute path")
    for apps_root in roots:
        if not apps_root.is_dir():
            raise SetupSymlinkError(f"app checkout not found: {apps_root}")
    lock = _setup_lock(resolved_data_home)
    try:
        return _setup_symlinks_for_roots_locked(
            apps_roots,
            data_home=resolved_data_home,
            config_home=config_home,
            kinds=kinds,
            dry_run=False,
            replace_foreign=replace_foreign,
            replace_foreign_roots=replace_foreign_roots,
            run_package_installers=run_package_installers,
            bin_home=bin_home,
            home_dir=home_dir,
            report_conflicts=report_conflicts,
            check_sdk=check_sdk,
        )
    finally:
        _release_setup_lock(lock)


def _setup_symlinks_for_roots_locked(
    apps_roots: Sequence[Path | str],
    *,
    data_home: Path | str | None = None,
    config_home: Path | str | None = None,
    kinds: Sequence[str] | None = None,
    dry_run: bool = False,
    replace_foreign: bool = False,
    replace_foreign_roots: Sequence[Path | str] = (),
    run_package_installers: bool = False,
    bin_home: Path | str | None = None,
    home_dir: Path | str | None = None,
    report_conflicts: bool = False,
    check_sdk: bool = True,
) -> SetupReport:
    """Plan and apply links while the data-home setup lock is held."""
    roots = tuple(dict.fromkeys(Path(root) for root in apps_roots))
    if not roots:
        raise SetupSymlinkError("at least one app checkout root is required")
    for apps_root in roots:
        if not apps_root.is_dir():
            raise SetupSymlinkError(f"app checkout not found: {apps_root}")
    selected = tuple(ALL_KINDS) if not kinds else tuple(kinds)
    unknown = [kind for kind in selected if kind not in ALL_KINDS]
    if unknown:
        raise SetupSymlinkError(f"unknown link kind(s): {', '.join(unknown)}")
    data_home = default_data_home() if data_home is None else Path(data_home)
    config_home = default_config_home() if config_home is None else Path(config_home)
    bin_home = Path.home() / ".local" / "bin" if bin_home is None else Path(bin_home)
    resolved_home = Path.home() if home_dir is None else Path(home_dir)
    for label, path in (
        ("data_home", data_home),
        ("config_home", config_home),
        ("bin_home", bin_home),
    ):
        if not path.is_absolute():
            raise SetupSymlinkError(f"{label} must be an absolute path")

    report = SetupReport()
    packages: list[PlasmoidPackage] = []
    package_names: set[str] = set()
    if "plasmoids" in selected:
        # Verify SDK-based packages before touching any existing links.
        if check_sdk:
            requirements = set()
            for root in roots:
                marker = root / "commonui-sdk.required"
                if marker.is_symlink():
                    raise SetupSymlinkError(f"invalid SDK marker: {marker}")
                if marker.is_file():
                    requirements.add(marker.read_text(encoding="ascii").strip())
            for version in sorted(requirements):
                try:
                    probe = subprocess.run(
                        [sys.executable, str(Path(__file__).with_name("check_commonui_sdk.py")), version],
                        capture_output=True, text=True, timeout=30, check=False,
                    )
                except subprocess.TimeoutExpired as error:
                    raise SetupSymlinkError("CommonUI SDK probe timed out") from error
                if probe.returncode:
                    raise SetupSymlinkError(probe.stderr.strip() or "CommonUI SDK probe failed")
        # Roots are ordered by preference: installed release bundles come
        # before the checkout, so the first package with an ID wins.
        for apps_root in roots:
            for package in discover_plasmoid_packages(apps_root):
                if package.name in package_names:
                    continue
                package_names.add(package.name)
                packages.append(package)
    for package in packages:
        if package.has_installer and not run_package_installers:
            report.warnings.append(
                f"{package.name}: package installer skipped "
                "(pass --run-package-installers to run it)"
            )
    common_ui_module = next(
        (
            root / "libs" / "common-qt-qml" / "CommonUi"
            for root in roots
            if (root / "libs" / "common-qt-qml" / "CommonUi").is_dir()
        ),
        None,
    )
    specs_by_destination: dict[Path, LinkSpec] = {}
    for apps_root in roots:
        for spec in build_link_specs(
            apps_root,
            data_home=data_home,
            config_home=config_home,
            kinds=selected,
            common_ui_module=common_ui_module,
            include_plasmoid_packages=False,
            home_dir=resolved_home,
        ):
            _add_spec(specs_by_destination, spec)
        if "services" in selected:
            reaper = apps_root / "scripts" / "ram-build-reaper.sh"
            if reaper.is_file() and not reaper.is_symlink():
                _add_spec(
                    specs_by_destination,
                    LinkSpec(
                        kind="script",
                        source=reaper,
                        destination=bin_home / "ram-build-reaper.sh",
                    ),
                )
            sync_gate = apps_root / "scripts" / "dotfiles_sync_gate.py"
            if sync_gate.is_file() and not sync_gate.is_symlink():
                _add_spec(
                    specs_by_destination,
                    LinkSpec(
                        kind="script",
                        source=sync_gate,
                        destination=bin_home / "dotfiles-sync-gate",
                    ),
                )
            crash_guard = apps_root / "scripts" / "plasma_crash_guard.py"
            if crash_guard.is_file() and not crash_guard.is_symlink():
                _add_spec(
                    specs_by_destination,
                    LinkSpec(
                        kind="script",
                        source=crash_guard,
                        destination=bin_home / "plasma-crash-guard",
                    ),
                )
            for helper_name in ("install-dev", "dev_run"):
                helper = apps_root / helper_name
                if helper.is_file() and not helper.is_symlink():
                    _add_spec(
                        specs_by_destination,
                        LinkSpec(
                            kind="script",
                            source=helper,
                            destination=bin_home / helper_name,
                        ),
                    )
    for package in packages:
        if package.has_installer:
            continue
        _add_spec(
            specs_by_destination,
            LinkSpec(
                kind="plasmoid",
                source=package.source,
                destination=data_home / "plasma" / "plasmoids" / package.name,
            ),
        )
    report.outcomes.extend(
        apply_link_specs(
            list(specs_by_destination.values()),
            roots,
            replace_foreign=replace_foreign,
            replace_foreign_roots=tuple(Path(root) for root in replace_foreign_roots),
            dry_run=dry_run,
            report_conflicts=report_conflicts,
            data_home=data_home,
        )
    )
    if "themes" in selected:
        conflicted_dests = {
            outcome.destination for outcome in report.outcomes if outcome.status == "conflict"
        }
        for spec in specs_by_destination.values():
            if spec.kind != "vscode-theme" or spec.destination in conflicted_dests:
                continue
            reg_outcome, reg_warning = register_vscode_theme_extension(spec, dry_run=dry_run)
            if reg_outcome is not None:
                report.outcomes.append(reg_outcome)
            if reg_warning:
                report.warnings.append(reg_warning)

    if "plasmoids" in selected:
        for package in packages:
            if not package.has_installer or not run_package_installers:
                continue
            if dry_run:
                report.outcomes.append(
                    LinkOutcome("plasmoid", package.source, package.source, "would-install")
                )
                continue
            try:
                subprocess.run(
                    ["bash", "install.sh"],
                    cwd=package.source,
                    check=True,
                )
            except (OSError, subprocess.CalledProcessError) as error:
                raise SetupSymlinkError(
                    f"plasmoid install failed: {package.name}"
                ) from error
            report.outcomes.append(
                LinkOutcome("plasmoid", package.source, package.source, "installed")
            )
        migration = migrate_musicplayer_plasmoid_ids(config_home, dry_run=dry_run)
        if migration is not None:
            report.outcomes.append(migration)

    for apps_root in roots:
        report.outcomes.extend(
            retire_stale_links(
                apps_root,
                data_home=data_home,
                config_home=config_home,
                kinds=selected,
                dry_run=dry_run,
                bin_home=bin_home,
                home_dir=resolved_home,
            )
        )
    return report


def setup_symlinks(
    apps_root: Path | str = APPS_ROOT,
    *,
    data_home: Path | str | None = None,
    config_home: Path | str | None = None,
    kinds: Sequence[str] | None = None,
    dry_run: bool = False,
    replace_foreign: bool = False,
    replace_foreign_roots: Sequence[Path | str] = (),
    run_package_installers: bool = False,
    bin_home: Path | str | None = None,
    home_dir: Path | str | None = None,
) -> SetupReport:
    """Plan and install the app-owned runtime links. Raises SetupSymlinkError."""
    return setup_symlinks_for_roots(
        (apps_root,),
        data_home=data_home,
        config_home=config_home,
        bin_home=bin_home,
        home_dir=home_dir,
        kinds=kinds,
        dry_run=dry_run,
        replace_foreign=replace_foreign,
        replace_foreign_roots=replace_foreign_roots,
        run_package_installers=run_package_installers,
    )


def _summary_line(outcome: LinkOutcome) -> str:
    labels = {
        "unchanged": "unchanged",
        "linked": "linked",
        "relinked": "relinked",
        "would-link": "would link",
        "would-relink": "would relink",
        "relinked-identical-copy": "linked generated copy",
        "would-relink-identical-copy": "would link identical generated copy",
        "copied": "copied",
        "would-copy": "would copy",
        "updated-generated-copy": "updated generated copy",
        "would-update-generated-copy": "would update generated copy",
        "adopted-generated-copy": "adopted generated copy",
        "would-adopt-generated-copy": "would adopt generated copy",
        "removed": "removed stale",
        "would-remove": "would remove stale",
        "migrated": "migrated",
        "would-migrate": "would migrate ids",
        "installed": "installed",
        "would-install": "would install",
    }
    name = outcome.destination.name or outcome.destination
    summary = f"  {name}: {labels.get(outcome.status, outcome.status)}"
    return f"{summary}; {outcome.detail}" if outcome.detail else summary


def parse_args(argv: Sequence[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Install app-owned runtime links, Plasma widgets, and generated themes"
    )
    parser.add_argument(
        "--apps-root",
        type=Path,
        action="append",
        dest="apps_roots",
        help="app checkout root; may be repeated to link several roots together",
    )
    parser.add_argument("--data-home", type=Path)
    parser.add_argument("--config-home", type=Path)
    parser.add_argument("--bin-home", type=Path)
    parser.add_argument(
        "--plasmoids",
        action="store_true",
        help="only install Plasma widgets and their common-ui links",
    )
    parser.add_argument(
        "--launchers",
        action="store_true",
        help="only install application launchers and local icons",
    )
    parser.add_argument(
        "--services",
        action="store_true",
        help="only install systemd user units",
    )
    parser.add_argument(
        "--themes",
        action="store_true",
        help="only install generated CommonUI KDE, Zed, Winc, and VS Code themes",
    )
    parser.add_argument(
        "--run-package-installers",
        action="store_true",
        help="run install.sh for widget packages that ship one",
    )
    parser.add_argument(
        "--replace-foreign-links",
        action="store_true",
        help="replace symlinks that point outside this app checkout",
    )
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument(
        "--check",
        action="store_true",
        help="report missing or conflicting links without changing anything",
    )
    return parser.parse_args(argv)


def main(argv: Sequence[str] | None = None) -> int:
    args = parse_args(argv)
    kinds: list[str] = []
    if args.plasmoids:
        kinds.append("plasmoids")
    if args.launchers:
        kinds.append("launchers")
    if args.services:
        kinds.append("services")
    if args.themes:
        kinds.append("themes")
    dry_run = bool(args.dry_run or args.check)
    try:
        report = setup_symlinks_for_roots(
            args.apps_roots or [APPS_ROOT],
            data_home=args.data_home,
            config_home=args.config_home,
            bin_home=args.bin_home,
            kinds=kinds or None,
            dry_run=dry_run,
            replace_foreign=args.replace_foreign_links,
            run_package_installers=args.run_package_installers,
        )
    except (OSError, ValueError) as error:
        print(f"setup-symlinks: {error}", file=sys.stderr)
        return 1

    for outcome in report.outcomes:
        print(_summary_line(outcome))
    for warning in report.warnings:
        print(f"notice: {warning}", file=sys.stderr)

    if args.check and report.changed:
        print("setup-symlinks: links need updating", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
