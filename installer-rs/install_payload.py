#!/usr/bin/env python3
"""Populate the self-contained CommonUI installer payload tree."""

from __future__ import annotations

import hashlib
import json
import os
import shutil
import sys
from pathlib import Path


IGNORED_PLASMOID_ENTRIES = {"common-ui", "tests", "__pycache__", ".git"}

PAYLOAD_ROOT_FILES = (
    ("release-components.json", "release-components.json", 0o644),
    ("commonui-sdk/VERSION", "commonui-sdk.required", 0o644),
    ("audio-editor/audioeditor-mue.xml", "mime/audioeditor-mue.xml", 0o644),
)
PAYLOAD_SCRIPTS = (
    ("scripts/app_release.py", 0o755),
    ("scripts/app_build.py", 0o644),
    ("scripts/dotfiles_sync_gate.py", 0o755),
    ("scripts/setup_symlinks.py", 0o755),
    ("scripts/check_commonui_sdk.py", 0o644),
    ("scripts/plasma_crash_guard.py", 0o755),
    ("scripts/ram-build-reaper.sh", 0o755),
)
PAYLOAD_UNITS = (
    ("watchlistd/watchlistd.service", "systemd/watchlistd.service"),
    ("watchers/watchers.service", "systemd/watchers.service"),
    ("rclone-go/mytoolbox/mytoolbox.service", "systemd/mytoolbox.service"),
    (
        "everything-search/everything-search-hdd-indexer.service",
        "systemd/everything-search-hdd-indexer.service",
    ),
    (
        "everything-search/everything-search-hdd-indexer.timer",
        "systemd/everything-search-hdd-indexer.timer",
    ),
    (
        "systemd/user/plasma-plasmashell.service.d/10-commonui-resilience.conf",
        "systemd/plasma-plasmashell.service.d/10-commonui-resilience.conf",
    ),
)


def _copy_regular_file(
    src: Path, target: Path, mode: int, files: set[Path]
) -> None:
    if src.is_symlink() or not src.is_file():
        raise FileNotFoundError(
            f"required installer payload file is missing or a symlink: {src}"
        )
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, target)
    os.chmod(target, mode)
    files.add(target)


def _installer_service_source(root: Path) -> Path:
    candidates = (
        root / "installer-rs/systemd/commonui-installer.service",
        root.parent / "installer-rs/systemd/commonui-installer.service",
    )
    for candidate in candidates:
        if candidate.is_file() and not candidate.is_symlink():
            return candidate
    raise FileNotFoundError(
        "required installer payload file is missing or a symlink: "
        "installer-rs/systemd/commonui-installer.service"
    )


def _copy_regular_tree(src: Path, dst: Path, files: set[Path]) -> None:
    for path in sorted(src.rglob("*")):
        rel = path.relative_to(src)
        if any(part in IGNORED_PLASMOID_ENTRIES for part in rel.parts):
            continue
        if path.suffix.lower() in {".pyc", ".pyo"} or path.is_symlink():
            continue
        target = dst / rel
        if path.is_dir():
            target.mkdir(parents=True, exist_ok=True)
        elif path.is_file():
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(path, target)
            files.add(target)


def install_payload(root: Path, dest: Path) -> None:
    manifest = json.loads((root / "release-components.json").read_text(encoding="utf-8"))
    files: set[Path] = set()
    for source_rel, dest_rel, mode in PAYLOAD_ROOT_FILES:
        _copy_regular_file(root / source_rel, dest / dest_rel, mode, files)
    for source_rel, mode in PAYLOAD_SCRIPTS:
        _copy_regular_file(root / source_rel, dest / source_rel, mode, files)
    for source_rel, dest_rel in PAYLOAD_UNITS:
        _copy_regular_file(root / source_rel, dest / dest_rel, 0o644, files)
    _copy_regular_file(
        _installer_service_source(root),
        dest / "systemd/commonui-installer.service",
        0o644,
        files,
    )
    for pr in sorted({*root.glob("*/plasmoids"), root / "plasmoids"}):
        if pr.is_symlink() or not pr.is_dir():
            continue
        _copy_regular_tree(pr, dest / pr.relative_to(root), files)
    for comp in manifest["components"]:
        if not comp.get("release") or comp.get("install") != "binary":
            continue
        rel = Path(comp["path"])
        src_dir, dst_dir = root / rel, dest / rel
        for desktop in src_dir.glob("*.desktop"):
            if desktop.is_symlink() or not desktop.is_file():
                continue
            dst_dir.mkdir(parents=True, exist_ok=True)
            target = dst_dir / desktop.name
            shutil.copyfile(desktop, target)
            files.add(target)
            group, icon_name = "", None
            for line in desktop.read_text(encoding="utf-8").splitlines():
                s = line.strip()
                if s.startswith("[") and s.endswith("]"):
                    group = s
                elif group == "[Desktop Entry]" and s.startswith("Icon="):
                    icon_name = s[5:].strip()
                    break
            if icon_name and not Path(icon_name).is_absolute():
                icons = sorted(
                    (
                        p
                        for p in src_dir.rglob("*")
                        if p.stem == icon_name
                        and p.suffix.lower() in {".svg", ".png"}
                        and not p.is_symlink()
                        and p.is_file()
                    ),
                    key=lambda p: (p.suffix.lower() != ".svg", p.as_posix()),
                )
                if icons:
                    out = dst_dir / icons[0].relative_to(src_dir)
                    out.parent.mkdir(parents=True, exist_ok=True)
                    shutil.copyfile(icons[0], out)
                    files.add(out)
    entries = []
    for path in sorted(files):
        data = path.read_bytes()
        entries.append(
            {
                "path": path.relative_to(dest).as_posix(),
                "size": len(data),
                "sha256": hashlib.sha256(data).hexdigest(),
            }
        )
    payload_manifest = {"schema_version": 1, "files": entries}
    (dest / "payload-manifest.json").write_text(
        json.dumps(payload_manifest, sort_keys=True) + "\n", encoding="utf-8"
    )


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: install_payload.py APP_ROOT PAYLOAD_DIR")
    install_payload(Path(sys.argv[1]), Path(sys.argv[2]))
