#!/usr/bin/env python3
"""Print a release component's version from release-components.json.

Component Makefiles use this to stamp version metadata without maintaining
their own copy of the manifest lookup expression.

    python3 scripts/manifest-version.py --manifest release-components.json --app watchlistd
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path
from typing import Any


def manifest_version(manifest_path: Path, app: str) -> str:
    try:
        manifest: Any = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return ""
    components = manifest.get("components") if isinstance(manifest, dict) else None
    if not isinstance(components, list):
        return ""
    for component in components:
        if (
            isinstance(component, dict)
            and component.get("id") == app
            and component.get("release")
        ):
            version = component.get("version")
            return version if isinstance(version, str) else ""
    return ""


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--manifest", required=True, type=Path)
    parser.add_argument("--app", required=True)
    args = parser.parse_args()
    print(manifest_version(args.manifest, args.app))
    return 0


if __name__ == "__main__":
    sys.exit(main())
