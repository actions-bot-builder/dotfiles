#!/usr/bin/env python3
"""Check that each Widgets reference item has exactly one QML render case."""
import re
from collections import Counter
from pathlib import Path


def snapshot_inventory(manifest: Path, fixture: Path) -> dict[str, tuple[int, int]]:
    sizes = {}
    for line in manifest.read_text().splitlines():
        if not line.strip():
            continue
        name, width, height = line.split()
        size = (int(width), int(height))
        if name in sizes or min(size) <= 0:
            raise ValueError(f"{manifest}: duplicate or invalid reference item {name}")
        sizes[name] = size

    cases = Counter(re.findall(r'itemId === "([^"]+)"', fixture.read_text()))
    absent = sorted(sizes.keys() - cases.keys())
    extra = sorted(cases.keys() - sizes.keys())
    duplicates = sorted(name for name, count in cases.items() if count > 1)
    if absent or extra or duplicates:
        raise ValueError(f"{fixture}: missing {absent}, unexpected {extra}, duplicate {duplicates}")
    return sizes


if __name__ == "__main__":
    tests = Path(__file__).resolve().parent
    repository = tests.parents[2]
    snapshot_inventory(repository / "tests/snapshots/style-debugger/items/items.txt",
                       tests / "snapshots/ItemFixture.qml")
