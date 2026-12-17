#!/usr/bin/env python3
"""Pixel snapshots of the Rust/Slint style debugger tabs.

Each tab is rendered headlessly at the C++ gallery's own canvas (1200x1000) and
compared with `apps/tests/snapshots/style-debugger/<tab>.png`, the reference the
C++ and PySide6 debuggers are held to. On top of that, the render is compared
with its committed Slint baseline, so a change in a component shows up even
where the cross-language budget still passes.

    python3 apps/style-debugger-rust-slint/tests/snapshot_test.py
    python3 apps/style-debugger-rust-slint/tests/snapshot_test.py --update
    python3 apps/style-debugger-rust-slint/tests/snapshot_test.py --update --only standard-widgets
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
SNAPSHOT_DIR = APP_DIR / "tests" / "snapshots"
BASELINE_DIR = SNAPSHOT_DIR / "baselines"
CPP_REFERENCES = APP_ROOT / "tests" / "snapshots" / "style-debugger"

CANVAS = (1200, 1000)

# A cross-language render cannot be pixel-exact: text rasterizes differently and
# the pages are rebuilt from Slint components rather than Qt widgets. The numbers
# below are the *measured* gaps recorded at the last review; the test fails when
# a tab drifts further than its ceiling, which is what makes them regression
# gates rather than claims of pixel identity. Tighten a ceiling whenever its tab
# improves.
CEILINGS = {
    "standard-widgets": 16.5,   # measured 16.3% - functional date, slider and dial controls
    # Measured 12.8%: the folder pane is a real tree now (hover, selection,
    # expandable branches), where it used to be four static text lines that
    # happened to line up with the reference's rows.
    "views-delegates": 13.1,
    "ratings-meters": 8.6,      # measured 8.5% - sliders, meters and dials
    "theme-contrast": 8.2,      # measured 8.1% - live tag preview replaces the dead SAMPLE button
    "editor-syntax": 3.5,       # measured 2.9% - editor text rasterization
    "dialogs-toasts": 3.2,      # measured 2.7% - dialogs, pickers and the toast stack
}

# Pages with no C++ counterpart: the application window and its chrome are
# Slint-only, so these are held to their committed baseline rather than to a
# reference image.
WINDOW_PAGES = ("window",)

BASELINE_BUDGET_PERCENT = 0.5
BASELINE_TOLERANCE = 12
REFERENCE_TOLERANCE = 24


def render_all() -> dict[str, QImage]:
    """Run the headless Slint renderer once and load every page it writes."""
    with tempfile.TemporaryDirectory(prefix="slint-snapshots-") as output:
        environment = dict(os.environ)
        environment["SLINT_SNAPSHOT_OUT"] = output
        result = subprocess.run(
            ["cargo", "test", "--test", "snapshot_render", "--", "--nocapture"],
            env=environment,
            cwd=APP_DIR,
            capture_output=True,
            text=True,
            check=False,
        )
        if result.returncode != 0:
            sys.stderr.write(result.stdout + result.stderr)
            raise SystemExit("the Slint snapshot renderer failed")

        images: dict[str, QImage] = {}
        for name in (*CEILINGS, *WINDOW_PAGES):
            path = Path(output) / f"{name}.ppm"
            image = QImage(str(path))
            if image.isNull():
                sys.stderr.write(result.stdout + result.stderr)
                raise SystemExit(f"{name}: the Slint fixture did not render")
            images[name] = image.convertToFormat(QImage.Format.Format_RGB32)
        return images


def packed(image: QImage) -> array:
    values = array("I")
    values.frombytes(bytes(image.constBits()))
    return values


def save_failure_artifacts(prefix: str, actual: QImage, expected: QImage | None = None) -> Path:
    artifacts = Path(tempfile.mkdtemp(prefix=prefix))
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
    update = "--update" in sys.argv[1:]
    args = [arg for arg in sys.argv[1:] if arg != "--update"]
    only = None
    if args:
        valid = {*CEILINGS, *WINDOW_PAGES}
        if len(args) != 2 or args[0] != "--only" or args[1] not in valid:
            raise SystemExit("usage: snapshot_test.py [--update] [--only PAGE]")
        only = args[1]
    failures = 0
    images = render_all()

    for name, image in images.items():
        if only is not None and name != only:
            continue
        baseline = BASELINE_DIR / f"{name}.png"

        if update:
            baseline.parent.mkdir(parents=True, exist_ok=True)
            if not image.save(str(baseline), "PNG"):
                raise SystemExit(f"could not write {baseline}")
            print(f"updated {baseline.relative_to(APP_ROOT)}")
            continue

        if not baseline.exists():
            artifacts = save_failure_artifacts(f"slint-snapshot-{name}-", image)
            print(f"FAIL {name}: missing baseline {baseline}; artifacts in {artifacts}")
            failures += 1
        else:
            expected_image = QImage(str(baseline))
            if expected_image.size() != image.size():
                artifacts = save_failure_artifacts(
                    f"slint-snapshot-{name}-", image, expected_image
                )
                print(
                    f"FAIL {name}: baseline is {expected_image.width()}x{expected_image.height()}, "
                    f"render is {image.width()}x{image.height()}; artifacts in {artifacts}"
                )
                failures += 1
            else:
                total = CANVAS[0] * CANVAS[1]
                changed = differing(
                    packed(image),
                    packed(expected_image.convertToFormat(QImage.Format.Format_RGB32)),
                    BASELINE_TOLERANCE,
                )
                budget = int(total * BASELINE_BUDGET_PERCENT / 100)
                if changed > budget:
                    artifacts = save_failure_artifacts(
                        f"slint-snapshot-{name}-", image, expected_image
                    )
                    print(
                        f"FAIL {name} baseline: {changed}/{total} pixels differ "
                        f"(budget {budget}); artifacts in {artifacts}"
                    )
                    failures += 1
                else:
                    print(f"ok   {name} baseline: {changed}/{total} pixels differ (budget {budget})")

        if name in WINDOW_PAGES:
            continue

        reference_path = CPP_REFERENCES / f"{name}.png"
        reference = QImage(str(reference_path))
        if reference.isNull():
            artifacts = save_failure_artifacts(f"slint-reference-{name}-", image)
            print(f"FAIL {name}: no C++ reference at {reference_path}; artifacts in {artifacts}")
            failures += 1
            continue
        if reference.size() != image.size():
            artifacts = save_failure_artifacts(f"slint-reference-{name}-", image, reference)
            print(
                f"FAIL {name}: reference is {reference.width()}x{reference.height()}, "
                f"render is {image.width()}x{image.height()}; artifacts in {artifacts}"
            )
            failures += 1
            continue
        changed = differing(
            packed(image),
            packed(reference.convertToFormat(QImage.Format.Format_RGB32)),
            REFERENCE_TOLERANCE,
        )
        percent = 100.0 * changed / total
        limit = CEILINGS[name]
        status = "ok  " if percent <= limit else "FAIL"
        print(f"{status} {name} vs C++: {percent:.1f}% of pixels differ (ceiling {limit:.1f}%)")
        if percent > limit:
            artifacts = save_failure_artifacts(f"slint-reference-{name}-", image, reference)
            print(f"     artifacts in {artifacts}")
            failures += 1

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
