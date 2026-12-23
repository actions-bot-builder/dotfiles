"""Shared deterministic Qt environment for the QML snapshot harnesses."""

from __future__ import annotations

import os
import tempfile
from pathlib import Path

MODULE_DIR = Path(__file__).resolve().parents[1]
FONT_DIR = MODULE_DIR.parent / "common-qt" / "tests" / "snapshots" / "fonts"


def snapshot_renderer() -> tuple[Path, Path, Path]:
    """Return the built Qt renderer, its import directory, and bundled fonts."""
    import_path = Path(
        os.environ.get("COMMON_UI_NATIVE_IMPORT_PATH", f"/tmp/commonui-watchers-native-{os.getuid()}")
    )
    renderer = import_path / "commonui_qml_snapshot_renderer"
    if not renderer.is_file():
        raise SystemExit(
            f"missing QML snapshot renderer: {renderer}; build it with make -C {MODULE_DIR} build-native"
        )
    return renderer, import_path, FONT_DIR


def snapshot_environment() -> dict[str, str]:
    """Pin locale and scale; the native renderer registers the bundled font."""
    environment = dict(os.environ)
    environment.pop("FONTCONFIG_FILE", None)
    environment.pop("FONTCONFIG_PATH", None)
    environment.update(
        {
            "QT_QPA_PLATFORM": "offscreen",
            "QT_QUICK_BACKEND": "software",
            "QT_FORCE_STDERR_LOGGING": "1",
            "QT_SCALE_FACTOR": "1",
            "QT_SCREEN_SCALE_FACTORS": "",
            "QT_FONT_DPI": "96",
            "QT_STYLE_OVERRIDE": "",
            "QT_QPA_PLATFORMTHEME": "",
            "LC_ALL": "C.UTF-8",
            "LANGUAGE": "C",
        }
    )
    return environment


def snapshot_artifact_dir(prefix: str) -> Path:
    """Create an artifact directory even if the configured temp root was removed."""
    temporary_root = Path(tempfile.gettempdir())
    temporary_root.mkdir(parents=True, exist_ok=True)
    return Path(tempfile.mkdtemp(prefix=prefix, dir=temporary_root))
