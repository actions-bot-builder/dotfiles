#!/usr/bin/env python3
"""Package the public userscripts served by the Watchers daemon."""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import stat
import zipfile
from pathlib import Path


MANIFEST_SCHEMA_VERSION = 1
SCRIPT_NAME = re.compile(r"[A-Za-z0-9][A-Za-z0-9._-]*\.user\.js\Z")


def validate_files(files: list[Path]) -> None:
    if not files:
        raise ValueError("no .user.js bundles were found")
    names = [path.name for path in files]
    invalid = [name for name in names if not SCRIPT_NAME.fullmatch(name)]
    if invalid:
        raise ValueError("invalid userscript bundle name(s): " + ", ".join(invalid))
    if len(names) != len(set(names)):
        raise ValueError("userscript bundle filenames must be unique")
    symlinks = [path for path in files if path.is_symlink()]
    if symlinks:
        raise ValueError("userscript bundle sources must not be symlinks: " + ", ".join(map(str, symlinks)))


def create_manifest_from_contents(
    files: list[Path], contents: list[bytes], source_commit: str
) -> dict:
    validate_files(files)
    if len(files) != len(contents):
        raise ValueError("manifest file contents must match the source file list")
    if not re.fullmatch(r"[0-9a-fA-F]{40,64}", source_commit):
        raise ValueError("source_commit must be a full Git commit hash")
    return {
        "schema_version": MANIFEST_SCHEMA_VERSION,
        "source_commit": source_commit,
        "assets": {
            path.name: hashlib.sha256(data).hexdigest()
            for path, data in zip(files, contents)
        },
    }


def create_manifest(files: list[Path], source_commit: str) -> dict:
    validate_files(files)
    return create_manifest_from_contents(
        files, [path.read_bytes() for path in files], source_commit
    )


def extract_archive(archive_path: Path, destination: Path) -> list[Path]:
    if destination.is_symlink():
        raise ValueError("userscript extraction destination must not be a symlink")
    if destination.exists() and not destination.is_dir():
        raise ValueError("userscript extraction destination must be a directory")
    destination.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(archive_path) as archive:
        members = [item for item in archive.infolist() if not item.is_dir()]
        names = [item.filename for item in members]
        if not names or any(not SCRIPT_NAME.fullmatch(name) for name in names):
            raise ValueError("userscript archive must contain safe .user.js filenames only")
        if len(names) != len(set(names)):
            raise ValueError("userscript archive contains duplicate filenames")
        if any(stat.S_ISLNK(item.external_attr >> 16) for item in members):
            raise ValueError("userscript archive must not contain symlinks")

        extracted = []
        for member in members:
            path = destination / member.filename
            if path.is_symlink() or (path.exists() and not path.is_file()):
                raise ValueError(f"refusing to overwrite non-regular extraction target: {path}")
            data = archive.read(member)
            flags = os.O_WRONLY | os.O_CREAT | os.O_TRUNC | getattr(os, "O_NOFOLLOW", 0)
            try:
                descriptor = os.open(path, flags, 0o644)
            except OSError as error:
                raise ValueError(f"could not extract {member.filename}: {error}") from error
            with os.fdopen(descriptor, "wb") as handle:
                handle.write(data)
            extracted.append(path)
    return extracted


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--manifest-output", type=Path)
    parser.add_argument("--source-commit")
    parser.add_argument("--extract-archive", action="store_true")
    args = parser.parse_args()

    if args.extract_archive:
        if args.manifest_output or args.source_commit:
            parser.error("--extract-archive cannot be combined with manifest options")
        extract_archive(args.source, args.output)
        print(args.output)
        return

    if bool(args.manifest_output) != bool(args.source_commit):
        parser.error("--manifest-output and --source-commit must be provided together")
    if args.source_commit and not re.fullmatch(r"[0-9a-fA-F]{40,64}", args.source_commit):
        parser.error("--source-commit must be a full Git commit hash")

    files = sorted(path for path in args.source.glob("*.user.js") if path.is_file())
    validate_files(files)
    contents = [path.read_bytes() for path in files]
    if args.output.is_symlink():
        raise ValueError("userscript archive output must not be a symlink")
    if args.manifest_output and args.manifest_output.is_symlink():
        raise ValueError("userscript manifest output must not be a symlink")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path, data in zip(files, contents):
            info = zipfile.ZipInfo(path.name, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (0o644 & 0xFFFF) << 16
            archive.writestr(info, data)
    if args.manifest_output:
        manifest = create_manifest_from_contents(files, contents, args.source_commit)
        args.manifest_output.parent.mkdir(parents=True, exist_ok=True)
        args.manifest_output.write_text(
            json.dumps(manifest, indent=2, sort_keys=True) + "\n",
            encoding="utf-8",
        )
    print(args.output)


if __name__ == "__main__":
    main()
