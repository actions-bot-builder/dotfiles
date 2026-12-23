#!/usr/bin/env python3
"""Write local build provenance for the CommonUI installer."""

from __future__ import annotations

import argparse
import json
import os
from pathlib import Path
import tempfile


APP_IDS = {"mytoolbox", "watchlistd"}


def build_info_from_environment(app_id: str) -> dict[str, object]:
    commit = os.environ.get("COMMONUI_BUILD_INFO_COMMIT", "")
    branch = os.environ.get("COMMONUI_BUILD_INFO_BRANCH", "")
    requested_channel = os.environ.get("COMMONUI_BUILD_INFO_CHANNEL", "development")
    if not commit or len(commit) > 80:
        raise ValueError("COMMONUI_BUILD_INFO_COMMIT must contain 1 to 80 characters")
    if len(branch) > 120 or "\n" in branch or "\r" in branch:
        raise ValueError("COMMONUI_BUILD_INFO_BRANCH must contain at most 120 characters")
    if requested_channel not in {"development", "release"}:
        raise ValueError("COMMONUI_BUILD_INFO_CHANNEL must be development or release")
    dirty = commit.endswith("-dirty")
    channel = (
        "release"
        if requested_channel == "release" and not dirty and branch in {"", "main"}
        else "development"
    )
    return {
        "app_id": app_id,
        "channel": channel,
        "commit": commit,
        "branch": branch,
        "dirty": dirty,
    }


def write_build_info(install_dir: Path, info: dict[str, object]) -> Path:
    install_dir.mkdir(parents=True, exist_ok=True)
    if install_dir.is_symlink() or not install_dir.is_dir():
        raise ValueError(f"build-info install directory must be a real directory: {install_dir}")
    destination = install_dir / f"{info['app_id']}.commonui-build-info.json"
    if info["channel"] != "development":
        if destination.is_symlink():
            destination.unlink()
        elif destination.exists():
            if not destination.is_file():
                raise ValueError(f"build-info destination is not a regular file: {destination}")
            destination.unlink()
        return destination
    if destination.is_symlink():
        raise ValueError(f"refusing to replace symlinked build-info file: {destination}")
    if destination.exists() and not destination.is_file():
        raise ValueError(f"build-info destination is not a regular file: {destination}")

    payload = (json.dumps(info, sort_keys=True, separators=(",", ":")) + "\n").encode()
    if destination.exists() and destination.read_bytes() == payload:
        return destination
    descriptor, temporary_name = tempfile.mkstemp(
        prefix=f".{destination.name}.", dir=install_dir
    )
    temporary = Path(temporary_name)
    try:
        os.fchmod(descriptor, 0o600)
        with os.fdopen(descriptor, "wb") as output:
            descriptor = -1
            output.write(payload)
            output.flush()
            os.fsync(output.fileno())
        os.replace(temporary, destination)
        directory_fd = os.open(install_dir, os.O_RDONLY | getattr(os, "O_DIRECTORY", 0))
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
    finally:
        if descriptor >= 0:
            os.close(descriptor)
        temporary.unlink(missing_ok=True)
    return destination


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app-id", required=True, choices=sorted(APP_IDS))
    parser.add_argument("--install-dir", required=True, type=Path)
    args = parser.parse_args()
    info = build_info_from_environment(args.app_id)
    destination = write_build_info(args.install_dir, info)
    if info["channel"] == "development":
        print(f"Wrote development build metadata: {destination}")
    else:
        print(f"Cleared development build metadata for {args.app_id}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
