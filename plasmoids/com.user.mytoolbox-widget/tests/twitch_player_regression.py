#!/usr/bin/env python3
"""Live Plasma regression test for clicking a MyToolbox Twitch stream row.

Runs the real widget package in ``plasmoidviewer`` on an isolated Xvfb display
with a synthetic ``watchers-<uid>/mytoolbox.json`` export containing two live
streams. A test-only copy swaps the WebEngine leaf for a stub so the test stays
offline and does not require QtWebEngine, while the production row delegate,
click wiring, the shared ``plasmoids/common/twitch/PlayerWindow.qml``, and embed
URL helpers are exercised.
"""

from __future__ import annotations

import json
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

APP_ROOT = Path(__file__).resolve().parents[3]
PACKAGE_DIR = APP_ROOT / "plasmoids" / "com.user.mytoolbox-widget"
COMMON_TWITCH_DIR = APP_ROOT / "plasmoids" / "common" / "twitch"
SCREEN_SIZE = "500x1000x24"
VIEWER_WINDOW = "460x900"
VIEWPORT_WIDTH = 420
VIEWPORT_HEIGHT = 396
RESULT_PLACEHOLDER = "__TWITCH_PLAYER_RESULT_PATH__"
VIEWER_TIMEOUT_SECONDS = 30

STREAMS = [
    {
        "login": "alpha_streamer",
        "name": "Alpha Streamer",
        "title": "First synthetic live stream",
        "category": "Science & Technology",
        "avatar_url": "https://example.com/alpha.png",
    },
    {
        "login": "beta_streamer",
        "name": "Beta Streamer",
        "title": "Second synthetic live stream",
        "category": "Games & Demos",
        "avatar_url": "https://example.com/beta.png",
    },
]
CLICKED_INDEX = 1
CLICKED_STREAM = STREAMS[CLICKED_INDEX]
EXPECTED_EMBED_URL = (
    "https://player.twitch.tv/?channel=beta_streamer"
    "&parent=localhost&autoplay=true"
)

STUB_EMBED_VIEW = """\
import QtQuick
import "TwitchUtils.js" as Utils

Item {
    id: stub

    property string login: ""
    property bool autoplay: true
    property bool muted: false

    readonly property string embedUrl: Utils.twitchEmbedUrl(stub.login,
        stub.muted ? { autoplay: stub.autoplay, muted: true }
                   : { autoplay: stub.autoplay })
    readonly property string embedHtml: Utils.twitchEmbedHtml(stub.embedUrl)

    objectName: "twitchEmbedViewStub"
    function loadEmbed() {}
}
"""

PROBE_BLOCK = """\

    function __twitchRegressionFind(item, wanted, depth) {
        if (!item || (depth || 0) > 40)
            return null
        if (String(item.objectName || "") === wanted)
            return item
        const collections = [item.children, item.data]
        for (let c = 0; c < collections.length; ++c) {
            const values = collections[c]
            if (!values)
                continue
            for (let i = 0; i < values.length; ++i) {
                const found = __twitchRegressionFind(values[i], wanted, (depth || 0) + 1)
                if (found)
                    return found
            }
        }
        return null
    }

    Timer {
        id: __twitchRegressionProbe
        interval: 100
        repeat: true
        running: true
        property int phase: 0
        property int attempts: 0
        property var rowInfo: ({})

        function finish(payload) {
            jsonStore.saveConfig(__TWITCH_PLAYER_RESULT_PATH__,
                { result: JSON.stringify(payload) }, ({}), 1)
            __twitchRegressionProbe.stop()
            Qt.quit()
        }

        function fail(reason) {
            jsonStore.saveConfig(__TWITCH_PLAYER_RESULT_PATH__,
                { error: String(reason) }, ({}), 1)
            __twitchRegressionProbe.stop()
            Qt.quit()
        }

        onTriggered: {
            if (attempts++ > 120) {
                fail("timed out during phase " + phase)
                return
            }
            if (phase === 0) {
                const row = __twitchRegressionFind(root, "twitchStreamRow-1")
                if (!row)
                    return
                rowInfo = {
                    login: String(row.login || ""),
                    title: String(row.title || ""),
                    category: String(row.category || "")
                }
                phase = 1
                attempts = 0
                row.clicked()
                return
            }
            if (phase === 1) {
                if (!twitchPlayerWindow.visible)
                    return
                const loader = __twitchRegressionFind(
                    twitchPlayerWindow.contentItem, "twitchEmbedLoader")
                if (!loader || !loader.item)
                    return
                finish({
                    row: rowInfo,
                    window: {
                        visible: twitchPlayerWindow.visible,
                        width: twitchPlayerWindow.width,
                        height: twitchPlayerWindow.height,
                        minimumWidth: twitchPlayerWindow.minimumWidth,
                        minimumHeight: twitchPlayerWindow.minimumHeight,
                        login: twitchPlayerWindow.login,
                        embedUrl: twitchPlayerWindow.embedUrl
                    },
                    loaderActive: loader.active,
                    embed: {
                        objectName: String(loader.item.objectName || ""),
                        login: String(loader.item.login || ""),
                        embedUrl: String(loader.item.embedUrl || "")
                    }
                })
            }
        }
    }
"""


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
        "twitch_streams": list(STREAMS),
        "rss_news": [],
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


def _prepare_package(root: Path, result_path: Path) -> Path:
    plasmoids_dir = root / "plasmoids"
    package = plasmoids_dir / "com.user.mytoolbox-widget"
    shutil.copytree(PACKAGE_DIR, package)
    common_twitch = plasmoids_dir / "common" / "twitch"
    shutil.copytree(
        COMMON_TWITCH_DIR,
        common_twitch,
        ignore=shutil.ignore_patterns("tests", "__pycache__"),
    )
    main_qml = package / "contents" / "ui" / "main.qml"
    source = main_qml.read_text(encoding="utf-8")
    source, width_count = re.subn(
        r"(fullRepresentation:\s*UI\.Panel\s*\{\s*\n\s*Layout\.minimumWidth:\s*)320\b",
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
        raise RuntimeError("could not raise the minimum test viewport in main.qml")
    end = source.rfind("}")
    if end < 0:
        raise RuntimeError("main.qml has no closing brace for the test probe")
    probe = PROBE_BLOCK.replace(
        RESULT_PLACEHOLDER, json.dumps(str(result_path))
    )
    source = source[:end] + probe + "\n" + source[end:]
    main_qml.write_text(source, encoding="utf-8")
    (common_twitch / "EmbedView.qml").write_text(STUB_EMBED_VIEW, encoding="utf-8")
    return package


def _run_viewer(
    package: Path, root: Path, result_path: Path
) -> tuple[dict | None, str]:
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
                "xvfb-run",
                "-a",
                "-s",
                f"-screen 0 {SCREEN_SIZE}",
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
            start_new_session=True,
        )
        payload = None
        started = time.monotonic()
        try:
            while time.monotonic() - started < VIEWER_TIMEOUT_SECONDS:
                if result_path.is_file():
                    try:
                        record = json.loads(result_path.read_text(encoding="utf-8"))
                    except json.JSONDecodeError:
                        record = None
                    if isinstance(record, dict):
                        if "error" in record:
                            return {"error": str(record["error"])}, ""
                        encoded = record.get("result")
                        if isinstance(encoded, str):
                            payload = json.loads(encoded)
                            break
                if process.poll() is not None:
                    break
                time.sleep(0.1)
        finally:
            if process.poll() is None:
                try:
                    os.killpg(os.getpgid(process.pid), signal.SIGTERM)
                except ProcessLookupError:
                    pass
                try:
                    process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    try:
                        os.killpg(os.getpgid(process.pid), signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    process.wait()
    return payload, log_path.read_text(encoding="utf-8")


def _validate(payload: dict) -> None:
    expected_row = {
        "login": CLICKED_STREAM["login"],
        "title": CLICKED_STREAM["title"],
        "category": CLICKED_STREAM["category"],
    }
    if payload.get("row") != expected_row:
        raise AssertionError(
            f"clicked row data {payload.get('row')!r}, expected {expected_row!r}"
        )

    window = payload.get("window") or {}
    if window.get("visible") is not True:
        raise AssertionError(f"Twitch player window did not become visible: {window!r}")
    if window.get("width", 0) < 400 or window.get("height", 0) < 300:
        raise AssertionError(
            f"Twitch player window {window.get('width')}x{window.get('height')} "
            "is smaller than 400x300"
        )
    if window.get("minimumWidth", 0) < 400 or window.get("minimumHeight", 0) < 300:
        raise AssertionError(
            f"Twitch player minimum size {window.get('minimumWidth')}x"
            f"{window.get('minimumHeight')} is smaller than 400x300"
        )
    if window.get("login") != CLICKED_STREAM["login"]:
        raise AssertionError(
            f"player opened {window.get('login')!r}, expected {CLICKED_STREAM['login']!r}"
        )
    if window.get("embedUrl") != EXPECTED_EMBED_URL:
        raise AssertionError(
            f"player embed URL {window.get('embedUrl')!r}, expected {EXPECTED_EMBED_URL!r}"
        )

    embed = payload.get("embed") or {}
    if payload.get("loaderActive") is not True:
        raise AssertionError("Twitch embed loader was not active after opening")
    if embed.get("objectName") != "twitchEmbedViewStub":
        raise AssertionError(f"unexpected embed view: {embed!r}")
    if embed.get("login") != CLICKED_STREAM["login"]:
        raise AssertionError(
            f"embed view login {embed.get('login')!r}, expected {CLICKED_STREAM['login']!r}"
        )
    if embed.get("embedUrl") != EXPECTED_EMBED_URL:
        raise AssertionError(
            f"embed view URL {embed.get('embedUrl')!r}, expected {EXPECTED_EMBED_URL!r}"
        )


def main() -> int:
    missing = _missing_prerequisite()
    if missing:
        print(f"skip: live MyToolbox Twitch player regression test ({missing})")
        return 0

    with tempfile.TemporaryDirectory(prefix="mytoolbox-twitch-test-") as temporary:
        root = Path(temporary)
        result_path = root / "config" / "twitch-player-result.json"
        package = _prepare_package(root, result_path)
        payload, output = _run_viewer(package, root, result_path)
        if payload is None:
            print("FAIL: plasmoidviewer produced no Twitch player result", file=sys.stderr)
            if output.strip():
                print(output, file=sys.stderr)
            return 1
        if "error" in payload:
            print(f"FAIL: {payload['error']}", file=sys.stderr)
            return 1
        try:
            _validate(payload)
        except AssertionError as error:
            print(f"FAIL: {error}", file=sys.stderr)
            return 1
        print(
            "ok: MyToolbox Twitch row click opened the video-only player for "
            f"{CLICKED_STREAM['login']} at {payload['window']['width']}x"
            f"{payload['window']['height']}"
        )
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
