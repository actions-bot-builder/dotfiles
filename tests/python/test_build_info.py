import importlib.util
import json
from pathlib import Path
import stat

import pytest


APPS_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APPS_ROOT / "scripts" / "write_build_info.py"
SPEC = importlib.util.spec_from_file_location("write_build_info", SCRIPT)
write_build_info = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(write_build_info)


def test_development_install_writes_private_provenance_sidecar(tmp_path, monkeypatch):
    monkeypatch.setenv("COMMONUI_BUILD_INFO_COMMIT", "a" * 40 + "-dirty")
    monkeypatch.setenv("COMMONUI_BUILD_INFO_BRANCH", "feature/example")
    monkeypatch.setenv("COMMONUI_BUILD_INFO_CHANNEL", "development")

    info = write_build_info.build_info_from_environment("mytoolbox")
    destination = write_build_info.write_build_info(tmp_path, info)

    assert json.loads(destination.read_text(encoding="utf-8")) == {
        "app_id": "mytoolbox",
        "branch": "feature/example",
        "channel": "development",
        "commit": "a" * 40 + "-dirty",
        "dirty": True,
    }
    assert stat.S_IMODE(destination.stat().st_mode) == 0o600


def test_release_channel_requires_clean_main_build_and_removes_dev_marker(
    tmp_path, monkeypatch
):
    monkeypatch.setenv("COMMONUI_BUILD_INFO_COMMIT", "b" * 40)
    monkeypatch.setenv("COMMONUI_BUILD_INFO_BRANCH", "main")
    monkeypatch.setenv("COMMONUI_BUILD_INFO_CHANNEL", "release")
    destination = tmp_path / "watchlistd.commonui-build-info.json"
    destination.write_text('{"channel":"development"}\n', encoding="utf-8")

    info = write_build_info.build_info_from_environment("watchlistd")
    write_build_info.write_build_info(tmp_path, info)

    assert info["channel"] == "release"
    assert not destination.exists()

    monkeypatch.setenv("COMMONUI_BUILD_INFO_BRANCH", "feature/example")
    non_main = write_build_info.build_info_from_environment("watchlistd")
    assert non_main["channel"] == "development"


def test_dev_marker_writer_refuses_to_replace_symlink(tmp_path):
    target = tmp_path / "outside.json"
    target.write_text("preserve\n", encoding="utf-8")
    marker = tmp_path / "mytoolbox.commonui-build-info.json"
    marker.symlink_to(target)

    with pytest.raises(ValueError, match="symlinked build-info"):
        write_build_info.write_build_info(
            tmp_path,
            {
                "app_id": "mytoolbox",
                "channel": "development",
                "commit": "c" * 40,
                "branch": "main",
                "dirty": False,
            },
        )
    assert target.read_text(encoding="utf-8") == "preserve\n"
