from pathlib import Path

import yaml


ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = ROOT / ".github/workflows/userscripts-release.yml"
RELEASE_WORKFLOW = ROOT / ".github/workflows/release.yml"


def load_workflow(path: Path) -> dict:
    return yaml.safe_load(path.read_text(encoding="utf-8"))


def test_release_workflow_runs_for_userscript_and_library_changes():
    workflow = load_workflow(WORKFLOW)
    events = workflow.get("on", workflow.get(True, {}))

    for event_name in ("push", "pull_request"):
        paths = events[event_name]["paths"]
        assert "userscripts/**" in paths
        assert "watchers/chrome-media-extension/**" in paths
        assert "watchers/tests/**" in paths
        assert "watchers/src/userscripts_update.rs" in paths
        assert "watchers/Cargo.lock" in paths
        assert "tests/python/test_bundle_userscripts.py" in paths
        assert "tests/python/test_userscripts_release_workflow.py" in paths


def test_rolling_release_requires_userscript_and_library_tests_before_publish():
    workflow = load_workflow(WORKFLOW)
    jobs = workflow["jobs"]

    test_build = jobs["test_build"]
    assert not test_build.get("continue-on-error", False)
    assert any(
        step.get("uses") == "actions-rust-lang/setup-rust-toolchain@v1"
        for step in test_build["steps"]
    )
    assert any(
        step.get("name") == "Install Watchers Rust test dependencies"
        for step in test_build["steps"]
    )
    run_steps = [
        step.get("run", "")
        for step in test_build["steps"]
        if isinstance(step, dict)
    ]
    assert "make test-userscripts" in run_steps
    assert any("make build APP=userscripts" in step for step in run_steps)

    makefile = (ROOT / "Makefile").read_text(encoding="utf-8")
    test_target = makefile.split("\ntest-userscripts:\n", maxsplit=1)[1].split(
        "\n\n", maxsplit=1
    )[0]
    assert "test APP=userscripts" in test_target
    assert "check-youtube-tracker-lib" in test_target
    assert "-C watchers test-extension" in test_target
    assert "-C watchers test-userscripts" in test_target
    assert "test_bundle_userscripts.py" in test_target
    assert "test_userscripts_release_workflow.py" in test_target

    publish = jobs["publish"]
    assert publish["needs"] == ["test_build"]
    assert "github.event_name == 'push'" in publish["if"]
    assert "github.ref == 'refs/heads/main'" in publish["if"]
    assert publish["permissions"]["contents"] == "write"
    assert publish["steps"][0]["uses"] == "actions/checkout@v7"
    assert publish["steps"][0]["with"]["ref"] == "${{ github.sha }}"
    publish_script = next(
        step["run"]
        for step in publish["steps"]
        if step.get("name") == "Update the rolling userscripts release"
    )
    assert 'tag="userscripts-latest"' in publish_script
    assert "gh release upload" in publish_script
    assert "userscripts-manifest.json" in publish_script
    uploads = [
        line.strip()
        for line in publish_script.splitlines()
        if line.strip().startswith("gh release upload")
    ]
    assert len(uploads) == 2, uploads
    assert "*.user.js" in uploads[0]
    assert "userscripts.zip" in uploads[0]
    assert "userscripts-manifest.json" in uploads[1]
    assert publish_script.index(uploads[0]) < publish_script.index(uploads[1])
    build_script = next(
        step["run"]
        for step in test_build["steps"]
        if step.get("name") == "Build standalone userscripts"
    )
    assert "--manifest-output" in build_script
    dependency_step = next(
        step["run"]
        for step in test_build["steps"]
        if step.get("name") == "Install userscript Python test dependencies"
    )
    assert "pytest pyyaml" in dependency_step


def test_versioned_userscripts_release_is_blocked_by_the_same_required_tests():
    jobs = load_workflow(RELEASE_WORKFLOW)["jobs"]
    gate = jobs["userscripts_release_gate"]
    assert not gate.get("continue-on-error", False)
    assert gate["env"]["CARGO_BUILD_JOBS"] == 6
    assert any(
        step.get("uses") == "actions-rust-lang/setup-rust-toolchain@v1"
        for step in gate["steps"]
    )
    assert any(
        step.get("run") == "make test-userscripts"
        for step in gate["steps"]
        if isinstance(step, dict)
    )
    assert any(
        "pytest pyyaml" in step.get("run", "")
        for step in gate["steps"]
        if isinstance(step, dict)
    )
    publish = jobs["publish"]
    assert "userscripts_release_gate" in publish["needs"]
    assert "needs.userscripts_release_gate.result == 'success'" in publish["if"]
    assert "needs.userscripts_release_gate.result == 'skipped'" in publish["if"]
    assert "matrix." not in publish["if"]


def test_all_scripts_use_the_rolling_release_for_update_and_download_urls():
    scripts = sorted((ROOT / "userscripts/src").rglob("*.user.js"))
    base = "https://github.com/actions-bot-builder/dotfiles/releases/download/userscripts-latest"
    assert scripts

    for path in scripts:
        source = path.read_text(encoding="utf-8")
        url = f"{base}/{path.name}"
        assert f"// @downloadURL  {url}" in source
        assert f"// @updateURL    {url}" in source


def test_release_packaging_does_not_pin_a_script_count_or_name_registry():
    workflow = WORKFLOW.read_text(encoding="utf-8")
    bundler = (ROOT / "watchers/scripts/bundle_userscripts.py").read_text(
        encoding="utf-8"
    )
    updater = (ROOT / "watchers/src/userscripts_update.rs").read_text(
        encoding="utf-8"
    )
    assert "--extract-archive" in workflow
    assert "EXPECTED =" not in bundler
    assert "SCRIPT_NAMES" not in updater
    assert (ROOT / "watchers/tests/userscripts_delivery.rs").is_file()


def test_versioned_userscript_release_uses_a_dynamic_archive_artifact():
    manifest = load_workflow(ROOT / "release-components.json")
    component = next(
        item for item in manifest["components"] if item["id"] == "userscripts"
    )
    assert component["artifact"] == "{app}/dist/userscripts.zip"
    assert component["artifact_packaging"] == "userscripts-zip"
    assert "artifacts" not in component
    assert not any(
        node.get("kind") == "userscript"
        for node in manifest.get("dependency_nodes", [])
    )
