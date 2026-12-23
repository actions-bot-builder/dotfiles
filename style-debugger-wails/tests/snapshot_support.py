"""Shared plumbing for the Wails gallery's snapshot comparisons.

The item and tab suites both capture through Playwright and both compare the
result against a committed C++ reference with the same channel tolerance and
pixel-count semantics the QML and Slint ports use.
"""

from __future__ import annotations

import os
import subprocess
import sys
import tempfile
from array import array
from pathlib import Path

from PySide6.QtGui import QImage

APP_DIR = Path(__file__).resolve().parent.parent
APP_ROOT = APP_DIR.parent
FRONTEND_DIR = APP_DIR / "frontend"
ITEMS_DIR = APP_ROOT / "tests" / "snapshots" / "style-debugger" / "items"
MANIFEST = ITEMS_DIR / "items.txt"
CAPTURE = FRONTEND_DIR / "snapshots" / "capture-snapshots.mjs"

CHANNEL_TOLERANCE = 12


def capture(target: str, verbose: bool) -> Path:
    """Render every item or tab and return the directory of PNGs."""
    output = Path(tempfile.mkdtemp(prefix=f"commonui-wails-{target}-"))
    environment = dict(os.environ)
    environment["SNAPSHOT_ITEMS_OUT"] = str(output)
    node = environment.get("NODE", "node")
    result = subprocess.run(
        [node, str(CAPTURE), target],
        env=environment,
        cwd=FRONTEND_DIR,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(f"the Svelte {target} renderer failed")
    if verbose:
        print(result.stdout.strip())
    return output


def read_manifest() -> dict[str, tuple[int, int]]:
    sizes: dict[str, tuple[int, int]] = {}
    for line in MANIFEST.read_text().splitlines():
        if not line.strip():
            continue
        name, width, height = line.split()
        sizes[name] = (int(width), int(height))
    return sizes


def packed(image: QImage) -> array:
    values = array("I")
    values.frombytes(bytes(image.constBits()))
    return values


def differing(actual: array, expected: array, tolerance: int = CHANNEL_TOLERANCE) -> int:
    count = 0
    for left, right in zip(actual, expected):
        if (
            abs((left >> 16 & 0xFF) - (right >> 16 & 0xFF)) > tolerance
            or abs((left >> 8 & 0xFF) - (right >> 8 & 0xFF)) > tolerance
            or abs((left & 0xFF) - (right & 0xFF)) > tolerance
        ):
            count += 1
    return count


def save_artifacts(name: str, actual: QImage, expected: QImage | None = None) -> Path:
    artifacts = Path(tempfile.mkdtemp(prefix=f"commonui-wails-{name.replace('/', '-')}-diff-"))
    actual.save(str(artifacts / "actual.png"), "PNG")
    if expected is not None and not expected.isNull():
        expected.save(str(artifacts / "expected.png"), "PNG")
    return artifacts
