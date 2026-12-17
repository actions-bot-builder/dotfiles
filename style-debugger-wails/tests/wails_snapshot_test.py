#!/usr/bin/env python3
"""Wails-owned visual baselines for the gallery screens nothing else covers.

The C++ reference tree only knows the controls and tabs both Qt galleries draw.
The Wails gallery adds a window shell, a Component Matrix tab, its own dialog
windows, toasts and a popup layer, so those screens are committed here instead:
`apps/tests/snapshots/style-debugger-wails`.

Unlike the cross-engine suites, both sides of this comparison are Chrome, so the
budget is tight (1%). Rewrite the baselines only after reviewing the image diff:

    WAILS_UPDATE_SNAPSHOTS=1 python3 apps/style-debugger-wails/tests/wails_snapshot_test.py

    python3 apps/style-debugger-wails/tests/wails_snapshot_test.py
    python3 apps/style-debugger-wails/tests/wails_snapshot_test.py --verbose
"""

from __future__ import annotations

import os
import sys

from PySide6.QtGui import QImage

from snapshot_support import APP_ROOT, capture, differing, packed, save_artifacts

BASELINE_DIR = APP_ROOT / "tests" / "snapshots" / "style-debugger-wails"
CAPTURES = (
    "gallery-shell",
    "menubar-file",
    "menubar-edit",
    "window-maximized",
    "matrix",
    "theme-editor",
    "issues-dialog",
    "component-debug",
    "error-details",
    "shortcut-help",
    "ui-settings",
    "color-picker",
    "preview-dialog",
    "settings-dialog",
    "settings-advanced",
    "issues-empty",
    "dialog-basic",
    "menu-popup",
    "combo-popup",
    "tooltip",
    "context-menu",
    "toasts",
    "table-combo",
    "table-edit",
)

BUDGET_PERCENT = 1.0


def main() -> int:
    verbose = "--verbose" in sys.argv[1:]
    update = os.environ.get("WAILS_UPDATE_SNAPSHOTS") == "1"
    renders = capture("wails", verbose)
    failures = 0

    if update:
        BASELINE_DIR.mkdir(parents=True, exist_ok=True)

    for name in CAPTURES:
        image = QImage(str(renders / f"{name}.png"))
        if image.isNull():
            print(f"FAIL {name}: the Svelte screen did not render")
            failures += 1
            continue

        reference_path = BASELINE_DIR / f"{name}.png"
        if update:
            actual = image.convertToFormat(QImage.Format.Format_RGB32)
            if not actual.save(str(reference_path), "PNG"):
                print(f"FAIL {name}: could not write {reference_path}")
                failures += 1
            else:
                print(f"updated {reference_path.relative_to(APP_ROOT)}")
            continue

        reference = QImage(str(reference_path))
        if reference.isNull():
            actual = image.convertToFormat(QImage.Format.Format_RGB32)
            artifacts = save_artifacts(name, actual)
            print(
                f"FAIL {name}: missing {reference_path.relative_to(APP_ROOT)} "
                f"(run make update-snapshots in apps/style-debugger-wails); artifacts in {artifacts}"
            )
            failures += 1
            continue
        if image.size() != reference.size():
            actual = image.convertToFormat(QImage.Format.Format_RGB32)
            expected = reference.convertToFormat(QImage.Format.Format_RGB32)
            artifacts = save_artifacts(name, actual, expected)
            print(
                f"FAIL {name}: render is {image.width()}x{image.height()}, "
                f"baseline is {reference.width()}x{reference.height()}; artifacts in {artifacts}"
            )
            failures += 1
            continue

        actual = image.convertToFormat(QImage.Format.Format_RGB32)
        expected = reference.convertToFormat(QImage.Format.Format_RGB32)
        total = actual.width() * actual.height()
        changed = differing(packed(actual), packed(expected))
        percent = 100.0 * changed / total
        status = "ok  " if percent <= BUDGET_PERCENT else "FAIL"
        print(f"{status} {name}: {percent:.2f}% of pixels differ (ceiling {BUDGET_PERCENT:.1f}%)")
        if percent > BUDGET_PERCENT:
            print(f"     artifacts in {save_artifacts(name, actual, expected)}")
            failures += 1

    print(f"{len(CAPTURES)} Wails-only screens compared against their baselines")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
