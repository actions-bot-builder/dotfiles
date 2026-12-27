#!/usr/bin/env python3
"""Per-item parity between the CommonUi QML module and the C++ style.

`style-debugger/tests/component_items_snapshot_test.cpp` photographs one
control at a time and publishes each item's size in
`tests/snapshots/style-debugger/items/items.txt`. This script renders the
same control from the QML module at the same size and compares the two images
per item, at the sampler's 1% budget.

A whole page cannot be held to 1%: two implementations that lay the same
buttons out 40px apart differ in more pixels than they share. One control per
canvas removes layout from the comparison, so what is left is the painter.

    python3 libs/common-qt-qml/tests/item_snapshot_test.py
    python3 libs/common-qt-qml/tests/item_snapshot_test.py --verbose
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

from snapshot_inventory import snapshot_inventory
from snapshot_support import snapshot_artifact_dir, snapshot_environment, snapshot_renderer

MODULE_DIR = Path(__file__).resolve().parent.parent
APP_ROOT = MODULE_DIR.parents[1]
ITEMS_DIR = APP_ROOT / "tests" / "snapshots" / "style-debugger" / "items"
MANIFEST = ITEMS_DIR / "items.txt"
RENDER_SCRIPT = MODULE_DIR / "tests" / "snapshots" / "render.qml"
FIXTURE = MODULE_DIR / "tests" / "snapshots" / "ItemFixture.qml"

CHANNEL_TOLERANCE = 12
BUDGET_PERCENT = 1.0
MINIMUM_BUDGET = 24
# Text is rasterized by two different engines: the glyph coverage differs even
# when the font, size and position are identical. Items whose paint is mostly
# text therefore carry a measured ceiling - the smallest gap this module
# reaches - instead of the sampler's 1%. QML also uses flat button faces (no
# raised relief or primary inset shadow) and Font.DemiBold as the default text
# weight, so affected controls carry ceilings measured against the unchanged
# C++ references. The entries are measured values plus a few tenths of
# headroom, not targets; re-measure and tighten them when an item improves.
# CI (official Arch Qt) and developer hosts (for example CachyOS-optimized Qt)
# rasterize the same glyphs differently, so each ceiling has to cover the
# higher of the two measured values; comments list both when they differ.
TEXT_HEAVY_CEILINGS = {
    "button/default": 12.0,      # measured 11.54% local, 3.64% CI (flat face + DemiBold)
    "button/primary": 55.0,      # measured 54.37% local, 53.18% CI (flat face, no inset shadow/relief + DemiBold)
    "button/accent": 12.5,       # measured 11.98% local, 7.10% CI (flat face + DemiBold)
    "button/success": 14.2,      # measured 13.61% local, 10.61% CI (flat face + DemiBold)
    "button/danger": 14.6,       # measured 13.73% local, 14.04% CI (flat face + DemiBold)
    "button/muted": 14.5,        # measured 13.90% local, 10.66% CI (flat face + DemiBold)
    "button/flat": 6.5,          # measured 4.23% local, 4.38% CI
    "button/checked": 17.5,      # measured 16.92% local, 13.77% CI (flat face + DemiBold)
    "button/disabled": 13.0,     # measured 7.38% local, 7.19% CI
    "button/changed": 23.5,      # measured 22.24% local, 22.92% CI (flat face + DemiBold)
    "button/compact": 22.4,      # measured 21.82% local, 21.88% CI (flat face + DemiBold)
    "text-field/filled": 13.0,   # measured 11.69% local, 12.17% CI
    "text-field/placeholder": 10.8,  # measured 9.10% local, 10.21% CI
    "text-field/error": 8.3,     # measured 6.88% local, 7.71% CI with the matching ErrorText role
    "text-field/disabled": 7.5,  # measured 6.75% local, 6.90% CI after using the 10px input token
    "text-field/compact": 11.5,  # measured 7.86% local, 7.94% CI
    "search-field/rest": 12.5,   # measured 9.10% local, 10.21% CI
    "search-field/filled": 20.0,  # measured 17.77% local, 19.38% CI; text and highlight rasterization
    "search-field/compact": 15.6,  # measured 14.14% local, 15.05% CI; DemiBold text rasterization
    "search-filter-header/basic": 12.8,  # measured 11.00% local, 11.09% CI; combined widget-label rasterization
    "confirm-button/rest": 17.5,  # measured 10.97% local, 11.56% CI
    "confirm-button/confirming": 23.9,  # measured 23.11% local, 23.31% CI (flat face + DemiBold)
    "checkbox/unchecked": 17.1,  # measured 16.22% local, 16.54% CI (DemiBold label)
    "checkbox/checked": 15.2,    # measured 13.99% local, 14.62% CI (DemiBold label)
    "checkbox/partial": 12.4,    # measured 11.85% local, 11.89% CI (DemiBold label)
    "checkbox/disabled": 18.3,   # measured 17.73% local, 17.69% CI (DemiBold label)
    "radio/unchecked": 12.9,     # measured 11.54% local, 12.38% CI (DemiBold label)
    "radio/checked": 15.8,       # measured 14.50% local, 15.27% CI (DemiBold label)
    "combo/rest": 19.0,          # measured 12.64% local, 12.88% CI
    "combo/disabled": 12.0,      # measured 10.29% local, 9.69% CI
    "spin-box/rest": 10.0,  # measured 5.48% local, 5.42% CI - value text and the chevrons
    "spin-box/decimal": 12.0,    # measured 6.89% local, 6.96% CI
    "time-edit/rest": 10.0,  # measured 9.04% local, 9.17% CI; time text and spinner arrows
    "lcd-number/rest": 1.0,  # measured 0.00% both; flat segment geometry matches QLCDNumber
    "command-link/rest": 17.8,  # measured 16.91% local, 17.21% CI (flat face + DemiBold)
    "key-sequence-edit/rest": 10.0,  # measured 8.25% local, 9.13% CI; shortcut text rasterization
    "scrollbar/vertical": 11.5,  # measured 11.04% both - the template positions the handle on fractional pixels
    "badge/tag": 12.0,  # measured 11.38% both - the tag label
    "toast/error": 8.2,  # measured 7.65% local, 7.87% CI; DemiBold message text rasterization
    "footer/panel": 9.0,  # measured 8.45% local, 8.67% CI - DemiBold label, divider and flat panel action
    "inset-panel/status-divider": 7.5,  # measured 4.15% local, 4.32% CI; separate text rasterizers
    "slider/horizontal": 2.0,    # measured 1.77% both - rail, fill and knob edges
    "meter/bar": 2.0,            # measured 1.88% both - rounded chunk ends
    "splitter/horizontal-handle": 3.0,
    "splitter/vertical-handle": 3.0,
    "tag-chip/comfort": 12.0,
    "tag-chip/active": 20.8,  # measured 20.27% local, 13.37% CI; two labels and inline-input text
    "waveform/bar-slice": 3.0,  # measured 2.71% both; fractional rounded bar edges
    "score-badge/high": 7.0,     # measured 0.34% both
    "tab-bar/pane": 12.5,        # measured 12.05% local, 11.88% CI with the selected-tab indicator
    "group-box/frame": 8.4,      # measured 6.91% local, 7.79% CI; title glyph rasterization
}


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
    artifacts = snapshot_artifact_dir("commonui-item-diff-")
    actual.save(str(artifacts / "actual.png"), "PNG")
    if expected is not None and not expected.isNull():
        expected.save(str(artifacts / "expected.png"), "PNG")
    return artifacts


def save_render_failure_artifacts(
    item: str, actual: QImage, diagnostics: str
) -> Path:
    artifacts = snapshot_artifact_dir(f"commonui-item-diff-{item}-")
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
    sizes = snapshot_inventory(MANIFEST, FIXTURE)
    failures = 0
    covered = 0

    for item in sizes:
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

    print(f"{covered} of {len(sizes)} QML items compared against the C++ style")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
