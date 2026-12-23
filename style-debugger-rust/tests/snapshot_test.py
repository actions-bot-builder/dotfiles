#!/usr/bin/env python3
"""Pixel snapshots of the Rust/QML style debugger tabs.

Each tab is rendered at the C++ gallery's own canvas (1200x1000) and compared
with `tests/snapshots/style-debugger/<tab>.png`, the reference the C++ and
PySide6 debuggers are held to. On top of that, the render is compared with its
committed QML baseline, so a change in the module shows up even where the
cross-language budget still passes.

    python3 style-debugger-rust/tests/snapshot_test.py
    python3 style-debugger-rust/tests/snapshot_test.py --update
    python3 style-debugger-rust/tests/snapshot_test.py --update --only standard-widgets
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
import tempfile
from array import array
from dataclasses import dataclass
from pathlib import Path

from PySide6.QtGui import QImage

APP_DIR = Path(__file__).resolve().parent.parent
APP_ROOT = APP_DIR.parent
SNAPSHOT_DIR = APP_DIR / "tests" / "snapshots"
BASELINE_DIR = SNAPSHOT_DIR / "baselines"
STUB_DIR = SNAPSHOT_DIR / "stub"
RENDER_SCRIPT = APP_ROOT / "libs" / "common-qt-qml" / "tests" / "snapshots" / "render.qml"
MODULE_DIR = APP_ROOT / "libs" / "common-qt-qml"
CPP_REFERENCES = APP_ROOT / "tests" / "snapshots" / "style-debugger"

sys.path.insert(0, str(MODULE_DIR / "tests"))
from snapshot_support import snapshot_environment, snapshot_renderer

CANVAS = (1200, 1000)

# A cross-language render cannot be pixel-exact: text rasterizes differently and
# the widgets lay out splitter panes from size hints. The numbers below are the
# *measured* gaps recorded at the last review; the test fails when a tab drifts
# further than its ceiling, which is what makes them regression gates rather
# than claims of pixel identity. Tighten a ceiling whenever its tab improves.
CEILINGS = {
    "standard-widgets": 13.9,   # measured 13.7% - widget metrics + text rasterization
    "views-delegates": 14.6,    # measured 14.1% - splitter widths + card chrome
    "common-components": 8.8,    # measured 8.2% - tag/path/detail chrome and text rasterization
    "dialogs-toasts": 3.5,      # measured 2.7%
    "ratings-meters": 8.0,      # measured 7.4% - group rows + cards land exactly
    "theme-contrast": 7.2,      # measured 6.7%
    "editor-syntax": 4.0,       # measured 3.0% - editor text rasterization
}

BASELINE_BUDGET_PERCENT = 0.5
BASELINE_TOLERANCE = 12
REFERENCE_TOLERANCE = 24


@dataclass(frozen=True)
class Tab:
    name: str
    size: tuple[int, int] = CANVAS
    compare_cpp_reference: bool = True


# The C++ gallery does not publish a component-matrix reference image yet.
GALLERY_TABS = (
    "standard-widgets",
    "views-delegates",
    "common-components",
    "component-matrix",
    "dialogs-toasts",
    "ratings-meters",
    "theme-contrast",
    "editor-syntax",
)
TABS = tuple(
    Tab(name, compare_cpp_reference=name != "component-matrix") for name in GALLERY_TABS
) + (
    # Keep a taller capture of the matrix's search examples. The default
    # 1200x1000 C++ gallery viewport ends just as the SearchBar group starts,
    # so it cannot catch sizing or painter regressions in the grammar preview.
    Tab("component-matrix-search", (1200, 1500), False),
    # Capture the complete scrollable component catalog in one image so every
    # preview row, not just the initial viewport, is protected by a baseline.
    Tab("component-matrix-full", (1200, 8500), False),
)


def render(tab: Tab) -> QImage:
    handle, target = tempfile.mkstemp(suffix=".png", prefix=f"debugger-{tab.name}-")
    os.close(handle)
    Path(target).unlink(missing_ok=True)
    environment = snapshot_environment()
    renderer, native_import_path, font_dir = snapshot_renderer()
    with tempfile.TemporaryDirectory(prefix="debugger-scene-") as scene:
        # The render script lives inside the module, where versionless imports
        # are rejected; copy it out and pass the fixture by absolute path so the
        # fixture's own relative import still resolves.
        shutil.copy2(RENDER_SCRIPT, Path(scene) / RENDER_SCRIPT.name)
        command = [
            str(renderer),
            str(Path(scene) / RENDER_SCRIPT.name),
            str(SNAPSHOT_DIR / f"{tab.name}.qml"),
            str(tab.size[0]),
            str(tab.size[1]),
            target,
            "",
            str(MODULE_DIR),
            str(native_import_path),
            str(font_dir),
            str(STUB_DIR),
        ]
        result = subprocess.run(
            command, env=environment, cwd=scene, capture_output=True, text=True, check=False
        )
    image = QImage(target)
    if result.returncode != 0:
        artifacts = save_failure_artifacts(tab, image, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        raise SystemExit(
            f"{tab.name}: QML renderer exited with status {result.returncode}; artifacts in {artifacts}"
        )
    if image.isNull():
        artifacts = save_failure_artifacts(tab, None, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(f"{tab.name}: the QML fixture did not render; artifacts in {artifacts}")
    # A page that fails to load still leaves a grab: a black frame. Surface the
    # runtime's complaint instead of committing a blank baseline.
    errors = [line for line in (result.stdout + result.stderr).splitlines()
              if "is not a type" in line or "unavailable" in line
              or "failed to load" in line or "Cannot assign" in line
              or "is not defined" in line]
    if errors:
        artifacts = save_failure_artifacts(tab, image, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        raise SystemExit(
            f"{tab.name}: the QML page reported errors:\n" + "\n".join(errors)
            + f"\nartifacts in {artifacts}"
        )
    if len(set(image.pixel(x, y) for y in range(0, image.height(), 37)
               for x in range(0, image.width(), 37))) <= 1:
        artifacts = save_failure_artifacts(tab, image, result.stdout + result.stderr)
        Path(target).unlink(missing_ok=True)
        raise SystemExit(f"{tab.name}: the render is a single colour; artifacts in {artifacts}")
    Path(target).unlink(missing_ok=True)
    return image.convertToFormat(QImage.Format.Format_RGB32)


def packed(image: QImage) -> array:
    values = array("I")
    values.frombytes(bytes(image.constBits()))
    return values


def save_failure_artifacts(
    tab: Tab, actual: QImage | None, diagnostics: str = ""
) -> Path:
    artifacts = Path(tempfile.mkdtemp(prefix=f"debugger-snapshot-{tab.name}-"))
    if actual is not None and not actual.isNull():
        actual.save(str(artifacts / "actual.png"), "PNG")
    for label, source in (
        ("baseline.png", BASELINE_DIR / f"{tab.name}.png"),
        ("cpp-reference.png", CPP_REFERENCES / f"{tab.name}.png"),
    ):
        if source.is_file():
            shutil.copy2(source, artifacts / label)
    fixture = SNAPSHOT_DIR / f"{tab.name}.qml"
    if fixture.is_file():
        shutil.copy2(fixture, artifacts / "fixture.qml")
    shutil.copy2(RENDER_SCRIPT, artifacts / "render.qml")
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
    update = "--update" in sys.argv[1:]
    args = [arg for arg in sys.argv[1:] if arg != "--update"]
    only = None
    if args:
        if len(args) != 2 or args[0] != "--only" or args[1] not in {tab.name for tab in TABS}:
            raise SystemExit("usage: snapshot_test.py [--update] [--only TAB]")
        only = args[1]
    failures = 0

    for tab in TABS:
        if only is not None and tab.name != only:
            continue
        image = render(tab)
        baseline = BASELINE_DIR / f"{tab.name}.png"

        if update:
            baseline.parent.mkdir(parents=True, exist_ok=True)
            if not image.save(str(baseline), "PNG"):
                raise SystemExit(f"could not write {baseline}")
            print(f"updated {baseline.relative_to(APP_ROOT)}")
            continue

        if not baseline.exists():
            artifacts = save_failure_artifacts(tab, image)
            print(f"FAIL {tab.name}: missing baseline {baseline}; artifacts in {artifacts}")
            failures += 1
        else:
            expected_image = QImage(str(baseline))
            if expected_image.size() != image.size():
                artifacts = save_failure_artifacts(tab, image)
                print(
                    f"FAIL {tab.name}: baseline is {expected_image.width()}x{expected_image.height()}, "
                    f"render is {image.width()}x{image.height()}; artifacts in {artifacts}"
                )
                failures += 1
            else:
                total = image.width() * image.height()
                changed = differing(
                    packed(image), packed(expected_image.convertToFormat(QImage.Format.Format_RGB32)),
                    BASELINE_TOLERANCE)
                budget = int(total * BASELINE_BUDGET_PERCENT / 100)
                if changed > budget:
                    artifacts = save_failure_artifacts(tab, image)
                    print(
                        f"FAIL {tab.name} baseline: {changed}/{total} pixels differ "
                        f"(budget {budget}); artifacts in {artifacts}"
                    )
                    failures += 1
                else:
                    print(f"ok   {tab.name} baseline: {changed}/{total} pixels differ (budget {budget})")

        if not tab.compare_cpp_reference:
            continue

        reference_path = CPP_REFERENCES / f"{tab.name}.png"
        reference = QImage(str(reference_path))
        if reference.isNull():
            artifacts = save_failure_artifacts(tab, image)
            print(f"FAIL {tab.name}: no C++ reference at {reference_path}; artifacts in {artifacts}")
            failures += 1
            continue
        if reference.size() != image.size():
            artifacts = save_failure_artifacts(tab, image)
            print(
                f"FAIL {tab.name}: reference is {reference.width()}x{reference.height()}, "
                f"render is {image.width()}x{image.height()}; artifacts in {artifacts}"
            )
            failures += 1
            continue
        changed = differing(
            packed(image), packed(reference.convertToFormat(QImage.Format.Format_RGB32)),
            REFERENCE_TOLERANCE)
        percent = 100.0 * changed / total
        limit = CEILINGS[tab.name]
        status = "ok  " if percent <= limit else "FAIL"
        print(f"{status} {tab.name} vs C++: {percent:.1f}% of pixels differ (ceiling {limit:.1f}%)")
        if percent > limit:
            artifacts = save_failure_artifacts(tab, image)
            print(f"     artifacts in {artifacts}")
            failures += 1

    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
