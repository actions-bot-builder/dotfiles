"""Contract tests for plasmoid compatibility with older CommonUI SDK builds.

Plasmoids are installed separately from commonui-sdk and may run against an
older package than the checkout they came from. New widget code must therefore
not bind optional WatcherDataSource properties that older SDK QML objects do
not expose.
"""

from __future__ import annotations

import re
from pathlib import Path

APP_ROOT = Path(__file__).resolve().parents[2]
PLASMOIDS_ROOT = APP_ROOT / "plasmoids"
COMMON_UI_ROOT = APP_ROOT / "libs/common-qt-qml/CommonUi"
WATCHER_DATA_SOURCE = COMMON_UI_ROOT / "WatcherDataSource.qml"
DEVICES_UI = PLASMOIDS_ROOT / "com.user.devices-bottlenecks-alerts/contents/ui"
DEVICES_MAIN = DEVICES_UI / "main.qml"
DEVICES_UTILS = DEVICES_UI / "BottleneckUtils.js"


def _plasmoid_qml_files() -> list[Path]:
    files: list[Path] = []
    for path in PLASMOIDS_ROOT.rglob("*.qml"):
        relative = path.relative_to(PLASMOIDS_ROOT)
        # plasmoids/common-ui is a compatibility symlink to CommonUi.qml; its
        # source is checked directly below.
        if relative.parts and relative.parts[0] == "common-ui":
            continue
        if path.is_file():
            files.append(path)
    return sorted(files)


def test_watcher_data_source_keeps_legacy_defaults() -> None:
    source = WATCHER_DATA_SOURCE.read_text(encoding="utf-8")
    assert re.search(r"property\s+bool\s+requireHeartbeat\s*:\s*true\b", source)
    assert re.search(r"property\s+bool\s+allowSharedDirectory\s*:\s*false\b", source)
    assert "requireHeartbeat: root.requireHeartbeat" in source
    assert "allowSharedDirectory: root.allowSharedDirectory" in source


def test_plasmoids_do_not_bind_optional_watcher_properties_directly() -> None:
    assignment = re.compile(r"^\s*(requireHeartbeat|allowSharedDirectory)\s*:", re.MULTILINE)
    offenders = []
    for path in _plasmoid_qml_files():
        match = assignment.search(path.read_text(encoding="utf-8"))
        if match:
            line = path.read_text(encoding="utf-8").count("\n", 0, match.start()) + 1
            offenders.append(f"{path.relative_to(APP_ROOT)}:{line}: {match.group(1)}")
    assert not offenders, (
        "Optional WatcherDataSource properties break older commonui-sdk builds; "
        "guard them through BottleneckUtils.configureDiskChurnSource():\n"
        + "\n".join(offenders)
    )


def test_devices_widget_uses_guarded_optional_property_helper() -> None:
    main = DEVICES_MAIN.read_text(encoding="utf-8")
    utils = DEVICES_UTILS.read_text(encoding="utf-8")

    disk_churn = re.search(
        r"UI\.WatcherDataSource\s*\{\s*id:\s*diskChurn\b(?P<body>.*?)\n\s*\}",
        main,
        re.DOTALL,
    )
    assert disk_churn, "main.qml is missing the diskChurn WatcherDataSource"
    body = disk_churn.group("body")
    assert "ChurnUtils.configureDiskChurnSource(diskChurn)" in body
    assert "requireHeartbeat:" not in body
    assert "allowSharedDirectory:" not in body

    helper = re.search(
        r"function\s+configureDiskChurnSource\s*\(sourceObject\)\s*\{(?P<body>.*?)\n\}",
        utils,
        re.DOTALL,
    )
    assert helper, "BottleneckUtils.js is missing configureDiskChurnSource()"
    helper_body = helper.group("body")
    assert '"requireHeartbeat" in sourceObject' in helper_body
    assert '"allowSharedDirectory" in sourceObject' in helper_body
    assert "sourceObject.requireHeartbeat = false" in helper_body
    assert "sourceObject.allowSharedDirectory = true" in helper_body
