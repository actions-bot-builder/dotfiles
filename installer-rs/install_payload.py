#!/usr/bin/env python3
"""Copy plasmoid sources, desktop templates, and matching icons into the installer payload."""

from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path


def install_payload(root: Path, dest: Path) -> None:
    manifest = json.loads((root / "release-components.json").read_text(encoding="utf-8"))
    for pr in sorted({*root.glob("*/plasmoids"), root / "plasmoids"}):
        if pr.is_symlink() or not pr.is_dir():
            continue
        target = dest / pr.relative_to(root)
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(pr, target, symlinks=True, dirs_exist_ok=True)
    for comp in manifest["components"]:
        if not comp.get("release") or comp.get("install") != "binary":
            continue
        rel = Path(comp["path"])
        src_dir, dst_dir = root / rel, dest / rel
        for desktop in src_dir.glob("*.desktop"):
            if desktop.is_symlink() or not desktop.is_file():
                continue
            dst_dir.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(desktop, dst_dir / desktop.name)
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


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("usage: install_payload.py APP_ROOT PAYLOAD_DIR")
    install_payload(Path(sys.argv[1]), Path(sys.argv[2]))
