import copy
import importlib.util
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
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
    local_test_target=None,
):
    return {
        "id": identifier,
        "version": version,
        "release": release,
        "language": "cpp",
        "depends_on": list(depends_on),
        **(
            {"path": identifier, "target": "all"}
            if release or test_target or local_test_target
            else {}
        ),
        **({"artifact": f"{{app}}/{identifier}"} if release or install == "binary" else {}),
        **({"install": install} if install else {}),
        **({"install_requires": list(install_requires)} if install_requires else {}),
        **({"test_target": test_target} if test_target else {}),
        **({"local_test_target": local_test_target} if local_test_target else {}),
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


@pytest.mark.parametrize(
    ("field", "value"),
    [
        ("artifact", "{app}/renamed-app"),
        ("runtime_assets", [{"source": "helper.js", "install": "app-a/helper.js"}]),
        ("install_requires", ["dependency"]),
        ("env_requirements", [{"name": "NEW_SETTING", "required": False}]),
    ],
)
def test_release_metadata_changes_require_a_version_bump(field, value):
    dependency = {**component("dependency", release=True), "install": "binary"}
    app = {**component("app-a", release=True), "install": "binary"}
    base = manifest(dependency, app)
    changed_app = {**app, field: value}
    head = manifest(dependency, changed_app)

    with pytest.raises(ValueError, match=rf"release metadata changed without a version bump: .*{field}"):
        app_build.release_plan(base, head)

    bumped_app = {**changed_app, "version": "v0.0.1"}
    assert app_build.release_plan(base, manifest(dependency, bumped_app))[
        "build_components"
    ] == ["app-a"]


@pytest.mark.parametrize(
    ("field", "value"),
    [
        ("source", "scripts/./helper.js"),
        ("source", r"scripts\\helper.js"),
        ("install", "app-a/./helper.js"),
        ("install", r"app-a\\helper.js"),
    ],
)
def test_runtime_asset_paths_reject_dot_and_backslash_segments(field, value):
    app = {
        **component("app-a", release=True),
        "install": "binary",
        "runtime_assets": [{"source": "helper.js", "install": "app-a/helper.js"}],
    }
    app["runtime_assets"][0][field] = value

    with pytest.raises(ValueError, match=rf"runtime asset {field} must be a safe relative path"):
        app_build.validate_manifest(manifest(app))


def test_runtime_asset_and_plasmoid_install_paths_cannot_overlap():
    runtime = {
        **component("app-a", release=True),
        "install": "binary",
        "runtime_assets": [
            {"source": "helper.js", "install": "commonui-apps-launcher/shared"}
        ],
    }
    bundle = {
        **component("app-b", release=True),
        "install": "binary",
        "plasmoid_bundle": {
            "roots": ["plasmoids/example-widget"],
            "install": "commonui-apps-launcher/shared/widgets",
        },
    }

    with pytest.raises(ValueError, match="collides with app-a install path"):
        app_build.validate_manifest(manifest(runtime, bundle))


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
    pkgbuild = (APP_ROOT / "commonui-sdk/PKGBUILD").read_text()
    assert f"pkgver={sdk['version'].removeprefix('v')}" in pkgbuild
    assert 'pkgver="$(<VERSION)"' not in pkgbuild
    assert 'local sdk_tag="${pkgname}-v${pkgver}"' in pkgbuild
    assert 'git -C "${source_root}" ls-remote --exit-code origin "refs/tags/${sdk_tag}"' in pkgbuild
    assert (
        '[[ "${source_version}" == "${pkgver}" && '
        '"${source_pkgver}" == "${pkgver}" ]]'
    ) in pkgbuild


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
    sdk_pkgbuild = tmp_path / "commonui-sdk/PKGBUILD"
    sdk_pkgbuild.write_text("pkgver=0.0.1\npkgrel=1\n", encoding="utf-8")
    installer_pkgbuild = tmp_path / "installer/PKGBUILD"
    installer_pkgbuild.parent.mkdir(parents=True)
    installer_pkgbuild.write_text(
        "optdepends=(\n"
        "  'commonui-sdk>=0.0.1: shared QML runtime for SDK-backed Plasma widgets'\n"
        ")\n",
        encoding="utf-8",
    )
    state = manifest(
        {**component("common-qt", "v" + initial_version, release=False), "version_file": version_file},
        {**component("app-a", release=True, depends_on=("common-qt",)), "version_file": "VERSION"},
        component("unrelated", release=True),
        {
            **component("commonui-sdk", "v0.0.1", release=False, depends_on=("common-qt",)),
            "bump_on_dependency_change": True,
            "version_file": "commonui-sdk/VERSION",
            "version_file_format": "semver-patch",
            "pkgver_file": "commonui-sdk/PKGBUILD",
        },
    )
    manifest_file = tmp_path / "release-components.json"
    manifest_file.write_text(json.dumps(state), encoding="utf-8")
    monkeypatch.setattr(app_build, "APPS_ROOT", tmp_path)
    monkeypatch.setattr(app_build, "MANIFEST_PATH", manifest_file)
    monkeypatch.setattr(app_build, "load_manifest", lambda: state)

    assert app_build.main(["set-version", "--app", "common-qt"]) == 0

    serialized = manifest_file.read_text()
    updated = json.loads(serialized)
    serialized_lines = serialized.splitlines()
    for item in updated["components"]:
        line = next(line for line in serialized_lines if f'"id": "{item["id"]}"' in line)
        assert line.lstrip().startswith("{ ")
        assert line.rstrip().endswith(("},", "}"))
    next_version = f"0.0.{app_build.version_sequence('v' + initial_version) + 1}"
    assert (common_qt / "VERSION").read_text().strip() == next_version
    assert f'version = "{next_version}"' in (common_qt / "pyproject.toml").read_text()
    assert f'__version__ = "{next_version}"' in (common_qt / "bindings/python_commonui.py").read_text()
    assert (tmp_path / "VERSION").read_text().strip() == "0.0.1"
    assert sdk_version_file.read_text().strip() == "0.0.2"
    assert "pkgver=0.0.2" in sdk_pkgbuild.read_text()
    assert (
        "commonui-sdk>=0.0.2: shared QML runtime for SDK-backed Plasma widgets"
        in installer_pkgbuild.read_text()
    )
    assert app_build._index(updated)["commonui-sdk"]["version"] == "v0.0.2"
    assert app_build.release_plan(state, updated)["versions"] == {"app-a": "v0.0.1"}
    assert updated["components"][2]["version"] == "v0.0.0"


def test_version_command_rejects_a_manual_version_override(capsys):
    with pytest.raises(SystemExit) as error:
        app_build.main(
            ["set-version", "--app", "musicplayer", "--version", "v0.0.99999"]
        )

    assert error.value.code == 2
    assert "unrecognized arguments: --version" in capsys.readouterr().err


def test_no_version_change_selects_no_release_builds():
    state = manifest(component("app-a", release=True))

    assert app_build.release_plan(state, state)["build_components"] == []


def test_selected_build_components_rebuild_recovered_releases_in_dependency_order():
    state = manifest(
        component("shared", release=True),
        component("app-a", release=True, depends_on=("shared",)),
        component("app-b", release=True, depends_on=("app-a",)),
    )

    selected = app_build.selected_build_components(
        {"build_components": []}, state, '["app-b", "shared", "app-a"]'
    )

    assert selected == ["shared", "app-a", "app-b"]


def test_selected_build_components_reject_invalid_workflow_lists():
    state = manifest(component("app-a", release=True))
    plan = {"build_components": ["app-a"]}

    with pytest.raises(ValueError, match="JSON array"):
        app_build.selected_build_components(plan, state, "not-json")
    with pytest.raises(ValueError, match="not a release target"):
        app_build.selected_build_components(plan, state, '["missing"]')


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


def test_initial_plan_keeps_manifest_version_when_a_version_tag_is_missing():
    current = manifest(component("app-a", version="v0.0.5", release=True, test_target="test"))

    result = app_build.release_plan(None, current)

    assert result["versions"] == {"app-a": "v0.0.5"}
    assert result["tags"] == {"app-a": "app-a-v0.0.5"}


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
            "app-a",
            release=True,
            install="binary",
            depends_on=("watchlistd",),
            install_requires=("watchlistd",),
        ),
    )
    state["components"][1]["runtime_assets"] = [
        {
            "source": "assets/demo.wav",
            "install": "app-a/demo.wav",
            "env": "APP_A_DEMO_WAV",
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
        "app-a": [
            Path("/tmp/stage/app-a/app-a-native-app-a"),
            Path("/tmp/stage/app-a/app-a-native-runtime-app-a-demo.wav"),
        ],
    }
    monkeypatch.setenv("PATH", "/usr/bin:/bin")
    monkeypatch.delenv("APP_A_DEMO_WAV", raising=False)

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
        "app-a", "native", state, ["--config", "demo.json"], app_cwd
    )

    assert result == 7
    assert built_order == [("watchlistd", "native"), ("app-a", "native")]
    arguments, cwd, env, check = calls[0]
    assert arguments == [str(paths["app-a"][0]), "--config", "demo.json"]
    assert env["PATH"].startswith("/tmp/stage/watchlistd:/tmp/stage/app-a:")
    assert env["PATH"].endswith("/usr/bin:/bin")
    assert env["APP_A_DEMO_WAV"] == str(paths["app-a"][1])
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


def test_local_build_accepts_multiple_apps(monkeypatch):
    state = manifest(
        component("app-a", release=True),
        component("app-b", release=True),
    )
    calls = []

    def fake_build(identifier, cpu, manifest_value, *, include_dependency_notices=False):
        calls.append((identifier, cpu, include_dependency_notices))

    monkeypatch.setattr(app_build, "load_manifest", lambda: state)
    monkeypatch.setattr(app_build, "build_component", fake_build)

    assert app_build.main(["build", "--app", "app-a", "--app", "app-b"]) == 0
    assert calls == [
        ("app-a", "native", False),
        ("app-b", "native", False),
    ]


def test_release_build_accepts_explicit_apps_without_plan(monkeypatch):
    state = manifest(
        component("app-a", release=True),
        component("app-b", release=True, depends_on=("app-a",)),
    )
    calls = []

    def fake_build(identifier, cpu, manifest_value, *, include_dependency_notices=False):
        calls.append((identifier, cpu, include_dependency_notices))

    def fail_plan(*_args, **_kwargs):
        raise AssertionError("explicit APP must not run the version-diff plan")

    monkeypatch.setattr(app_build, "load_manifest", lambda: state)
    monkeypatch.setattr(app_build, "release_plan", fail_plan)
    monkeypatch.setattr(app_build, "build_component", fake_build)

    assert app_build.main(
        [
            "build-selected",
            "--cpu",
            "intel13",
            "--app",
            "app-b",
            "--app",
            "app-a",
        ]
    ) == 0
    assert calls == [
        ("app-a", "intel13", True),
        ("app-b", "intel13", True),
    ]


def test_release_test_accepts_explicit_apps_without_plan(monkeypatch):
    state = manifest(
        component("app-a", release=True, test_target="test"),
        component("app-b", release=True, test_target="test"),
    )
    calls = []

    def fake_test(identifier, cpu, manifest_value):
        calls.append((identifier, cpu))

    def fail_plan(*_args, **_kwargs):
        raise AssertionError("explicit APP must not run the version-diff plan")

    monkeypatch.setattr(app_build, "load_manifest", lambda: state)
    monkeypatch.setattr(app_build, "release_plan", fail_plan)
    monkeypatch.setattr(app_build, "test_component", fake_test)

    assert app_build.main(
        [
            "test-selected",
            "--cpu",
            "intel13",
            "--app",
            "app-a",
            "--app",
            "app-b",
        ]
    ) == 0
    assert calls == [("app-a", "intel13"), ("app-b", "intel13")]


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
    state = manifest(
        component(
            "musicplayer",
            release=True,
            test_target="test",
            depends_on=("common-qt-qml",),
        )
    )
    state["components"][0]["language"] = "cpp"
    build_root = tmp_path / "native"
    captured = []

    monkeypatch.setattr(app_build, "_build_root", lambda _cpu: build_root)
    monkeypatch.setattr(app_build, "_cpu_environment", lambda *_args, **_kwargs: {})

    def fake_run(command, *, cwd, env, check):
        captured.append((command, cwd, env, check))

    monkeypatch.setattr(app_build.subprocess, "run", fake_run)

    app_build.test_component("musicplayer", "native", state)

    assert captured[0][0] == [
        "make",
        "-C",
        str(app_build.APPS_ROOT / "libs/common-qt-qml"),
        "build-native",
        f"NATIVE_BUILD_DIR={build_root / 'common-qt-qml'}",
        "NATIVE_BUILD_TESTING=OFF",
    ]
    assert captured[0][3] is True
    assert f"QML_NATIVE_IMPORT_DIR={build_root / 'common-qt-qml'}" in captured[1][0]
    assert captured[1][0][3] == "test"
    assert captured[1][3] is True


def test_test_all_runs_release_and_local_only_test_targets(monkeypatch, capsys):
    state = manifest(
        component("release-app", release=True, test_target="test"),
        component("experimental-app", release=True, local_test_target="test"),
        component("untested-library", release=False),
    )
    calls = []
    monkeypatch.setattr(
        app_build,
        "test_component",
        lambda identifier, cpu, current: calls.append((identifier, cpu, current)),
    )
    monkeypatch.setattr(app_build, "load_manifest", lambda: state)

    assert app_build.main(["test-all", "--cpu", "native"]) == 0

    assert calls == [
        ("release-app", "native", state),
        ("experimental-app", "native", state),
    ]
    assert "Testing all 2 components with local test targets" in capsys.readouterr().out


def test_component_uses_a_local_only_test_target(tmp_path, monkeypatch):
    state = manifest(
        {
            **component("experimental-app", release=True, local_test_target="verify"),
            "language": "go",
        }
    )
    captured = []
    monkeypatch.setattr(app_build, "APPS_ROOT", tmp_path)
    monkeypatch.setattr(app_build, "REPO_ROOT", tmp_path)
    monkeypatch.setattr(app_build, "_build_root", lambda _cpu: tmp_path / "build")
    monkeypatch.setattr(
        app_build.subprocess,
        "run",
        lambda command, **_kwargs: captured.append(command),
    )

    app_build.test_component("experimental-app", "native", state)

    assert captured[0][:4] == [
        "make",
        "-C",
        str(tmp_path / "experimental-app"),
        "verify",
    ]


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

    with pytest.raises(ValueError, match="no supported installer"):
        app_build.binary_install_order("userscripts", state)


def test_version_listing_includes_components_without_build_targets(capsys, monkeypatch):
    state = manifest(
        component("app-with-target", version="v0.0.3", release=True),
        {
            "id": "release-without-target",
            "version": "v0.0.4",
            "release": True,
            "language": "cpp",
            "depends_on": [],
        },
        {
            "id": "source-only",
            "version": "v0.0.5",
            "release": False,
            "language": "cpp",
            "depends_on": [],
        },
    )
    monkeypatch.setattr(app_build, "load_manifest", lambda: state)

    assert app_build.main(["list", "--all"]) == 0
    output = capsys.readouterr().out
    assert "app-with-target\trelease\tv0.0.3\tcpp" in output
    assert "release-without-target\trelease\tv0.0.4\tcpp" in output
    assert "source-only\tbuild-only\tv0.0.5\tcpp" in output

    assert app_build.main(["list"]) == 0
    default_output = capsys.readouterr().out
    assert "app-with-target\trelease\tv0.0.3\tcpp" in default_output
    assert "release-without-target" not in default_output
    assert "source-only" not in default_output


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


def test_plan_defaults_to_head_and_worktree(tmp_path):
    checkout = tmp_path / "checkout"
    scripts = checkout / "scripts"
    scripts.mkdir(parents=True)
    (scripts / "app_build.py").write_bytes(SCRIPT.read_bytes())
    manifest_path = checkout / "release-components.json"
    write_manifest(
        manifest_path,
        manifest(component("sample-app", version="v0.0.1", release=True)),
    )
    git(checkout, "init", "-q")
    commit_all(checkout, "base")

    write_manifest(
        manifest_path,
        manifest(component("sample-app", version="v0.0.2", release=True)),
    )
    result = subprocess.run(
        [sys.executable, "scripts/app_build.py", "plan", "--format", "json"],
        cwd=checkout,
        capture_output=True,
        text=True,
    )
    assert result.returncode == 0, result.stderr
    plan = json.loads(result.stdout)
    assert plan["build_components"] == ["sample-app"]
    assert plan["tags"] == {"sample-app": "sample-app-v0.0.2"}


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
        "native": ("x86-64", "x86-64", "v1"),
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


def test_test_cpu_environment_uses_portable_compiler_defaults(monkeypatch):
    for key in ("CFLAGS", "CXXFLAGS", "RUSTFLAGS", "GOAMD64"):
        monkeypatch.delenv(key, raising=False)
    spec = app_build.load_manifest()
    components = {component["id"]: component for component in spec["components"]}

    cpp_env = app_build._cpu_environment("native", components["mymedia"], spec, for_tests=True)
    rust_env = app_build._cpu_environment("native", components["watchers"], spec, for_tests=True)
    go_env = app_build._cpu_environment("native", components["watchlistd"], spec, for_tests=True)

    assert "-march=" not in cpp_env.get("CFLAGS", "")
    assert "-march=" not in cpp_env.get("CXXFLAGS", "")
    assert "-C target-cpu=x86-64" in rust_env.get("RUSTFLAGS", "")
    assert rust_env["CARGO_BUILD_TARGET"] == "x86_64-unknown-linux-gnu"
    assert go_env["GOAMD64"] == "v1"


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


def test_plasmoid_bundle_archives_widgets_and_sdk_requirement(tmp_path, monkeypatch):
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
    (apps / "commonui-sdk").mkdir()
    (apps / "commonui-sdk/VERSION").write_text("0.0.5\n")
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
    assert "libs/common-qt-qml/CommonUi/qmldir" not in names
    assert "commonui-sdk.required" in names
    assert not any("common-ui" in name for name in names)


def test_app_owned_plasmoids_are_bundled_with_their_component_releases():
    spec = app_build.load_manifest()
    components = app_build._index(spec)

    assert components["musicplayer"]["plasmoid_bundle"] == {
        "roots": [
            "plasmoids/org.commonui.musicplayer-control",
            "plasmoids/org.commonui.musicplayer-taskbar",
            "plasmoids/common",
        ],
        "install": "commonui-apps-launcher/plasmoid-sources/musicplayer",
    }
    assert components["mytoolbox"]["plasmoid_bundle"] == {
        "roots": ["plasmoids/com.user.mytoolbox-widget"],
        "install": "commonui-apps-launcher/plasmoid-sources/mytoolbox",
    }
    assert "common-qt-qml" in components["mytoolbox"]["depends_on"]
    for root in (
        "plasmoids/org.commonui.musicplayer-control",
        "plasmoids/org.commonui.musicplayer-taskbar",
        "plasmoids/common",
        "plasmoids/com.user.mytoolbox-widget",
    ):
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
    assert components["everything-search-gui"]["depends_on"] == [
        "common-qt",
        "dotfiles-qt",
        "everything-search",
    ]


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


def bumped(state, versions):
    updated = copy.deepcopy(state)
    components = app_build._index(updated)
    for identifier, version in versions.items():
        components[identifier]["version"] = version
    return updated


def assert_dependency_order(state, identifiers):
    components = app_build._index(state)
    positions = {identifier: index for index, identifier in enumerate(identifiers)}
    for identifier in identifiers:
        for dependency in components[identifier]["depends_on"]:
            if dependency in positions:
                assert positions[dependency] < positions[identifier], (
                    f"{dependency} must come before {identifier}"
                )


def git(checkout, *args):
    return subprocess.run(
        ["git", *args],
        cwd=checkout,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()


def commit_all(checkout, message):
    git(checkout, "add", "-A")
    git(
        checkout,
        "-c", "user.name=test",
        "-c", "user.email=test@example.com",
        "commit",
        "-q",
        "-m",
        message,
    )
    return git(checkout, "rev-parse", "HEAD")


def write_manifest(path, state):
    path.write_text(json.dumps(state, indent=2) + "\n", encoding="utf-8")


def _no_change_states():
    base = manifest(
        component("shared", release=False, test_target="test"),
        component("app-a", release=True, depends_on=("shared",), test_target="test"),
    )
    return base, copy.deepcopy(base)


def _shared_ui_states():
    base = manifest(
        component("shared", release=False, test_target="test"),
        component("ui-kit", release=False, depends_on=("shared",), test_target="test"),
        component("app-a", release=True, depends_on=("ui-kit",), test_target="test"),
        component("app-b", release=True, depends_on=("shared",), test_target="test"),
        component("release-no-tests", release=True, depends_on=("shared",)),
        component("tool-py", release=False, depends_on=("shared",), test_target="test"),
        component("unrelated", release=True, test_target="test"),
    )
    head = bumped(
        base,
        {
            "shared": "v0.0.1",
            "app-a": "v0.0.1",
            "app-b": "v0.0.1",
            "release-no-tests": "v0.0.1",
        },
    )
    return base, head


def _diamond_states():
    base = manifest(
        component("core", release=False, test_target="test"),
        component("zeta-app", release=True, depends_on=("core",), test_target="test"),
        component("alpha-lib", release=False, depends_on=("core",), test_target="test"),
        component("mid-app", release=True, depends_on=("alpha-lib",), test_target="test"),
        component(
            "beta-app",
            release=True,
            depends_on=("zeta-app", "mid-app"),
            test_target="test",
        ),
        component("orphan", release=True, test_target="test"),
    )
    head = bumped(
        base,
        {
            "core": "v0.0.1",
            "zeta-app": "v0.0.1",
            "mid-app": "v0.0.1",
            "beta-app": "v0.0.1",
        },
    )
    return base, head


def _overlapping_roots_states():
    base = manifest(
        component("lib-a", release=False, test_target="test"),
        component("lib-b", release=False, test_target="test"),
        component("app-x", release=True, depends_on=("lib-a", "lib-b"), test_target="test"),
        component("app-y", release=True, depends_on=("lib-b",), test_target="test"),
        component("unrelated", release=True, test_target="test"),
    )
    head = bumped(
        base,
        {
            "lib-a": "v0.0.1",
            "lib-b": "v0.0.1",
            "app-x": "v0.0.1",
            "app-y": "v0.0.1",
        },
    )
    return base, head


def _added_component_states():
    base = manifest(component("existing", release=True, test_target="test"))
    head = manifest(
        component("existing", release=True, test_target="test"),
        component("new-lib", release=False, test_target="test"),
        component("new-app", release=True, depends_on=("new-lib",), test_target="test"),
    )
    return base, head


def _removed_component_states():
    base = manifest(
        component("old-app", release=True, test_target="test"),
        component("keep-app", release=True, test_target="test"),
    )
    head = manifest(component("keep-app", release=True, test_target="test"))
    return base, head


def _non_release_package_states():
    base = manifest(
        component("shared", release=False, test_target="test"),
        component("ui-kit", release=False, depends_on=("shared",), test_target="test"),
        {
            **component("sdk", release=False, depends_on=("ui-kit",)),
            "bump_on_dependency_change": True,
        },
        component("consumer", release=True, depends_on=("ui-kit",), test_target="test"),
    )
    head = bumped(
        base,
        {"shared": "v0.0.1", "sdk": "v0.0.1", "consumer": "v0.0.1"},
    )
    return base, head


def _multi_digit_states():
    base = manifest(
        component("app-a", version="v0.0.9", release=True, test_target="test"),
        component("app-b", version="v0.0.2", release=True, test_target="test"),
    )
    head = bumped(base, {"app-a": "v0.0.10", "app-b": "v0.0.10"})
    return base, head


_NO_CHANGE_BASE, _NO_CHANGE_HEAD = _no_change_states()
_SHARED_UI_BASE, _SHARED_UI_HEAD = _shared_ui_states()
_DIAMOND_BASE, _DIAMOND_HEAD = _diamond_states()
_OVERLAPPING_BASE, _OVERLAPPING_HEAD = _overlapping_roots_states()
_ADDED_BASE, _ADDED_HEAD = _added_component_states()
_REMOVED_BASE, _REMOVED_HEAD = _removed_component_states()
_NON_RELEASE_BASE, _NON_RELEASE_HEAD = _non_release_package_states()
_MULTI_DIGIT_BASE, _MULTI_DIGIT_HEAD = _multi_digit_states()


@pytest.mark.parametrize(
    (
        "base",
        "head",
        "expected_changed",
        "expected_build",
        "expected_test",
        "expected_versions",
    ),
    [
        pytest.param(
            _NO_CHANGE_BASE,
            _NO_CHANGE_HEAD,
            [],
            [],
            [],
            {},
            id="no-manifest-version-changes",
        ),
        pytest.param(
            _SHARED_UI_BASE,
            _SHARED_UI_HEAD,
            ["app-a", "app-b", "release-no-tests", "shared"],
            ["app-a", "app-b", "release-no-tests"],
            ["shared", "ui-kit", "app-a", "app-b", "tool-py"],
            {
                "app-a": "v0.0.1",
                "app-b": "v0.0.1",
                "release-no-tests": "v0.0.1",
            },
            id="shared-ui-library-selection-and-tests",
        ),
        pytest.param(
            _DIAMOND_BASE,
            _DIAMOND_HEAD,
            ["beta-app", "core", "mid-app", "zeta-app"],
            ["zeta-app", "mid-app", "beta-app"],
            ["core", "alpha-lib", "zeta-app", "mid-app", "beta-app"],
            {
                "zeta-app": "v0.0.1",
                "mid-app": "v0.0.1",
                "beta-app": "v0.0.1",
            },
            id="diamond-dependency-order",
        ),
        pytest.param(
            _OVERLAPPING_BASE,
            _OVERLAPPING_HEAD,
            ["app-x", "app-y", "lib-a", "lib-b"],
            ["app-x", "app-y"],
            ["lib-a", "lib-b", "app-x", "app-y"],
            {"app-x": "v0.0.1", "app-y": "v0.0.1"},
            id="overlapping-roots-deduplicate-dependents",
        ),
        pytest.param(
            _ADDED_BASE,
            _ADDED_HEAD,
            ["new-app", "new-lib"],
            ["new-app"],
            ["new-lib", "new-app"],
            {"new-app": "v0.0.0"},
            id="new-component-is-selected",
        ),
        pytest.param(
            _REMOVED_BASE,
            _REMOVED_HEAD,
            [],
            [],
            [],
            {},
            id="removed-component-without-version-change",
        ),
        pytest.param(
            _NON_RELEASE_BASE,
            _NON_RELEASE_HEAD,
            ["consumer", "sdk", "shared"],
            ["consumer"],
            ["shared", "ui-kit", "consumer"],
            {"consumer": "v0.0.1"},
            id="non-release-testable-library-and-package",
        ),
        pytest.param(
            _MULTI_DIGIT_BASE,
            _MULTI_DIGIT_HEAD,
            ["app-a", "app-b"],
            ["app-a", "app-b"],
            ["app-a", "app-b"],
            {"app-a": "v0.0.10", "app-b": "v0.0.10"},
            id="multi-digit-versions",
        ),
    ],
)
def test_release_plan_table_driven_selection_and_ordering(
    base,
    head,
    expected_changed,
    expected_build,
    expected_test,
    expected_versions,
):
    result = app_build.release_plan(base, head)

    assert result["changed_components"] == expected_changed
    assert result["build_components"] == expected_build
    assert result["test_components"] == expected_test
    assert result["versions"] == expected_versions
    assert set(result["tags"]) == set(expected_build)
    assert len(result["build_components"]) == len(set(result["build_components"]))
    assert len(result["test_components"]) == len(set(result["test_components"]))
    assert_dependency_order(head, result["affected_components"])
    assert_dependency_order(head, result["build_components"])
    assert_dependency_order(head, result["test_components"])


def test_release_plan_generates_tags_for_multi_digit_versions_and_custom_format():
    base = manifest(component("app-a", version="v0.0.9", release=True))
    base["tag_format"] = "{component}/v{sequence}"
    head = bumped(base, {"app-a": "v0.0.10"})

    result = app_build.release_plan(base, head)

    assert result["tags"] == {"app-a": "app-a/v10"}


def _missing_dependents_states():
    base = manifest(
        component("lib", release=False),
        component("z-app", release=True, depends_on=("lib",)),
        component("a-app", release=True, depends_on=("lib",)),
        component("m-app", release=True, depends_on=("lib",)),
    )
    return base, bumped(base, {"lib": "v0.0.1"})


def _missing_transitive_dependents_states():
    base = manifest(
        component("lib", release=False),
        component("mid", release=True, depends_on=("lib",)),
        component("leaf", release=True, depends_on=("mid",)),
    )
    return base, bumped(base, {"lib": "v0.0.1"})


def _stale_package_states():
    base = manifest(
        component("lib", release=False),
        {
            **component("sdk", release=False, depends_on=("lib",)),
            "bump_on_dependency_change": True,
        },
    )
    return base, bumped(base, {"lib": "v0.0.1"})


def _stale_transitive_package_states():
    base = manifest(
        component("lib", release=False),
        component("wrapper", release=False, depends_on=("lib",)),
        {
            **component("sdk", release=False, depends_on=("wrapper",)),
            "bump_on_dependency_change": True,
        },
    )
    return base, bumped(base, {"lib": "v0.0.1"})


def _version_decrease_states():
    base = manifest(component("app", version="v0.0.2", release=True))
    return base, bumped(base, {"app": "v0.0.1"})


_DECREASE_BASE, _DECREASE_HEAD = _version_decrease_states()
_MISSING_BASE, _MISSING_HEAD = _missing_dependents_states()
_MISSING_TRANSITIVE_BASE, _MISSING_TRANSITIVE_HEAD = _missing_transitive_dependents_states()
_STALE_PACKAGE_BASE, _STALE_PACKAGE_HEAD = _stale_package_states()
_STALE_TRANSITIVE_BASE, _STALE_TRANSITIVE_HEAD = _stale_transitive_package_states()


@pytest.mark.parametrize(
    ("base", "head", "message"),
    [
        pytest.param(
            _DECREASE_BASE,
            _DECREASE_HEAD,
            "version must increase, not decrease",
            id="version-decrease",
        ),
        pytest.param(
            _MISSING_BASE,
            _MISSING_HEAD,
            "release dependents need a version bump: a-app, m-app, z-app",
            id="missing-multiple-dependent-bumps",
        ),
        pytest.param(
            _MISSING_TRANSITIVE_BASE,
            _MISSING_TRANSITIVE_HEAD,
            "release dependents need a version bump: leaf, mid",
            id="missing-transitive-dependent-bumps",
        ),
        pytest.param(
            _STALE_PACKAGE_BASE,
            _STALE_PACKAGE_HEAD,
            "versioned source packages need a version bump: sdk",
            id="stale-versioned-source-package",
        ),
        pytest.param(
            _STALE_TRANSITIVE_BASE,
            _STALE_TRANSITIVE_HEAD,
            "versioned source packages need a version bump: sdk",
            id="stale-transitive-versioned-source-package",
        ),
    ],
)
def test_release_plan_table_driven_validation_errors(base, head, message):
    with pytest.raises(ValueError) as error:
        app_build.release_plan(base, head)

    assert message in str(error.value)


def _cascade_base():
    return manifest(
        component("shared", release=False, test_target="test"),
        component("tool", release=False, depends_on=("shared",), test_target="test"),
        {
            **component("sdk", release=False, depends_on=("shared",)),
            "bump_on_dependency_change": True,
        },
        component("app-a", release=True, depends_on=("shared",), test_target="test"),
        component(
            "app-b",
            release=True,
            depends_on=("app-a", "shared"),
            test_target="test",
        ),
        component("unrelated", release=True, test_target="test"),
    )


_CASCADE_BASE = _cascade_base()


@pytest.mark.parametrize(
    ("identifier", "new_version", "expected_changed", "expected_versions"),
    [
        pytest.param(
            "shared",
            None,
            ["app-a", "app-b", "sdk", "shared"],
            {
                "shared": "v0.0.1",
                "app-a": "v0.0.1",
                "app-b": "v0.0.1",
                "sdk": "v0.0.1",
                "tool": "v0.0.0",
                "unrelated": "v0.0.0",
            },
            id="default-bump-shared-library",
        ),
        pytest.param(
            "shared",
            "v0.0.5",
            ["app-a", "app-b", "sdk", "shared"],
            {
                "shared": "v0.0.5",
                "app-a": "v0.0.1",
                "app-b": "v0.0.1",
                "sdk": "v0.0.1",
                "tool": "v0.0.0",
                "unrelated": "v0.0.0",
            },
            id="explicit-jump-only-initiating-component",
        ),
        pytest.param(
            "app-a",
            "v0.0.10",
            ["app-a", "app-b"],
            {
                "shared": "v0.0.0",
                "app-a": "v0.0.10",
                "app-b": "v0.0.1",
                "sdk": "v0.0.0",
                "tool": "v0.0.0",
                "unrelated": "v0.0.0",
            },
            id="release-app-only-builds-dependents",
        ),
        pytest.param(
            "app-b",
            None,
            ["app-b"],
            {
                "shared": "v0.0.0",
                "app-a": "v0.0.0",
                "app-b": "v0.0.1",
                "sdk": "v0.0.0",
                "tool": "v0.0.0",
                "unrelated": "v0.0.0",
            },
            id="leaf-app-does-not-bump-dependency",
        ),
        pytest.param(
            "sdk",
            None,
            ["sdk"],
            {
                "shared": "v0.0.0",
                "app-a": "v0.0.0",
                "app-b": "v0.0.0",
                "sdk": "v0.0.1",
                "tool": "v0.0.0",
                "unrelated": "v0.0.0",
            },
            id="versioned-source-package-only",
        ),
    ],
)
def test_cascade_version_bump_table_driven(identifier, new_version, expected_changed, expected_versions):
    original = copy.deepcopy(_CASCADE_BASE)

    updated, changed = app_build.cascade_version_bump(_CASCADE_BASE, identifier, new_version)

    assert changed == expected_changed
    assert {name: item["version"] for name, item in app_build._index(updated).items()} == expected_versions
    assert _CASCADE_BASE == original


_CASCADE_ERROR_BASE = manifest(
    component("app-a", version="v0.0.2", release=True, test_target="test"),
    component("app-b", release=True, depends_on=("app-a",), test_target="test"),
)


@pytest.mark.parametrize(
    ("identifier", "new_version", "message"),
    [
        pytest.param(
            "missing",
            None,
            "unknown component or dependency node 'missing'",
            id="unknown-component",
        ),
        pytest.param(
            "app-a",
            "v0.0.2",
            "app-a version must increase beyond v0.0.2",
            id="equal-version",
        ),
        pytest.param(
            "app-a",
            "v0.0.1",
            "app-a version must increase beyond v0.0.2",
            id="lower-version",
        ),
        pytest.param("app-a", "0.0.3", "expected v0.0.N", id="malformed-version"),
    ],
)
def test_cascade_version_bump_table_driven_errors(identifier, new_version, message):
    with pytest.raises(ValueError) as error:
        app_build.cascade_version_bump(_CASCADE_ERROR_BASE, identifier, new_version)

    assert message in str(error.value)


def test_cascade_release_version_bump_updates_each_release_once_and_honors_skip():
    base = manifest(
        component("app-a", version="v0.0.2", release=True),
        component("app-b", version="v0.0.4", release=True, depends_on=("app-a",)),
        component("unrelated", version="v0.0.7", release=True),
    )

    updated, changed = app_build.cascade_release_version_bump(base)

    assert changed == ["app-a", "app-b", "unrelated"]
    assert {name: item["version"] for name, item in app_build._index(updated).items()} == {
        "app-a": "v0.0.3",
        "app-b": "v0.0.5",
        "unrelated": "v0.0.8",
    }
    assert app_build.release_plan(base, updated)["build_components"] == [
        "app-a",
        "app-b",
        "unrelated",
    ]

    skipped, skipped_changed = app_build.cascade_release_version_bump(
        base, skip=("app-b",)
    )
    assert skipped_changed == ["app-a", "unrelated"]
    assert app_build._index(skipped)["app-b"]["version"] == "v0.0.4"
    with pytest.raises(ValueError, match="unknown components in --skip: missing"):
        app_build.cascade_release_version_bump(base, skip=("missing",))


_COMMIT_BASE = manifest(
    component("common-ui", release=False, test_target="test"),
    component("app-a", release=True, depends_on=("common-ui",), test_target="test"),
    component(
        "app-b",
        release=True,
        depends_on=("app-a", "common-ui"),
        test_target="test",
    ),
    component("unrelated", release=True, test_target="test"),
)


@pytest.mark.parametrize(
    ("steps", "expected_changed", "expected_build", "expected_test", "expected_versions"),
    [
        pytest.param(
            [("bump", "common-ui"), ("doc",)],
            ["app-a", "app-b", "common-ui"],
            ["app-a", "app-b"],
            ["common-ui", "app-a", "app-b"],
            {"app-a": "v0.0.1", "app-b": "v0.0.1"},
            id="shared-ui-bump-then-docs-commit",
        ),
        pytest.param(
            [("bump", "common-ui"), ("bump", "unrelated")],
            ["app-a", "app-b", "common-ui", "unrelated"],
            ["app-a", "app-b", "unrelated"],
            ["common-ui", "app-a", "app-b", "unrelated"],
            {"app-a": "v0.0.1", "app-b": "v0.0.1", "unrelated": "v0.0.1"},
            id="shared-ui-and-unrelated-bumps-across-commits",
        ),
        pytest.param(
            [("bump", "common-ui"), ("bump", "app-a")],
            ["app-a", "app-b", "common-ui"],
            ["app-a", "app-b"],
            ["common-ui", "app-a", "app-b"],
            {"app-a": "v0.0.2", "app-b": "v0.0.2"},
            id="dependent-app-bumped-in-later-commit",
        ),
        pytest.param(
            [("bump", "common-ui"), ("bump", "common-ui")],
            ["app-a", "app-b", "common-ui"],
            ["app-a", "app-b"],
            ["common-ui", "app-a", "app-b"],
            {"app-a": "v0.0.2", "app-b": "v0.0.2"},
            id="shared-ui-bumped-twice-across-commits",
        ),
        pytest.param(
            [("bump", "common-ui"), ("revert",)],
            [],
            [],
            [],
            {},
            id="bump-reverted-within-push",
        ),
    ],
)
def test_plan_cli_over_multiple_commits(
    tmp_path,
    steps,
    expected_changed,
    expected_build,
    expected_test,
    expected_versions,
):
    checkout = tmp_path / "checkout"
    scripts = checkout / "scripts"
    scripts.mkdir(parents=True)
    (scripts / "app_build.py").write_bytes(SCRIPT.read_bytes())
    manifest_path = checkout / "release-components.json"
    write_manifest(manifest_path, _COMMIT_BASE)
    git(checkout, "init", "-q")
    base_commit = commit_all(checkout, "base")
    state = copy.deepcopy(_COMMIT_BASE)
    head_commit = base_commit

    for step in steps:
        action = step[0]
        if action == "bump":
            state, _ = app_build.cascade_version_bump(state, step[1])
            write_manifest(manifest_path, state)
            head_commit = commit_all(checkout, f"bump {step[1]}")
        elif action == "doc":
            (checkout / "README.md").write_text("docs\n", encoding="utf-8")
            head_commit = commit_all(checkout, "docs")
        elif action == "revert":
            state = copy.deepcopy(_COMMIT_BASE)
            write_manifest(manifest_path, state)
            head_commit = commit_all(checkout, "revert")
        else:
            raise AssertionError(step)

    result = subprocess.run(
        [
            sys.executable,
            "scripts/app_build.py",
            "plan",
            "--base",
            base_commit,
            "--head",
            head_commit,
            "--format",
            "json",
        ],
        cwd=checkout,
        capture_output=True,
        text=True,
    )

    assert result.returncode == 0, result.stderr
    plan = json.loads(result.stdout)
    assert plan["changed_components"] == expected_changed
    assert plan["build_components"] == expected_build
    assert plan["test_components"] == expected_test
    assert plan["versions"] == expected_versions
    assert set(plan["tags"]) == set(expected_build)
    assert_dependency_order(state, plan["build_components"])


_REAL_COMMON_QT_BUILD = {
    "audio-editor",
    "cliphist-gui",
    "everything-search-gui",
    "gitgui",
    "kanata-viewer",
    "kwin-thumbnailaside",
    "musicplayer",
    "mymedia",
    "mytoolbox",
    "osd-overlay",
    "pie_menu",
    "prompter",
    "soundboard",
    "style-debugger",
    "style-debugger-rust",
    "userscripts",
    "watchers",
    "yek-prompt",
    "zettelkasten-app",
}
_REAL_COMMON_QT_TEST = (_REAL_COMMON_QT_BUILD | {
    "common-qt",
    "common-qt-qml",
    "style-debugger-py",
    "dotfiles-qt",
}) - {"style-debugger-rust"}
_REAL_DESIGN_TOKENS_BUILD = _REAL_COMMON_QT_BUILD | {
    "style-debugger-rust-slint",
    "style-debugger-wails",
}
_REAL_DESIGN_TOKENS_TEST = (_REAL_DESIGN_TOKENS_BUILD | {
    "design-tokens",
    "common-qt",
    "common-qt-qml",
    "style-debugger-py",
    "dotfiles-qt",
}) - {"style-debugger-rust", "style-debugger-rust-slint", "style-debugger-wails"}


@pytest.mark.parametrize(
    ("library", "expected_changed", "expected_build", "expected_test"),
    [
        pytest.param(
            "common-qt",
            _REAL_COMMON_QT_BUILD | {"common-qt", "commonui-sdk"},
            _REAL_COMMON_QT_BUILD,
            _REAL_COMMON_QT_TEST,
            id="common-qt",
        ),
        pytest.param(
            "common-qt-qml",
            {
                "common-qt-qml",
                "commonui-sdk",
                "musicplayer",
                "mytoolbox",
                "style-debugger-rust",
            },
            {"musicplayer", "mytoolbox", "style-debugger-rust"},
            {
                "common-qt-qml",
                "musicplayer",
                "mytoolbox",
            },
            id="common-qt-qml",
        ),
        pytest.param(
            "design-tokens",
            _REAL_DESIGN_TOKENS_BUILD | {"design-tokens", "commonui-sdk"},
            _REAL_DESIGN_TOKENS_BUILD,
            _REAL_DESIGN_TOKENS_TEST,
            id="design-tokens",
        ),
        pytest.param(
            "common-qt-wails",
            {"common-qt-wails", "style-debugger-wails"},
            {"style-debugger-wails"},
            set(),
            id="common-qt-wails",
        ),
        pytest.param(
            "style-debugger-py",
            {"commonui-sdk", "musicplayer", "mytoolbox", "style-debugger-py"},
            {"musicplayer", "mytoolbox"},
            {"musicplayer", "mytoolbox", "style-debugger-py"},
            id="style-debugger-py",
        ),
        pytest.param(
            "commonui-sdk",
            {"commonui-sdk", "musicplayer", "mytoolbox"},
            {"musicplayer", "mytoolbox"},
            {"musicplayer", "mytoolbox"},
            id="commonui-sdk",
        ),
    ],
)
def test_release_plan_on_real_manifest_shared_libraries(
    library, expected_changed, expected_build, expected_test
):
    base = app_build.load_manifest()
    head, changed = app_build.cascade_version_bump(base, library)

    assert set(changed) == expected_changed
    plan = app_build.release_plan(base, head)
    assert set(plan["changed_components"]) == expected_changed
    assert set(plan["build_components"]) == expected_build
    assert set(plan["test_components"]) == expected_test
    assert len(plan["build_components"]) == len(set(plan["build_components"]))
    assert len(plan["test_components"]) == len(set(plan["test_components"]))
    assert plan["versions"] == {
        identifier: app_build._index(head)[identifier]["version"]
        for identifier in expected_build
    }
    assert set(plan["tags"]) == expected_build
    assert_dependency_order(head, plan["build_components"])
    assert_dependency_order(head, plan["test_components"])

    base_components = app_build._index(base)
    head_components = app_build._index(head)
    for identifier, component_info in base_components.items():
        if identifier in expected_changed:
            assert app_build.version_sequence(head_components[identifier]["version"]) == (
                app_build.version_sequence(component_info["version"]) + 1
            )
        else:
            assert head_components[identifier]["version"] == component_info["version"]


def test_cascade_version_bump_does_not_rebump_shared_dependents_with_a_base():
    base = manifest(
        component("pie-menu", version="v0.0.8", release=True),
        {
            **component(
                "commonui-sdk",
                version="v0.0.10",
                release=False,
                depends_on=("pie-menu",),
            ),
            "bump_on_dependency_change": True,
        },
        component("go-common", version="v0.0.1", release=False),
        component(
            "mytoolbox",
            version="v0.0.17",
            release=True,
            depends_on=("commonui-sdk", "go-common"),
        ),
    )

    first, first_changed = app_build.cascade_version_bump(base, "pie-menu")
    second, second_changed = app_build.cascade_version_bump(
        first, "go-common", base=base
    )
    third, third_changed = app_build.cascade_version_bump(
        second, "mytoolbox", base=base
    )

    assert first_changed == ["commonui-sdk", "mytoolbox", "pie-menu"]
    assert second_changed == ["go-common"]
    assert third_changed == []
    assert {
        name: item["version"] for name, item in app_build._index(third).items()
    } == {
        "pie-menu": "v0.0.9",
        "commonui-sdk": "v0.0.11",
        "go-common": "v0.0.2",
        "mytoolbox": "v0.0.18",
    }


def test_sequential_set_version_commands_bump_each_component_only_once(tmp_path):
    checkout = tmp_path / "checkout"
    scripts = checkout / "scripts"
    scripts.mkdir(parents=True)
    (scripts / "app_build.py").write_bytes(SCRIPT.read_bytes())
    manifest_path = checkout / "release-components.json"
    base = manifest(
        component("pie-menu", version="v0.0.8", release=True),
        {
            **component(
                "commonui-sdk",
                version="v0.0.10",
                release=False,
                depends_on=("pie-menu",),
            ),
            "bump_on_dependency_change": True,
        },
        component("go-common", version="v0.0.1", release=False),
        component(
            "mytoolbox",
            version="v0.0.17",
            release=True,
            depends_on=("commonui-sdk", "go-common"),
        ),
        component("unrelated", version="v0.0.5", release=True),
    )
    write_manifest(manifest_path, base)
    git(checkout, "init", "-q")
    commit_all(checkout, "base")

    def set_version(identifier):
        return subprocess.run(
            [sys.executable, "scripts/app_build.py", "set-version", "--app", identifier],
            cwd=checkout,
            capture_output=True,
            text=True,
        )

    for identifier in ("pie-menu", "go-common", "mytoolbox"):
        result = set_version(identifier)
        assert result.returncode == 0, result.stderr

    updated = json.loads(manifest_path.read_text(encoding="utf-8"))
    assert {item["id"]: item["version"] for item in updated["components"]} == {
        "pie-menu": "v0.0.9",
        "commonui-sdk": "v0.0.11",
        "go-common": "v0.0.2",
        "mytoolbox": "v0.0.18",
        "unrelated": "v0.0.5",
    }
    assert "No version changes" in set_version("mytoolbox").stdout
    assert app_build.release_plan(base, updated)["build_components"] == [
        "pie-menu",
        "mytoolbox",
    ]


def test_plan_cli_validates_version_files_across_git_revisions(tmp_path):
    checkout = tmp_path / "checkout"
    scripts = checkout / "scripts"
    scripts.mkdir(parents=True)
    (scripts / "app_build.py").write_bytes(SCRIPT.read_bytes())
    version_file = checkout / "app-a" / "VERSION"
    version_file.parent.mkdir(parents=True)
    version_file.write_text("0.0.1\n", encoding="utf-8")
    manifest_path = checkout / "release-components.json"
    state = manifest(
        {
            **component("app-a", version="v0.0.1", release=True, test_target="test"),
            "version_file": "app-a/VERSION",
            "version_file_format": "semver-patch",
        }
    )
    write_manifest(manifest_path, state)
    git(checkout, "init", "-q")
    base_commit = commit_all(checkout, "base")

    state = bumped(state, {"app-a": "v0.0.2"})
    write_manifest(manifest_path, state)
    version_file.write_text("0.0.2\n", encoding="utf-8")
    head_commit = commit_all(checkout, "bump app-a")

    def run_plan(base, head):
        return subprocess.run(
            [
                sys.executable,
                "scripts/app_build.py",
                "plan",
                "--base",
                base,
                "--head",
                head,
                "--format",
                "json",
            ],
            cwd=checkout,
            capture_output=True,
            text=True,
        )

    valid = run_plan(base_commit, head_commit)
    assert valid.returncode == 0, valid.stderr
    plan = json.loads(valid.stdout)
    assert plan["build_components"] == ["app-a"]
    assert plan["tags"] == {"app-a": "app-a-v0.0.2"}

    state = bumped(state, {"app-a": "v0.0.3"})
    write_manifest(manifest_path, state)
    mismatched_worktree = run_plan(head_commit, "WORKTREE")
    assert mismatched_worktree.returncode == 2
    assert "expects '0.0.3'" in mismatched_worktree.stderr

    mismatched_commit = commit_all(checkout, "mismatched version file")
    mismatched_head = run_plan(head_commit, mismatched_commit)
    assert mismatched_head.returncode == 2
    assert "disagrees with the manifest version" in mismatched_head.stderr


def test_initial_release_plan_on_real_manifest_selects_full_inventory_once():
    state = app_build.load_manifest()

    plan = app_build.release_plan(None, state)

    release_ids = {
        component_info["id"] for component_info in state["components"] if component_info["release"]
    }
    test_ids = {
        component_info["id"] for component_info in state["components"] if component_info.get("test_target")
    }
    assert set(plan["build_components"]) == release_ids
    assert len(plan["build_components"]) == len(release_ids)
    assert set(plan["test_components"]) == test_ids
    assert len(plan["test_components"]) == len(test_ids)
    assert plan["versions"] == {
        component_info["id"]: component_info["version"]
        for component_info in state["components"]
        if component_info["release"]
    }
    assert set(plan["tags"]) == release_ids
    assert_dependency_order(state, plan["build_components"])
    assert_dependency_order(state, plan["test_components"])


def test_experimental_style_debuggers_are_skipped_by_local_and_ci_tests(capsys):
    state = app_build.load_manifest()
    components = {component_info["id"]: component_info for component_info in state["components"]}

    experimental = {
        "style-debugger-rust",
        "style-debugger-rust-slint",
        "style-debugger-wails",
    }
    ignored = {"style-debugger-rust", "style-debugger-rust-slint"}
    complete = {"style-debugger", "style-debugger-py"}

    assert all(components[identifier].get("experimental") for identifier in ignored)
    assert all("test_target" not in components[identifier] for identifier in experimental)
    assert all("local_test_target" not in components[identifier] for identifier in ignored)
    assert components["style-debugger-wails"].get("local_test_target") == "test"
    for identifier in sorted(ignored):
        app_build.test_component(identifier, "native", state)
    assert "Skipping tests for experimental component" in capsys.readouterr().out
    plan = app_build.release_plan(None, state)
    assert ignored.isdisjoint(plan["test_components"])
    assert all(components[identifier].get("test_target") == "test" for identifier in complete)


@pytest.mark.parametrize(
    ("tag_format", "expected_tag", "expected_error"),
    [
        pytest.param(
            "{component}-v0.0.{sequence}",
            "app-v0.0.1",
            None,
            id="default-format",
        ),
        pytest.param(
            "{component}-{version}-{sequence}",
            "app-v0.0.1-1",
            None,
            id="version-placeholder",
        ),
        pytest.param("{component}/{sequence}", "app/1", None, id="custom-prefix"),
        pytest.param(
            "{component}-{version}",
            None,
            "must include {component} and {sequence}",
            id="missing-sequence",
        ),
        pytest.param(
            "v0.0.{sequence}",
            None,
            "must include {component} and {sequence}",
            id="missing-component",
        ),
        pytest.param(
            "{{component}}-{sequence}",
            None,
            "must include {component} and {sequence}",
            id="escaped-component-is-not-a-field",
        ),
        pytest.param(
            "{component}-{sequence}-{bogus}",
            None,
            "unsupported placeholders",
            id="unknown-placeholder",
        ),
        pytest.param(
            "{component}-{sequence",
            None,
            "invalid braces",
            id="unmatched-brace",
        ),
    ],
)
def test_manifest_tag_format_validation_table_driven(
    tag_format, expected_tag, expected_error
):
    state = manifest(component("app", release=True))
    state["tag_format"] = tag_format

    if expected_error is not None:
        with pytest.raises(ValueError) as error:
            app_build.validate_manifest(state)
        assert expected_error in str(error.value)
        return

    app_build.validate_manifest(state)
    plan = app_build.release_plan(state, bumped(state, {"app": "v0.0.1"}))
    assert plan["tags"] == {"app": expected_tag}


def _validation_manifest(*components, **overrides):
    state = manifest(*components)
    state.update(overrides)
    return state


def _validation_app(**overrides):
    state = component("app-a", release=True, install="binary", test_target="test")
    state.update(overrides)
    if state.get("artifact") is None:
        state.pop("artifact", None)
    return state


@pytest.mark.parametrize(
    ("state", "message"),
    [
        pytest.param(
            _validation_manifest(schema_version=2),
            "unsupported release manifest schema_version",
            id="schema-version",
        ),
        pytest.param(
            {"schema_version": 1},
            "release manifest must define cpu_targets",
            id="missing-cpu-targets",
        ),
        pytest.param(
            _validation_manifest(cpu_targets={"native": {}}),
            "cpu target native must define cxx",
            id="cpu-target-missing-fields",
        ),
        pytest.param(
            _validation_manifest(cpu_targets={"native": []}),
            "cpu target native must be an object",
            id="cpu-target-not-object",
        ),
        pytest.param(
            _validation_manifest(_validation_app(), tag_format="not-templated"),
            "must include {component} and {sequence}",
            id="tag-format-missing-placeholders",
        ),
        pytest.param(
            _validation_manifest(components=[]),
            "release manifest must define components",
            id="empty-components",
        ),
        pytest.param(
            manifest(component("bad id", release=True)),
            "invalid component id",
            id="invalid-component-id",
        ),
        pytest.param(
            manifest(component("dup", release=True), component("dup", release=True)),
            "duplicate component id",
            id="duplicate-component-id",
        ),
        pytest.param(
            manifest(component("app-a", "0.0.1", release=True)),
            "app-a version must be a v0.0.N semver release",
            id="invalid-version",
        ),
        pytest.param(
            manifest(_validation_app(release="true")),
            "app-a must declare whether it produces a release artifact",
            id="release-not-boolean",
        ),
        pytest.param(
            manifest(_validation_app(depends_on="shared")),
            "app-a depends_on must be a list",
            id="depends-on-not-list",
        ),
        pytest.param(
            manifest(_validation_app(), component("app-b", release=True, depends_on=("missing",))),
            "app-b depends on unknown component missing",
            id="unknown-dependency",
        ),
        pytest.param(
            manifest(
                component("app-a", release=True, depends_on=("app-b",)),
                component("app-b", release=True, depends_on=("app-a",)),
            ),
            "dependency cycle",
            id="dependency-cycle",
        ),
        pytest.param(
            manifest(_validation_app(path="")),
            "release component app-a needs path and target",
            id="release-missing-path",
        ),
        pytest.param(
            manifest(_validation_app(artifact=None)),
            "release component app-a needs an artifact path",
            id="release-missing-artifact",
        ),
        pytest.param(
            manifest(_validation_app(artifact="{app}/../outside")),
            "app-a artifact must be a safe artifact path",
            id="artifact-parent-traversal",
        ),
        pytest.param(
            manifest(_validation_app(artifact="/absolute/tool")),
            "app-a artifact must be a safe artifact path",
            id="artifact-absolute",
        ),
        pytest.param(
            manifest(_validation_app(artifact="{app}/dir/")),
            "app-a artifact must be a safe artifact path",
            id="artifact-trailing-slash",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    artifact=None,
                    artifacts=["{app}/one/tool", "{app}/two/tool"],
                )
            ),
            "duplicate staged release asset",
            id="duplicate-artifact-basenames",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    artifact="{app}/runtime-tool.zip",
                    runtime_assets=[
                        {
                            "source": "tool.zip",
                            "install": "app-a/tool",
                            "env": "APP_A_TOOL",
                            "archive": True,
                        }
                    ],
                )
            ),
            "duplicate staged release asset",
            id="artifact-runtime-asset-collision",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "a",
                            "install": "app-a/foo-bar",
                            "env": "APP_A_FIRST",
                        },
                        {
                            "source": "b",
                            "install": "app-a/foo/bar",
                            "env": "APP_A_SECOND",
                        },
                    ]
                )
            ),
            "duplicate staged release asset",
            id="runtime-asset-slug-collision",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "a/runtime.zip",
                            "install": "app-a/first",
                            "env": "APP_A_FIRST",
                            "archive": True,
                        },
                        {
                            "source": "b/runtime.zip",
                            "install": "app-a/second",
                            "env": "APP_A_SECOND",
                            "archive": True,
                        },
                    ]
                )
            ),
            "duplicate staged release asset",
            id="runtime-archive-basename-collision",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    install=None,
                    runtime_assets=[
                        {
                            "source": "helper.lua",
                            "install": "app-a/helper.lua",
                            "env": "APP_A_HELPER",
                        }
                    ],
                )
            ),
            "app-a runtime_assets require an installable binary or plugin release",
            id="runtime-assets-non-binary",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "/etc/passwd",
                            "install": "app-a/file",
                            "env": "APP_A_FILE",
                        }
                    ]
                )
            ),
            "runtime asset source must be a safe relative path",
            id="runtime-asset-absolute-source",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "{unknown}/file",
                            "install": "app-a/file",
                            "env": "APP_A_FILE",
                        }
                    ]
                )
            ),
            "runtime asset source has an unknown build path",
            id="runtime-asset-unknown-placeholder",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "runtime.zip",
                            "install": "app-a/runtime",
                            "archive": True,
                        }
                    ]
                )
            ),
            "runtime archive needs an environment variable",
            id="runtime-archive-missing-env",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "a",
                            "install": "app-a/same",
                            "env": "APP_A_FIRST",
                        },
                        {
                            "source": "b",
                            "install": "app-a/same",
                            "env": "APP_A_SECOND",
                        },
                    ]
                )
            ),
            "duplicate runtime asset install path",
            id="duplicate-runtime-install-path",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "a",
                            "install": "app-a/first",
                            "env": "APP_A_SHARED",
                        },
                        {
                            "source": "b",
                            "install": "app-a/second",
                            "env": "APP_A_SHARED",
                        },
                    ]
                )
            ),
            "duplicate runtime asset environment variable",
            id="duplicate-runtime-env",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    runtime_assets=[
                        {
                            "source": "a",
                            "install": "app-a/first",
                            "env": "lowercase",
                        }
                    ]
                )
            ),
            "runtime asset env must be an environment variable name",
            id="invalid-runtime-env-name",
        ),
        pytest.param(
            manifest(_validation_app(install="script")),
            "app-a install must be 'binary' or 'plugin' when present",
            id="invalid-install-value",
        ),
        pytest.param(
            manifest(_validation_app(install="plugin")),
            "app-a plugin install needs plugin_files",
            id="plugin-install-without-files",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    install="plugin",
                    plugin_files=[{"artifact": "missing.so", "install": "lib/app.so"}],
                )
            ),
            "app-a plugin_files artifact must name a release artifact",
            id="plugin-file-unknown-artifact",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    install="plugin",
                    plugin_files=[{"artifact": "app-a", "install": "../escape.so"}],
                )
            ),
            "app-a plugin_files install must be a safe relative path",
            id="plugin-file-unsafe-path",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    plugin_files=[{"artifact": "app-a", "install": "lib/app.so"}],
                )
            ),
            "app-a plugin_files require install='plugin'",
            id="plugin-files-without-plugin-install",
        ),
        pytest.param(
            manifest(component("app-a", release=False, install="binary")),
            "app-a binary installer needs release artifacts",
            id="binary-installer-without-release",
        ),
        pytest.param(
            manifest(_validation_app(version_file_format="semver-major")),
            "unsupported version_file_format",
            id="invalid-version-file-format",
        ),
        pytest.param(
            manifest(_validation_app(version_file_format="semver-patch")),
            "app-a version_file_format needs version_file",
            id="version-file-format-without-file",
        ),
        pytest.param(
            manifest(
                _validation_app(
                    version_file="../outside",
                    version_file_format="semver-patch",
                )
            ),
            "app-a version_file must be a safe repository-relative path",
            id="unsafe-version-file",
        ),
        pytest.param(
            manifest(_validation_app(language=None)),
            "app-a language must be a supported language",
            id="missing-language",
        ),
        pytest.param(
            manifest(_validation_app(language="java")),
            "app-a language must be a supported language",
            id="unsupported-language",
        ),
        pytest.param(
            manifest(_validation_app(compile_languages=[])),
            "app-a compile_languages must be a list of supported languages",
            id="empty-compile-languages",
        ),
        pytest.param(
            manifest(_validation_app(compile_languages=["cpp", "ruby"])),
            "app-a compile_languages must be a list of supported languages",
            id="unsupported-compile-language",
        ),
        pytest.param(
            manifest(_validation_app(license="   ")),
            "app-a license must be a non-empty SPDX expression",
            id="empty-license",
        ),
        pytest.param(
            manifest(_validation_app(license_files=["../LICENSE"])),
            "app-a license_files must be safe repository-relative paths",
            id="unsafe-license-file",
        ),
        pytest.param(
            manifest(_validation_app(language="rust")),
            "app-a must declare rust_license_manifests for bundled Rust code",
            id="rust-notice-manifest-required",
        ),
        pytest.param(
            manifest(_validation_app(language="go")),
            "app-a must declare go_license_packages for bundled Go code",
            id="go-notice-packages-required",
        ),
        pytest.param(
            manifest(_validation_app(go_license_packages=[])),
            "go_license_packages must be a non-empty list",
            id="go-notice-packages-invalid",
        ),
        pytest.param(
            manifest(_validation_app(go_license_tags="prod")),
            "go_license_tags must be a list of non-empty build tags",
            id="go-notice-tags-invalid",
        ),
        pytest.param(
            manifest(_validation_app(go_license_cgo="yes")),
            "go_license_cgo must be a boolean",
            id="go-notice-cgo-invalid",
        ),
        pytest.param(
            manifest(_validation_app(node_license_package_dir="../frontend")),
            "node_license_package_dir must be a safe relative path",
            id="node-notice-dir-unsafe",
        ),
        pytest.param(
            manifest(_validation_app(run_artifact="missing")),
            "run_artifact must match one of its artifact names",
            id="run-artifact-mismatch",
        ),
        pytest.param(
            manifest(_validation_app(install=None, run_artifact="app-a")),
            "run_artifact requires install='binary'",
            id="run-artifact-non-binary",
        ),
        pytest.param(
            manifest(_validation_app(install_requires=["missing"])),
            "app-a installs unknown component missing",
            id="install-requires-unknown",
        ),
        pytest.param(
            manifest(
                component("app-a", release=True),
                component("app-b", release=True, install="binary", install_requires=("app-a",)),
            ),
            "app-b install dependency app-a is not an installable binary",
            id="install-requires-non-binary",
        ),
        pytest.param(
            manifest(
                component("app-a", release=True, install="binary", install_requires=("app-b",)),
                component("app-b", release=True, install="binary", install_requires=("app-a",)),
            ),
            "install dependency cycle",
            id="install-requires-cycle",
        ),
    ],
)
def test_validate_manifest_table_driven_edge_cases(state, message):
    with pytest.raises(ValueError) as error:
        app_build.validate_manifest(state)

    assert message in str(error.value)


@pytest.mark.parametrize(
    ("filename", "content", "mode", "message"),
    [
        pytest.param(
            "../escape.txt",
            b"x",
            None,
            "unsafe entry",
            id="parent-traversal",
        ),
        pytest.param("/absolute.txt", b"x", None, "unsafe entry", id="absolute"),
        pytest.param("dir\\file.txt", b"x", None, "unsafe entry", id="backslash"),
        pytest.param("C:/file.txt", b"x", None, "unsafe entry", id="drive-letter"),
        pytest.param("dir//file.txt", b"x", None, "unsafe entry", id="empty-segment"),
        pytest.param("./file.txt", b"x", None, "unsafe entry", id="dot-segment"),
        pytest.param(
            "link.txt",
            b"target",
            stat.S_IFLNK | 0o777,
            "unsafe entry",
            id="symlink-entry",
        ),
    ],
)
def test_runtime_archive_rejects_unsafe_entries_table_driven(
    tmp_path, filename, content, mode, message
):
    archive_path = tmp_path / "unsafe.zip"
    with zipfile.ZipFile(archive_path, "w") as archive:
        info = zipfile.ZipInfo(filename)
        if mode is not None:
            info.external_attr = mode << 16
        archive.writestr(info, content)

    with pytest.raises(ValueError, match=message):
        app_build.read_runtime_archive(archive_path)


def test_runtime_archive_rejects_duplicates_empty_and_invalid_archives(tmp_path):
    duplicate_path = tmp_path / "duplicate.zip"
    with zipfile.ZipFile(duplicate_path, "w") as archive:
        archive.writestr("a.txt", b"one")
        with pytest.warns(UserWarning, match="Duplicate name"):
            archive.writestr("a.txt", b"two")
    with pytest.raises(ValueError, match="repeats an entry"):
        app_build.read_runtime_archive(duplicate_path)

    empty_path = tmp_path / "empty.zip"
    with zipfile.ZipFile(empty_path, "w"):
        pass
    with pytest.raises(ValueError, match="runtime archive is empty"):
        app_build.read_runtime_archive(empty_path)

    invalid_path = tmp_path / "invalid.zip"
    invalid_path.write_bytes(b"not a zip")
    with pytest.raises(ValueError, match="not a valid zip"):
        app_build.read_runtime_archive(invalid_path)

    valid_path = tmp_path / "valid.zip"
    with zipfile.ZipFile(valid_path, "w") as archive:
        archive.writestr("dir/", b"")
        archive.writestr("dir/file.txt", b"content")
    assert app_build.read_runtime_archive(valid_path) == [
        (Path("dir/file.txt"), b"content")
    ]


def test_stage_runtime_assets_table_driven_paths_and_errors(tmp_path, monkeypatch):
    apps_root = tmp_path / "apps"
    app_dir = apps_root / "app-a"
    (app_dir / "scripts").mkdir(parents=True)
    (app_dir / "scripts/helper.lua").write_bytes(b"relative helper")
    source_root = tmp_path / "source-root"
    (source_root / "bundle").mkdir(parents=True)
    (source_root / "bundle/runtime.zip").write_bytes(b"archive")
    outside = tmp_path / "outside.lua"
    outside.write_bytes(b"secret")
    (app_dir / "escape.lua").symlink_to(outside)
    monkeypatch.setattr(app_build, "APPS_ROOT", apps_root)
    staged = tmp_path / "staged"
    staged.mkdir()
    component_info = component("app-a", release=True, install="binary")

    assets = [
        {
            "source": "scripts/helper.lua",
            "install": "app-a/helper.lua",
            "env": "APP_A_HELPER",
        },
        {
            "source": "{superbuild}/bundle/runtime.zip",
            "install": "app-a/runtime",
            "env": "APP_A_RUNTIME",
            "archive": True,
        },
    ]
    staged_files = app_build.stage_runtime_assets(
        "app-a",
        "intel13",
        {**component_info, "runtime_assets": assets},
        staged,
        {"superbuild": source_root},
    )
    assert [path.name for path in staged_files] == [
        "app-a-intel13-runtime-app-a-helper.lua",
        "app-a-intel13-runtime-runtime.zip",
    ]
    assert staged_files[0].read_bytes() == b"relative helper"
    assert staged_files[1].read_bytes() == b"archive"

    failing_assets = [
        (
            {"source": "missing.lua", "install": "app-a/missing.lua", "env": "APP_A_MISSING"},
            "missing runtime asset",
        ),
        (
            {"source": "escape.lua", "install": "app-a/escape.lua", "env": "APP_A_ESCAPE"},
            "missing runtime asset",
        ),
        (
            {"source": str(outside), "install": "app-a/outside.lua", "env": "APP_A_OUTSIDE"},
            "missing runtime asset",
        ),
    ]
    for asset, message in failing_assets:
        with pytest.raises(FileNotFoundError, match=message):
            app_build.stage_runtime_assets(
                "app-a",
                "intel13",
                {**component_info, "runtime_assets": [asset]},
                staged,
                {},
            )


@pytest.mark.parametrize(
    ("state", "identifier", "cpu", "message"),
    [
        pytest.param(
            manifest(component("app-a", release=True, test_target="test")),
            "missing",
            "native",
            "unknown component 'missing'",
            id="unknown-component",
        ),
        pytest.param(
            manifest(component("shared", release=False)),
            "shared",
            "native",
            "shared is a shared contract with no standalone build target",
            id="shared-contract-no-target",
        ),
        pytest.param(
            manifest(component("app-a", release=True, install="binary", test_target="test")),
            "app-a",
            "mystery",
            "unknown CPU target 'mystery'",
            id="unknown-cpu",
        ),
        pytest.param(
            manifest(
                {
                    **component("js-app", release=True, test_target="test"),
                    "language": "javascript",
                }
            ),
            "js-app",
            "native",
            "no standalone build adapter for js-app",
            id="javascript-adapter-required",
        ),
    ],
)
def test_build_component_table_driven_errors(state, identifier, cpu, message):
    with pytest.raises(ValueError, match=message):
        app_build.build_component(identifier, cpu, state)


@pytest.mark.parametrize(
    ("state", "identifier", "message"),
    [
        pytest.param(
            manifest(component("app-a", release=True, test_target="test")),
            "missing",
            "unknown component 'missing'",
            id="unknown-component",
        ),
        pytest.param(
            manifest(component("app-a", release=True)),
            "app-a",
            "app-a has no test target in the release manifest",
            id="no-test-target",
        ),
    ],
)
def test_test_component_table_driven_errors(state, identifier, message):
    with pytest.raises(ValueError, match=message):
        app_build.test_component(identifier, "native", state)


def test_test_component_javascript_tests_table_driven(tmp_path, monkeypatch):
    app_dir = tmp_path / "js-app"
    tests_dir = app_dir / "tests"
    tests_dir.mkdir(parents=True)
    (tests_dir / "b.test.mjs").write_text("", encoding="utf-8")
    (tests_dir / "a.test.mjs").write_text("", encoding="utf-8")
    monkeypatch.setattr(app_build, "APPS_ROOT", tmp_path)
    state = manifest(
        {
            **component("js-app", release=True, test_target="test"),
            "language": "javascript",
        }
    )
    calls = []

    def fake_run(command, *, cwd, env, check):
        calls.append((command, cwd, env, check))

    monkeypatch.setattr(app_build.subprocess, "run", fake_run)

    with pytest.raises(ValueError, match="js-app has no Node test files"):
        empty_state = manifest(
            {
                **component("empty-js-app", release=True, test_target="test"),
                "language": "javascript",
                "path": "empty-js-app",
            }
        )
        (tmp_path / "empty-js-app" / "tests").mkdir(parents=True)
        app_build.test_component("empty-js-app", "native", empty_state)

    app_build.test_component("js-app", "native", state)

    command, cwd, env, check = calls[0]
    assert command == [
        "node",
        "--test",
        str(tests_dir / "a.test.mjs"),
        str(tests_dir / "b.test.mjs"),
    ]
    assert cwd == app_build.REPO_ROOT
    assert env["WATCHLIST_OPENAPI_SPEC"] == str(tmp_path / "watchlistd/openapi.yaml")
    assert check is True


def test_selected_cli_runs_builds_and_tests_in_plan_order(monkeypatch):
    state = manifest(component("app-a", release=True, test_target="test"))
    build_calls = []
    test_calls = []

    def fake_build(identifier, cpu, manifest_value, *, include_dependency_notices=False):
        build_calls.append((identifier, cpu, include_dependency_notices))

    def fake_test(identifier, cpu, manifest_value):
        test_calls.append((identifier, cpu))

    monkeypatch.setattr(app_build, "load_manifest", lambda: state)
    monkeypatch.setattr(app_build, "_load_revision_manifest", lambda _ref: state)
    monkeypatch.setattr(
        app_build,
        "release_plan",
        lambda _base, _head: {
            "build_components": ["app-b", "app-a"],
            "test_components": ["lib", "app-b", "app-a"],
        },
    )
    monkeypatch.setattr(app_build, "build_component", fake_build)
    monkeypatch.setattr(app_build, "test_component", fake_test)

    assert app_build.main(["build-selected", "--base", "HEAD", "--cpu", "intel13"]) == 0
    assert app_build.main(["test-selected", "--base", "HEAD", "--cpu", "intel13"]) == 0

    assert build_calls == [
        ("app-b", "intel13", True),
        ("app-a", "intel13", True),
    ]
    assert test_calls == [
        ("lib", "intel13"),
        ("app-b", "intel13"),
        ("app-a", "intel13"),
    ]


def test_run_component_gates_dotfiles_sync_consumers(monkeypatch):
    state = manifest(
        {
            **component("sync-app", release=True, install="binary"),
            "env_requirements": [
                {"name": "DOTFILES_SYNC_REPO", "source": "installer"}
            ],
        }
    )
    binary = Path("/tmp/stage/sync-app-native-sync-app")
    calls = []

    monkeypatch.setattr(
        app_build,
        "build_component",
        lambda _identifier, _cpu, _manifest: [binary],
    )
    monkeypatch.setenv("DOTFILES_SYNC_REPO", "/tmp/synthetic-sync")

    def fake_run(arguments, *, cwd, env, check):
        calls.append((arguments, cwd, env, check))
        return app_build.subprocess.CompletedProcess(arguments, 0)

    monkeypatch.setattr(app_build.subprocess, "run", fake_run)

    assert app_build.run_component("sync-app", "native", state, ["--flag"]) == 0
    assert len(calls) == 2
    gate_arguments, _gate_cwd, gate_env, gate_check = calls[0]
    assert gate_arguments[0] == sys.executable
    assert gate_arguments[1].endswith("scripts/dotfiles_sync_gate.py")
    assert gate_arguments[2:] == ["--app", "sync-app"]
    assert gate_env["DOTFILES_SYNC_REPO"] == "/tmp/synthetic-sync"
    assert gate_check is False
    assert calls[1][0] == [str(binary), "--flag"]

    calls.clear()

    def failing_gate(arguments, *, cwd, env, check):
        calls.append((arguments, cwd, env, check))
        return app_build.subprocess.CompletedProcess(arguments, 1)

    monkeypatch.setattr(app_build.subprocess, "run", failing_gate)
    assert app_build.run_component("sync-app", "native", state, []) == 1
    assert len(calls) == 1
    assert calls[0][0][1].endswith("scripts/dotfiles_sync_gate.py")


def test_run_component_preserves_existing_runtime_environment(monkeypatch):
    state = manifest(
        {
            **component("app-a", release=True, install="binary", test_target="test"),
            "runtime_assets": [
                {
                    "source": "helper.lua",
                    "install": "app-a/helper.lua",
                    "env": "APP_A_HELPER",
                }
            ],
        }
    )
    state["cpu_targets"]["intel13"] = {
        "cxx": "raptorlake",
        "rust": "raptorlake",
        "goamd64": "v3",
    }
    binary = Path("/tmp/stage/app-a-intel13-app-a")
    runtime_asset = Path("/tmp/stage/app-a-intel13-runtime-app-a-helper.lua")
    captured = {}

    monkeypatch.setattr(
        app_build,
        "build_component",
        lambda _identifier, _cpu, _manifest: [binary, runtime_asset],
    )
    monkeypatch.setenv("APP_A_HELPER", "/already/configured/helper.lua")

    def fake_run(arguments, *, cwd, env, check):
        captured.update(arguments=arguments, cwd=cwd, env=env, check=check)
        return app_build.subprocess.CompletedProcess(arguments, 0)

    monkeypatch.setattr(app_build.subprocess, "run", fake_run)

    assert app_build.run_component("app-a", "intel13", state, ["--flag"]) == 0
    assert captured["arguments"] == [str(binary), "--flag"]
    assert captured["env"]["APP_A_HELPER"] == "/already/configured/helper.lua"
    assert captured["env"]["PATH"].startswith(str(binary.parent))
    assert captured["check"] is False


def test_stage_component_licenses_table_driven_missing_file(tmp_path, monkeypatch):
    monkeypatch.setattr(app_build, "APPS_ROOT", tmp_path)
    state = manifest(
        {
            **component("app-a", release=True),
            "license_files": ["LICENSES/missing.txt"],
        }
    )
    assert not (tmp_path / "LICENSES/missing.txt").exists()

    with pytest.raises(FileNotFoundError, match="missing declared license text"):
        app_build.stage_component_licenses("app-a", "intel13", state, tmp_path / "staged")
