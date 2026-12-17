#!/usr/bin/env python3
"""Bundle the QML files and native module used by the Rust debugger."""

from __future__ import annotations

import argparse
import zipfile
from pathlib import Path


def add_tree(archive: zipfile.ZipFile, source: Path, prefix: str) -> None:
    if not source.is_dir():
        raise FileNotFoundError(f"runtime bundle source directory is missing: {source}")
    for path in sorted(source.rglob("*")):
        if path.is_symlink():
            raise ValueError(f"runtime bundle source contains a symlink: {path}")
        if path.is_file():
            archive_name = Path(prefix, path.relative_to(source)).as_posix()
            archive.write(path, archive_name)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--app-qml", type=Path, required=True)
    parser.add_argument("--common-ui-qml", type=Path, required=True)
    parser.add_argument("--watchers-module", type=Path, required=True)
    args = parser.parse_args()

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        add_tree(archive, args.app_qml, "src/qml")
        add_tree(archive, args.common_ui_qml, "CommonUi")
        add_tree(archive, args.watchers_module, "Watchers")
    print(args.output)


if __name__ == "__main__":
    main()
