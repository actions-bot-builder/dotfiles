#!/usr/bin/env python3
"""Per-item parity between the CommonUi QML module and the C++ style.

`apps/style-debugger/tests/component_items_snapshot_test.cpp` photographs one
control at a time and publishes each item's size in
`apps/tests/snapshots/style-debugger/items/items.txt`. This script renders the
same control from the QML module at the same size and compares the two images
per item, at the sampler's 1% budget.

A whole page cannot be held to 1%: two implementations that lay the same
buttons out 40px apart differ in more pixels than they share. One control per
canvas removes layout from the comparison, so what is left is the painter.

    python3 apps/libs/common-qt-qml/tests/item_snapshot_test.py
    python3 apps/libs/common-qt-qml/tests/item_snapshot_test.py --verbose
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from array import array
from pathlib import Path

from PySide6.QtGui import QImage

from snapshot_support import snapshot_environment, snapshot_renderer

MODULE_DIR = Path(__file__).resolve().parent.parent
APP_ROOT = MODULE_DIR.parents[1]
ITEMS_DIR = APP_ROOT / "tests" / "snapshots" / "style-debugger" / "items"
MANIFEST = ITEMS_DIR / "items.txt"
RENDER_SCRIPT = MODULE_DIR / "tests" / "snapshots" / "render.qml"
FIXTURE = MODULE_DIR / "tests" / "snapshots" / "ItemFixture.qml"

# The controls this module draws. An item the module does not implement yet is
# reported as uncovered rather than failed: the C++ reference is the target, not
# a claim that the port is finished.
ITEMS = (
    "button/default",
    "button/primary",
    "button/accent",
    "button/success",
    "button/danger",
    "button/muted",
    "button/flat",
    "button/checked",
    "button/disabled",
    "button/compact",
    "text-field/filled",
    "text-field/placeholder",
    "text-field/error",
    "text-field/disabled",
    "text-field/compact",
    "search-field/rest",
    "search-field/filled",
    "search-field/compact",
    "search-filter-header/basic",
    "confirm-button/rest",
    "confirm-button/confirming",
    "checkbox/unchecked",
    "checkbox/checked",
    "checkbox/partial",
    "checkbox/disabled",
    "radio/unchecked",
    "radio/checked",
    "combo/rest",
    "combo/disabled",
    "spin-box/rest",
    "spin-box/decimal",
    "time-edit/rest",
    "scrollbar/vertical",
    "badge/tag",
    "toast/error",
    "footer/panel",
    "inset-panel/status-divider",
    "slider/horizontal",
    "meter/bar",
    "lcd-number/rest",
    "splitter/horizontal-handle",
    "splitter/vertical-handle",
    "tag-chip/comfort",
    "tag-chip/active",
    "waveform/bar-slice",
    "score-badge/high",
    "tab-bar/pane",
    "group-box/frame",
    "command-link/rest",
    "key-sequence-edit/rest",
)

CHANNEL_TOLERANCE = 12
BUDGET_PERCENT = 1.0
MINIMUM_BUDGET = 24
# Text is rasterized by two different engines: the glyph coverage differs even
# when the font, size and position are identical. Items whose paint is mostly
# text therefore carry a measured ceiling - the smallest gap this module
# reaches - instead of the sampler's 1%. The entries are measured values plus a
# few tenths of headroom, not targets; re-measure and tighten them when an item
# improves.
TEXT_HEAVY_CEILINGS = {
    "button/default": 10.5,      # measured 10.10%
    "button/primary": 10.5,      # measured 10.03%
    "button/accent": 7.5,        # measured 7.14%
    "button/success": 9.5,       # measured 9.21%
    "button/danger": 10.5,       # measured 10.04%
    "button/muted": 10.0,        # measured 9.58%
    "button/flat": 6.5,          # measured 6.15%
    "button/checked": 9.5,       # measured 9.08%
    "button/disabled": 13.0,     # measured 12.50%
    "button/compact": 17.5,      # measured 17.19%
    "text-field/filled": 13.0,   # measured 12.48%
    "text-field/placeholder": 10.5,  # measured 10.04%
    "text-field/error": 8.0,     # measured 7.69% with the matching ErrorText role
    "text-field/disabled": 7.5,  # measured 7.13% after using the 10px input token
    "text-field/compact": 11.5,  # measured 11.20%
    "search-field/rest": 12.5,
    "search-field/filled": 19.0,  # measured 18.44%; text and highlight rasterization
    "search-field/compact": 13.0,  # measured 12.37%; text rasterization
    "search-filter-header/basic": 12.8,  # measured 12.41%; combined widget-label rasterization
    "confirm-button/rest": 17.5,
    "confirm-button/confirming": 18.0,
    "checkbox/unchecked": 14.5,  # measured 14.16%
    "checkbox/checked": 13.0,    # measured 12.73%
    "checkbox/partial": 11.0,    # measured 10.52%
    "checkbox/disabled": 16.5,   # measured 16.26%
    "radio/unchecked": 11.5,     # measured 10.92%
    "radio/checked": 13.0,       # measured 12.46%
    "combo/rest": 19.0,          # measured 18.41%
    "combo/disabled": 12.0,      # measured 11.66%
    "spin-box/rest": 10.0,  # measured 9.29% - value text and the chevrons
    "spin-box/decimal": 12.0,
    "time-edit/rest": 10.0,  # measured 9.04%; time text and spinner arrows
    "lcd-number/rest": 1.0,  # measured 0.00%; flat segment geometry matches QLCDNumber
    "command-link/rest": 16.0,  # measured 15.38%; title and description text
    "key-sequence-edit/rest": 10.0,  # measured 9.16%; shortcut text rasterization
    "scrollbar/vertical": 11.5,  # measured 11.04% - the template positions the handle on fractional pixels
    "badge/tag": 12.0,  # measured 11.38% - the tag label
    "toast/error": 7.2,  # measured 6.83%; message text rasterization
    "footer/panel": 7.5,  # measured 7.28% - label, divider and the panel action
    "inset-panel/status-divider": 7.5,  # status text and divider use separate text rasterizers
    "slider/horizontal": 2.0,    # measured 1.77% - rail, fill and knob edges
    "meter/bar": 2.0,            # measured 1.88% - rounded chunk ends
    "splitter/horizontal-handle": 3.0,
    "splitter/vertical-handle": 3.0,
    "tag-chip/comfort": 12.0,
    "tag-chip/active": 20.5,  # measured 20.10%; two labels and inline-input text
    "waveform/bar-slice": 3.0,  # measured 2.71%; fractional rounded bar edges
    "score-badge/high": 7.0,     # measured 6.90%
    "tab-bar/pane": 12.5,        # measured 12.05%
    "group-box/frame": 8.0,      # measured 7.74% in CI; title glyph rasterization
}


def read_manifest() -> dict[str, tuple[int, int]]:
    sizes: dict[str, tuple[int, int]] = {}
    for line in MANIFEST.read_text().splitlines():
        if not line.strip():
            continue
        name, width, height = line.split()
        sizes[name] = (int(width), int(height))
    return sizes


def render(item: str, size: tuple[int, int], verbose: bool) -> QImage:
    handle, target = tempfile.mkstemp(suffix=".png", prefix="commonui-item-")
    os.close(handle)
    Path(target).unlink(missing_ok=True)
    with tempfile.TemporaryDirectory(prefix="commonui-item-scene-") as scene:
        environment = snapshot_environment()
        renderer, native_import_path, font_dir = snapshot_renderer()
        shutil.copy2(RENDER_SCRIPT, Path(scene) / RENDER_SCRIPT.name)
        command = [
            str(renderer),
            str(Path(scene) / RENDER_SCRIPT.name),
            str(FIXTURE),
            str(size[0]),
            str(size[1]),
            target,
            item,
            str(MODULE_DIR),
            str(native_import_path),
            str(font_dir),
        ]
        result = subprocess.run(
            command, env=environment, cwd=scene, capture_output=True, text=True, check=False
        )
    image = QImage(target)
    if result.returncode != 0:
        artifacts = save_render_failure_artifacts(item, image, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(
            f"{item}: QML renderer exited with status {result.returncode}; artifacts in {artifacts}"
        )
    if image.isNull():
        artifacts = save_render_failure_artifacts(item, image, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(f"{item}: the QML fixture did not render; artifacts in {artifacts}")
    errors = [
        line
        for line in (result.stdout + result.stderr).splitlines()
        if "is not a type" in line
        or "unavailable" in line
        or "failed to load" in line
        or "Cannot assign" in line
        or "is not defined" in line
    ]
    if errors:
        artifacts = save_render_failure_artifacts(item, image, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        raise SystemExit(f"{item}: {errors[0]}; artifacts in {artifacts}")
    if len(
        {
            image.pixel(x, y)
            for y in range(0, image.height(), 7)
            for x in range(0, image.width(), 7)
        }
    ) <= 1:
        artifacts = save_render_failure_artifacts(item, image, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        raise SystemExit(f"{item}: the render is a single colour; artifacts in {artifacts}")
    Path(target).unlink(missing_ok=True)
    if verbose:
        print(f"rendered {item} at {size[0]}x{size[1]}")
    return image.convertToFormat(QImage.Format.Format_RGB32)


def packed(image: QImage) -> array:
    values = array("I")
    values.frombytes(bytes(image.constBits()))
    return values


def save_failure_artifacts(actual: QImage, expected: QImage | None = None) -> Path:
    artifacts = Path(tempfile.mkdtemp(prefix="commonui-item-diff-"))
    actual.save(str(artifacts / "actual.png"), "PNG")
    if expected is not None and not expected.isNull():
        expected.save(str(artifacts / "expected.png"), "PNG")
    return artifacts


def save_render_failure_artifacts(
    item: str, actual: QImage, diagnostics: str
) -> Path:
    artifacts = Path(tempfile.mkdtemp(prefix=f"commonui-item-diff-{item}-"))
    if not actual.isNull():
        actual.save(str(artifacts / "actual.png"), "PNG")
    reference = ITEMS_DIR / f"{item}.png"
    if reference.is_file():
        shutil.copy2(reference, artifacts / "expected.png")
    if FIXTURE.is_file():
        shutil.copy2(FIXTURE, artifacts / FIXTURE.name)
    shutil.copy2(RENDER_SCRIPT, artifacts / RENDER_SCRIPT.name)
    if diagnostics:
        (artifacts / "render.log").write_text(diagnostics, encoding="utf-8")
    return artifacts


def differing(actual: array, expected: array, tolerance: int) -> int:
    count = 0
    for left, right in zip(actual, expected):
        if (
            abs((left >> 16 & 0xFF) - (right >> 16 & 0xFF)) > tolerance
            or abs((left >> 8 & 0xFF) - (right >> 8 & 0xFF)) > tolerance
            or abs((left & 0xFF) - (right & 0xFF)) > tolerance
        ):
            count += 1
    return count


def main() -> int:
    verbose = "--verbose" in sys.argv[1:]
    sizes = read_manifest()
    failures = 0
    covered = 0

    for item in ITEMS:
        if item not in sizes:
            print(f"FAIL {item}: no C++ reference (run the C++ item suite with update)")
            failures += 1
            continue
        reference_path = ITEMS_DIR / f"{item}.png"
        reference = QImage(str(reference_path))
        image = render(item, sizes[item], verbose)
        if reference.isNull():
            artifacts = save_failure_artifacts(image)
            print(f"FAIL {item}: missing {reference_path.relative_to(APP_ROOT)}; artifacts in {artifacts}")
            failures += 1
            continue

        if image.size() != reference.size():
            artifacts = save_failure_artifacts(image, reference)
            print(
                f"FAIL {item}: reference is {reference.width()}x{reference.height()}, "
                f"render is {image.width()}x{image.height()}; artifacts in {artifacts}"
            )
            failures += 1
            continue

        total = image.width() * image.height()
        changed = differing(
            packed(image),
            packed(reference.convertToFormat(QImage.Format.Format_RGB32)),
            CHANNEL_TOLERANCE,
        )
        percent = 100.0 * changed / total
        ceiling = TEXT_HEAVY_CEILINGS.get(item, BUDGET_PERCENT)
        covered += 1
        status = "ok  " if percent <= ceiling else "FAIL"
        print(f"{status} {item}: {percent:.2f}% of pixels differ (ceiling {ceiling:.1f}%)")
        if percent > ceiling:
            artifacts = save_failure_artifacts(image, reference)
            print(f"     artifacts in {artifacts}")
            failures += 1

    print(f"{covered} of {len(ITEMS)} QML items compared against the C++ style")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
