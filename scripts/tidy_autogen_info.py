"""Remove unbuilt version-stamp sources from a Qt AUTOGEN input file."""

from __future__ import annotations

import json
import sys
from pathlib import Path
from typing import Any


def filter_missing_version_stamp_sources(info_path: Path) -> int:
    """Drop only missing generated build-stamp sources from AUTOGEN metadata."""
    info_path = Path(info_path)
    data: dict[str, Any] = json.loads(info_path.read_text(encoding="utf-8"))
    sources = data.get("SOURCES", [])
    if not isinstance(sources, list):
        raise ValueError(f"{info_path} has no valid SOURCES list")

    kept = [
        source
        for source in sources
        if not (
            isinstance(source, list)
            and source
            and isinstance(source[0], str)
            and source[0].endswith("_version_stamp.cpp")
            and Path(source[0]).is_absolute()
            and not Path(source[0]).is_file()
        )
    ]
    removed = len(sources) - len(kept)
    if removed:
        data["SOURCES"] = kept
        info_path.write_text(json.dumps(data, indent="\t") + "\n", encoding="utf-8")
    return removed


def main() -> int:
    if len(sys.argv) != 2:
        print(f"usage: {Path(sys.argv[0]).name} <AutogenInfo.json>", file=sys.stderr)
        return 2
    try:
        removed = filter_missing_version_stamp_sources(Path(sys.argv[1]))
    except (OSError, ValueError, json.JSONDecodeError) as error:
        print(f"tidy_autogen_info: {error}", file=sys.stderr)
        return 1
    if removed:
        print(f"Skipped {removed} missing build-stamp source(s) in Qt AUTOGEN metadata")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
