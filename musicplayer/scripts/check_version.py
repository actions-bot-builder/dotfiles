#!/usr/bin/env python3
"""Validate the standalone Musicplayer version."""

from pathlib import Path
import re
import sys

VERSION_FILE = Path(__file__).resolve().parents[1] / "VERSION"
SEMVER = re.compile(r"^0\.0\.(?:0|[1-9]\d*)$")


def main() -> int:
    version = VERSION_FILE.read_text(encoding="utf-8").strip()
    if not SEMVER.fullmatch(version):
        print(f"invalid VERSION {version!r}; expected canonical SemVer 0.0.<patch>", file=sys.stderr)
        return 1
    print(f"ok: Musicplayer version is {version}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
