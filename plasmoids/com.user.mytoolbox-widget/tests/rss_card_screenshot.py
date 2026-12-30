#!/usr/bin/env python3
"""Live Plasma screenshot regression test for the MyToolbox RSS card.

Runs the real widget package in ``plasmoidviewer`` on an isolated Xvfb display
with a synthetic ``watchers-<uid>/mytoolbox.json`` export, then compares the
captured RSS card layout with ``tests/snapshots/rss-card.png``.

Plasma Viewer opens desktop applets at their minimum representation size, so
the test copies the package to a temporary directory and raises only
``fullRepresentation``'s minimum size to the widget's preferred width and enough
height to keep the RSS card above the scroll fold. The checkout's production
QML and CommonUi module are loaded; no user status files or display session are
used.

    python3 plasmoids/com.user.mytoolbox-widget/tests/rss_card_screenshot.py
    python3 plasmoids/com.user.mytoolbox-widget/tests/rss_card_screenshot.py --update
"""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from pathlib import Path

APP_ROOT = Path(__file__).resolve().parents[3]
PACKAGE_DIR = APP_ROOT / "plasmoids" / "com.user.mytoolbox-widget"
COMMON_TWITCH_DIR = APP_ROOT / "plasmoids" / "common" / "twitch"
SNAPSHOT_PATH = Path(__file__).resolve().parent / "snapshots" / "rss-card.png"

SCREEN_SIZE = "500x1000x24"
VIEWER_WINDOW = "460x900"
VIEWPORT_WIDTH = 420
VIEWPORT_HEIGHT = 396
# Interior of the opaque panel, inset vertically past the rounded corners. The
# panel starts at the viewer window's origin (0, 0) and is 420x396.
CROP = (0, 8, VIEWPORT_WIDTH, VIEWPORT_HEIGHT - 16)
CHANNEL_TOLERANCE = 24
PIXEL_BUDGET_PERCENT = 3.0

RSS_FIXTURE = (
    {
        "title": "Newest story about QML layout verification",
        "url": "https://example.com/newest",
        "source": "Example Feed",
        "published": "2026-12-29T11:00:00Z",
    },
    {
        "title": "Second newest RSS headline",
        "url": "https://example.com/second",
        "source": "Example Feed",
        "published": "2026-12-29T10:00:00Z",
    },
    {
        # The widget drops blank titles before rendering.
        "title": "   ",
        "url": "https://example.com/blank",
        "source": "Other Feed",
        "published": "2026-12-29T09:30:00Z",
    },
    {
        "title": (
            "Older third story with a deliberately very long headline that "
            "should be elided cleanly inside the RSS card"
        ),
        "url": "https://example.com/third",
        "source": "Other Feed",
        "published": "2026-12-29T09:00:00Z",
    },
    {
        "title": "Oldest synthetic build pipeline note",
        "url": "https://example.com/oldest",
        "source": "Other Feed",
        "published": "2026-12-29T08:00:00Z",
    },
    {
        "title": "Synthetic packet trace calibration report",
        "url": "https://example.com/synthetic-six",
        "source": "Other Feed",
        "published": "2026-12-29T07:00:00Z",
    },
    {
        "title": "Fictional database migration benchmark",
        "url": "https://example.com/synthetic-seven",
        "source": "Other Feed",
        "published": "2026-12-29T06:00:00Z",
    },
    {
        "title": "Synthetic rendering test with warning accent",
        "url": "https://example.com/synthetic-eight",
        "source": "Other Feed",
        "published": "2026-12-29T05:00:00Z",
        "highlighted": True,
    },
    {
        "title": "Fictional background worker scheduling update",
        "url": "https://example.com/synthetic-nine",
        "source": "Other Feed",
        "published": "2026-12-29T04:00:00Z",
    },
)


def _qml_import_paths() -> list[str]:
    paths: list[str] = [str(APP_ROOT / "libs" / "common-qt-qml")]
    candidates = [
        os.environ.get("COMMON_UI_NATIVE_IMPORT_PATH"),
        f"/tmp/commonui-watchers-native-{os.getuid()}",
    ]
    for command in ("qtpaths6", "qtpaths"):
        executable = shutil.which(command)
        if not executable:
            continue
        try:
            result = subprocess.run(
                [executable, "--query", "QT_INSTALL_QML"],
                check=True,
                capture_output=True,
                text=True,
            )
            path = result.stdout.strip()
            if path:
                candidates.append(path)
        except (OSError, subprocess.SubprocessError):
            pass
    candidates.extend(
        (
            "/usr/lib/qt6/qml",
            "/usr/lib64/qt6/qml",
            "/usr/lib/x86_64-linux-gnu/qt6/qml",
        )
    )
    for candidate in candidates:
        if not candidate:
            continue
        resolved = str(Path(candidate))
        if Path(resolved).is_dir() and resolved not in paths:
            paths.append(resolved)
    return paths


def _missing_prerequisite() -> str | None:
    if shutil.which("plasmoidviewer") is None:
        return "plasmoidviewer is not installed"
    if shutil.which("xvfb-run") is None:
        return "xvfb-run is not installed"
    if importlib.util.find_spec("PySide6") is None:
        return "PySide6 is not installed"
    paths = _qml_import_paths()
    required_modules = (
        Path("CommonUi/ThemeBridge/qmldir"),
        Path("CommonUi/Helpers/qmldir"),
        Path("Watchers/Native/qmldir"),
    )
    missing = [
        str(module)
        for module in required_modules
        if not any((Path(path) / module).is_file() for path in paths)
    ]
    if missing:
        return "missing QML runtime module(s): " + ", ".join(missing)
    return None


def _write_fixture(runtime_dir: Path) -> None:
    now_ms = int(time.time() * 1000)
    data = {
        "blocked": [],
        "dotfiles_error": "",
        "dotfiles_last_sync": "",
        "dotfiles_paused": False,
        "dotfiles_status": "",
        "failed_services": [],
        "links": [],
        "remote_errors": [],
        "remotes": [],
        "twitch_streams": [],
        "rss_news": list(RSS_FIXTURE),
    }
    envelope = {
        "schema_version": 1,
        "generation": 1,
        "updated_at_ms": now_ms,
        "last_success_at_ms": now_ms,
        "status": "ok",
        "error": None,
        "data": data,
    }
    for name in ("mytoolbox.json", "status.json"):
        path = runtime_dir / name
        path.write_text(json.dumps(envelope), encoding="utf-8")
        os.chmod(path, 0o600)


def _prepare_package(root: Path) -> Path:
    plasmoids_dir = root / "plasmoids"
    package = plasmoids_dir / "com.user.mytoolbox-widget"
    shutil.copytree(PACKAGE_DIR, package)
    shutil.copytree(
        COMMON_TWITCH_DIR,
        plasmoids_dir / "common" / "twitch",
        ignore=shutil.ignore_patterns("tests", "__pycache__"),
    )
    main_qml = package / "contents" / "ui" / "main.qml"
    source = main_qml.read_text(encoding="utf-8")
    source, width_count = re.subn(
        r"(fullRepresentation:\s*UI\.Panel\s*\{\s*\n\s*Layout\.minimumWidth:\s*)"
        r"320\b",
        rf"\g<1>{VIEWPORT_WIDTH}",
        source,
        count=1,
    )
    source, height_count = re.subn(
        r"(fullRepresentation:\s*UI\.Panel\s*\{\s*\n\s*Layout\.minimumWidth:\s*"
        r"\d+\s*\n\s*Layout\.minimumHeight:\s*)240\b",
        rf"\g<1>{VIEWPORT_HEIGHT}",
        source,
        count=1,
    )
    if width_count != 1 or height_count != 1:
        raise RuntimeError(
            "could not raise the minimum test viewport in "
            f"{PACKAGE_DIR / 'contents/ui/main.qml'}"
        )
    main_qml.write_text(source, encoding="utf-8")
    return package


def _capture_panel(target: Path) -> None:
    """Capture the live panel crop. Run inside xvfb-run (the --capture mode)."""
    from PySide6.QtGui import QGuiApplication

    application = QGuiApplication([])
    screen = application.primaryScreen()
    if screen is None:
        raise RuntimeError("Xvfb display has no primary screen")

    with tempfile.TemporaryDirectory(prefix="mytoolbox-rss-shot-") as temporary:
        root = Path(temporary)
        home = root / "home"
        config = root / "config"
        cache = root / "cache"
        data = root / "data"
        temporary_root = root / "tmp"
        for directory in (home, config, cache, data, temporary_root):
            directory.mkdir(parents=True)
        runtime_dir = temporary_root / f"watchers-{os.getuid()}"
        runtime_dir.mkdir(mode=0o700)
        _write_fixture(runtime_dir)
        package = _prepare_package(root)

        environment = dict(os.environ)
        for key in (
            "WAYLAND_DISPLAY",
            "XDG_SESSION_TYPE",
            "QML2_IMPORT_PATH",
            "QML_IMPORT_PATH",
        ):
            environment.pop(key, None)
        import_paths = _qml_import_paths()
        environment.update(
            {
                "HOME": str(home),
                "XDG_CONFIG_HOME": str(config),
                "XDG_CACHE_HOME": str(cache),
                "XDG_DATA_HOME": str(data),
                "TMPDIR": str(temporary_root),
                "QT_QPA_PLATFORM": "xcb",
                "QML2_IMPORT_PATH": os.pathsep.join(import_paths),
                "QML_IMPORT_PATH": os.pathsep.join(import_paths),
                "QT_SCALE_FACTOR": "1",
                "QT_SCREEN_SCALE_FACTORS": "",
                "QT_FONT_DPI": "96",
                "QT_STYLE_OVERRIDE": "",
                "QT_QPA_PLATFORMTHEME": "",
                "LC_ALL": "C.UTF-8",
                "LANGUAGE": "C",
            }
        )

        log_path = root / "viewer.log"
        with log_path.open("w", encoding="utf-8") as log:
            process = subprocess.Popen(
                [
                    "plasmoidviewer",
                    "-a",
                    str(package),
                    "-f",
                    "planar",
                    "-l",
                    "floating",
                    "-s",
                    VIEWER_WINDOW,
                    "--qwindowgeometry",
                    f"{VIEWER_WINDOW}+0+0",
                ],
                env=environment,
                stdout=log,
                stderr=subprocess.STDOUT,
                text=True,
            )
            try:
                started = time.monotonic()
                deadline = started + 20
                previous: bytes | None = None
                stable_samples = 0
                captured = False
                while time.monotonic() < deadline:
                    returncode = process.poll()
                    if returncode is not None:
                        raise RuntimeError(
                            f"plasmoidviewer exited early with status {returncode}"
                        )
                    time.sleep(0.4)
                    pixmap = screen.grabWindow(0)
                    if pixmap.isNull():
                        continue
                    image = pixmap.toImage()
                    if image.isNull():
                        continue
                    pixels = bytes(image.constBits())
                    if pixels == previous:
                        stable_samples += 1
                    else:
                        previous = pixels
                        stable_samples = 0
                    if stable_samples >= 2 and time.monotonic() - started >= 3.0:
                        crop = image.copy(*CROP)
                        target.parent.mkdir(parents=True, exist_ok=True)
                        if crop.isNull() or not crop.save(str(target), "PNG"):
                            raise RuntimeError(f"could not save screenshot to {target}")
                        captured = True
                        break
                if not captured:
                    raise RuntimeError("timed out waiting for a stable widget screenshot")
            except Exception as error:
                log.flush()
                diagnostics = log_path.read_text(encoding="utf-8").strip()
                if diagnostics:
                    raise RuntimeError(f"{error}\nviewer log:\n{diagnostics}") from error
                raise
            finally:
                process.terminate()
                try:
                    process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()


def _capture_via_xvfb(target: Path) -> None:
    environment = dict(os.environ)
    for key in ("WAYLAND_DISPLAY", "XDG_SESSION_TYPE"):
        environment.pop(key, None)
    environment.update(
        {
            "QT_QPA_PLATFORM": "xcb",
            "QT_SCALE_FACTOR": "1",
            "QT_FONT_DPI": "96",
            "LC_ALL": "C.UTF-8",
            "LANGUAGE": "C",
        }
    )
    result = subprocess.run(
        [
            "xvfb-run",
            "-a",
            "-s",
            f"-screen 0 {SCREEN_SIZE}",
            sys.executable,
            str(Path(__file__).resolve()),
            "--capture",
            str(target),
        ],
        env=environment,
        capture_output=True,
        text=True,
        timeout=40,
    )
    if result.returncode != 0:
        detail = (result.stdout + result.stderr).strip()
        raise RuntimeError(f"live Plasma screenshot failed:\n{detail}")


def _differing_pixels(actual, expected) -> int:
    from PySide6.QtGui import QImage

    actual = actual.convertToFormat(QImage.Format.Format_RGB32)
    expected = expected.convertToFormat(QImage.Format.Format_RGB32)
    differing = 0
    for y in range(actual.height()):
        actual_row = memoryview(actual.scanLine(y)).cast("I")
        expected_row = memoryview(expected.scanLine(y)).cast("I")
        if bytes(actual_row) == bytes(expected_row):
            continue
        for x in range(actual.width()):
            lhs = actual_row[x]
            rhs = expected_row[x]
            channel_delta = max(
                abs(((lhs >> 16) & 0xFF) - ((rhs >> 16) & 0xFF)),
                abs(((lhs >> 8) & 0xFF) - ((rhs >> 8) & 0xFF)),
                abs((lhs & 0xFF) - (rhs & 0xFF)),
            )
            if channel_delta > CHANNEL_TOLERANCE:
                differing += 1
    return differing


def _compare(actual_path: Path, baseline_path: Path) -> int:
    from PySide6.QtGui import QImage

    actual = QImage(str(actual_path))
    expected = QImage(str(baseline_path))
    if actual.isNull():
        raise RuntimeError(f"captured screenshot is unreadable: {actual_path}")
    if expected.isNull():
        raise RuntimeError(
            f"missing baseline {baseline_path}; regenerate it with "
            f"{Path(__file__).name} --update"
        )
    if actual.size() != expected.size():
        artifacts = _save_artifacts(actual, expected)
        raise AssertionError(
            f"RSS card screenshot is {actual.width()}x{actual.height()}, expected "
            f"{expected.width()}x{expected.height()}; artifacts in {artifacts}"
        )
    actual = actual.convertToFormat(QImage.Format.Format_RGB32)
    expected = expected.convertToFormat(QImage.Format.Format_RGB32)
    total = actual.width() * actual.height()
    differing = _differing_pixels(actual, expected)
    budget = int(total * PIXEL_BUDGET_PERCENT / 100)
    if differing > budget:
        artifacts = _save_artifacts(actual, expected)
        raise AssertionError(
            f"{differing}/{total} RSS card screenshot pixels differ "
            f"(budget {budget}); artifacts in {artifacts}"
        )
    print(
        f"ok: MyToolbox RSS card screenshot: {differing}/{total} pixels differ "
        f"(budget {budget})"
    )
    return differing


def _save_artifacts(actual, expected) -> Path:
    from PySide6.QtGui import QImage

    artifacts = Path(tempfile.mkdtemp(prefix="plasmoids-rss-snapshot-"))
    actual.save(str(artifacts / "actual.png"), "PNG")
    expected.save(str(artifacts / "expected.png"), "PNG")
    if actual.size() == expected.size():
        diff = QImage(actual.size(), QImage.Format.Format_RGB32)
        for y in range(actual.height()):
            actual_row = memoryview(actual.scanLine(y)).cast("I")
            expected_row = memoryview(expected.scanLine(y)).cast("I")
            for x in range(actual.width()):
                lhs = actual_row[x]
                rhs = expected_row[x]
                channel_delta = max(
                    abs(((lhs >> 16) & 0xFF) - ((rhs >> 16) & 0xFF)),
                    abs(((lhs >> 8) & 0xFF) - ((rhs >> 8) & 0xFF)),
                    abs((lhs & 0xFF) - (rhs & 0xFF)),
                )
                diff.setPixel(
                    x,
                    y,
                    0xFFFF00FF if channel_delta > CHANNEL_TOLERANCE else 0xFF000000,
                )
        diff.save(str(artifacts / "diff.png"), "PNG")
    return artifacts


def main(arguments: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--capture",
        type=Path,
        help="internal mode: capture the panel crop on an existing X display",
    )
    parser.add_argument(
        "--update",
        action="store_true",
        help="replace the checked-in screenshot baseline",
    )
    options = parser.parse_args(arguments)

    if options.capture is not None:
        _capture_panel(options.capture)
        return 0

    missing = _missing_prerequisite()
    if missing:
        print(f"skip: live MyToolbox RSS screenshot test ({missing})")
        return 0

    with tempfile.TemporaryDirectory(prefix="mytoolbox-rss-compare-") as temporary:
        actual_path = Path(temporary) / "actual.png"
        _capture_via_xvfb(actual_path)
        if options.update:
            SNAPSHOT_PATH.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(actual_path, SNAPSHOT_PATH)
            print(f"updated {SNAPSHOT_PATH.relative_to(APP_ROOT)}")
            return 0
        try:
            _compare(actual_path, SNAPSHOT_PATH)
        except AssertionError as error:
            print(f"FAIL: {error}", file=sys.stderr)
            return 1
        except RuntimeError as error:
            print(f"FAIL: {error}", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
