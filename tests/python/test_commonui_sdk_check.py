import importlib.util
from pathlib import Path
import sys

import pytest


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts" / "check_commonui_sdk.py"
SPEC = importlib.util.spec_from_file_location("check_commonui_sdk", SCRIPT)
sdk_check = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(sdk_check)


class FakeEngine:
    def __init__(self, import_paths: list[str]) -> None:
        self._import_paths = import_paths

    def importPathList(self) -> list[str]:
        return self._import_paths


def _write_modules(root: Path, modules: tuple[str, ...]) -> None:
    for module in modules:
        manifest = root / module / "qmldir"
        manifest.parent.mkdir(parents=True, exist_ok=True)
        manifest.write_text(f"module {module.replace('/', '.')}\n", encoding="utf-8")


def test_sdk_probe_reports_all_earlier_shadowing_modules(tmp_path: Path) -> None:
    installed = tmp_path / "usr" / "lib" / "qt6" / "qml"
    user_local = tmp_path / "home" / "user" / ".local" / "lib" / "qt6" / "qml"
    shadowed_modules = (
        "CommonUi/ThemeBridge",
        "CommonUi/Helpers",
        "Watchers/Native",
    )
    _write_modules(installed, sdk_check.SDK_MODULES)
    _write_modules(user_local, shadowed_modules)

    with pytest.raises(ValueError) as error:
        sdk_check._verify_module_paths(
            FakeEngine([str(user_local), str(installed)]), installed, strict=True
        )

    message = str(error.value)
    assert "earlier QML import paths shadow the installed SDK" in message
    assert str(user_local / "CommonUi" / "ThemeBridge") in message
    assert str(user_local / "CommonUi" / "Helpers") in message
    assert str(user_local / "Watchers" / "Native") in message
    assert "this check changed no files" in message


def test_sdk_probe_accepts_user_modules_after_installed_sdk(tmp_path: Path) -> None:
    installed = tmp_path / "usr" / "lib" / "qt6" / "qml"
    user_local = tmp_path / "home" / "user" / ".local" / "lib" / "qt6" / "qml"
    _write_modules(installed, sdk_check.SDK_MODULES)
    _write_modules(user_local, ("CommonUi/ThemeBridge",))

    sdk_check._verify_module_paths(
        FakeEngine([str(installed), str(user_local)]), installed, strict=True
    )
