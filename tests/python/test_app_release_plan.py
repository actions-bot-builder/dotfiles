import importlib.util
import json
import os
from pathlib import Path
import zipfile

import pytest


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts" / "app_build.py"
SPEC = importlib.util.spec_from_file_location("app_build", SCRIPT)
app_build = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(app_build)


def manifest(*components):
    return {
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {
            "native": {"cxx": "native", "rust": "native", "goamd64": "v1"}
        },
        "components": list(components),
    }


def component(
    identifier,
    version="v0.0.0",
    *,
    release,
    depends_on=(),
    install=None,
    install_requires=(),
    test_target=None,
):
    return {
        "id": identifier,
        "version": version,
        "release": release,
        "depends_on": list(depends_on),
        **({"path": identifier, "target": "all"} if release or test_target else {}),
        **({"artifact": f"{{app}}/{identifier}"} if release or install == "binary" else {}),
        **({"install": install} if install else {}),
        **({"install_requires": list(install_requires)} if install_requires else {}),
        **({"test_target": test_target} if test_target else {}),
    }


def test_shared_component_version_builds_only_its_transitive_release_dependents():
    base = manifest(
        component("shared", release=False),
        component("app-a", release=True, depends_on=("shared",), test_target="test"),
        component("app-b", release=True, depends_on=("app-a",), test_target="test"),
        component("python-app", release=False, depends_on=("shared",), test_target="test"),
        component("unrelated", release=True),
    )
    head, _ = app_build.cascade_version_bump(base, "shared")

    result = app_build.release_plan(base, head)

    assert result["changed_components"] == ["app-a", "app-b", "shared"]
    assert result["build_components"] == ["app-a", "app-b"]
    assert set(result["test_components"]) == {"app-a", "app-b", "python-app"}
    assert result["tags"] == {
        "app-a": "app-a-v0.0.1",
        "app-b": "app-b-v0.0.1",
    }


def test_plasmoid_bundle_manifest_changes_require_a_release_version_bump():
    app = component("app-a", version="v0.0.1", release=True, install="binary")
    base = manifest(app)
    head = manifest(
        {
            **app,
            "plasmoid_bundle": {
                "roots": ["app-a/plasmoids"],
                "install": "commonui-apps-launcher/plasmoid-sources/app-a",
            },
        }
    )

    with pytest.raises(ValueError, match="plasmoid bundle changed without a version bump"):
        app_build.release_plan(base, head)

    bumped = manifest(
        {
            **head["components"][0],
            "version": "v0.0.2",
        }
    )
    assert app_build.release_plan(base, bumped)["build_components"] == ["app-a"]


def test_source_package_versions_cascade_without_becoming_release_artifacts():
    base = manifest(
        component("common-qt", release=False),
        component("common-qt-qml", release=False, depends_on=("common-qt",)),
        component("style-debugger-py", release=False, depends_on=("common-qt",)),
        {
            **component(
                "commonui-sdk",
                release=False,
                depends_on=("common-qt", "common-qt-qml", "style-debugger-py"),
            ),
            "bump_on_dependency_change": True,
            "version_file": "commonui-sdk/VERSION",
            "version_file_format": "semver-patch",
        },
        component("python-app", release=True, depends_on=("common-qt",)),
    )

    updated, changed = app_build.cascade_version_bump(base, "common-qt")

    assert set(changed) == {"common-qt", "commonui-sdk", "python-app"}
    assert app_build._index(updated)["commonui-sdk"]["version"] == "v0.0.1"
    plan = app_build.release_plan(base, updated)
    assert plan["build_components"] == ["python-app"]
    assert "commonui-sdk" not in plan["build_components"]


def test_dependency_cascade_flag_must_be_boolean():
    state = manifest(
        {
            **component("sdk", release=False),
            "bump_on_dependency_change": "yes",
        }
    )

    with pytest.raises(ValueError, match="bump_on_dependency_change must be a boolean"):
        app_build.validate_manifest(state)


def test_commonui_sdk_package_is_versioned_without_a_binary_release():
    state = app_build.load_manifest()
    sdk = app_build._index(state)["commonui-sdk"]

    assert sdk["release"] is False
    assert sdk["bump_on_dependency_change"] is True
    assert app_build._current_version_file(sdk) == sdk["version"].removeprefix("v")
    assert "tag=${pkgname}-v${pkgver}" in (APP_ROOT / "commonui-sdk/PKGBUILD").read_text()


def test_planner_rejects_a_stale_versioned_source_package():
    base = manifest(
        component("common-qt", release=False),
        {
            **component("commonui-sdk", release=False, depends_on=("common-qt",)),
            "bump_on_dependency_change": True,
        },
    )
    head = json.loads(json.dumps(base))
    head["components"][0]["version"] = "v0.0.1"

    message = "versioned source packages need a version bump: commonui-sdk"
    with pytest.raises(ValueError, match=message):
        app_build.release_plan(base, head)


def test_an_app_version_builds_that_app_and_its_dependents_only():
    base = manifest(
        component("app-a", release=True),
        component("app-b", release=True, depends_on=("app-a",)),
        component("unrelated", release=True),
    )
    head, _ = app_build.cascade_version_bump(base, "app-a", "v0.0.2")


    assert app_build.release_plan(base, head)["build_components"] == ["app-a", "app-b"]


def test_planner_rejects_reusing_a_transitive_dependent_version():
    base = manifest(
        component("shared", release=False),
        component("app-a", release=True, depends_on=("shared",)),
        component("app-b", release=True, depends_on=("shared", "app-a")),
    )
    head, _ = app_build.cascade_version_bump(base, "shared")
    assert app_build.release_plan(base, head)["versions"] == {
        "app-a": "v0.0.1",
        "app-b": "v0.0.1",
    }

    head["components"][2]["version"] = "v0.0.0"
    with pytest.raises(ValueError, match="release dependents need a version bump: app-b"):
        app_build.release_plan(base, head)


def test_default_version_command_updates_common_qt_and_dependent_metadata(tmp_path, monkeypatch):
    common_qt = tmp_path / "libs/common-qt"
    for relative in ("VERSION", "pyproject.toml", "bindings/python_commonui.py", "scripts/check_version.py"):
        target = common_qt / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes((APP_ROOT / "libs/common-qt" / relative).read_bytes())
    version_file = "libs/common-qt/VERSION"
    initial_version = (common_qt / "VERSION").read_text().strip()
    sdk_version_file = tmp_path / "commonui-sdk/VERSION"
    sdk_version_file.parent.mkdir(parents=True)
    sdk_version_file.write_text("0.0.1\n", encoding="utf-8")
    state = manifest(
        {**component("common-qt", "v" + initial_version, release=False), "version_file": version_file},
        {**component("app-a", release=True, depends_on=("common-qt",)), "version_file": "VERSION"},
        component("unrelated", release=True),
        {
            **component("commonui-sdk", "v0.0.1", release=False, depends_on=("common-qt",)),
            "bump_on_dependency_change": True,
            "version_file": "commonui-sdk/VERSION",
            "version_file_format": "semver-patch",
        },
    )
    manifest_file = tmp_path / "release-components.json"
    manifest_file.write_text(json.dumps(state), encoding="utf-8")
    monkeypatch.setattr(app_build, "APPS_ROOT", tmp_path)
    monkeypatch.setattr(app_build, "MANIFEST_PATH", manifest_file)
    monkeypatch.setattr(app_build, "load_manifest", lambda: state)

    assert app_build.main(["set-version", "--app", "common-qt"]) == 0

    updated = json.loads(manifest_file.read_text())
    next_version = f"0.0.{app_build.version_sequence('v' + initial_version) + 1}"
    assert (common_qt / "VERSION").read_text().strip() == next_version
    assert f'version = "{next_version}"' in (common_qt / "pyproject.toml").read_text()
    assert f'__version__ = "{next_version}"' in (common_qt / "bindings/python_commonui.py").read_text()
    assert (tmp_path / "VERSION").read_text().strip() == "0.0.1"
    assert sdk_version_file.read_text().strip() == "0.0.2"
    assert app_build._index(updated)["commonui-sdk"]["version"] == "v0.0.2"
    assert app_build.release_plan(state, updated)["versions"] == {"app-a": "v0.0.1"}
    assert updated["components"][2]["version"] == "v0.0.0"


def test_no_version_change_selects_no_release_builds():
    state = manifest(component("app-a", release=True))

    assert app_build.release_plan(state, state)["build_components"] == []


def test_release_plan_accepts_historical_manifests_without_new_notice_metadata():
    base = manifest(component("watchlistd", release=True, install="binary"))
    base["components"][0]["language"] = "go"
    head = json.loads(json.dumps(base))
    head["components"][0]["go_license_packages"] = ["./cmd/watchlistd"]
    head["components"][0]["go_license_cgo"] = False

    result = app_build.release_plan(base, head)

    assert result["changed_components"] == []
    assert result["build_components"] == []


def test_omnitray_api_release_cascades_through_local_go_consumers():
    base = app_build.load_manifest()
    head, _ = app_build.cascade_version_bump(base, "omnitray-plugin-api")
    plan = app_build.release_plan(base, head)

    assert set(plan["build_components"]) == {"watchlistd", "mymedia", "mytoolbox", "userscripts", "watchers"}
    for library in ("omnitray-plugin-api", "omnitray", "omnitray-rclone-plugin"):
        assert library in plan["test_components"]
    assert plan["build_components"].index("watchlistd") < plan["build_components"].index("mytoolbox")


def test_initial_repository_release_selects_every_artifact_once():
    current = manifest(
        component("shared", release=False),
        component("app-a", release=True, depends_on=("shared",), test_target="test"),
        component("app-b", release=True, depends_on=("app-a",), test_target="test"),
    )

    result = app_build.release_plan(None, current)

    assert result["changed_components"] == ["app-a", "app-b", "shared"]
    assert result["build_components"] == ["app-a", "app-b"]
    assert result["test_components"] == ["app-a", "app-b"]


def test_binary_install_plan_includes_runtime_dependencies_in_order():
    state = manifest(
        component("shared", release=False),
        component("watchlistd", release=True, install="binary"),
        component(
            "mymedia",
            release=True,
            install="binary",
            depends_on=("shared", "watchlistd"),
            install_requires=("watchlistd",),
        ),
        component("unrelated", release=True, install="binary"),
    )

    assert app_build.binary_install_order("mymedia", state) == ["watchlistd", "mymedia"]


def test_run_plan_builds_binary_runtime_dependencies_and_selects_executable():
    state = manifest(
        component("watchlistd", release=True, install="binary"),
        component(
            "mymedia",
            release=True,
            install="binary",
            depends_on=("watchlistd",),
            install_requires=("watchlistd",),
        ),
    )
    state["components"][1]["runtime_assets"] = [
        {
            "source": "assets/demo.wav",
            "install": "mymedia/demo.wav",
            "env": "MYMEDIA_DEMO_WAV",
        }
    ]

    assert app_build.runtime_run_plan("mymedia", state) == (["watchlistd", "mymedia"], "mymedia")


def test_run_plan_requires_an_explicit_choice_for_multi_binary_apps():
    state = manifest(
        {
            **component("soundboard", release=True, install="binary"),
            "artifacts": ["{app}/midi-soundboard", "{app}/midi-soundboard-router"],
        }
    )

    with pytest.raises(ValueError, match="set run_artifact"):
        app_build.runtime_run_plan("soundboard", state)

    state["components"][0]["run_artifact"] = "midi-soundboard"
    assert app_build.runtime_run_plan("soundboard", state) == (["soundboard"], "midi-soundboard")


def test_run_builds_declared_binaries_preserves_environment_and_passes_arguments(monkeypatch):
    state = manifest(
        component("watchlistd", release=True, install="binary"),
        component(
            "mymedia",
            release=True,
            install="binary",
            depends_on=("watchlistd",),
            install_requires=("watchlistd",),
        ),
    )
    state["components"][1]["runtime_assets"] = [
        {
            "source": "assets/demo.wav",
            "install": "mymedia/demo.wav",
            "env": "MYMEDIA_DEMO_WAV",
        }
    ]
    state["components"][0]["language"] = "go"
    state["components"][0]["go_license_packages"] = ["."]
    state["components"][0]["go_license_cgo"] = False
    state["components"][1]["language"] = "cpp"
    built_order = []
    calls = []
    paths = {
        "watchlistd": [Path("/tmp/stage/watchlistd/watchlistd-native-watchlistd")],
        "mymedia": [
            Path("/tmp/stage/mymedia/mymedia-native-mymedia"),
            Path("/tmp/stage/mymedia/mymedia-native-runtime-mymedia-demo.wav"),
        ],
    }
    monkeypatch.setenv("PATH", "/usr/bin:/bin")
    monkeypatch.delenv("MYMEDIA_DEMO_WAV", raising=False)

    def fake_build(identifier, cpu, manifest_value):
        built_order.append((identifier, cpu))
        return paths[identifier]

    def fake_run(arguments, *, cwd, env, check):
        calls.append((arguments, cwd, env, check))
        return app_build.subprocess.CompletedProcess(arguments, 7)

    monkeypatch.setattr(app_build, "build_component", fake_build)
    monkeypatch.setattr(app_build.subprocess, "run", fake_run)

    app_cwd = Path("/tmp/current-work")
    result = app_build.run_component(
        "mymedia", "native", state, ["--config", "demo.json"], app_cwd
    )

    assert result == 7
    assert built_order == [("watchlistd", "native"), ("mymedia", "native")]
    arguments, cwd, env, check = calls[0]
    assert arguments == [str(paths["mymedia"][0]), "--config", "demo.json"]
    assert env["PATH"].startswith("/tmp/stage/watchlistd:/tmp/stage/mymedia:")
    assert env["PATH"].endswith("/usr/bin:/bin")
    assert env["MYMEDIA_DEMO_WAV"] == str(paths["mymedia"][1])
    assert cwd == app_cwd
    assert check is False


def test_run_extracts_declared_runtime_archives_for_the_child(monkeypatch, tmp_path):
    app = component("style-debugger-rust", release=True, install="binary")
    app["language"] = "rust"
    app["rust_license_manifests"] = ["style-debugger-rust/Cargo.toml"]
    state = manifest(app)
    state["components"][0]["runtime_assets"] = [
        {
            "source": "{cargo}/release/runtime.zip",
            "install": "style-debugger-rust",
            "env": "STYLE_DEBUGGER_RUST_RUNTIME_DIR",
            "archive": True,
        }
    ]
    binary = tmp_path / "style-debugger-rust-native-style-debugger-rust"
    archive_path = tmp_path / "style-debugger-rust-native-runtime-runtime.zip"
    with zipfile.ZipFile(archive_path, "w") as archive:
        archive.writestr("src/qml/Main.qml", "Window {}\n")
    captured = {}

    def fake_build(identifier, cpu, manifest_value):
        return [binary, archive_path]

    def fake_run(arguments, *, cwd, env, check):
        runtime_dir = Path(env["STYLE_DEBUGGER_RUST_RUNTIME_DIR"])
        captured["runtime_dir"] = runtime_dir
        captured["qml"] = (runtime_dir / "src/qml/Main.qml").read_text()
        return app_build.subprocess.CompletedProcess(arguments, 0)

    monkeypatch.setattr(app_build, "build_component", fake_build)
    monkeypatch.setattr(app_build.subprocess, "run", fake_run)

    assert app_build.run_component("style-debugger-rust", "native", state, []) == 0
    assert captured["qml"] == "Window {}\n"
    assert not captured["runtime_dir"].exists()


def test_local_build_skips_release_notice_generators(monkeypatch):
    state = manifest(component("watchers", release=True, install="binary"))
    calls = []

    def fake_build(identifier, cpu, manifest_value, *, include_dependency_notices=False):
        calls.append((identifier, cpu, include_dependency_notices))

    monkeypatch.setattr(app_build, "load_manifest", lambda: state)
    monkeypatch.setattr(app_build, "build_component", fake_build)

    assert app_build.main(["build", "--app", "watchers"]) == 0
    assert calls == [("watchers", "native", False)]


def test_release_build_generates_dependency_notices(monkeypatch):
    state = manifest(component("watchers", release=True, install="binary"))
    calls = []

    def fake_build(identifier, cpu, manifest_value, *, include_dependency_notices=False):
        calls.append((identifier, cpu, include_dependency_notices))

    monkeypatch.setattr(app_build, "load_manifest", lambda: state)
    monkeypatch.setattr(app_build, "_load_revision_manifest", lambda _ref: state)
    monkeypatch.setattr(
        app_build,
        "release_plan",
        lambda _base, _head: {"build_components": ["watchers"]},
    )
    monkeypatch.setattr(app_build, "build_component", fake_build)

    assert app_build.main(["build-selected", "--base", "HEAD", "--cpu", "intel13"]) == 0
    assert calls == [("watchers", "intel13", True)]


def test_musicplayer_qml_tests_import_the_built_watchers_native_module(tmp_path, monkeypatch):
    state = manifest(component("musicplayer", release=True, test_target="test"))
    state["components"][0]["language"] = "cpp"
    build_root = tmp_path / "native"
    captured = {}

    monkeypatch.setattr(app_build, "_build_root", lambda _cpu: build_root)
    monkeypatch.setattr(app_build, "_cpu_environment", lambda *_args: {})

    def fake_run(command, *, cwd, env, check):
        captured.update(command=command, cwd=cwd, env=env, check=check)

    monkeypatch.setattr(app_build.subprocess, "run", fake_run)

    app_build.test_component("musicplayer", "native", state)

    assert f"QML_NATIVE_IMPORT_DIR={build_root / 'common-qt-qml'}" in captured["command"]
    assert captured["command"][3] == "test"
    assert captured["check"] is True


def test_runtime_archive_rejects_traversal_before_extracting(tmp_path):
    archive_path = tmp_path / "unsafe.zip"
    with zipfile.ZipFile(archive_path, "w") as archive:
        archive.writestr("../../outside.txt", "unsafe")

    with pytest.raises(ValueError, match="unsafe entry"):
        app_build.extract_runtime_archive(archive_path, tmp_path / "runtime")

    assert not (tmp_path / "runtime").exists()


def test_release_license_inputs_include_component_and_transitive_dependency_terms(tmp_path, monkeypatch):
    state = manifest(
        component("common", release=False),
        component("app-a", release=True, depends_on=("common",)),
    )
    state["components"][0]["license_files"] = ["licenses/common.txt"]
    state["components"][1]["license_files"] = ["licenses/app-a.txt"]
    app_root = tmp_path / "apps"
    (app_root / "licenses").mkdir(parents=True)
    (app_root / "licenses/common.txt").write_text("common terms\n")
    (app_root / "licenses/app-a.txt").write_text("app terms\n")
    monkeypatch.setattr(app_build, "APPS_ROOT", app_root)
    staged_directory = tmp_path / "stage"
    staged_directory.mkdir()

    assert app_build.component_license_inputs("app-a", state) == [
        ("common", "licenses/common.txt"),
        ("app-a", "licenses/app-a.txt"),
    ]
    staged = app_build.stage_component_licenses("app-a", "native", state, staged_directory)

    assert [path.name for path in staged] == [
        "app-a-native-license-common-licenses-common.txt",
        "app-a-native-license-app-a-licenses-app-a.txt",
    ]
    assert [path.read_text() for path in staged] == ["common terms\n", "app terms\n"]


def test_rust_release_notices_are_generated_for_declared_manifest_roots(tmp_path, monkeypatch):
    app_root = tmp_path / "apps"
    manifest_path = app_root / "crate" / "Cargo.toml"
    manifest_path.parent.mkdir(parents=True)
    manifest_path.write_text("[package]\nname = \"crate\"\n")
    monkeypatch.setattr(app_build, "APPS_ROOT", app_root)
    staged_directory = tmp_path / "stage"
    staged_directory.mkdir()
    calls = []

    def fake_run(command, *, cwd, check):
        calls.append((command, cwd, check))
        output = Path(command[command.index("--output") + 1])
        output.write_text("generated notices\n")
        return app_build.subprocess.CompletedProcess(command, 0)

    monkeypatch.setattr(app_build.subprocess, "run", fake_run)
    component_info = {
        "id": "example-app",
        "rust_license_manifests": ["crate/Cargo.toml"],
    }

    staged = app_build.stage_rust_license_notices(
        "example-app", "intel13", component_info, staged_directory
    )

    assert [path.name for path in staged] == [
        "example-app-intel13-license-third-party-rust-crate.html"
    ]
    assert staged[0].read_text() == "generated notices\n"
    command, cwd, check = calls[0]
    assert command[1] == str(app_root / "scripts/license-notices-rust.py")
    assert command[command.index("--manifest-path") + 1] == str(manifest_path)
    assert cwd == app_root
    assert check is True


@pytest.mark.parametrize(
    ("stage_function", "component_info", "expected_name", "script_name"),
    [
        (
            app_build.stage_go_license_notices,
            {"id": "watchlistd", "path": "watchlistd", "go_license_packages": ["./cmd/watchlistd"]},
            "example-app-intel13-license-third-party-go.html",
            "license-notices-go.py",
        ),
        (
            app_build.stage_node_license_notices,
            {"id": "style-debugger-wails", "path": "style-debugger-wails", "node_license_package_dir": "frontend"},
            "example-app-intel13-license-third-party-node.html",
            "license-notices-node.py",
        ),
    ],
)
def test_non_rust_dependency_notices_are_generated_and_staged(
    stage_function, component_info, expected_name, script_name, tmp_path, monkeypatch
):
    app_root = tmp_path / "apps"
    package_dir = app_root / component_info["path"]
    package_dir.mkdir(parents=True)
    monkeypatch.setattr(app_build, "APPS_ROOT", app_root)
    staged_directory = tmp_path / "stage"
    staged_directory.mkdir()
    calls = []

    def fake_run(command, *, cwd, check):
        calls.append((command, cwd, check))
        output = Path(command[command.index("--output") + 1])
        output.write_text("generated notices\n")
        return app_build.subprocess.CompletedProcess(command, 0)

    monkeypatch.setattr(app_build.subprocess, "run", fake_run)
    staged = stage_function("example-app", "intel13", component_info, staged_directory)

    assert [path.name for path in staged] == [expected_name]
    assert staged[0].read_text() == "generated notices\n"
    command, cwd, check = calls[0]
    assert command[1] == str(app_root / "scripts" / script_name)
    assert cwd == app_root
    assert check is True


def test_every_release_component_has_declared_license_texts_and_qt_projects_use_gpl():
    spec = app_build.load_manifest()
    components = {component_info["id"]: component_info for component_info in spec["components"]}
    for component_info in spec["components"]:
        assert component_info.get("license"), component_info["id"]
        files = component_info.get("license_files", [])
        assert files, component_info["id"]
        assert all((app_build.APPS_ROOT / path).is_file() for path in files), component_info["id"]

    qt_components = {
        "common-qt", "dotfiles-qt", "common-qt-qml", "style-debugger-py",
        "audio-editor", "cliphist-gui", "everything-search-gui", "gitgui",
        "kanata-viewer", "kwin-thumbnailaside", "musicplayer", "mymedia",
        "osd-overlay", "pie_menu", "prompter", "soundboard", "style-debugger",
        "dolphin-omnitray-rclone-plugin", "yek-prompt",
        "zettelkasten-app",
    }
    assert all(components[name]["license"] == "GPL-3.0-or-later" for name in qt_components)
    apache_components = {
        "design-tokens", "common-qt-wails", "go-common", "watchers-protocol",
        "watchlist-api", "watchlistd", "watchers", "mytoolbox",
        "style-debugger-wails", "userscripts",
    }
    assert all(components[name]["license"] == "Apache-2.0" for name in apache_components)
    assert components["everything-search"]["license"] == "MIT OR Apache-2.0"
    assert components["style-debugger-rust"]["license"] == "GPL-3.0-only"
    assert components["style-debugger-rust-slint"]["license"] == "GPL-3.0-only"


def test_every_released_rust_binary_declares_its_dependency_notice_root():
    spec = app_build.load_manifest()
    for component_info in spec["components"]:
        if not component_info.get("release") or component_info.get("install") != "binary":
            continue
        has_rust = component_info.get("language") == "rust" or "rust" in component_info.get(
            "compile_languages", []
        )
        if has_rust:
            assert component_info["rust_license_manifests"]
            assert all(
                (app_build.APPS_ROOT / path).is_file()
                for path in component_info["rust_license_manifests"]
            )


def test_every_released_go_binary_declares_its_dependency_notice_graph():
    spec = app_build.load_manifest()
    for component_info in spec["components"]:
        if not component_info.get("release") or component_info.get("install") != "binary":
            continue
        has_go = component_info.get("language") == "go" or "go" in component_info.get(
            "compile_languages", []
        )
        if has_go:
            assert component_info["go_license_packages"]
            assert isinstance(component_info.get("go_license_cgo"), bool)
            assert all(isinstance(pattern, str) and pattern for pattern in component_info["go_license_packages"])


def test_wails_frontend_declares_a_node_production_dependency_notice():
    spec = app_build.load_manifest()
    component_info = next(item for item in spec["components"] if item["id"] == "style-debugger-wails")
    package_dir = app_build.APPS_ROOT / component_info["path"] / component_info["node_license_package_dir"]
    assert (package_dir / "package.json").is_file()


def test_released_apps_declare_non_embedded_runtime_files():
    spec = app_build.load_manifest()
    components = {component_info["id"]: component_info for component_info in spec["components"]}

    expected = {
        "musicplayer": [
            ("scripts/spotify_bridge.py", "musicplayer/spotify_bridge.py", "MUSICPLAYER_SPOTIFY_BRIDGE"),
        ],
        "mymedia": [
            (
                "scripts/mpv/mymedia_next_episode.lua",
                "mymedia/mpv/scripts/mymedia_next_episode.lua",
                "MYMEDIA_NEXT_EPISODE_SCRIPT",
            ),
            (
                "scripts/mpv/mymedia_media_logic.lua",
                "mymedia/mpv/scripts/mymedia_media_logic.lua",
                None,
            ),
        ],
        "pie_menu": [("assets/ringtone.wav", "pie_menu/ringtone.wav", "PIE_MENU_RINGTONE")],
        "prompter": [("aistudio_schema.json", "prompter/aistudio_schema.json", "PROMPTER_SCHEMA")],
        "style-debugger-rust": [
            (
                "{cargo}/release/style-debugger-rust-runtime.zip",
                "style-debugger-rust",
                "STYLE_DEBUGGER_RUST_RUNTIME_DIR",
            ),
        ],
        "watchers": [
            (
                "{cargo}/release/watchers-userscripts.zip",
                "watchers/userscripts",
                "WATCHERS_USERSCRIPTS_DIR",
            ),
            ("water-bottle.svg", "watchers/water-bottle.svg", "WATCHERS_HYDRATION_ICON"),
        ],
    }
    for identifier, expected_assets in expected.items():
        component_info = components[identifier]
        declared_assets = component_info.get("runtime_assets", [])
        for source, install, env_name in expected_assets:
            asset = next((item for item in declared_assets if item["source"] == source), None)
            assert asset is not None, (identifier, source)
            assert asset["install"] == install
            assert asset.get("env") == env_name
            if source.startswith("{"):
                assert asset.get("archive") is True
            else:
                assert (app_build.APPS_ROOT / component_info["path"] / source).is_file()


def test_binary_install_plan_rejects_app_specific_artifacts():
    state = manifest(component("userscripts", release=True))

    with pytest.raises(ValueError, match="no binary installer"):
        app_build.binary_install_order("userscripts", state)


def test_public_binary_install_dependencies_match_runtime_services():
    spec = app_build.load_manifest()

    assert app_build.binary_install_order("mymedia", spec) == ["watchlistd", "mymedia"]
    assert app_build.binary_install_order("everything-search-gui", spec) == ["everything-search-gui"]


def test_existing_repository_history_without_manifest_is_an_initial_release(tmp_path, monkeypatch):
    (tmp_path / "README.md").write_text("existing repository\n", encoding="utf-8")
    commands = [
        ["git", "init", "-q"],
        ["git", "add", "README.md"],
        ["git", "-c", "user.name=test", "-c", "user.email=test@example.com", "commit", "-q", "-m", "seed"],
    ]
    for command in commands:
        app_build.subprocess.run(command, cwd=tmp_path, check=True, capture_output=True, text=True)
    revision = app_build.subprocess.run(
        ["git", "rev-parse", "HEAD"], cwd=tmp_path, check=True, capture_output=True, text=True
    ).stdout.strip()
    monkeypatch.setattr(app_build, "REPO_ROOT", tmp_path)
    monkeypatch.setattr(app_build, "APPS_ROOT", tmp_path)
    monkeypatch.setattr(app_build, "MANIFEST_PATH", tmp_path / "release-components.json")

    assert app_build._load_revision_manifest(revision) is None


def test_standalone_checkout_named_apps_uses_its_own_git_root(tmp_path):
    checkout = tmp_path / "apps"
    scripts = checkout / "scripts"
    scripts.mkdir(parents=True)
    (scripts / "app_build.py").write_bytes(SCRIPT.read_bytes())
    (checkout / "release-components.json").write_text(
        json.dumps(manifest(component("sample", release=True)), indent=2) + "\n",
        encoding="utf-8",
    )

    commands = [
        ["git", "init", "-q"],
        ["git", "add", "scripts/app_build.py", "release-components.json"],
        [
            "git",
            "-c",
            "user.name=test",
            "-c",
            "user.email=test@example.com",
            "commit",
            "-q",
            "-m",
            "seed",
        ],
        ["python3", "scripts/app_build.py", "plan", "--base", "HEAD", "--head", "WORKTREE", "--format", "json"],
    ]
    for command in commands:
        result = app_build.subprocess.run(
            command,
            cwd=checkout,
            capture_output=True,
            text=True,
        )
        assert result.returncode == 0, result.stderr

    assert '"build_components": []' in result.stdout


def test_staged_artifacts_are_unique_across_cpu_targets():
    source = Path("myapp")

    assert app_build.staged_artifact_name("myapp", "intel13", source) == "myapp-intel13-myapp"
    assert app_build.staged_artifact_name("myapp", "amd5700u", source) == "myapp-amd5700u-myapp"


def test_local_build_root_matches_the_ram_build_root(monkeypatch):
    for key in ("APPS_BUILD_ROOT", "RAM_BUILD_ROOT", "RAM_BUILD", "CI"):
        monkeypatch.delenv(key, raising=False)
    user = app_build.pwd.getpwuid(os.getuid()).pw_name
    assert app_build._build_root("native") == Path("/tmp/ram-build") / f"{user}-dotfiles" / "native"

    monkeypatch.setenv("RAM_BUILD", "0")
    assert app_build._build_root("native") == app_build.REPO_ROOT / "dotfiles-apps" / "app-builds" / "native"


def test_cpu_profiles_apply_the_requested_architecture_to_each_compiler(monkeypatch):
    for key in ("CFLAGS", "CXXFLAGS", "RUSTFLAGS", "GOAMD64"):
        monkeypatch.delenv(key, raising=False)
    spec = app_build.load_manifest()
    components = {component["id"]: component for component in spec["components"]}
    expected = {
        "native": ("native", "native", "v1"),
        "intel13": ("raptorlake", "raptorlake", "v3"),
        "intel11": ("tigerlake", "tigerlake", "v3"),
        "amd5700u": ("znver2", "znver2", "v3"),
    }

    for cpu, (cxx, rust, goamd64) in expected.items():
        cpp_env = app_build._cpu_environment(cpu, components["mymedia"], spec)
        rust_env = app_build._cpu_environment(cpu, components["watchers"], spec)
        go_env = app_build._cpu_environment(cpu, components["watchlistd"], spec)
        assert cpp_env["CXXFLAGS"].endswith(f"-march={cxx}")
        assert f"-C target-cpu={rust}" in rust_env["RUSTFLAGS"]
        assert rust_env["CARGO_BUILD_TARGET"] == "x86_64-unknown-linux-gnu"
        assert go_env["GOAMD64"] == goamd64


def test_superbuild_configure_stamp_tracks_all_cpu_compiler_flags():
    makefile = (APP_ROOT / "make/superbuild.mk").read_text(encoding="utf-8")
    key = makefile.split("superbuild_configure_key =", 1)[1].split("\n\n", 1)[0]
    for variable in ("$(CFLAGS)", "$(CXXFLAGS)", "$(RUSTFLAGS)"):
        assert variable in key


def test_release_builds_skip_nested_common_ui_tests_but_test_targets_include_them():
    spec = app_build.load_manifest()
    components = {component["id"]: component for component in spec["components"]}
    build_root = Path("/tmp/app-build-contract")

    for identifier in ("common-qt-qml", "style-debugger-rust"):
        build_args = app_build._make_arguments(components[identifier], "native", build_root)
        test_args = app_build._make_arguments(components[identifier], "native", build_root, testing=True)
        assert "NATIVE_BUILD_TESTING=OFF" in build_args
        assert "NATIVE_BUILD_TESTING=ON" in test_args


def test_version_bump_advances_release_versions_for_all_dependents():
    state = manifest(
        component("shared", release=False),
        component("app-a", release=True, depends_on=("shared",)),
        component("app-b", release=True, depends_on=("app-a",)),
        component("unrelated", release=True),
    )

    updated, changed = app_build.cascade_version_bump(state, "shared", "v0.0.3")
    versions = {component["id"]: component["version"] for component in updated["components"]}

    assert changed == ["app-a", "app-b", "shared"]
    assert versions == {
        "shared": "v0.0.3",
        "app-a": "v0.0.1",
        "app-b": "v0.0.1",
        "unrelated": "v0.0.0",
    }


def test_manifest_rejects_bad_versions_missing_dependencies_and_cycles():
    with pytest.raises(ValueError, match="v0.0.N"):
        app_build.validate_manifest(manifest(component("app-a", "0.0.1", release=True)))

    assert app_build.version_sequence("v0.0.1") == 1
    with pytest.raises(ValueError, match="expected v0.0.N"):
        app_build.version_sequence("v0.0.00000001")

    with pytest.raises(ValueError, match="unknown component"):
        app_build.validate_manifest(manifest(component("app-a", release=True, depends_on=("missing",))))

    with pytest.raises(ValueError, match="dependency cycle"):
        app_build.validate_manifest(
            manifest(
                component("app-a", release=True, depends_on=("app-b",)),
                component("app-b", release=True, depends_on=("app-a",)),
            )
        )


def test_runtime_asset_archive_flag_must_be_boolean():
    app = component("app-a", release=True, install="binary")
    app["runtime_assets"] = [
        {
            "source": "runtime.zip",
            "install": "app-a/runtime",
            "env": "APP_A_RUNTIME_DIR",
            "archive": None,
        }
    ]

    with pytest.raises(ValueError, match="archive must be a boolean"):
        app_build.validate_manifest(manifest(app))


def test_plasmoid_bundle_rejects_unsafe_paths():
    app = component("app-a", release=True, install="binary")
    app["plasmoid_bundle"] = {"roots": ["../escape"], "install": "data/app-a"}
    with pytest.raises(ValueError, match="plasmoid_bundle roots"):
        app_build.validate_manifest(manifest(app))

    app["plasmoid_bundle"] = {"roots": ["app-a/plasmoids"], "install": "/absolute"}
    with pytest.raises(ValueError, match="plasmoid_bundle install"):
        app_build.validate_manifest(manifest(app))


def test_plasmoid_bundle_archives_widgets_and_common_ui(tmp_path, monkeypatch):
    apps = tmp_path / "apps"
    package = apps / "demo" / "plasmoids" / "com.example.widget"
    (package / "contents" / "ui").mkdir(parents=True)
    (package / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.widget"}}), encoding="utf-8"
    )
    (package / "contents" / "ui" / "main.qml").write_text("Item {}\n", encoding="utf-8")
    common_ui = apps / "libs" / "common-qt-qml" / "CommonUi"
    common_ui.mkdir(parents=True)
    (common_ui / "qmldir").write_text("module CommonUi\n", encoding="utf-8")
    (apps / "demo" / "plasmoids" / "common-ui").symlink_to(common_ui)
    monkeypatch.setattr(app_build, "APPS_ROOT", apps)

    app = component("demo", release=True, install="binary")
    app["plasmoid_bundle"] = {
        "roots": ["demo/plasmoids"],
        "install": "data/plasmoid-sources/demo",
    }
    app_build.validate_manifest(manifest(app))
    staged_directory = tmp_path / "staged"
    staged_directory.mkdir()
    staged = app_build.stage_plasmoid_bundle("demo", "native", app, staged_directory)

    assert [path.name for path in staged] == ["demo-native-runtime-plasmoids.zip"]
    entries = dict(app_build.read_runtime_archive(staged[0]))
    names = {path.as_posix() for path in entries}
    assert "demo/plasmoids/com.example.widget/metadata.json" in names
    assert "demo/plasmoids/com.example.widget/contents/ui/main.qml" in names
    assert "libs/common-qt-qml/CommonUi/qmldir" in names
    assert not any("common-ui" in name for name in names)


def test_app_owned_plasmoids_are_bundled_with_their_component_releases():
    spec = app_build.load_manifest()
    components = app_build._index(spec)

    assert components["musicplayer"]["plasmoid_bundle"] == {
        "roots": ["musicplayer/plasmoids"],
        "install": "commonui-apps-launcher/plasmoid-sources/musicplayer",
    }
    assert components["mytoolbox"]["plasmoid_bundle"] == {
        "roots": ["rclone-go/plasmoids"],
        "install": "commonui-apps-launcher/plasmoid-sources/mytoolbox",
    }
    assert "common-qt-qml" in components["mytoolbox"]["depends_on"]
    for root in ("musicplayer/plasmoids", "rclone-go/plasmoids"):
        assert (app_build.APPS_ROOT / root).is_dir()


def test_common_qt_qml_version_bump_cascades_to_mytoolbox_plasmoid_release():
    base = app_build.load_manifest()

    updated, changed = app_build.cascade_version_bump(base, "common-qt-qml")

    assert "mytoolbox" in changed
    components = app_build._index(updated)
    assert app_build.version_sequence(components["mytoolbox"]["version"]) == (
        app_build.version_sequence(app_build._index(base)["mytoolbox"]["version"]) + 1
    )


def test_release_components_must_declare_artifact_paths():
    invalid = manifest(component("app-a", release=True))
    del invalid["components"][0]["artifact"]

    with pytest.raises(ValueError, match="needs an artifact path"):
        app_build.validate_manifest(invalid)


def test_everything_search_core_is_not_published_as_a_standalone_binary():
    spec = app_build.load_manifest()
    components = {component["id"]: component for component in spec["components"]}

    assert components["everything-search"]["release"] is False
    assert components["everything-search-gui"]["depends_on"] == ["common-qt", "everything-search"]


def test_shared_libraries_with_direct_test_suites_are_in_the_release_test_plan():
    spec = app_build.load_manifest()

    for identifier in ("design-tokens", "common-qt", "dotfiles-qt", "common-qt-qml"):
        component_info = next(item for item in spec["components"] if item["id"] == identifier)
        assert component_info["test_target"] == "test"


def test_musicplayer_project_version_matches_the_release_manifest():
    spec = app_build.load_manifest()
    musicplayer = next(component for component in spec["components"] if component["id"] == "musicplayer")
    assert app_build._current_version_file(musicplayer) == app_build.version_file_value(musicplayer)


def test_common_qt_project_version_uses_the_release_format():
    spec = app_build.load_manifest()
    common_qt = next(component for component in spec["components"] if component["id"] == "common-qt")
    assert app_build._current_version_file(common_qt) == app_build.version_file_value(common_qt)


def test_zero_padded_component_releases_map_to_canonical_cmake_versions():
    component_info = {
        "id": "musicplayer",
        "version": "v0.0.42",
        "version_file_format": "semver-patch",
    }

    assert app_build.version_file_value(component_info) == "0.0.42"


def test_build_inventory_paths_exist_and_have_local_entrypoints():
    spec = app_build.load_manifest()
    for component in spec["components"]:
        path = app_build.APPS_ROOT / component["path"]
        assert path.exists(), component["id"]
        if not component.get("target"):
            continue
        entrypoint = path / "build.mjs" if component["language"] == "javascript" else path / "Makefile"
        assert entrypoint.is_file(), f"{component['id']} needs {entrypoint}"


@pytest.mark.parametrize(
    ("cpu", "language", "expected"),
    [
        ("intel13", "cpp", "-march=raptorlake"),
        ("intel11", "rust", "-C target-cpu=tigerlake"),
        ("amd5700u", "rust", "-C target-cpu=znver2"),
    ],
)
def test_cpu_targets_apply_the_selected_compiler_architecture(cpu, language, expected):
    spec = app_build.load_manifest()
    component = {"language": language}

    env = app_build._cpu_environment(cpu, component, spec)

    if language == "cpp":
        assert expected in env["CXXFLAGS"]
        assert expected in env["CFLAGS"]
    else:
        assert expected in env["RUSTFLAGS"]
