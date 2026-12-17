#!/usr/bin/env python3
"""Package the public userscripts served by the Watchers daemon."""

from __future__ import annotations

import argparse
import zipfile
from pathlib import Path


EXPECTED = {
    "imdb-watchlist.user.js",
    "music-stream-saver.user.js",
    "watchers-status.user.js",
}


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    files = sorted(path for path in args.source.glob("*.user.js") if path.is_file())
    names = {path.name for path in files}
    if names != EXPECTED:
        missing = ", ".join(sorted(EXPECTED - names))
        unexpected = ", ".join(sorted(names - EXPECTED))
        raise ValueError(f"userscript bundle mismatch (missing: {missing}; unexpected: {unexpected})")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(args.output, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for path in files:
            archive.write(path, path.name)
    print(args.output)


if __name__ == "__main__":
    main()
