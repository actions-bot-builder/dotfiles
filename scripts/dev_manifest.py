#!/usr/bin/env python3
"""Record and remove files installed by opt-in development builds.

Development builds (`make ... DEV=1`) may overwrite release installs in
~/.local/bin and ~/.local/share. Recording what they installed lets
`make clean-dev` remove only those paths and leave the CommonUI SDK and
release installs untouched. The manifest lives in host-local state under
$XDG_STATE_HOME/dotfiles-dev/manifest.
"""

from __future__ import annotations

import argparse
import os
import shutil
import sys
import tempfile
from pathlib import Path


def default_manifest() -> Path:
    state_home = os.environ.get("XDG_STATE_HOME") or str(Path.home() / ".local" / "state")
    return Path(state_home) / "dotfiles-dev" / "manifest"


def normalize(raw: str) -> str:
    if "\n" in raw or "\t" in raw or not raw.strip():
        raise ValueError(f"invalid manifest path: {raw!r}")
    path = os.path.expanduser(raw)
    if not os.path.isabs(path):
        path = os.path.abspath(path)
    return os.path.normpath(path)


def read_lines(path: Path) -> list[str]:
    if not path.exists():
        return []
    if not path.is_file() or path.is_symlink():
        raise ValueError(f"manifest is not a regular file: {path}")
    return [line for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


def write_lines(path: Path, lines: list[str]) -> None:
    if not lines:
        try:
            path.unlink()
        except FileNotFoundError:
            pass
        try:
            path.parent.rmdir()
        except OSError:
            pass
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    payload = "\n".join(sorted(set(lines))) + "\n"
    descriptor, temporary = tempfile.mkstemp(prefix=f".{path.name}.", dir=path.parent)
    try:
        with os.fdopen(descriptor, "w", encoding="utf-8") as stream:
            stream.write(payload)
            stream.flush()
            os.fsync(stream.fileno())
        os.chmod(temporary, 0o644)
        os.replace(temporary, path)
    finally:
        try:
            os.unlink(temporary)
        except FileNotFoundError:
            pass
    directory_fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(directory_fd)
    finally:
        os.close(directory_fd)


def parse_entry(line: str) -> tuple[str, str] | None:
    if "\t" not in line:
        return None
    kind, raw = line.split("\t", 1)
    if kind not in {"file", "dir"} or not raw:
        return None
    return kind, raw


def remove_path(kind: str, raw: str) -> None:
    path = Path(raw)
    if not os.path.lexists(path):
        return
    if path.is_symlink() or path.is_file():
        path.unlink()
        print(f"Removed {path}")
        return
    if path.is_dir():
        if kind == "dir":
            shutil.rmtree(path)
            print(f"Removed directory {path}")
        else:
            print(f"Skipping directory not recorded as one: {path}", file=sys.stderr)
        return
    print(f"Skipping unsupported path: {path}", file=sys.stderr)


def command_record(manifest: Path, kind: str, paths: list[str]) -> int:
    lines = set(read_lines(manifest))
    for raw in paths:
        lines.add(f"{kind}\t{normalize(raw)}")
    write_lines(manifest, sorted(lines))
    return 0


def command_remove(manifest: Path, paths: list[str]) -> int:
    if not manifest.exists():
        return 0
    targets = {normalize(raw) for raw in paths}
    lines = [
        line
        for line in read_lines(manifest)
        if (entry := parse_entry(line)) is None or entry[1] not in targets
    ]
    write_lines(manifest, lines)
    return 0


def command_clean(manifest: Path) -> int:
    if not manifest.exists():
        return 0
    for line in read_lines(manifest):
        entry = parse_entry(line)
        if entry is None:
            print(f"Ignoring unrecognized manifest entry: {line!r}", file=sys.stderr)
            continue
        remove_path(*entry)
    write_lines(manifest, [])
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--manifest", type=Path, default=default_manifest())
    subparsers = parser.add_subparsers(dest="command", required=True)

    record = subparsers.add_parser("record", help="record installed paths")
    record.add_argument("--dir", action="store_true", help="record directory trees")
    record.add_argument("paths", nargs="+")

    remove = subparsers.add_parser("remove", help="forget paths without deleting them")
    remove.add_argument("paths", nargs="+")

    subparsers.add_parser("clean", help="delete every recorded path and the manifest")

    args = parser.parse_args(argv)
    try:
        if args.command == "record":
            return command_record(args.manifest, "dir" if args.dir else "file", args.paths)
        if args.command == "remove":
            return command_remove(args.manifest, args.paths)
        if args.command == "clean":
            return command_clean(args.manifest)
    except (OSError, ValueError) as error:
        print(f"dev_manifest: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
