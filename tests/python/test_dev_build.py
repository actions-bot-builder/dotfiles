import importlib.util
import json
import os
import subprocess
import sys
from pathlib import Path

import pytest


APP_ROOT = Path(__file__).resolve().parents[2]
MANIFEST_SCRIPT = APP_ROOT / "scripts" / "dev_manifest.py"
SPEC = importlib.util.spec_from_file_location("dev_manifest", MANIFEST_SCRIPT)
dev_manifest = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(dev_manifest)

APP_BUILD_SCRIPT = APP_ROOT / "scripts" / "app_build.py"
APP_BUILD_SPEC = importlib.util.spec_from_file_location("app_build_dev", APP_BUILD_SCRIPT)
app_build = importlib.util.module_from_spec(APP_BUILD_SPEC)
assert APP_BUILD_SPEC.loader is not None
APP_BUILD_SPEC.loader.exec_module(app_build)

DEV_BUILDS_SCRIPT = APP_ROOT / "scripts" / "dev_builds.py"
DEV_BUILDS_SPEC = importlib.util.spec_from_file_location("dev_builds_dev", DEV_BUILDS_SCRIPT)
dev_builds = importlib.util.module_from_spec(DEV_BUILDS_SPEC)
assert DEV_BUILDS_SPEC.loader is not None
DEV_BUILDS_SPEC.loader.exec_module(dev_builds)


def test_manifest_clean_removes_only_recorded_paths_and_preserves_unrelated_files(tmp_path):
    manifest = tmp_path / "state" / "dotfiles-dev" / "manifest"
    installed_binary = tmp_path / "bin" / "mymedia"
    release_binary = tmp_path / "bin" / "release-app"
    linked_desktop = tmp_path / "share" / "applications" / "mymedia.desktop"
    module_tree = tmp_path / "lib" / "qt6" / "qml" / "CommonUi" / "ThemeBridge"
    for path in (installed_binary, release_binary):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("binary\n", encoding="utf-8")
    linked_desktop.parent.mkdir(parents=True, exist_ok=True)
    linked_desktop.write_text("desktop\n", encoding="utf-8")
    module_tree.mkdir(parents=True, exist_ok=True)
    (module_tree / "qmldir").write_text("module CommonUi.ThemeBridge\n", encoding="utf-8")

    assert dev_manifest.main(
        ["--manifest", str(manifest), "record", str(installed_binary), str(linked_desktop)]
    ) == 0
    assert dev_manifest.main(
        ["--manifest", str(manifest), "record", "--dir", str(module_tree)]
    ) == 0
    assert manifest.is_file()

    assert dev_manifest.main(["--manifest", str(manifest), "clean"]) == 0

    assert not installed_binary.exists()
    assert not linked_desktop.exists()
    assert not module_tree.exists()
    assert release_binary.exists()
    assert not manifest.exists()


def test_manifest_record_is_idempotent_and_remove_forgets_without_deleting(tmp_path):
    manifest = tmp_path / "manifest"
    installed = tmp_path / "bin" / "tool"
    installed.parent.mkdir()
    installed.write_text("tool\n", encoding="utf-8")

    for _ in range(2):
        assert dev_manifest.main(
            ["--manifest", str(manifest), "record", str(installed)]
        ) == 0
    lines = manifest.read_text(encoding="utf-8").splitlines()
    assert lines == [f"file\t{installed}"]

    assert dev_manifest.main(
        ["--manifest", str(manifest), "remove", str(installed)]
    ) == 0
    assert installed.exists()
    assert not manifest.exists()


def test_manifest_preserves_unrecognized_lines_and_ignores_missing_paths(tmp_path):
    manifest = tmp_path / "manifest"
    manifest.write_text("future-entry\tkeep me\nfile\t" + str(tmp_path / "missing") + "\n", encoding="utf-8")

    assert dev_manifest.main(["--manifest", str(manifest), "clean"]) == 0
    assert not manifest.exists()


def test_manifest_rejects_control_characters_in_recorded_paths(tmp_path):
    manifest = tmp_path / "manifest"
    assert dev_manifest.main(
        ["--manifest", str(manifest), "record", "bad\tpath"]
    ) == 1
    assert not manifest.exists()


def test_app_build_forwards_dev_flag_to_make():
    component = {
        "id": "mymedia",
        "language": "cpp",
        "compile_languages": ["cpp"],
    }
    build_root = Path("/tmp/build-root")

    release_args = app_build._make_arguments(component, "native", build_root)
    dev_args = app_build._make_arguments(component, "native", build_root, dev=True)

    assert not any(argument.startswith("DEV=") for argument in release_args)
    assert "DEV=1" in dev_args


def _synthetic_manifest():
    return {
        "schema_version": 1,
        "tag_format": "{component}-{version}-{sequence}",
        "cpu_targets": {
            "native": {"cxx": "native", "rust": "x86-64", "goamd64": "v1"}
        },
        "components": [
            {
                "id": "app-a",
                "version": "v0.0.1",
                "release": True,
                "install": "binary",
                "language": "cpp",
                "path": "app-a",
                "target": "app",
                "artifact": "{superbuild}/app-a/app-a",
                "depends_on": [],
                "license": "GPL-3.0-or-later",
                "license_files": ["LICENSES/GPL-3.0-or-later.txt"],
            },
            {
                "id": "app-b",
                "version": "v0.0.1",
                "release": True,
                "install": "binary",
                "language": "cpp",
                "path": "app-b",
                "target": "app",
                "artifact": "{superbuild}/app-b/app-b",
                "plasmoid_bundle": {"roots": ["plasmoids/app-b"], "install": "app-b"},
                "depends_on": [],
                "license": "GPL-3.0-or-later",
                "license_files": ["LICENSES/GPL-3.0-or-later.txt"],
            },
            {
                "id": "dolphin-omnitray-rclone-plugin",
                "version": "v0.0.1",
                "release": True,
                "install": "plugin",
                "language": "cpp",
                "path": "plugin",
                "target": "build-plugin",
                "artifacts": ["{build}/bin/overlay.so"],
                "plugin_files": [
                    {
                        "artifact": "overlay.so",
                        "install": "lib/qt6/plugins/kf6/overlayicon/overlay.so",
                    }
                ],
                "runtime_assets": [
                    {
                        "source": "emblems/emblem.svg",
                        "install": "icons/hicolor/scalable/emblems/emblem.svg",
                    }
                ],
                "depends_on": [],
                "license": "GPL-3.0-or-later",
                "license_files": ["LICENSES/GPL-3.0-or-later.txt"],
            },
            {
                "id": "build-only",
                "version": "v0.0.1",
                "release": False,
                "language": "go",
                "path": "build-only",
                "target": "build",
                "depends_on": [],
                "license": "Apache-2.0",
                "license_files": ["LICENSES/Apache-2.0.txt"],
            },
        ],
    }


def test_install_list_is_generated_from_the_manifest():
    manifest = _synthetic_manifest()

    rows = dict(dev_builds.install_target_rows(manifest))

    assert {"app-a", "app-b", "dolphin-omnitray-rclone-plugin", "dolphin"} <= set(rows)
    assert {"common-qt-qml", "plasmoids", "all"} <= set(rows)
    assert "build-only" not in rows


def test_install_dev_invokes_component_install_with_dev_flag(monkeypatch, capsys):
    manifest = _synthetic_manifest()
    calls = []
    monkeypatch.setattr(dev_builds.app_build, "load_manifest", lambda: manifest)
    monkeypatch.setattr(
        dev_builds.subprocess,
        "run",
        lambda command, **kwargs: calls.append((command, kwargs)) or subprocess.CompletedProcess(command, 0),
    )
    monkeypatch.setattr(dev_builds, "_restart_active_unit", lambda _unit: None)

    assert dev_builds.main(["install", "app-a"]) == 0
    command, kwargs = calls[0]
    assert command == ["make", "-C", "app-a", "install", "DEV=1"]
    assert kwargs["cwd"] == APP_ROOT
    assert kwargs["check"] is True
    assert "app-b" not in capsys.readouterr().out


def test_install_dev_plugin_uses_user_install(monkeypatch):
    manifest = _synthetic_manifest()
    calls = []
    monkeypatch.setattr(dev_builds.app_build, "load_manifest", lambda: manifest)
    monkeypatch.setattr(
        dev_builds.subprocess,
        "run",
        lambda command, **kwargs: calls.append(command) or subprocess.CompletedProcess(command, 0),
    )

    assert dev_builds.main(["install", "dolphin"]) == 0
    assert calls[0][-2:] == ["install-user", "DEV=1"]


def test_install_dev_all_expands_and_runs_qml_and_plasmoids(monkeypatch):
    manifest = _synthetic_manifest()
    calls = []
    monkeypatch.setattr(dev_builds.app_build, "load_manifest", lambda: manifest)
    monkeypatch.setattr(
        dev_builds.subprocess,
        "run",
        lambda command, **kwargs: calls.append(command) or subprocess.CompletedProcess(command, 0),
    )
    monkeypatch.setattr(dev_builds, "configure_qml_session_environment", lambda: None)
    monkeypatch.setattr(dev_builds, "_restart_active_unit", lambda _unit: None)

    assert dev_builds.main(["install", "all"]) == 0
    commands = [call[1:] for call in calls]
    assert ["-C", "app-a", "install", "DEV=1"] in commands
    assert ["-C", "app-b", "install", "DEV=1"] in commands
    assert ["-C", "plugin", "install-user", "DEV=1"] in commands
    assert ["install-dev-plasmoid-libs"] in commands
    assert ["install-plasmoids"] in commands


def test_install_dev_rejects_unknown_target(monkeypatch, capsys):
    monkeypatch.setattr(dev_builds.app_build, "load_manifest", lambda: _synthetic_manifest())

    assert dev_builds.main(["install", "missing"]) == 2
    assert "unknown install target" in capsys.readouterr().err


def test_dev_run_uses_isolated_dev_build_and_never_installs(monkeypatch, tmp_path):
    manifest = _synthetic_manifest()
    monkeypatch.delenv("APPS_BUILD_ROOT", raising=False)
    monkeypatch.setenv("RAM_BUILD_ROOT", str(tmp_path / "ram"))
    monkeypatch.delenv("APP_ARTIFACTS_ROOT", raising=False)
    monkeypatch.delenv("DEV_ARTIFACTS_ROOT", raising=False)
    monkeypatch.delenv("DEV_BUILD_ROOT", raising=False)
    monkeypatch.setattr(dev_builds.app_build, "load_manifest", lambda: manifest)
    seen = {}

    def fake_run_component(identifier, cpu, manifest_value, app_args, cwd, *, dev=False):
        seen.update(
            identifier=identifier,
            cpu=cpu,
            app_args=app_args,
            cwd=cwd,
            dev=dev,
            build_root=os.environ.get("APPS_BUILD_ROOT"),
            artifacts=os.environ.get("APP_ARTIFACTS_ROOT"),
        )
        return 0

    def forbidden(*_args, **_kwargs):
        raise AssertionError("dev_run must not invoke make or systemctl")

    monkeypatch.setattr(dev_builds.app_build, "run_component", fake_run_component)
    monkeypatch.setattr(dev_builds.subprocess, "run", forbidden)

    assert dev_builds.main(["run", "app-a", "--", "--flag", "value"]) == 0
    assert seen["identifier"] == "app-a"
    assert seen["dev"] is True
    assert seen["app_args"] == ["--flag", "value"]
    assert seen["build_root"] == str(tmp_path / "ram" / "dev")
    assert seen["artifacts"] == str(APP_ROOT / ".build" / "dev-artifacts")
    assert "APPS_BUILD_ROOT" not in os.environ


def test_dev_run_dolphin_stages_plugin_and_launches_host(monkeypatch, tmp_path):
    manifest = _synthetic_manifest()
    repo = tmp_path / "repo"
    (repo / "plugin" / "emblems").mkdir(parents=True)
    emblem = repo / "plugin" / "emblems" / "emblem.svg"
    emblem.write_text("<svg/>\n", encoding="utf-8")
    staged_plugin = tmp_path / "stage" / "overlay.so"
    staged_plugin.parent.mkdir(parents=True)
    staged_plugin.write_text("plugin\n", encoding="utf-8")
    calls = []
    builds = []

    def fake_build(identifier, cpu, manifest_value, *, dev=False):
        builds.append((identifier, cpu, dev))
        return [staged_plugin]

    def fake_run(command, **kwargs):
        calls.append((command, kwargs))
        return subprocess.CompletedProcess(command, 0)

    monkeypatch.setattr(dev_builds, "APP_ROOT", repo)
    monkeypatch.setattr(dev_builds.app_build, "load_manifest", lambda: manifest)
    monkeypatch.setattr(dev_builds.app_build, "build_component", fake_build)
    monkeypatch.setattr(dev_builds.subprocess, "run", fake_run)
    monkeypatch.delenv("DOLPHIN_BIN", raising=False)
    monkeypatch.setenv("QT_PLUGIN_PATH", "/existing/plugins")
    monkeypatch.setenv("XDG_DATA_DIRS", "/existing/share")

    assert dev_builds.main(["run", "dolphin", "--select", "/tmp"]) == 0
    assert builds == [("dolphin-omnitray-rclone-plugin", "native", True)]
    command, kwargs = calls[0]
    assert command == ["dolphin", "--select", "/tmp"]
    plugin_root = repo / ".build" / "dev-run" / "native" / "dolphin"
    assert kwargs["env"]["QT_PLUGIN_PATH"] == f"{plugin_root / 'lib/qt6/plugins'}:/existing/plugins"
    assert kwargs["env"]["XDG_DATA_DIRS"] == f"{plugin_root / 'share'}:/existing/share"
    linked_plugin = plugin_root / "lib/qt6/plugins/kf6/overlayicon/overlay.so"
    assert linked_plugin.is_symlink()
    assert linked_plugin.resolve() == staged_plugin.resolve()
    linked_emblem = plugin_root / "share/icons/hicolor/scalable/emblems/emblem.svg"
    assert linked_emblem.is_symlink()
    assert linked_emblem.resolve() == emblem.resolve()


def test_restore_qml_environment_restores_prior_value(monkeypatch, tmp_path):
    monkeypatch.setenv("XDG_STATE_HOME", str(tmp_path / "state"))
    backup = dev_builds.qml_env_backup_path()
    backup.parent.mkdir(parents=True)
    backup.write_text("/prior/qml\n", encoding="utf-8")
    calls = []
    monkeypatch.setattr(dev_builds, "_systemd_user_available", lambda: True)
    monkeypatch.setattr(
        dev_builds.subprocess,
        "run",
        lambda command, **kwargs: calls.append(command) or subprocess.CompletedProcess(command, 0),
    )

    assert dev_builds.main(["restore-qml-env"]) == 0
    assert calls == [["systemctl", "--user", "set-environment", "QML_IMPORT_PATH=/prior/qml"]]
    assert not backup.exists()


def test_restore_qml_environment_unsets_when_prior_was_empty(monkeypatch, tmp_path):
    monkeypatch.setenv("XDG_STATE_HOME", str(tmp_path / "state"))
    backup = dev_builds.qml_env_backup_path()
    backup.parent.mkdir(parents=True)
    backup.write_text("\n", encoding="utf-8")
    calls = []
    monkeypatch.setattr(dev_builds, "_systemd_user_available", lambda: True)
    monkeypatch.setattr(
        dev_builds.subprocess,
        "run",
        lambda command, **kwargs: calls.append(command) or subprocess.CompletedProcess(command, 0),
    )

    assert dev_builds.main(["restore-qml-env"]) == 0
    assert calls == [["systemctl", "--user", "unset-environment", "QML_IMPORT_PATH"]]
    assert not backup.exists()


def test_root_dev_commands_list_generated_targets():
    for script in ("install-dev", "dev_run"):
        result = subprocess.run(
            [str(APP_ROOT / script), "--list"],
            capture_output=True,
            text=True,
            check=True,
        )
        assert "mymedia" in result.stdout
    run_list = subprocess.run(
        [str(APP_ROOT / "dev_run"), "--list"],
        capture_output=True,
        text=True,
        check=True,
    )
    assert "dolphin" in run_list.stdout
