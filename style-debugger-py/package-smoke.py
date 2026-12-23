"""Hermetic import and plugin check for an installed CommonUI wheel."""

from __future__ import annotations

import os
import sys
import tempfile
from pathlib import Path

import commonui


def main() -> int:
    with tempfile.TemporaryDirectory(prefix="commonui-wheel-smoke-") as temp_dir:
        for variable in ("XDG_CONFIG_HOME", "XDG_CACHE_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME"):
            path = Path(temp_dir) / variable.removeprefix("XDG_").lower()
            path.mkdir()
            os.environ[variable] = str(path)
        commonui.prepare_plugin_path()

        import commonui_widgets

        SearchLineEdit = commonui_widgets.SearchLineEdit

        venv_root = Path(sys.prefix).resolve()
        package_root = Path(commonui.__file__).resolve().parent
        extension_path = Path(commonui_widgets.__file__).resolve()
        if not package_root.is_relative_to(venv_root) or not extension_path.is_relative_to(venv_root):
            raise RuntimeError("CommonUI was imported outside the temporary virtual environment")

        app = commonui.create_app([], "commonui-wheel-smoke")
        if app.style().objectName() != "commonui":
            raise RuntimeError("the installed qcommonuistyle plugin was not selected")

        search = SearchLineEdit("Wheel smoke")
        search.setDebounceInterval(25)
        if search.placeholderText() != "Wheel smoke":
            raise RuntimeError("the installed CommonUI widget binding is unusable")

        expected_theme = Path(os.environ["XDG_CONFIG_HOME"]) / "commonui" / "theme.json"
        if commonui.theme_path() != expected_theme:
            raise RuntimeError("CommonUI did not use the isolated XDG config directory")

        app.quit()
        print(f"CommonUI {commonui.__version__}: wheel import, widget binding, and style plugin passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
