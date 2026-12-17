#!/usr/bin/env python3
"""Whole-tab parity between the Wails/Svelte gallery and the C++ gallery.

`apps/style-debugger/tests/gallery_snapshot_test.cpp` photographs every gallery
tab page at 1200x1000, and the PySide6 gallery answers to the same references.
This script renders the Svelte page components on the same canvas with the
Playwright harness and compares each tab against those committed images.

The Tabs budget is not the item suite's 1%: a whole page is laid out by two
different engines, so the useful gate is a measured ceiling per tab. A tab that
drifts beyond what the page already differs by fails.

    python3 apps/style-debugger-wails/tests/gallery_snapshot_test.py
    python3 apps/style-debugger-wails/tests/gallery_snapshot_test.py --verbose
"""

from __future__ import annotations

import sys

from PySide6.QtGui import QImage

from snapshot_support import ITEMS_DIR, capture, differing, packed, save_artifacts

SNAPSHOT_DIR = ITEMS_DIR.parent

# The C++ gallery's tabs that this gallery also renders. Component Matrix is a
# Wails addition and has no C++ reference.
TABS = (
    "standard-widgets",
    "views-delegates",
    "common-components",
    "ratings-meters",
    "dialogs-toasts",
    "theme-contrast",
    "editor-syntax",
)

BUDGET_PERCENT = 15.0

# Measured gaps between a Qt page and the Svelte page at the same canvas. The
# entries are measured values plus headroom, not targets: a change that moves
# the layout fails them.
#
# The large ceilings are layout, not paint: each page lays itself out with a
# browser engine instead of Qt layouts, so the same widgets land at different
# offsets. The gate still catches a tab that drifts further, and the item suite
# covers the painters at 1%.
TAB_CEILINGS = {
    "standard-widgets": 15.9,    # measured 15.26%
    "views-delegates": 10.4,     # measured 9.83% - the page's own layout
    "common-components": 9.4,    # measured 8.84%
    "ratings-meters": 6.5,       # measured 5.82%
    "dialogs-toasts": 13.2,      # measured 12.55%
    "theme-contrast": 12.5,      # measured 11.89%
    "editor-syntax": 8.3,        # measured 7.76% - pinned DejaVu Sans Mono
}


def main() -> int:
    verbose = "--verbose" in sys.argv[1:]
    renders = capture("tabs", verbose)
    failures = 0

    for name in TABS:
        image = QImage(str(renders / f"{name}.png"))
        if image.isNull():
            print(f"FAIL {name}: the Svelte page did not render")
            failures += 1
            continue

        reference_path = SNAPSHOT_DIR / f"{name}.png"
        reference = QImage(str(reference_path))
        if reference.isNull():
            actual = image.convertToFormat(QImage.Format.Format_RGB32)
            artifacts = save_artifacts(name, actual)
            print(f"FAIL {name}: missing {reference_path}; artifacts in {artifacts}")
            failures += 1
            continue

        if image.size() != reference.size():
            actual = image.convertToFormat(QImage.Format.Format_RGB32)
            expected = reference.convertToFormat(QImage.Format.Format_RGB32)
            artifacts = save_artifacts(name, actual, expected)
            print(
                f"FAIL {name}: render is {image.width()}x{image.height()}, "
                f"reference is {reference.width()}x{reference.height()}; artifacts in {artifacts}"
            )
            failures += 1
            continue

        actual = image.convertToFormat(QImage.Format.Format_RGB32)
        expected = reference.convertToFormat(QImage.Format.Format_RGB32)
        total = actual.width() * actual.height()
        changed = differing(packed(actual), packed(expected))
        percent = 100.0 * changed / total
        ceiling = TAB_CEILINGS.get(name, BUDGET_PERCENT)
        status = "ok  " if percent <= ceiling else "FAIL"
        print(f"{status} {name}: {percent:.2f}% of pixels differ (ceiling {ceiling:.1f}%)")
        if percent > ceiling:
            print(f"     artifacts in {save_artifacts(name, actual, expected)}")
            failures += 1

    print(f"{len(TABS)} gallery tabs compared against the C++ gallery")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
