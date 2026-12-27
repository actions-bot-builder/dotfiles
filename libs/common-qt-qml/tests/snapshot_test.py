#!/usr/bin/env python3
"""Snapshot regression test for the CommonUi QML module.

Each fixture in `tests/snapshots/` is rendered offscreen and compared with its
committed baseline. The baseline is the module's *own* render, so any change to
a painter, token or metric fails here with the exact pixel count.

Where the C++ suite has the same scene, the fixture is also diffed against that
reference image, and the palette probe below requires the widgets' colours to be
the colours this module paints. That is what ties the QML render to the
`QProxyStyle` original instead of only to its own previous output.

    python3 libs/common-qt-qml/tests/snapshot_test.py
    python3 libs/common-qt-qml/tests/snapshot_test.py --update [fixture-name ...]
"""

from __future__ import annotations

import os
import re
import shutil
import subprocess
import sys
import tempfile
from array import array
from dataclasses import dataclass
from pathlib import Path

from PySide6.QtGui import QImage

from snapshot_support import (
    snapshot_artifact_dir,
    snapshot_environment,
    snapshot_renderer,
)

MODULE_DIR = Path(__file__).resolve().parent.parent
APP_ROOT = MODULE_DIR.parents[1]
SNAPSHOT_DIR = MODULE_DIR / "tests" / "snapshots"
RENDER_SCRIPT = SNAPSHOT_DIR / "render.qml"
CPP_SNAPSHOTS = APP_ROOT / "libs" / "common-qt" / "tests" / "snapshots" / "style"


@dataclass(frozen=True)
class Fixture:
    name: str
    file: str
    width: int
    height: int
    # The C++ scene photograph, when the suite has the same one.
    reference: Path | None = None
    # Cross-language renders cannot be pixel-exact (text rasterization), so the
    # reference diff is held to a budget instead of zero.
    reference_budget_percent: float = 0.0
    # The committed baselines are rendered in the CI image (official Arch Qt).
    # A developer host can rasterize the same bundled glyphs a few pixels
    # differently (for example CachyOS-optimized Qt packages); these measured
    # exceptions cover text-heavy fixtures on both toolchains while all other
    # fixtures keep the default.
    baseline_budget_percent: float | None = None
    # Palette roles this fixture has to paint; no reference image needed.
    probe: bool = False
    # Extra local assets copied beside the fixture before rendering.
    assets: tuple[str, ...] = ()


FIXTURES = (
    Fixture(
        "components",
        "ComponentsFixture.qml",
        560,
        1120,
        probe=True,
        # Measured 1.81% (11370 pixels) between official Arch Qt and
        # CachyOS-optimized Qt hosts; text antialiasing only.
        baseline_budget_percent=2.2,
    ),
    Fixture(
        "search-highlight",
        "SearchHighlightFixture.qml",
        560,
        240,
        # Measured 3.05% (4101 pixels) across the same two Qt toolchains.
        baseline_budget_percent=3.4,
    ),
    Fixture(
        "tabs",
        "TabsFixture.qml",
        480,
        146,
        # Measured 12.4% in CI and 12.1% locally: cross-language tab widths,
        # text rasterization and the pane tab indicator, with the fixture's
        # approximate layout.
        reference=CPP_SNAPSHOTS / "tabs.png",
        reference_budget_percent=13.0,
        # Measured 3.29% (2303 pixels) between the two Qt toolchains.
        baseline_budget_percent=3.6,
    ),
    Fixture(
        "circular-avatar",
        "CircularAvatarFixture.qml",
        116,
        64,
        assets=("circular-avatar.svg",),
    ),
)

# A cross-language comparison cannot be pixel-exact: text rasterizes differently
# between Widgets and Quick. Anything beyond this is real drift.
CHANNEL_TOLERANCE = 12
PIXEL_BUDGET_PERCENT = 0.5
REFERENCE_CHANNEL_TOLERANCE = 24

# The C++ style gallery the palette probe compares against.
CPP_GALLERY = (
    APP_ROOT / "tests" / "snapshots" / "style-debugger" / "standard-widgets.png"
)

# Palette roles that must appear as painted pixels in both the C++ gallery and
# the QML render. They are read from ThemePalette.qml, not restated here.
PROBE_ROLES = (
    "window",
    "surface",
    "button",
    "comboPopup",
    "selection",
    "accent",
    "elevated",
    "artworkBorder",
)


def theme_colors() -> dict[str, str]:
    tokens_source = (MODULE_DIR / "CommonUi" / "Tokens.qml").read_text(encoding="utf-8")
    token_map = {
        name: value.lower()
        for name, value in re.findall(
            r'readonly property color (\w+):\s*"(#[0-9a-fA-F]{6,8})"', tokens_source
        )
    }
    theme_source = (MODULE_DIR / "CommonUi" / "ThemePalette.qml").read_text(
        encoding="utf-8"
    )
    colors = {
        name: value.lower()
        for name, value in re.findall(
            r'readonly property color (\w+):\s*"(#[0-9a-fA-F]{6,8})"', theme_source
        )
    }
    for name, token_name in re.findall(
        r"readonly property color (\w+):\s*Tokens\.(\w+)", theme_source
    ):
        if token_name in token_map:
            colors[name] = token_map[token_name]
    for name, token_name in re.findall(
        r'readonly property color (\w+):\s*configuredColor\("[^"]+",\s*Tokens\.(\w+)\)',
        theme_source,
    ):
        if token_name in token_map:
            colors[name] = token_map[token_name]
    return colors


def render(fixture: Fixture) -> QImage:
    handle, name = tempfile.mkstemp(suffix=".png", prefix=f"commonui-{fixture.name}-")
    os.close(handle)
    Path(name).unlink(missing_ok=True)
    # A QML file that lives under the module's own directory is treated as part
    # of the module, where versionless library imports are rejected. Run the
    # fixture from a scratch directory so it is a plain application file like
    # the galleries; the render script and the fixture are copied together.
    with tempfile.TemporaryDirectory(prefix="commonui-scene-") as scene:
        # Keep locale and scale aligned with the C++ snapshot harness.
        environment = snapshot_environment()
        renderer, native_import_path, font_dir = snapshot_renderer()
        assets = (RENDER_SCRIPT, SNAPSHOT_DIR / fixture.file) + tuple(
            SNAPSHOT_DIR / name for name in fixture.assets
        )
        for asset in assets:
            shutil.copy2(asset, Path(scene) / asset.name)
        command = [
            str(renderer),
            str(Path(scene) / RENDER_SCRIPT.name),
            str(Path(scene) / fixture.file),
            str(fixture.width),
            str(fixture.height),
            name,
            "",
            str(MODULE_DIR),
            str(native_import_path),
            str(font_dir),
        ]
        # ...and run from that directory: a working directory inside the module
        # tree puts the runtime back into the module's strict import mode.
        result = subprocess.run(
            command,
            env=environment,
            cwd=scene,
            capture_output=True,
            text=True,
            check=False,
        )
    image = QImage(name)
    if result.returncode != 0:
        artifacts = save_render_failure_artifacts(
            fixture, image, result.stdout + result.stderr
        )
        Path(name).unlink(missing_ok=True)
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(
            f"{fixture.name}: QML renderer exited with status {result.returncode}; artifacts in {artifacts}"
        )
    if image.isNull():
        artifacts = save_render_failure_artifacts(
            fixture, image, result.stdout + result.stderr
        )
        Path(name).unlink(missing_ok=True)
        sys.stderr.write(result.stdout + result.stderr)
        raise SystemExit(
            f"{fixture.name}: the QML fixture did not render; artifacts in {artifacts}"
        )
    errors = [
        line
        for line in (result.stdout + result.stderr).splitlines()
        if "is not a type" in line
        or "unavailable" in line
        or "failed to load" in line
        or "Cannot assign" in line
    ]
    if errors:
        artifacts = save_render_failure_artifacts(
            fixture, image, result.stdout + result.stderr
        )
        Path(name).unlink(missing_ok=True)
        raise SystemExit(
            f"{fixture.name}: the fixture reported errors:\n"
            + "\n".join(errors)
            + f"\nartifacts in {artifacts}"
        )
    Path(name).unlink(missing_ok=True)
    image.convertToFormat(QImage.Format.Format_RGB32)
    return image


def packed(image: QImage) -> array:
    """0xffRRGGBB per pixel, in memory order, via the RGB32 layout."""
    converted = image.convertToFormat(QImage.Format.Format_RGB32)
    values = array("I")
    values.frombytes(bytes(converted.constBits()))
    return values


def save_failure_artifacts(
    prefix: str, actual: QImage, expected: QImage | None = None
) -> Path:
    artifacts = snapshot_artifact_dir(prefix)
    actual.save(str(artifacts / "actual.png"), "PNG")
    if expected is not None and not expected.isNull():
        expected.save(str(artifacts / "expected.png"), "PNG")
    return artifacts


def save_render_failure_artifacts(
    fixture: Fixture, actual: QImage, diagnostics: str
) -> Path:
    artifacts = snapshot_artifact_dir(f"commonui-snapshot-{fixture.name}-")
    if not actual.isNull():
        actual.save(str(artifacts / "actual.png"), "PNG")
    expected_paths = [SNAPSHOT_DIR / f"commonui-{fixture.name}.png"]
    if fixture.reference is not None:
        expected_paths.append(fixture.reference)
    for index, expected in enumerate(expected_paths, start=1):
        if expected.is_file():
            shutil.copy2(expected, artifacts / f"expected-{index}.png")
    fixture_path = SNAPSHOT_DIR / fixture.file
    if fixture_path.is_file():
        shutil.copy2(fixture_path, artifacts / fixture_path.name)
    for asset in fixture.assets:
        asset_path = SNAPSHOT_DIR / asset
        if asset_path.is_file():
            shutil.copy2(asset_path, artifacts / asset_path.name)
    shutil.copy2(RENDER_SCRIPT, artifacts / RENDER_SCRIPT.name)
    if diagnostics:
        (artifacts / "render.log").write_text(diagnostics, encoding="utf-8")
    return artifacts


def compare(actual: array, expected: array, tolerance: int) -> int:
    differing = 0
    for left, right in zip(actual, expected):
        if (
            abs((left >> 16 & 0xFF) - (right >> 16 & 0xFF)) > tolerance
            or abs((left >> 8 & 0xFF) - (right >> 8 & 0xFF)) > tolerance
            or abs((left & 0xFF) - (right & 0xFF)) > tolerance
        ):
            differing += 1
    return differing


def has_color(pixels: array, hex_value: str, minimum: int) -> bool:
    wanted = 0xFF000000 | int(hex_value[-6:], 16)
    count = 0
    for value in pixels:
        if value == wanted:
            count += 1
            if count >= minimum:
                return True
    return False


def check_baseline(fixture: Fixture, image: QImage) -> int:
    baseline = SNAPSHOT_DIR / f"commonui-{fixture.name}.png"
    actual = packed(image)
    expected_image = QImage(str(baseline))
    if expected_image.isNull() or expected_image.size() != image.size():
        artifacts = save_failure_artifacts("commonui-snapshot-", image, expected_image)
        print(
            f"FAIL {baseline.name}: expected {expected_image.width()}x{expected_image.height()}, "
            f"rendered {image.width()}x{image.height()}; artifacts in {artifacts}"
        )
        return 1
    differing = compare(actual, packed(expected_image), CHANNEL_TOLERANCE)
    total = len(actual)
    budget_percent = (
        PIXEL_BUDGET_PERCENT
        if fixture.baseline_budget_percent is None
        else fixture.baseline_budget_percent
    )
    budget = int(total * budget_percent / 100)
    if differing > budget:
        artifacts = save_failure_artifacts("commonui-snapshot-", image, expected_image)
        print(
            f"FAIL {baseline.name}: {differing}/{total} pixels differ "
            f"(budget {budget}); artifacts in {artifacts}"
        )
        return 1
    print(f"ok   {baseline.name}: {differing}/{total} pixels differ (budget {budget})")
    return 0


def check_reference(fixture: Fixture, image: QImage) -> int:
    if fixture.reference is None:
        return 0
    reference = QImage(str(fixture.reference))
    if reference.isNull():
        artifacts = save_failure_artifacts("commonui-snapshot-reference-", image)
        print(
            f"FAIL missing C++ reference {fixture.reference}; artifacts in {artifacts}"
        )
        return 1
    total = min(reference.width() * reference.height(), image.width() * image.height())
    if reference.size() != image.size():
        # The reference is the same scene at the same size; a size mismatch is
        # itself the regression.
        artifacts = save_failure_artifacts(
            "commonui-snapshot-reference-", image, reference
        )
        print(
            f"FAIL {fixture.name}: reference is {reference.width()}x{reference.height()}, "
            f"render is {image.width()}x{image.height()}; artifacts in {artifacts}"
        )
        return 1
    differing = compare(packed(image), packed(reference), REFERENCE_CHANNEL_TOLERANCE)
    percent = 100.0 * differing / total
    budget = fixture.reference_budget_percent
    if percent > budget:
        artifacts = save_failure_artifacts(
            "commonui-snapshot-reference-", image, reference
        )
        print(
            f"FAIL {fixture.name} vs {fixture.reference.name}: {percent:.1f}% of pixels "
            f"differ (budget {budget:.1f}%); artifacts in {artifacts}"
        )
        return 1
    print(
        f"ok   {fixture.name} vs {fixture.reference.name}: {percent:.1f}% of pixels "
        f"differ (budget {budget:.1f}%)"
    )
    return 0


def check_palette() -> int:
    """The QML palette has to be the widget palette.

    Every probe role is read from ThemePalette.qml and required in both the C++ gallery
    and the components fixture's render.
    """
    failures = 0
    roles = theme_colors()
    reference_image = QImage(str(CPP_GALLERY))
    reference = packed(reference_image)
    actual_image = render(FIXTURES[0])
    actual = packed(actual_image)
    failed = False
    for role in PROBE_ROLES:
        value = roles.get(role)
        if value is None:
            print(f"FAIL ThemePalette.qml has no colour role '{role}'")
            failures += 1
            failed = True
            continue
        if not has_color(reference, value, 40):
            print(f"FAIL {role} {value} is not painted in {CPP_GALLERY.name}")
            failures += 1
            failed = True
        if not has_color(actual, value, 8):
            print(f"FAIL {role} {value} is not painted by the QML fixture")
            failures += 1
            failed = True
    if failed:
        artifacts = save_failure_artifacts(
            "commonui-snapshot-palette-", actual_image, reference_image
        )
        print(f"     palette comparison images: {artifacts}")
    return failures


def main() -> int:
    arguments = sys.argv[1:]
    update = bool(arguments and arguments[0] == "--update")
    requested_fixtures = arguments[1:] if update else []
    if not update and arguments:
        raise SystemExit("usage: snapshot_test.py [--update [fixture-name ...]]")
    unknown_fixtures = set(requested_fixtures) - {fixture.name for fixture in FIXTURES}
    if unknown_fixtures:
        raise SystemExit(
            "unknown snapshot fixture(s): " + ", ".join(sorted(unknown_fixtures))
        )
    fixtures = tuple(
        fixture
        for fixture in FIXTURES
        if not requested_fixtures or fixture.name in requested_fixtures
    )

    if update:
        for fixture in fixtures:
            image = render(fixture)
            baseline = SNAPSHOT_DIR / f"commonui-{fixture.name}.png"
            baseline.parent.mkdir(parents=True, exist_ok=True)
            if not image.save(str(baseline), "PNG"):
                raise SystemExit(f"could not write {baseline}")
            print(f"updated {baseline.relative_to(APP_ROOT)}")
        return 0

    failures = 0
    for fixture in FIXTURES:
        image = render(fixture)
        failures += check_baseline(fixture, image)
        failures += check_reference(fixture, image)

    failures += check_palette()
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
