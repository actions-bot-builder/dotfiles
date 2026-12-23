#!/usr/bin/env python3
"""Collect complete snapshot failure directories for a CI artifact upload."""

from __future__ import annotations

import argparse
import fnmatch
import shutil
from pathlib import Path


SNAPSHOT_DIRECTORY_PATTERNS = (
    "commonui-snapshot-*",
    "commonui-item-snapshot-*",
    "commonui-item-diff-*",
    "style-gallery-snapshot-*",
    "debugger-snapshot-*",
    "debugger-reference-*",
    "slint-snapshot-*",
    "slint-reference-*",
    "slint-item-diff-*",
    "commonui-wails-*-diff-*",
)


def is_snapshot_artifact_directory(path: Path) -> bool:
    return any(fnmatch.fnmatchcase(path.name, pattern) for pattern in SNAPSHOT_DIRECTORY_PATTERNS)


def collect_snapshot_artifacts(roots: list[Path], destination: Path) -> list[Path]:
    """Copy every failed comparison directory under destination, preserving its files."""
    destination = destination.absolute()
    if destination.is_symlink():
        raise ValueError(f"snapshot artifact destination must not be a symlink: {destination}")
    if destination.exists():
        if not destination.is_dir():
            raise ValueError(f"snapshot artifact destination is not a directory: {destination}")
        shutil.rmtree(destination)

    matches: list[tuple[Path, Path, Path]] = []
    for root in roots:
        root = root.resolve()
        if not root.is_dir():
            continue
        for candidate in root.rglob("*"):
            if candidate.is_symlink() or not candidate.is_dir():
                continue
            if candidate == destination or destination in candidate.parents:
                continue
            if is_snapshot_artifact_directory(candidate):
                matches.append((root, candidate, candidate.relative_to(root)))

    copied: list[Path] = []
    for root, source, relative in matches:
        target = destination / root.name / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copytree(source, target, symlinks=True)
        copied.append(target)
    return copied


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", action="append", type=Path, default=[], help="search root")
    parser.add_argument("--output", type=Path, required=True, help="artifact staging directory")
    args = parser.parse_args()
    try:
        copied = collect_snapshot_artifacts(args.root, args.output)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(f"Collected {len(copied)} snapshot failure directories in {args.output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
