"""The shared Qt style, from a PySide6 process.

The style is a C++ plugin, so these tests exercise the path a Python app takes:
resolve `qcommonuistyle.so`, let Qt load it through QStyleFactory, and check
painted pixels. The native build supplies the plugin under test.
"""

from __future__ import annotations

import os
import subprocess
import sys
from pathlib import Path
from unittest import mock

import pytest

BINDINGS_DIR = Path(__file__).resolve().parents[2] / "bindings"


@pytest.fixture(autouse=True)
def isolated_user_paths(tmp_path, monkeypatch):
    home = tmp_path / "home"
    home.mkdir()
    for name, relative in (
        ("XDG_CONFIG_HOME", ".config"),
        ("XDG_DATA_HOME", ".local/share"),
        ("XDG_STATE_HOME", ".local/state"),
        ("XDG_CACHE_HOME", ".cache"),
    ):
        directory = home / relative
        directory.mkdir(parents=True)
        monkeypatch.setenv(name, str(directory))
    monkeypatch.setenv("HOME", str(home))
    return home


def style_dir() -> Path:
    override = os.environ.get(
        "COMMON_QT_STYLE_PLUGIN_DIR"
    )
    if not override:
        pytest.skip("run make test-python-bindings to build the Qt plugin")
    directory = Path(override)
    assert (directory / "qcommonuistyle.so").is_file(), directory
    return directory


# A just-installed plugin must work before the next login applies the
# environment.d drop-in; these run before any QApplication exists, because that
# is the only point where the path still matters.
def _install_fake_plugin(home: Path) -> Path:
    root = home / ".local" / "lib" / "qt6" / "plugins"
    (root / "styles").mkdir(parents=True)
    (root / "styles" / "qcommonuistyle.so").write_bytes(b"")
    return root


def _plugin_module():
    pytest.importorskip("PySide6")
    sys.path.insert(0, str(BINDINGS_DIR))
    import commonui_plugin

    return commonui_plugin


# patch.dict, not monkeypatch: the helper writes QT_PLUGIN_PATH directly, and
# the whole environment has to be back the way it was for the gallery tests.
def test_installed_plugin_root_is_appended(isolated_user_paths) -> None:
    plugin = _plugin_module()
    root = _install_fake_plugin(isolated_user_paths)
    with mock.patch.dict(os.environ):
        os.environ.pop("QT_PLUGIN_PATH", None)
        os.environ.pop(plugin.PLUGIN_ROOT_ENV, None)
        plugin.prepare_plugin_path()
        assert os.environ["QT_PLUGIN_PATH"] == str(root)


def test_explicit_plugin_path_keeps_priority(isolated_user_paths) -> None:
    plugin = _plugin_module()
    root = _install_fake_plugin(isolated_user_paths)
    build_tree = "/tmp/some-build-tree/plugins"
    with mock.patch.dict(os.environ):
        os.environ["QT_PLUGIN_PATH"] = build_tree
        os.environ.pop(plugin.PLUGIN_ROOT_ENV, None)
        plugin.prepare_plugin_path()
        assert os.environ["QT_PLUGIN_PATH"].split(os.pathsep) == [build_tree, str(root)]


def test_missing_plugin_leaves_the_path_alone(isolated_user_paths) -> None:
    plugin = _plugin_module()
    with mock.patch.dict(os.environ):
        os.environ.pop("QT_PLUGIN_PATH", None)
        os.environ.pop(plugin.PLUGIN_ROOT_ENV, None)
        plugin.prepare_plugin_path()
        assert "QT_PLUGIN_PATH" not in os.environ


def test_create_app_keeps_its_own_application_name() -> None:
    """The shared bootstrap must not rename the host app the way install() used to."""
    plugin_dir = style_dir()
    import commonui

    bindings_dir = str(Path(commonui.__file__).resolve().parent)
    script = """
import commonui

app = commonui.create_app([], "folder-comparer")
assert app.applicationName() == "folder-comparer", app.applicationName()
assert app.style().objectName() == "commonui", app.style().objectName()
assert app.property("_commonUiThemedApplicationWindows") is True
from PySide6.QtWidgets import QWidget
window = QWidget()
commonui.enable_window_chrome(window)
assert window.property("_commonUiClientWindowChromeRequested") is True
print("ok")
"""
    result = subprocess.run(
        [sys.executable, "-c", script],
        capture_output=True,
        check=False,
        text=True,
        timeout=60,
        env={
            **os.environ,
            "QT_QPA_PLATFORM": "offscreen",
            "QT_PLUGIN_PATH": str(plugin_dir.parent),
            # The isolation fixture repoints HOME, so the subprocess cannot
            # rely on the user site to find the bindings under test.
            "PYTHONPATH": os.pathsep.join(
                [bindings_dir, os.environ.get("PYTHONPATH", "")]
            ).rstrip(os.pathsep),
        },
    )
    assert result.returncode == 0, result.stdout + result.stderr
    assert result.stdout.strip().endswith("ok")

