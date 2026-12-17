import subprocess
from pathlib import Path

import yaml


APP_ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = APP_ROOT / ".github/workflows/release.yml"
COMMON_QT_WORKFLOW = APP_ROOT / ".github/workflows/common-qt-ci.yml"


def test_release_workflow_only_runs_for_release_version_or_manifest_changes():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    push = workflow.get("on", workflow.get(True, {})).get("push", {})

    assert push.get("branches") == ["main"]
    paths = push.get("paths", [])
    assert "release-components.json" in paths
    assert "**/VERSION" in paths
    assert "installer/**" in paths
    assert "everything-search/**" in paths
    assert "cliphist-gui/**" in paths
    checks = workflow["jobs"]["checks"]
    assert "checks" in workflow["jobs"]["publish"]["needs"]
    assert any(
        "unittest discover -s installer/tests" in step.get("run", "")
        for step in checks["steps"]
    )


def test_release_checks_cover_symlink_setup_and_plasmoid_contracts():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))

    for event_name in ("push", "pull_request"):
        paths = events[event_name]["paths"]
        assert "scripts/setup_symlinks.py" in paths
        assert "tests/python/test_setup_symlinks.py" in paths
        assert "scripts/collect_snapshot_artifacts.py" in paths
        assert "tests/python/test_snapshot_artifacts.py" in paths
        assert "cliphist-gui/**" in paths
        assert "musicplayer/plasmoids/**" in paths
        assert "rclone-go/plasmoids/**" in paths
    checks = workflow["jobs"]["checks"]
    run_step = next(
        step["run"]
        for step in checks["steps"]
        if "tests/python/test_setup_symlinks.py" in step.get("run", "")
    )
    assert "tests/python/test_apps_plasma_metadata.py" in run_step
    assert "tests/python/test_mytoolbox_plasmoid_contract.py" in run_step
    assert "installer/tests" in next(
        step["run"] for step in checks["steps"] if "unittest discover" in step.get("run", "")
    )


def test_search_cli_is_installed_in_release_build_and_test_containers():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    for job_name, step_name in (
        ("build", "Install app build toolchains and system libraries"),
        ("test", "Install app test toolchains and system libraries"),
    ):
        install_step = next(
            step
            for step in workflow["jobs"][job_name]["steps"]
            if step.get("name") == step_name
        )
        command = " ".join(
            line.strip().removesuffix("\\")
            for line in install_step["run"].splitlines()
        )
        assert " fd " in f" {command} "


def test_installer_package_build_uses_cache_and_refreshes_its_vcs_checkout():
    makefile = (APP_ROOT / "Makefile").read_text(encoding="utf-8")
    target = makefile.split("install-commonui-installer:", 1)[1].split("\n\n", 1)[0]

    assert 'cache_dir="$${XDG_CACHE_HOME:-$${HOME}/.cache}/commonui-installer"' in target
    assert 'install -m644 installer/PKGBUILD "$$cache_dir/PKGBUILD"' in target
    assert 'cd "$$cache_dir"' in target
    assert "makepkg -Csi --needed" in target


def test_source_only_version_changes_still_run_their_selected_tests():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    jobs = workflow["jobs"]
    for job, output in (("build", "components"), ("test", "test_components")):
        condition = jobs[job]["if"]
        assert "github.event_name == 'push'" in condition
        assert "github.event_name == 'workflow_dispatch'" in condition
        assert "inputs.full_validation" in condition
        assert f"needs.plan.outputs.{output} != '[]'" in condition
    assert "needs.build.result == 'success'" in jobs["publish"]["if"]
    assert "test" not in jobs["publish"]["needs"]
    assert "test" in jobs["record_test_status"]["needs"]
    test_status_condition = jobs["record_test_status"]["if"]
    assert "needs.test.result == 'failure'" in test_status_condition
    assert "needs.test.result == 'success'" in test_status_condition
    assert "needs.test.result == 'skipped'" in test_status_condition
    assert "needs.publish.result == 'success'" in test_status_condition
    assert "needs.publish.result == 'skipped'" not in test_status_condition
    record_script = next(
        step["run"]
        for step in jobs["record_test_status"]["steps"]
        if step.get("name") == "Record the test result for this release"
    )
    assert "scripts/app_release_status.py" in record_script

    for job_name in ("build", "test"):
        safe_directory = next(
            step
            for step in jobs[job_name]["steps"]
            if step.get("name") == "Ensure the release base commit is available"
        )
        assert 'git config --global --add safe.directory "$GITHUB_WORKSPACE"' in safe_directory["run"]


def test_manual_full_validation_selects_every_component_without_publishing():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))

    assert events["workflow_dispatch"]["inputs"]["full_validation"]["type"] == "boolean"
    assert events["workflow_dispatch"]["inputs"]["full_validation"]["default"] is True
    plan = next(step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan")
    assert "inputs.full_validation ||" in plan["env"]["BEFORE"]
    assert "&& 'INITIAL'" in plan["env"]["BEFORE"]
    assert "github.event_name == 'push'" in workflow["jobs"]["publish"]["if"]


def test_full_validation_commit_marker_runs_all_components_without_publishing():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    plan = next(step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan")

    assert "contains(github.event.head_commit.message, '[full-validation]')" in plan["env"]["BEFORE"]
    assert "!contains(github.event.head_commit.message, '[full-validation]')" in workflow["jobs"]["publish"]["if"]
    assert "needs.publish.result == 'success'" in workflow["jobs"]["record_test_status"]["if"]


def test_full_release_commit_marker_runs_all_components_and_publishes():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    plan = next(step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan")
    publish = workflow["jobs"]["publish"]["if"]

    assert "contains(github.event.head_commit.message, '[full-release]')" in plan["env"]["BEFORE"]
    assert "github.event_name == 'push'" in publish
    assert "[full-release]" not in publish


def test_complete_style_debugger_galleries_trigger_shared_parity_ci():
    workflow = yaml.safe_load(COMMON_QT_WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))

    for event in ("push", "pull_request"):
        paths = events[event]["paths"]
        assert "style-debugger/**" in paths
        assert "style-debugger-py/**" in paths
        assert "style-debugger-rust/**" not in paths
        assert "style-debugger-rust-slint/**" not in paths
        assert "style-debugger-wails/**" not in paths


def test_ci_stages_uploadable_artifacts_outside_hidden_build_directories():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    build = workflow["jobs"]["build"]
    build_step = next(
        step
        for step in build["steps"]
        if step.get("name", "").startswith("Build selected apps")
    )
    upload_step = next(
        step for step in build["steps"] if step.get("uses", "").startswith("actions/upload-artifact")
    )

    assert build_step["env"]["APP_ARTIFACTS_ROOT"] == "${{ runner.temp }}/dotfiles-app-artifacts"
    assert "${{ runner.temp }}/dotfiles-app-artifacts/${{ matrix.cpu }}" == upload_step["with"]["path"]


def test_snapshot_render_failures_collect_and_upload_all_comparison_files():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    test_steps = workflow["jobs"]["test"]["steps"]
    collect = next(step for step in test_steps if step.get("name") == "Collect snapshot failures")
    upload = next(step for step in test_steps if step.get("name") == "Upload failed snapshot comparisons")

    assert '"$RUNNER_TEMP/dotfiles-snapshot-tmp"' in collect["run"]
    assert '"$RUNNER_TEMP/dotfiles-apps-build"' in collect["run"]
    assert "scripts/collect_snapshot_artifacts.py" in collect["run"]
    assert upload["with"]["path"] == ".snapshot-failures/"
    assert upload["with"]["if-no-files-found"] == "error"
    assert upload["with"]["include-hidden-files"] is True
    assert upload["with"]["name"] == (
        "snapshot-failure-images-${{ github.run_id }}-${{ matrix.name }}"
    )

    extended = yaml.safe_load((WORKFLOW.parent / "common-qt-ci.yml").read_text(encoding="utf-8"))
    qml_steps = extended["jobs"]["qml-snapshots"]["steps"]
    qml_detect = next(step for step in qml_steps if step.get("name") == "Detect QML snapshot failures")
    qml_upload = next(step for step in qml_steps if step.get("name") == "Upload QML snapshot differences")
    assert "commonui-snapshot-*" in qml_detect["run"]
    assert "commonui-item-diff-*" in qml_detect["run"]
    assert "-name actual.png" not in qml_detect["run"]
    assert "commonui-snapshot-*" in qml_upload["with"]["path"]
    assert "commonui-item-diff-*" in qml_upload["with"]["path"]


def test_published_release_reruns_verify_the_complete_asset_inventory():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    publish_script = next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the component release"
    )

    assert "verify_release_assets()" in publish_script
    assert publish_script.count("verify_release_assets") == 3
    assert publish_script.index('if [[ "$draft" == false ]]; then') < publish_script.index(
        '[[ "$(git rev-parse \'FETCH_HEAD^{commit}\')" == "$GITHUB_SHA" ]]'
    )


def test_release_assets_omit_license_docs():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    publish_script = next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the component release"
    )
    assert "! -name '*-license-*'" in publish_script
    assert "strip_license_assets" not in workflow["jobs"]


def test_release_api_creates_new_tag_at_the_built_commit():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    publish_script = next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the component release"
    )

    assert 'gh release create "$tag" --draft --target "$GITHUB_SHA"' in publish_script
    assert 'git push origin "$GITHUB_SHA:refs/tags/$tag"' not in publish_script
    assert 'echo "$tag has a release but no matching git tag"' in publish_script
    assert '[[ "$(git rev-parse \'FETCH_HEAD^{commit}\')" == "$GITHUB_SHA" ]]' in publish_script


def test_only_the_app_workflow_publishes_releases_on_main():
    workflow_dir = WORKFLOW.parent
    tracked_paths = subprocess.run(
        ["git", "ls-files", "--cached", "--others", "--exclude-standard"],
        cwd=APP_ROOT,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.splitlines()
    nested_workflows = []
    for path in tracked_paths:
        parts = path.split("/")
        if path.endswith(".yml") and any(
            parts[index : index + 2] == [".github", "workflows"]
            for index in range(1, len(parts) - 2)
        ):
            nested_workflows.append(path)
    assert not nested_workflows
    extended = yaml.safe_load((workflow_dir / "common-qt-ci.yml").read_text())
    extended_events = extended.get("on", extended.get(True, {}))
    assert set(extended_events) == {"workflow_dispatch", "workflow_run", "push", "pull_request"}
    assert "libs/common-qt/**" in extended_events["push"]["paths"]
    assert "tests/python/test_release_workflow.py" in extended_events["push"]["paths"]
    assert "style-debugger/**" in extended_events["push"]["paths"]
    assert "style-debugger-py/**" in extended_events["push"]["paths"]
    assert "style-debugger/**" in extended_events["pull_request"]["paths"]
    assert "style-debugger-py/**" in extended_events["pull_request"]["paths"]
    for job in extended["jobs"].values():
        assert "github.event.workflow_run.conclusion == 'success'" in job["if"]
        assert "secrets.GHCR_TOKEN || secrets.GITHUB_TOKEN" in job["container"]["credentials"]["password"]

    image = yaml.safe_load((workflow_dir / "common-qt-image.yml").read_text())
    image_events = image.get("on", image.get(True, {}))
    assert set(image_events) == {"push", "workflow_dispatch"}
    assert ".github/docker/common-qt/**" in image_events["push"]["paths"]
    login = next(
        step for step in image["jobs"]["publish"]["steps"] if step.get("name") == "Log in to GHCR"
    )
    assert "vars.GHCR_USERNAME" in login["with"]["username"]
    assert "secrets.GHCR_TOKEN" in login["with"]["password"]
    workflow = yaml.safe_load(WORKFLOW.read_text())
    assert workflow["permissions"] == {"contents": "read"}
    assert workflow["jobs"]["publish"]["permissions"] == {"contents": "write"}



def test_ci_build_and_test_jobs_use_the_dynamic_memory_budget():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    expected_steps = {
        "build": "Build selected apps for",
        "test": "Test selected apps on the runner CPU",
    }
    pinned_knobs = (
        "BUILD_JOBS",
        "CMAKE_BUILD_PARALLEL_LEVEL",
        "PARALLEL",
        "RAM_BUILD_JOBS",
        "BUILD_RAM_BUDGET_MB",
    )
    for job_name, step_name in expected_steps.items():
        job = workflow["jobs"][job_name]
        step = next(
            step
            for step in job["steps"]
            if step.get("name", "").startswith(step_name)
        )
        for environment in (job.get("env", {}), step["env"]):
            for knob in pinned_knobs:
                assert knob not in environment
        assert step["env"]["RAM_BUILD"] == "0"
        assert step["env"]["CI"] == "true"


def test_ci_test_job_shards_selected_components_into_separate_jobs():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    plan_job = workflow["jobs"]["plan"]
    plan_step = next(step for step in plan_job["steps"] if step.get("id") == "plan")
    test_job = workflow["jobs"]["test"]

    assert plan_job["outputs"]["test_matrix"] == "${{ steps.plan.outputs.test_matrix }}"
    assert 'print("test_matrix="' in plan_step["run"]
    assert test_job["strategy"]["fail-fast"] is False
    assert test_job["strategy"]["matrix"]["include"] == (
        "${{ fromJSON(needs.plan.outputs.test_matrix) }}"
    )
    test_step = next(
        step
        for step in test_job["steps"]
        if step.get("name", "").startswith("Test selected apps on the runner CPU")
    )
    assert test_step["env"]["COMPONENTS"] == "${{ matrix.components }}"
    assert "scripts/app_build.py test --app" in test_step["run"]
    assert "make release-test" not in test_step["run"]


def test_ci_installs_the_package_manager_used_by_the_wails_frontend():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    for job_name in ("build", "test"):
        install_step = next(
            step
            for step in workflow["jobs"][job_name]["steps"]
            if step.get("name", "").startswith("Install app")
        )
        assert "nodejs npm pnpm" in install_step["run"]


def test_ci_prefers_qt6_tools_for_qml_tests():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    for job_name in ("build", "test"):
        steps = workflow["jobs"][job_name]["steps"]
        qt_path = next(step for step in steps if step.get("name") == "Prefer Qt 6 tools")
        assert "/usr/lib/qt6/bin" in qt_path["run"]


def test_musicplayer_qml_tests_install_their_plasma_runtime_modules():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    install_step = next(
        step
        for step in workflow["jobs"]["test"]["steps"]
        if step.get("name") == "Install app test toolchains and system libraries"
    )

    assert "plasma-workspace plasma5support" in install_step["run"]


def test_ci_installs_the_wails_v3_gtk_and_webkit_backend():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    for job_name in ("build", "test"):
        install_step = next(
            step
            for step in workflow["jobs"][job_name]["steps"]
            if step.get("name", "").startswith("Install app")
        )
        assert "gtk4 webkitgtk-6.0" in install_step["run"]


def test_ci_installs_a_pinned_cargo_about_only_for_rust_release_components():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    build_steps = workflow["jobs"]["build"]["steps"]
    license_step = next(
        step
        for step in build_steps
        if step.get("name") == "Install cargo-about for Rust dependency notices"
    )

    assert "cargo-about --version 0.9.3 --locked --features cli" in license_step["run"]
    assert "style-debugger-rust-slint" in license_step["if"]
    test_names = {step.get("name") for step in workflow["jobs"]["test"]["steps"]}
    assert "Install cargo-about for Rust dependency notices" not in test_names
