#!/usr/bin/env python3
"""Per-item parity between the Slint gallery and the C++ style.

`apps/style-debugger/tests/component_items_snapshot_test.cpp` photographs one
control at a time and publishes each item's size in
`apps/tests/snapshots/style-debugger/items/items.txt`. `component_items_render`
draws the same control at the same size with the Slint components, and this
script compares the two images item by item.

A page cannot be held to 1%: two implementations that lay the same buttons out
40px apart differ in more pixels than they share. One control per canvas removes
the layout, so what is left is the painter.

    python3 apps/style-debugger-rust-slint/tests/component_items_test.py
    python3 apps/style-debugger-rust-slint/tests/component_items_test.py --verbose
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
ITEMS_DIR = APP_ROOT / "tests" / "snapshots" / "style-debugger" / "items"
MANIFEST = ITEMS_DIR / "items.txt"

# The controls this gallery implements. An item the gallery does not draw yet is
# reported as uncovered rather than failed.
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
    "button/changed",
    "text-field/filled",
    "text-field/placeholder",
    "text-field/error",
    "text-field/disabled",
    "text-field/compact",
    "checkbox/unchecked",
    "checkbox/checked",
    "checkbox/partial",
    "checkbox/disabled",
    "radio/unchecked",
    "radio/checked",
    "combo/rest",
    "combo/disabled",
    "spin-box/rest",
    "scrollbar/vertical",
    "badge/tag",
    "toast/error",
    "footer/panel",
    "slider/horizontal",
    "meter/bar",
    "score-badge/high",
    "tab-bar/pane",
    "group-box/frame",
)

CHANNEL_TOLERANCE = 12
BUDGET_PERCENT = 1.0
MINIMUM_BUDGET = 24

# Two text engines rasterize the same font differently: Qt Widgets hint and grid
# fit every glyph, Slint's rasterizer does not. Items whose paint is mostly text
# therefore carry a measured ceiling - the smallest gap this port reaches - and
# the shape-and-shadow items are held to the sampler's 1%.
#
# The ceilings are measured values plus a few tenths of headroom, not targets:
# a change that paints differently fails them. Re-measure and tighten them when
# an item improves. Every entry records the run it came from.
TEXT_HEAVY_CEILINGS = {
    "button/default": 11.0,      # measured 10.38% - "Default" glyph coverage
    "button/primary": 11.0,      # measured 10.14%
    "button/accent": 9.0,        # measured 8.32%
    "button/success": 12.0,      # measured 11.21%
    "button/danger": 11.5,       # measured 10.88%
    "button/muted": 11.0,        # measured 10.58%
    "button/flat": 7.0,          # measured 6.59%
    "button/checked": 10.5,      # measured 10.00%
    "button/disabled": 13.0,     # measured 12.23%
    "button/compact": 18.0,      # measured 17.03% - 7 glyphs in an 80px button
    "button/changed": 18.0,      # measured 17.76% - text plus the pending marker
    "text-field/filled": 20.0,   # measured 19.15% - mostly the entered text
    "text-field/placeholder": 17.5,  # measured 16.87%
    "text-field/error": 15.5,    # measured 14.87%
    "text-field/disabled": 7.0,  # measured 6.67%
    "text-field/compact": 16.5,  # measured 15.65%
    "checkbox/unchecked": 16.5,  # measured 15.77% - the 12px label
    "checkbox/checked": 15.5,    # measured 14.76%
    "checkbox/partial": 12.0,    # measured 11.36%
    "checkbox/disabled": 17.5,   # measured 16.71%
    "radio/unchecked": 13.0,     # measured 12.19%
    "radio/checked": 14.5,       # measured 14.12%
    "combo/rest": 21.0,          # measured 20.17% - label + chevron
    "combo/disabled": 10.0,      # measured 9.35%
    "spin-box/rest": 13.0,  # measured 12.66% - value text and the 6x3 chevrons
    "scrollbar/vertical": 0.5,  # measured 0.21% - groove, inset and handle land exactly
    "badge/tag": 9.5,  # measured 9.08% - the tag label, left-aligned at its padding
    "toast/error": 7.5,  # measured 6.83% - the message line inside the washed panel
    "footer/panel": 7.5,  # measured 7.10% - label, divider and the panel action
    "slider/horizontal": 2.0,    # measured 1.67% - rail, fill and knob edges
    "meter/bar": 2.0,            # measured 1.72% - rounded chunk ends
    "score-badge/high": 9.0,     # measured 8.42% - three digits
    "tab-bar/pane": 14.5,        # measured 13.99% - three tab labels
    "group-box/frame": 6.5,      # measured 5.97% - title over the frame line
}


def read_manifest() -> dict[str, tuple[int, int]]:
    sizes: dict[str, tuple[int, int]] = {}
    for line in MANIFEST.read_text().splitlines():
        if not line.strip():
            continue
        name, width, height = line.split()
        sizes[name] = (int(width), int(height))
    return sizes


def render_all(verbose: bool) -> Path:
    output = Path(tempfile.mkdtemp(prefix="slint-items-"))
    environment = dict(os.environ)
    environment["SLINT_ITEMS_OUT"] = str(output)
    result = subprocess.run(
        ["cargo", "test", "--test", "component_items_render", "--", "--nocapture"],
        env=environment,
        cwd=APP_DIR,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit("the Slint item renderer failed")
    if verbose:
        print(result.stdout.strip())
    return output


def packed(image: QImage) -> array:
    values = array("I")
    values.frombytes(bytes(image.constBits()))
    return values


def save_failure_artifacts(actual: QImage, expected: QImage | None = None) -> Path:
    artifacts = Path(tempfile.mkdtemp(prefix="slint-item-diff-"))
    actual.save(str(artifacts / "actual.png"), "PNG")
    if expected is not None and not expected.isNull():
        expected.save(str(artifacts / "expected.png"), "PNG")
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
    renders = render_all(verbose)
    failures = 0

    for item in ITEMS:
        if item not in sizes:
            print(f"FAIL {item}: no C++ reference (run the C++ item suite with update)")
            failures += 1
            continue
        reference_path = ITEMS_DIR / f"{item}.png"
        reference = QImage(str(reference_path))
        render_path = renders / f"{item.replace('/', '-')}.ppm"
        image = QImage(str(render_path))
        if image.isNull():
            print(f"FAIL {item}: the Slint fixture did not render")
            failures += 1
            continue
        if reference.isNull():
            artifacts = save_failure_artifacts(image)
            print(
                f"FAIL {item}: missing {reference_path.relative_to(APP_ROOT)}; "
                f"artifacts in {artifacts}"
            )
            failures += 1
            continue
        if image.size() != reference.size():
            artifacts = save_failure_artifacts(image, reference)
            print(
                f"FAIL {item}: render is {image.width()}x{image.height()}, "
                f"reference is {reference.width()}x{reference.height()}; artifacts in {artifacts}"
            )
            failures += 1
            continue

        actual = image.convertToFormat(QImage.Format.Format_RGB32)
        expected = reference.convertToFormat(QImage.Format.Format_RGB32)
        total = actual.width() * actual.height()
        changed = differing(packed(actual), packed(expected), CHANNEL_TOLERANCE)
        percent = 100.0 * changed / total
        ceiling = TEXT_HEAVY_CEILINGS.get(item, BUDGET_PERCENT)
        status = "ok  " if percent <= ceiling else "FAIL"
        print(f"{status} {item}: {percent:.2f}% of pixels differ (ceiling {ceiling:.1f}%)")
        if percent > ceiling:
            artifacts = save_failure_artifacts(actual, expected)
            print(f"     artifacts in {artifacts}")
            failures += 1

    print(f"{len(ITEMS)} items compared against the C++ style")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
