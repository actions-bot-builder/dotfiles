import importlib.util
import json
import subprocess
import sys
from pathlib import Path

import pytest
import yaml


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts/gen-release-automation.py"
MANIFEST = APP_ROOT / "release-components.json"
DEPENDENCIES = APP_ROOT / "release-build-dependencies.json"
WORKFLOW = APP_ROOT / ".github/workflows/release.yml"
SAFECXX_WORKFLOW = APP_ROOT / ".github/workflows/safecxx.yml"
CMAKE = APP_ROOT / "CMakeLists.txt"
NATIVE_CPP_APPS = APP_ROOT / "make/native-cpp-apps.mk"
DOCS = APP_ROOT / "docs/build-dependencies.md"

SPEC = importlib.util.spec_from_file_location("gen_release_automation", SCRIPT)
assert SPEC and SPEC.loader
generator = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = generator
SPEC.loader.exec_module(generator)


def test_component_paths_collapse_to_owned_watch_globs():
    assert generator.component_watch_path("libs/common-qt") == "libs/**"
    assert generator.component_watch_path("libs/design-tokens") == "libs/**"
    assert (
        generator.component_watch_path("userscripts/libs/watchlist-api.js")
        == "userscripts/**"
    )
    assert (
        generator.component_watch_path("rclone-go/mytoolbox")
        == "rclone-go/mytoolbox/**"
    )
    assert (
        generator.component_watch_path("kwin-plugins/thumbnailaside")
        == "kwin-plugins/thumbnailaside/**"
    )
    assert generator.component_watch_path("watchlistd") == "watchlistd/**"


def test_release_paths_include_every_manifest_component_and_its_inputs():
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    paths = generator.release_paths(manifest)

    assert len(paths) == len(set(paths))
    for component in manifest["components"]:
        expected = generator.component_watch_path(component["path"])
        assert expected in paths, component["id"]
    for fixed in (
        "release-components.json",
        "release-build-dependencies.json",
        "scripts/gen-release-automation.py",
        "docs/build-dependencies.md",
    ):
        assert fixed in paths


def test_validate_rejects_missing_and_stale_component_rows():
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    dependencies = json.loads(DEPENDENCIES.read_text(encoding="utf-8"))

    missing = json.loads(json.dumps(dependencies))
    missing["components"].pop("mymedia")
    with pytest.raises(SystemExit, match="missing component rows: mymedia"):
        generator.validate(manifest, missing)

    stale = json.loads(json.dumps(dependencies))
    stale["components"]["removed-app"] = {
        "groups": ["go"],
        "runtime": "stale",
    }
    with pytest.raises(SystemExit, match="stale component rows: removed-app"):
        generator.validate(manifest, stale)


def test_validate_rejects_duplicate_packages_and_unknown_groups():
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    dependencies = json.loads(DEPENDENCIES.read_text(encoding="utf-8"))

    duplicate = json.loads(json.dumps(dependencies))
    duplicate["package_groups"][1]["packages"].append("git")
    with pytest.raises(SystemExit, match="package git appears in both"):
        generator.validate(manifest, duplicate)

    unknown = json.loads(json.dumps(dependencies))
    unknown["components"]["mymedia"]["groups"].append("missing-group")
    with pytest.raises(SystemExit, match="unknown package groups: missing-group"):
        generator.validate(manifest, unknown)


def test_package_blocks_cover_groups_extras_and_test_packages():
    dependencies = json.loads(DEPENDENCIES.read_text(encoding="utf-8"))
    build = generator.release_packages(dependencies, test=False)
    test = generator.release_packages(dependencies, test=True)

    group_packages = {
        package
        for group in dependencies["package_groups"]
        for package in group["packages"]
    }
    assert "base-devel" not in build
    assert set(dependencies["workflow"]["container_provided"]).isdisjoint(build)
    assert set(build) == (group_packages - {"base-devel"}) | set(
        dependencies["workflow"]["shared_extra"]
    )
    assert set(test) == set(build) | set(dependencies["workflow"]["test_extra"])
    assert len(build) == len(set(build))
    assert len(test) == len(set(test))


def test_replace_region_requires_expected_markers():
    text = "prefix\n  # BEGIN GENERATED: demo (x)\n  old\n  # END GENERATED: demo\nsuffix\n"

    updated = generator._replace_region(
        text,
        "demo",
        lambda *, indent: f"{indent}# BEGIN GENERATED: demo (x)\n{indent}new\n{indent}# END GENERATED: demo",
        expected_count=1,
    )

    assert "old" not in updated
    assert "  new\n" in updated
    with pytest.raises(SystemExit, match="expected 2 generated region"):
        generator._replace_region(
            updated,
            "demo",
            lambda *, indent: "",
            expected_count=2,
        )


def test_native_cpp_apps_follow_the_manifest_into_make_and_cmake():
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    expected = {
        "audio-editor",
        "cliphist-gui",
        "everything-search-gui",
        "gitgui",
        "kanata-viewer",
        "musicplayer",
        "mymedia",
        "osd-overlay",
        "pie_menu",
        "prompter",
        "soundboard",
        "style-debugger",
        "yek-prompt",
        "zettelkasten-app",
    }
    assert set(generator.native_cpp_apps(manifest)) == expected
    assert NATIVE_CPP_APPS.read_text(encoding="utf-8") == generator.render_native_cpp_apps(
        manifest
    )
    for app in expected:
        assert f"\t{app}" in NATIVE_CPP_APPS.read_text(encoding="utf-8")
        assert f"add_subdirectory({app})" in CMAKE.read_text(encoding="utf-8")
    assert CMAKE.read_text(encoding="utf-8") == generator.render_cmake(
        manifest, CMAKE.read_text(encoding="utf-8")
    )

    updated = json.loads(json.dumps(manifest))
    updated["components"].append(
        {
            "id": "new-cpp-app",
            "version": "v0.0.1",
            "release": True,
            "language": "cpp",
            "path": "nested/new-cpp-app",
            "superbuild": True,
        }
    )
    assert "new-cpp-app" in generator.native_cpp_apps(updated)
    assert "\tnew-cpp-app" in generator.render_native_cpp_apps(updated)
    assert "add_subdirectory(nested/new-cpp-app)" in generator.render_cmake_apps(updated)
    assert '"nested/new-cpp-app/**"' in generator.render_safecxx_paths(updated)


def test_safecxx_workflow_paths_cover_native_cpp_apps():
    workflow = yaml.safe_load(SAFECXX_WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    paths = events["push"]["paths"]

    assert paths == events["pull_request"]["paths"]
    assert len(paths) == len(set(paths))
    for app in generator.native_cpp_apps(manifest):
        assert f"{app}/**" in paths, app
    for required in (
        ".github/workflows/safecxx.yml",
        "CMakeLists.txt",
        "cmake/**",
        "make/native-cpp-apps.mk",
        "release-components.json",
        "scripts/gen-release-automation.py",
        "scripts/safecxx-check.py",
        "libs/**",
    ):
        assert required in paths, required
    assert SAFECXX_WORKFLOW.read_text(encoding="utf-8") == generator.render_safecxx_workflow(
        SAFECXX_WORKFLOW.read_text(encoding="utf-8"), manifest
    )


def test_generated_workflow_package_lists_match_the_dependency_source():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    dependencies = json.loads(DEPENDENCIES.read_text(encoding="utf-8"))
    for job_name, step_name, expected in (
        (
            "build",
            "Install app build toolchains and system libraries",
            generator.release_packages(dependencies, test=False),
        ),
        (
            "test",
            "Install app test toolchains and system libraries",
            generator.release_packages(dependencies, test=True),
        ),
    ):
        step = next(
            step
            for step in workflow["jobs"][job_name]["steps"]
            if step.get("name") == step_name
        )
        run = step["run"]
        assert "# BEGIN GENERATED: " in run
        block = run.split("pacman -Syu --noconfirm --needed \\", 1)[1]
        lines = []
        for line in block.splitlines():
            stripped = line.strip()
            if stripped.startswith("#"):
                break
            lines.append(stripped.removesuffix("\\").strip())
        assert set(" ".join(lines).split()) == set(expected)


def test_generated_workflow_paths_cover_every_manifest_component():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))

    push_paths = events["push"]["paths"]
    assert push_paths == events["pull_request"]["paths"]
    assert len(push_paths) == len(set(push_paths))
    for component in manifest["components"]:
        watch_path = generator.component_watch_path(component["path"])
        assert watch_path in push_paths, component["id"]
    for required in (
        "CMakeLists.txt",
        "release-components.json",
        "release-build-dependencies.json",
        "scripts/gen-cmake-sources.py",
        "scripts/gen-cpp-json-fields.py",
        "scripts/gen-release-automation.py",
        "scripts/gen-repo-map.py",
        "docs/build-dependencies.md",
        "tests/python/test_gen_cmake_sources.py",
        "tests/python/test_gen_release_automation.py",
    ):
        assert required in push_paths


def test_generated_dependency_docs_cover_groups_and_components():
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    dependencies = json.loads(DEPENDENCIES.read_text(encoding="utf-8"))
    docs = DOCS.read_text(encoding="utf-8")

    assert docs.startswith("<!-- Generated by scripts/gen-release-automation.py")
    for group in dependencies["package_groups"]:
        assert f"| `{group['name']}` |" in docs
        for package in group["packages"]:
            assert package in docs
    for component in manifest["components"]:
        assert f"| `{component['id']}` |" in docs
        row = dependencies["components"][component["id"]]
        for group in row["groups"]:
            assert f"`{group}`" in docs
    # Generated output is deterministic and matches the checked-in file.
    assert docs == generator.render_docs(manifest, dependencies)


def test_committed_release_automation_is_current():
    result = subprocess.run(
        [sys.executable, str(SCRIPT), "--check"],
        cwd=APP_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0, result.stderr
