import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

import yaml

APP_ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = APP_ROOT / ".github/workflows/release.yml"
COMMON_QT_WORKFLOW = APP_ROOT / ".github/workflows/common-qt-ci.yml"
RELEASE_SHA = "a" * 40


def publish_script() -> str:
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    return next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the component release"
    )


def record_test_status_script() -> str:
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    return next(
        step["run"]
        for step in workflow["jobs"]["record_test_status"]["steps"]
        if step.get("name") == "Record the test result for this release"
    )


WATCHERS_TEST_CPUS = ("native", "intel13", "intel11", "amd5700u")
WATCHERS_TEST_ASSETS = {
    f"watchers-{cpu}-{suffix}"
    for cpu in WATCHERS_TEST_CPUS
    for suffix in (
        "watchers",
        "runtime-watchers-userscripts.zip",
        "runtime-watchers-water-bottle.svg",
    )
}


def run_publish_script(
    tmp_path: Path,
    *,
    release_exists: bool = False,
    release_draft: bool = True,
    release_assets: list[str] | None = None,
    release_target: str = RELEASE_SHA,
    tag_exists: bool = False,
    tag_commit: str = RELEASE_SHA,
    main_sha: str = RELEASE_SHA,
    main_sha_after_first: str | None = None,
    missing_cpu: str | None = None,
    draft_lag_views: int = 0,
    draft_lag_uploads: int = 0,
    draft_lag_edits: int = 0,
) -> tuple[subprocess.CompletedProcess[str], dict]:
    (tmp_path / "scripts").mkdir()
    for filename in ("app_release_status.py", "app_build.py"):
        shutil.copy2(APP_ROOT / "scripts" / filename, tmp_path / "scripts")
    shutil.copy2(APP_ROOT / "release-components.json", tmp_path)
    component_dir = tmp_path / "dist" / "watchers"
    component_dir.mkdir(parents=True)
    for name in WATCHERS_TEST_ASSETS:
        if missing_cpu is None or not name.startswith(f"watchers-{missing_cpu}-"):
            (component_dir / name).write_bytes(b"fixture")
    (component_dir / "watchers-native-license-notice.txt").write_text("notice")

    state = {
        "release_exists": release_exists,
        "release_draft": release_draft,
        "release_assets": release_assets or [],
        "release_target": release_target,
        "tag_exists": tag_exists,
        "tag_commit": tag_commit,
        "main_sha": main_sha,
        "main_sha_after_first": main_sha_after_first,
        "main_sha_reads": 0,
        "draft_lag_views": draft_lag_views,
        "draft_lag_uploads": draft_lag_uploads,
        "draft_lag_edits": draft_lag_edits,
        "calls": [],
    }
    state_path = tmp_path / "fake-github.json"
    state_path.write_text(json.dumps(state), encoding="utf-8")
    fake_bin = tmp_path / "bin"
    fake_bin.mkdir()
    fake_cli = r"""#!/usr/bin/env python3
import json
import os
import sys
from pathlib import Path

state_path = Path(os.environ["PUBLISH_STATE"])
state = json.loads(state_path.read_text(encoding="utf-8"))
tool = Path(sys.argv[0]).name
args = sys.argv[1:]

def save():
    state_path.write_text(json.dumps(state), encoding="utf-8")

def record():
    state["calls"].append([tool, *args])
    save()

if tool == "git":
    if args[:1] == ["ls-remote"]:
        ref = args[-1]
        if ref.startswith("refs/tags/"):
            if state["tag_exists"]:
                print(f"{state['tag_commit']}\t{ref}")
                raise SystemExit(0)
            raise SystemExit(2 if "--exit-code" in args else 0)
        if ref == "refs/heads/main":
            state["main_sha_reads"] += 1
            sha = state["main_sha"]
            if state["main_sha_reads"] > 1 and state["main_sha_after_first"]:
                sha = state["main_sha_after_first"]
            save()
            print(f"{sha}\t{ref}")
            raise SystemExit(0)
    if args[:1] == ["fetch"]:
        record()
        raise SystemExit(0)
    if args[:1] == ["rev-parse"]:
        print(state["tag_commit"])
        raise SystemExit(0)
    raise SystemExit(f"unexpected git command: {args}")

if args[:2] == ["release", "view"]:
    if not state["release_exists"]:
        print("release not found", file=sys.stderr)
        raise SystemExit(1)
    if state.get("created_in_run") and state.get("draft_lag_views", 0) > 0:
        state["draft_lag_views"] -= 1
        save()
        print("release not found", file=sys.stderr)
        raise SystemExit(1)
    if any("isDraft" in arg for arg in args):
        if any("targetCommitish" in arg for arg in args):
            print(json.dumps({
                "isDraft": state["release_draft"],
                "targetCommitish": state["release_target"],
            }))
        else:
            print(str(state["release_draft"]).lower())
    elif any("assets" in arg for arg in args):
        print("\n".join(sorted(state["release_assets"])))
    else:
        raise SystemExit(f"unexpected release view: {args}")
    raise SystemExit(0)

if args[:2] == ["release", "create"]:
    record()
    state["release_exists"] = True
    state["release_draft"] = True
    state["created_in_run"] = True
    if "--target" in args:
        state["created_target"] = args[args.index("--target") + 1]
        state["release_target"] = state["created_target"]
    save()
    raise SystemExit(0)

if args[:2] == ["release", "delete"]:
    record()
    state["release_exists"] = False
    state["release_assets"] = []
    if "--cleanup-tag" in args:
        state["tag_exists"] = False
    save()
    raise SystemExit(0)

if args[:2] == ["release", "delete-asset"]:
    record()
    state["release_assets"] = [name for name in state["release_assets"] if name != args[3]]
    save()
    raise SystemExit(0)

if args[:2] == ["release", "upload"]:
    record()
    if state.get("draft_lag_uploads", 0) > 0:
        state["draft_lag_uploads"] -= 1
        save()
        print("release not found", file=sys.stderr)
        raise SystemExit(1)
    state["release_assets"] = sorted(Path(path).name for path in args[3:-1])
    save()
    raise SystemExit(0)

if args[:2] == ["release", "edit"]:
    record()
    if state.get("draft_lag_edits", 0) > 0:
        state["draft_lag_edits"] -= 1
        save()
        print("release not found", file=sys.stderr)
        raise SystemExit(1)
    if "--draft=false" in args:
        state["release_draft"] = False
        save()
    raise SystemExit(0)

raise SystemExit(f"unexpected gh command: {args}")
"""
    for name in ("git", "gh"):
        fake = fake_bin / name
        fake.write_text(fake_cli, encoding="utf-8")
        fake.chmod(0o755)

    runner_temp = tmp_path / "runner-temp"
    runner_temp.mkdir()
    env = {
        **os.environ,
        "PATH": f"{fake_bin}{os.pathsep}{os.environ['PATH']}",
        "PUBLISH_STATE": str(state_path),
        "COMPONENT": "watchers",
        "VERSIONS": json.dumps({"watchers": "v0.0.2"}),
        "TAGS": json.dumps({"watchers": "watchers-v0.0.2"}),
        "GITHUB_SHA": RELEASE_SHA,
        "GITHUB_SERVER_URL": "https://github.com",
        "GITHUB_REPOSITORY": "actions-bot-builder/dotfiles",
        "GITHUB_RUN_ID": "12345",
        "GITHUB_STEP_SUMMARY": str(tmp_path / "summary.md"),
        "RUNNER_TEMP": str(runner_temp),
    }
    result = subprocess.run(
        ["bash", "-c", publish_script()],
        cwd=tmp_path,
        env=env,
        capture_output=True,
        text=True,
        check=False,
    )
    state = json.loads(state_path.read_text(encoding="utf-8"))
    return result, state


def test_release_workflow_only_runs_for_release_version_or_manifest_changes():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    push = workflow.get("on", workflow.get(True, {})).get("push", {})

    assert push.get("branches") == ["main"]
    paths = push.get("paths", [])
    assert "release-components.json" in paths
    assert "**/VERSION" in paths
    assert "installer/**" in paths
    assert "everything-search/**" in paths
    assert "audio-editor/**" in paths
    assert "watchers/**" in paths
    assert "style-debugger-wails/**" in paths
    assert "cliphist-gui/**" in paths
    checks = workflow["jobs"]["checks"]
    assert "checks" in workflow["jobs"]["publish"]["needs"]
    installer_test = next(
        step["run"]
        for step in checks["steps"]
        if "unittest discover -s installer/tests" in step.get("run", "")
    )
    assert "QT_QPA_PLATFORM=offscreen" in installer_test
    assert "PYTHONPATH=installer" in installer_test
    assert "unittest discover -s installer/tests -v" in installer_test


def test_release_checks_cover_symlink_setup_and_plasmoid_contracts():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))

    for event_name in ("push", "pull_request"):
        paths = events[event_name]["paths"]
        assert "scripts/setup_symlinks.py" in paths
        assert "scripts/ensure-eventcalendar-test-deps.sh" in paths
        assert "tests/python/test_setup_symlinks.py" in paths
        assert "scripts/collect_snapshot_artifacts.py" in paths
        assert "tests/python/test_snapshot_artifacts.py" in paths
        assert "cliphist-gui/**" in paths
        assert "plasmoids/**" in paths
        assert "tests/shell/**" in paths
    checks = workflow["jobs"]["checks"]
    run_step = next(
        step["run"]
        for step in checks["steps"]
        if "test-python-contracts" in step.get("run", "")
    )
    assert (
        'PYTHONPATH=installer make PYTHON="$installer_python" '
        "test-python-contracts"
    ) in run_step
    assert 'installer_python="$RUNNER_TEMP/installer-tests/bin/python"' in run_step
    install_python_step = next(
        step["run"]
        for step in checks["steps"]
        if step.get("name") == "Install installer test dependencies"
    )
    assert 'python3 -m venv "$RUNNER_TEMP/installer-tests"' in install_python_step
    assert (
        '"$RUNNER_TEMP/installer-tests/bin/python" -m pip install'
        in install_python_step
    )
    makefile = (APP_ROOT / "Makefile").read_text(encoding="utf-8")
    python_contracts_target = makefile.split("test-python-contracts:\n", 1)[1].split(
        "\n\n", 1
    )[0]
    assert "pytest -q $(PYTHON_TESTS_DIR)" in python_contracts_target
    assert "RELEASE_PYTHON_TESTS" not in makefile
    for name in (
        "test_setup_symlinks",
        "test_apps_plasma_metadata",
        "test_mytoolbox_plasmoid_contract",
        "test_commonui_sdk_check",
    ):
        assert (APP_ROOT / "tests/python" / f"{name}.py").is_file()
    assert "installer/tests" in next(
        step["run"]
        for step in checks["steps"]
        if "unittest discover" in step.get("run", "")
    )
    eventcalendar_step = next(
        step["run"]
        for step in checks["steps"]
        if "make test-eventcalendar" in step.get("run", "")
    )
    assert "make -C libs/design-tokens test" in eventcalendar_step
    assert "requirements-test.txt" in next(
        step["run"]
        for step in checks["steps"]
        if "eventcalendar-tests" in step.get("run", "")
    )
    assert "EVENTCALENDAR_PYTHON" in eventcalendar_step
    root_makefile = (APP_ROOT / "Makefile").read_text(encoding="utf-8")
    eventcalendar_target = root_makefile.split("test-eventcalendar:\n", 1)[1].split(
        "\n\n", 1
    )[0]
    assert "ensure-eventcalendar-test-deps.sh" in eventcalendar_target
    qml_target = root_makefile.split("test-eventcalendar-qml:\n", 1)[1].split(
        "\n\n", 1
    )[0]
    assert "build-native" in qml_target
    assert 'NATIVE_BUILD_DIR="$(EVENTCALENDAR_NATIVE_BUILD_DIR)"' in qml_target
    assert '-import "$(EVENTCALENDAR_NATIVE_BUILD_DIR)"' in qml_target
    qml_test = next(
        step
        for step in workflow["jobs"]["test"]["steps"]
        if step.get("name") == "Test Event Calendar QML"
    )
    assert qml_test["if"] == "matrix.name == 'cpp-libs'"
    assert qml_test["run"] == "make test-eventcalendar-qml"


def test_mytoolbox_release_build_uses_ci_branch_for_detached_checkout(tmp_path: Path):
    repo = tmp_path / "repo"
    repo.mkdir()
    subprocess.run(["git", "init", "-q"], cwd=repo, check=True)
    subprocess.run(["git", "config", "user.name", "CI Test"], cwd=repo, check=True)
    subprocess.run(
        ["git", "config", "user.email", "ci@example.invalid"], cwd=repo, check=True
    )
    (repo / "tracked.txt").write_text("source\n", encoding="utf-8")
    subprocess.run(["git", "add", "tracked.txt"], cwd=repo, check=True)
    subprocess.run(["git", "commit", "-qm", "fixture"], cwd=repo, check=True)
    subprocess.run(["git", "checkout", "--detach", "-q"], cwd=repo, check=True)

    environment = os.environ.copy()
    environment["GITHUB_REF_NAME"] = "main"
    result = subprocess.run(
        [
            "make",
            "--no-print-directory",
            "-pn",
            "-f",
            str(APP_ROOT / "rclone-go/mytoolbox/Makefile"),
        ],
        cwd=repo,
        env=environment,
        check=True,
        capture_output=True,
        text=True,
    )

    assert "GIT_BRANCH := main" in result.stdout


def test_mytoolbox_build_stamps_manifest_release_version(tmp_path: Path):
    repo = tmp_path / "repo"
    component = repo / "rclone-go" / "mytoolbox"
    component.mkdir(parents=True)
    manifest = json.loads(
        (APP_ROOT / "release-components.json").read_text(encoding="utf-8")
    )
    expected = next(
        item["version"] for item in manifest["components"] if item["id"] == "mytoolbox"
    )
    (repo / "release-components.json").write_text(
        json.dumps(manifest), encoding="utf-8"
    )
    subprocess.run(["git", "init", "-q"], cwd=repo, check=True)

    result = subprocess.run(
        [
            "make",
            "--no-print-directory",
            "-pn",
            "-f",
            str(APP_ROOT / "rclone-go/mytoolbox/Makefile"),
        ],
        cwd=component,
        check=True,
        capture_output=True,
        text=True,
    )

    assert f"APP_VERSION := {expected}" in result.stdout
    assert (
        "-X github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/version.Version="
        f"{expected}"
    ) in result.stdout


def test_go_app_makefiles_stamp_release_version_and_channel():
    manifest = json.loads(
        (APP_ROOT / "release-components.json").read_text(encoding="utf-8")
    )
    expected = {
        item["id"]: item["version"]
        for item in manifest["components"]
        if item["id"] in {"watchlistd", "mytoolbox"}
    }
    for relative, package, component, target in (
        (
            "watchlistd",
            "github.com/actions-bot-builder/dotfiles/watchlistd/internal/version",
            "watchlistd",
            "build",
        ),
        (
            "rclone-go/mytoolbox",
            "github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/version",
            "mytoolbox",
            "build-release",
        ),
    ):
        result = subprocess.run(
            [
                "make",
                "--no-print-directory",
                "-n",
                target,
                "APP_BUILD_CHANNEL=release",
            ],
            cwd=APP_ROOT / relative,
            check=True,
            capture_output=True,
            text=True,
        )
        assert f"-X {package}.Version={expected[component]}" in result.stdout
        assert f"-X {package}.BuildChannel=release" in result.stdout
        makefile = (APP_ROOT / relative / "Makefile").read_text(encoding="utf-8")
        assert "ifeq ($(GIT_BRANCH),HEAD)" in makefile
        assert "GITHUB_REF_NAME" in makefile


def test_rust_app_makefiles_stamp_release_version_and_channel():
    manifest = json.loads(
        (APP_ROOT / "release-components.json").read_text(encoding="utf-8")
    )
    expected = {
        item["id"]: item
        for item in manifest["components"]
        if item.get("language") == "rust" and item.get("release")
    }
    assert set(expected) == {
        "watchers",
        "style-debugger-rust",
        "style-debugger-rust-slint",
    }
    for component, item in expected.items():
        app_dir = APP_ROOT / item["path"]
        result = subprocess.run(
            [
                "make",
                "--no-print-directory",
                "-pn",
                "APP_BUILD_CHANNEL=release",
            ],
            cwd=app_dir,
            check=True,
            capture_output=True,
            text=True,
        )
        assert f"COMMONUI_BUILD_INFO_VERSION := {item['version']}" in result.stdout
        assert "COMMONUI_BUILD_INFO_CHANNEL := release" in result.stdout
        assert "COMMONUI_BUILD_INFO_COMMIT :=" in result.stdout
        assert "COMMONUI_BUILD_INFO_BRANCH :=" in result.stdout
        makefile = (app_dir / "Makefile").read_text(encoding="utf-8")
        assert "ifeq ($(GIT_BRANCH),HEAD)" in makefile
        assert "GITHUB_REF_NAME" in makefile
        cargo = (app_dir / "Cargo.toml").read_text(encoding="utf-8")
        assert 'rust-common = { path = "../libs/rust-common" }' in cargo
        source = "\n".join(
            path.read_text(encoding="utf-8", errors="replace")
            for path in sorted(app_dir.rglob("*.rs"))
            if "target" not in path.relative_to(app_dir).parts
        )
        assert "versioncheck::start_startup" in source
        assert f'Build::stamped("{component}")' in source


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
            line.strip().removesuffix("\\") for line in install_step["run"].splitlines()
        )
        assert " fd " in f" {command} "


def test_release_build_and_test_summaries_record_runtime_package_versions():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    for job_name in ("build", "test"):
        step = next(
            step
            for step in workflow["jobs"][job_name]["steps"]
            if step.get("name") == "Record installed runtime package versions"
        )
        assert "pacman -Q" in step["run"]
        assert "$GITHUB_STEP_SUMMARY" in step["run"]
        assert "glibc" in step["run"]
        assert "qt6-" in step["run"]


def test_release_jobs_check_out_the_triggering_commit_explicitly():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    for job_name in (
        "checks",
        "plan",
        "build",
        "test",
        "commonui_sdk_smoke",
        "ensure_commonui_sdk_tag",
        "build_commonui_sdk_package",
        "publish_commonui_sdk_package",
        "publish",
        "record_test_status",
    ):
        checkout = next(
            step
            for step in workflow["jobs"][job_name]["steps"]
            if step.get("uses", "").startswith("actions/checkout")
        )
        assert checkout.get("with", {}).get("ref") == "${{ github.sha }}", job_name


def test_ci_plan_outputs_and_published_inventory(tmp_path):
    plan_path = tmp_path / "plan.json"
    plan_path.write_text(
        json.dumps(
            {
                "build_components": [],
                "test_components": [],
                "versions": {},
                "tags": {},
            }
        )
    )
    command = [
        sys.executable,
        str(APP_ROOT / "scripts/ci_release_plan.py"),
        "--base",
        "INITIAL",
        "--plan",
        str(plan_path),
    ]
    result = subprocess.run(command, capture_output=True, text=True, check=True)
    outputs = dict(line.split("=", 1) for line in result.stdout.splitlines())
    assert json.loads(outputs["components"]) == []
    assert json.loads(outputs["test_matrix"])[0]["name"] == "none"
    assert json.loads(outputs["cpus"]) == list(WATCHERS_TEST_CPUS)

    manifest = json.loads((APP_ROOT / "release-components.json").read_text())
    version = next(
        c["version"] for c in manifest["components"] if c["id"] == "watchers"
    )
    published = {
        "tag_name": f"watchers-{version}",
        "draft": False,
        "assets": [{"name": name} for name in sorted(WATCHERS_TEST_ASSETS)],
    }
    pages_path = tmp_path / "pages.json"
    command.extend(("--release-pages", str(pages_path)))
    pages_path.write_text(json.dumps([[published]]))
    result = subprocess.run(command, capture_output=True, text=True, check=True)
    outputs = dict(line.split("=", 1) for line in result.stdout.splitlines())
    assert "watchers" not in json.loads(outputs["components"])
    assert "musicplayer" in json.loads(outputs["components"])
    assert outputs["build_uses_rust"] == "true"

    published["assets"].pop()
    pages_path.write_text(json.dumps([[published]]))
    result = subprocess.run(command, capture_output=True, text=True)
    assert result.returncode != 0
    assert "incomplete or stale asset inventory" in result.stderr

    published["draft"] = True
    pages_path.write_text(json.dumps([[published]]))
    result = subprocess.run(command, capture_output=True, text=True, check=True)
    outputs = dict(line.split("=", 1) for line in result.stdout.splitlines())
    assert json.loads(outputs["tags"])["watchers"] == f"watchers-{version}"
    assert "watchers" in json.loads(outputs["test_components"])


def test_sdk_validation_reacts_to_removed_media_source(tmp_path):
    workflow = yaml.safe_load(WORKFLOW.read_text())
    step = next(
        s for s in workflow["jobs"]["plan"]["steps"] if s.get("id") == "sdk-validation"
    )
    extended = yaml.safe_load(COMMON_QT_WORKFLOW.read_text())
    events = extended.get("on", extended.get(True, {}))
    native_cmake = (APP_ROOT / "libs/common-qt-qml/native/CMakeLists.txt").read_text()
    shared_sources = set(re.findall(r'(pie_menu/src/[^"\s]+\.cpp)"', native_cmake))
    assert "pie_menu/src/mediahubclient.cpp" in shared_sources
    for event in ("push", "pull_request"):
        assert shared_sources <= set(events[event]["paths"])
        assert "pie_menu/src/mediahubclient.h" in events[event]["paths"]

    def git(*args):
        return subprocess.check_output(
            [
                "git",
                "-c",
                "user.name=Test",
                "-c",
                "user.email=test@example.invalid",
                *args,
            ],
            cwd=tmp_path,
            text=True,
        ).strip()

    git("init", "--quiet")
    source = tmp_path / "pie_menu/src/mediahubclient.cpp"
    source.parent.mkdir(parents=True)
    source.write_text("// media client\n")
    git("add", ".")
    git("commit", "--quiet", "-m", "SDK input")
    base = git("rev-parse", "HEAD")
    (tmp_path / "notes.md").write_text("Notes\n")
    git("add", ".")
    git("commit", "--quiet", "-m", "Unrelated prose")

    output = tmp_path / "workflow-output"
    env = dict(
        os.environ,
        BASE=base,
        SDK_TAG="",
        EVENT="pull_request",
        PACKAGE_REQUIRED="false",
        GITHUB_OUTPUT=str(output),
    )

    def smoke_required():
        output.write_text("")
        subprocess.run(["bash", "-c", step["run"]], cwd=tmp_path, env=env, check=True)
        return output.read_text().strip()

    assert smoke_required() == "required=false"
    git("rm", "--quiet", "pie_menu/src/mediahubclient.cpp")
    git("commit", "--quiet", "-m", "Remove SDK input")
    assert smoke_required() == "required=true"


def test_release_jobs_recover_missing_versions_and_use_manifest_cpu_targets():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    concurrency = workflow["concurrency"]
    assert (
        concurrency["cancel-in-progress"]
        == "${{ github.event_name == 'pull_request' }}"
    )
    plan = next(
        step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan"
    )
    assert "RECOVER_RELEASES" in plan["env"]
    assert "gh api --paginate --slurp" in plan["run"]
    assert "scripts/ci_release_plan.py" in plan["run"]
    manifest = json.loads((APP_ROOT / "release-components.json").read_text())
    assert manifest["cpu_targets"]["native"] == {
        "cxx": "x86-64",
        "rust": "x86-64",
        "goamd64": "v1",
    }

    job = workflow["jobs"]["publish"]
    assert job["steps"][1]["with"]["pattern"] == "app-binaries-*"
    publish_run = publish_script()
    assert 'verify-release-assets --app "$COMPONENT"' in publish_run
    assert "ensure_commonui_sdk_tag" in job["needs"]
    assert "publish_commonui_sdk_package" in job["needs"]
    assert "needs.publish_commonui_sdk_package.result == 'success'" in job["if"]
    assert "needs.publish_commonui_sdk_package.result == 'skipped'" in job["if"]
    assert "needs.plan.outputs.commonui_sdk_package_required == 'false'" in job["if"]

    build = workflow["jobs"]["build"]
    build_step = next(
        step
        for step in build["steps"]
        if step.get("name", "").startswith("Build selected apps")
    )
    assert (
        build_step["env"]["COMPONENTS_JSON"] == "${{ needs.plan.outputs.components }}"
    )
    assert 'COMPONENTS_JSON="$COMPONENTS_JSON"' in build_step["run"]

    sdk = workflow["jobs"]["ensure_commonui_sdk_tag"]
    assert "github.event_name == 'push'" in sdk["if"]
    assert "[full-validation]" in sdk["if"]
    assert "git/refs" in sdk["steps"][-1]["run"]
    assert 'git show "$tag_commit:commonui-sdk/VERSION"' in sdk["steps"][-1]["run"]
    assert (
        'tagged_pkgver=$(git show "$tag_commit:commonui-sdk/PKGBUILD"'
        in sdk["steps"][-1]["run"]
    )

    package_build = workflow["jobs"]["build_commonui_sdk_package"]
    assert "needs.ensure_commonui_sdk_tag.result == 'success'" in package_build["if"]
    build_script = next(
        step["run"]
        for step in package_build["steps"]
        if step.get("name") == "Build and smoke-test the SDK package"
    )
    assert "<<'EOF'" in build_script
    assert "printf 'PKGDEST=%q\\n'" in build_script
    assert 'makepkg --config "$1" --cleanbuild --force --noconfirm' in build_script
    assert "scripts/check_commonui_sdk.py" in build_script
    assert package_build["steps"][-1]["uses"] == "actions/upload-artifact@v7"

    package_publish = workflow["jobs"]["publish_commonui_sdk_package"]
    package_publish_script = package_publish["steps"][-1]["run"]
    assert "gh release upload" in package_publish_script
    assert 'gh release view "$SDK_TAG" --json assets' in package_publish_script
    assert "releases/tags/$SDK_TAG" not in package_publish_script
    assert "already published with a verified digest" in package_publish_script
    assert "digest" in package_publish_script


def test_plan_falls_back_to_full_inventory_when_force_pushed_base_is_unavailable():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    plan = next(
        step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan"
    )
    run = plan["run"]

    missing_base_check = (
        '[[ "$base" != "INITIAL" ]] && ! git cat-file -e "$base^{commit}" 2>/dev/null'
    )
    assert missing_base_check in run
    assert (
        'echo "::warning::Release base commit $base is unavailable; planning from INITIAL"'
        in run
    )
    assert run.index("base=INITIAL", run.index(missing_base_check)) < run.index(
        'python3 scripts/app_build.py plan --base "$base"'
    )
    assert 'scripts/ci_release_plan.py --base "$base"' in run


def test_installer_package_build_uses_cache_and_refreshes_its_vcs_checkout():
    makefile = (APP_ROOT / "Makefile").read_text(encoding="utf-8")
    target = makefile.split("install-commonui-installer:", 1)[1].split("\n\n", 1)[0]

    assert (
        "PYTHONPATH=installer $(PYTHON) -m commonui_installer.self_update --latest"
        in target
    )


def test_release_build_avoids_private_wayland_api_and_publish_summary_has_cpu_targets():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    build_steps = workflow["jobs"]["build"]["steps"]
    build_step = next(
        step
        for step in build_steps
        if step.get("name", "").startswith("Build selected apps for ")
    )
    assert build_step["env"]["SUPERBUILD_CONFIGURE_FLAGS"] == (
        "-DCOMMON_QT_USE_PRIVATE_WAYLAND_API=OFF"
    )

    publish_step = next(
        step
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the component release"
    )
    assert publish_step["env"]["CPU_TARGETS"] == "${{ needs.plan.outputs.cpus }}"
    assert 'os.environ["CPU_TARGETS"]' in publish_step["run"]


def test_installer_package_requires_the_sdk_that_provides_its_plasmoid_plugins():
    pkgbuild = (APP_ROOT / "installer/PKGBUILD").read_text(encoding="utf-8")
    sdk_pkgbuild = (APP_ROOT / "commonui-sdk/PKGBUILD").read_text(encoding="utf-8")
    sdk_version = (
        (APP_ROOT / "commonui-sdk/VERSION").read_text(encoding="ascii").strip()
    )
    makefile = (APP_ROOT / "Makefile").read_text(encoding="utf-8")
    sdk_target = makefile.split("install-commonui-sdk:", 1)[1].split("\n\n", 1)[0]

    assert f"commonui-sdk>={sdk_version}" in pkgbuild
    assert 'cache_dir="$${XDG_CACHE_HOME:-$${HOME}/.cache}/commonui-sdk"' in sdk_target
    assert (
        'install -m644 "$$repo_root/commonui-sdk/PKGBUILD" "$$cache_dir/PKGBUILD"'
        in sdk_target
    )
    assert 'PKGDEST="$$cache_dir" makepkg -Cfsi' in sdk_target
    assert "check_commonui_sdk.py" in sdk_target
    assert "-DCOMMON_QT_BUILD_QML_PLUGINS=ON" in sdk_pkgbuild
    assert "-DCOMMON_QT_USE_PRIVATE_WAYLAND_API=OFF" in sdk_pkgbuild
    assert "_runtime_minor_range" in sdk_pkgbuild
    assert "for _package in pyside6 shiboken6; do" in sdk_pkgbuild
    assert 'cmake --build "${srcdir}/build-common-qt"' in sdk_pkgbuild
    assert "commonui-qml-plugins" in sdk_pkgbuild
    assert 'cmake --install "${srcdir}/build-common-qt-qml"' not in sdk_pkgbuild
    assert "-DCOMMON_QT_USE_PRIVATE_WAYLAND_API=OFF" in (
        APP_ROOT / "commonui-sdk/test-smoke.sh"
    ).read_text(encoding="utf-8")


def test_release_workflow_covers_all_commonui_sdk_recipe_dependencies():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    recipe = (APP_ROOT / "commonui-sdk/PKGBUILD").read_text(encoding="utf-8")
    packages: list[str] = []
    for field in ("depends", "makedepends"):
        match = re.search(rf"(?ms)^{field}=\((.*?)^\)", recipe)
        assert match is not None, field
        packages.extend(re.findall(r"'([^']+)'", match.group(1)))
    assert packages
    for job_name, step_name in (
        ("build", "Install app build toolchains and system libraries"),
        ("test", "Install app test toolchains and system libraries"),
        ("commonui_sdk_smoke", "Install SDK test dependencies"),
    ):
        step = next(
            item
            for item in workflow["jobs"][job_name]["steps"]
            if item.get("name") == step_name
        )
        tokens = set(step["run"].split())
        missing = sorted(package for package in packages if package not in tokens)
        assert not missing, (job_name, missing)


def test_release_checks_run_generated_commonqt_source_and_doc_checks():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    checks = workflow["jobs"]["checks"]
    test_step = next(
        step
        for step in checks["steps"]
        if "unittest discover -s installer/tests" in step.get("run", "")
    )
    assert "make check-generated" in test_step["run"]
    setup_go = next(
        step
        for step in checks["steps"]
        if step.get("uses", "").startswith("actions/setup-go@")
    )
    assert setup_go["with"]["go-version-file"] == "watchlistd/go.mod"
    makefile = (APP_ROOT / "Makefile").read_text(encoding="utf-8")
    target = makefile.split("check-generated:", 1)[1].split("\n\n", 1)[0]
    for check in (
        "check-cmake-sources",
        "check-cpp-json-fields",
        "check-release-automation",
        "check-design-tokens",
        "$(MAKE) -C libs/common-qt check-docs",
        "$(MAKE) -C libs/common-qt-qml check-parity-matrix",
        "$(MAKE) -C watchlistd verify-codegen",
    ):
        assert check in target, check
    assert "check-repo-map" not in target


def test_installer_package_embeds_its_revision_and_self_update_builder():
    pkgbuild = (APP_ROOT / "installer/PKGBUILD").read_text(encoding="utf-8")

    assert '_commonui_revision_ref="commit=${COMMONUI_INSTALLER_REVISION}"' in pkgbuild
    assert 'git -C "${checkout}" rev-parse HEAD' in pkgbuild
    assert '"${install_root}/BUILD_REVISION"' in pkgbuild
    assert '"${install_root}/commonui_installer/installer_logging.py"' in pkgbuild
    assert '"${install_root}/commonui_installer/self_update.py"' in pkgbuild
    assert '"${pkgdir}/usr/share/commonui-installer/PKGBUILD"' in pkgbuild
    assert (
        "installer source revision does not match the requested update revision"
        in pkgbuild
    )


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
    assert "test" in jobs["publish"]["needs"]
    assert "needs.test.result == 'success'" in jobs["publish"]["if"]
    assert "needs.test.result == 'skipped'" in jobs["publish"]["if"]
    assert "needs.plan.outputs.test_components == '[]'" in jobs["publish"]["if"]
    assert "test" in jobs["record_test_status"]["needs"]
    test_status_condition = jobs["record_test_status"]["if"]
    assert "needs.test.result == 'failure'" not in test_status_condition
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
    assert 'git fetch --no-tags origin "refs/tags/$tag"' in record_script
    assert "tag_commit=$(git rev-parse 'FETCH_HEAD^{commit}')" in record_script
    assert 'if [[ "$tag_commit" != "$GITHUB_SHA" ]]; then' in record_script
    assert record_script.index(
        'if [[ "$tag_commit" != "$GITHUB_SHA" ]]; then'
    ) < record_script.index('gh release view "$tag" --json body --jq .body')

    for job_name in ("build", "test"):
        safe_directory = next(
            step
            for step in jobs[job_name]["steps"]
            if step.get("name") == "Ensure the release base commit is available"
        )
        assert (
            'git config --global --add safe.directory "$GITHUB_WORKSPACE"'
            in safe_directory["run"]
        )


def test_record_test_status_does_not_relabel_a_release_built_from_another_commit(
    tmp_path,
):
    script = record_test_status_script()
    installed_sha = "a" * 40
    tested_sha = "b" * 40
    fake_bin = tmp_path / "bin"
    fake_bin.mkdir()
    state_path = tmp_path / "state.json"
    state_path.write_text(
        json.dumps({"tag_commit": installed_sha, "gh_calls": []}), encoding="utf-8"
    )
    fake_git = fake_bin / "git"
    fake_git.write_text(
        """#!/usr/bin/env python3
import json, os, sys
from pathlib import Path
state_path = Path(os.environ["STATUS_STATE"])
state = json.loads(state_path.read_text())
args = sys.argv[1:]
if args[:1] == ["fetch"]:
    raise SystemExit(0)
if args[:1] == ["rev-parse"]:
    print(state["tag_commit"])
    raise SystemExit(0)
raise SystemExit(f"unexpected git command: {args}")
""",
        encoding="utf-8",
    )
    fake_gh = fake_bin / "gh"
    fake_gh.write_text(
        """#!/usr/bin/env python3
import json, os, sys
from pathlib import Path
state_path = Path(os.environ["STATUS_STATE"])
state = json.loads(state_path.read_text())
args = sys.argv[1:]
state["gh_calls"].append(args)
if args[:2] == ["release", "view"]:
    print("Built from " + os.environ["TAG_COMMIT"] + ".")
elif args[:2] == ["release", "edit"]:
    notes_path = Path(args[args.index("--notes-file") + 1])
    state["updated_notes"] = notes_path.read_text()
else:
    raise SystemExit(f"unexpected gh command: {args}")
state_path.write_text(json.dumps(state))
""",
        encoding="utf-8",
    )
    fake_git.chmod(0o755)
    fake_gh.chmod(0o755)
    scripts = tmp_path / "scripts"
    scripts.mkdir()
    shutil.copy2(APP_ROOT / "scripts/app_release_status.py", scripts)
    runner_temp = tmp_path / "runner-temp"
    runner_temp.mkdir()
    environment = {
        **os.environ,
        "PATH": f"{fake_bin}{os.pathsep}{os.environ['PATH']}",
        "STATUS_STATE": str(state_path),
        "TAG_COMMIT": installed_sha,
        "COMPONENT": "app-a",
        "VERSIONS": json.dumps({"app-a": "v0.0.5"}),
        "TAGS": json.dumps({"app-a": "app-a-v0.0.5"}),
        "GITHUB_SHA": tested_sha,
        "GITHUB_SERVER_URL": "https://github.com",
        "GITHUB_REPOSITORY": "actions-bot-builder/dotfiles",
        "GITHUB_RUN_ID": "12345",
        "GITHUB_STEP_SUMMARY": str(tmp_path / "summary.md"),
        "TEST_RESULT": "success",
        "TEST_URL": "https://github.com/actions-bot-builder/dotfiles/actions/runs/12345",
        "RUNNER_TEMP": str(runner_temp),
    }

    result = subprocess.run(
        ["bash", "-c", script],
        cwd=tmp_path,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )

    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert result.returncode == 0, result.stderr
    assert "Skipping test-status update" in result.stdout
    assert state["gh_calls"] == []
    assert "updated_notes" not in state

    state_path.write_text(
        json.dumps({"tag_commit": tested_sha, "gh_calls": []}), encoding="utf-8"
    )
    current_environment = {**environment, "TAG_COMMIT": tested_sha}
    current_result = subprocess.run(
        ["bash", "-c", script],
        cwd=tmp_path,
        env=current_environment,
        capture_output=True,
        text=True,
        check=False,
    )
    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert current_result.returncode == 0, current_result.stderr
    assert [call[:3] for call in state["gh_calls"]] == [
        ["release", "view", "app-a-v0.0.5"],
        ["release", "edit", "app-a-v0.0.5"],
    ]
    assert "CI tests: **passed**" in state["updated_notes"]


def test_manual_full_validation_selects_every_component_without_publishing():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))

    assert events["workflow_dispatch"]["inputs"]["full_validation"]["type"] == "boolean"
    assert events["workflow_dispatch"]["inputs"]["full_validation"]["default"] is True
    plan = next(
        step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan"
    )
    assert "inputs.full_validation ||" in plan["env"]["BEFORE"]
    assert "&& 'INITIAL'" in plan["env"]["BEFORE"]
    assert "github.event_name == 'push'" in workflow["jobs"]["publish"]["if"]


def test_full_validation_commit_marker_runs_all_components_without_publishing():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    plan = next(
        step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan"
    )

    assert (
        "contains(github.event.head_commit.message, '[full-validation]')"
        in plan["env"]["BEFORE"]
    )
    assert (
        "!contains(github.event.head_commit.message, '[full-validation]')"
        in workflow["jobs"]["publish"]["if"]
    )
    assert (
        "needs.publish.result == 'success'"
        in workflow["jobs"]["record_test_status"]["if"]
    )


def test_full_release_commit_marker_runs_all_components_and_publishes():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    plan = next(
        step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan"
    )
    publish = workflow["jobs"]["publish"]["if"]

    assert (
        "contains(github.event.head_commit.message, '[full-release]')"
        in plan["env"]["BEFORE"]
    )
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
        step
        for step in build["steps"]
        if step.get("uses", "").startswith("actions/upload-artifact")
    )

    assert (
        build_step["env"]["APP_ARTIFACTS_ROOT"]
        == "${{ runner.temp }}/dotfiles-app-artifacts"
    )
    assert (
        "${{ runner.temp }}/dotfiles-app-artifacts/${{ matrix.cpu }}"
        == upload_step["with"]["path"]
    )


def test_snapshot_render_failures_collect_and_upload_all_comparison_files():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    test_steps = workflow["jobs"]["test"]["steps"]
    collect = next(
        step for step in test_steps if step.get("name") == "Collect snapshot failures"
    )
    upload = next(
        step
        for step in test_steps
        if step.get("name") == "Upload failed snapshot comparisons"
    )

    assert '"$RUNNER_TEMP/dotfiles-snapshot-tmp"' in collect["run"]
    assert '"$RUNNER_TEMP/dotfiles-apps-build"' in collect["run"]
    assert "scripts/collect_snapshot_artifacts.py" in collect["run"]
    assert upload["with"]["path"] == ".snapshot-failures/"
    assert upload["with"]["if-no-files-found"] == "error"
    assert upload["with"]["include-hidden-files"] is True
    assert upload["with"]["name"] == (
        "snapshot-failure-images-${{ github.run_id }}-${{ matrix.name }}"
    )

    extended = yaml.safe_load(
        (WORKFLOW.parent / "common-qt-ci.yml").read_text(encoding="utf-8")
    )
    qml_steps = extended["jobs"]["qml-snapshots"]["steps"]
    qml_build = next(
        step for step in qml_steps if step.get("name") == "Build the native QML bridge"
    )
    qml_detect = next(
        step for step in qml_steps if step.get("name") == "Detect QML snapshot failures"
    )
    qml_upload = next(
        step
        for step in qml_steps
        if step.get("name") == "Upload QML snapshot differences"
    )
    assert "commonui-qml-plugins" in qml_build["run"]
    assert "commonui-snapshot-*" in qml_detect["run"]
    assert "commonui-item-diff-*" in qml_detect["run"]
    assert "-name actual.png" not in qml_detect["run"]
    assert "commonui-snapshot-*" in qml_upload["with"]["path"]
    assert "commonui-item-diff-*" in qml_upload["with"]["path"]


def test_published_release_reruns_verify_the_complete_asset_inventory():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    publisher = publish_script()

    assert "verify_release_assets()" in publisher
    assert publisher.count("verify_release_assets") == 3
    tag_fetch = publisher.index('git fetch --no-tags origin "refs/tags/$tag"')
    tag_commit = publisher.index("tag_commit=$(git rev-parse 'FETCH_HEAD^{commit}')")
    tag_check = publisher.index('if [[ "$tag_commit" != "$GITHUB_SHA" ]]; then')
    assert tag_fetch < tag_commit < tag_check
    assert "assert_current_main" in publisher
    assert publisher.index('if [[ "$draft" == false ]]; then') < publisher.index(
        "assert_current_main"
    )
    assert publisher.rindex("assert_current_main") < publisher.index(
        'gh release edit "$tag" --draft=false'
    )
    assert "test" in workflow["jobs"]["publish"]["needs"]


def test_publisher_rejects_missing_staged_cpu_before_github_calls(tmp_path):
    result, state = run_publish_script(tmp_path, missing_cpu="native")
    assert result.returncode != 0
    assert "watchers-native-watchers" in result.stderr
    assert state["calls"] == []


def test_publisher_does_not_overwrite_a_published_release(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        release_exists=True,
        release_draft=False,
        release_assets=sorted(WATCHERS_TEST_ASSETS),
        tag_exists=True,
        tag_commit="b" * 40,
        main_sha="b" * 40,
    )

    assert result.returncode == 0, result.stderr
    assert "already published" in result.stdout
    assert not any(call[1:3] == ["release", "upload"] for call in state["calls"])
    assert not any(call[1:3] == ["release", "edit"] for call in state["calls"])


def test_publisher_rejects_a_published_release_with_incomplete_assets(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        release_exists=True,
        release_draft=False,
        release_assets=["watchers-intel13-watchers"],
        tag_exists=True,
    )

    assert result.returncode != 0
    assert "asset inventory does not match" in result.stderr
    assert not any(call[1:3] == ["release", "upload"] for call in state["calls"])
    assert not any(call[1:3] == ["release", "edit"] for call in state["calls"])


def test_publisher_rejects_a_queued_build_after_main_advances(tmp_path):
    result, state = run_publish_script(tmp_path, main_sha="b" * 40)

    assert result.returncode != 0
    assert "Refusing to publish stale build" in result.stderr
    assert not any(call[1:3] == ["release", "create"] for call in state["calls"])
    assert not any(call[1:3] == ["release", "upload"] for call in state["calls"])


def test_publisher_keeps_a_release_as_draft_if_main_advances_during_upload(tmp_path):
    result, state = run_publish_script(tmp_path, main_sha_after_first="b" * 40)

    assert result.returncode != 0
    assert "Refusing to publish stale build" in result.stderr
    assert state["main_sha_reads"] == 2
    assert state["release_draft"] is True
    assert any(call[1:3] == ["release", "upload"] for call in state["calls"])
    assert not any(call[1:3] == ["release", "edit"] for call in state["calls"])


def test_publisher_replaces_a_stale_draft_tag_from_another_commit(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        release_exists=True,
        release_draft=True,
        tag_exists=True,
        tag_commit="b" * 40,
    )

    assert result.returncode == 0, result.stderr
    assert state["release_draft"] is False
    assert [
        "gh",
        "release",
        "delete",
        "watchers-v0.0.2",
        "--yes",
        "--cleanup-tag",
    ] in state["calls"]
    assert state["created_target"] == RELEASE_SHA
    assert any(call[1:3] == ["release", "upload"] for call in state["calls"])


def test_publisher_replaces_a_stale_untagged_draft_from_another_commit(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        release_exists=True,
        release_draft=True,
        release_target="b" * 40,
        tag_exists=False,
    )

    assert result.returncode == 0, result.stderr
    assert state["release_draft"] is False
    assert [
        "gh",
        "release",
        "delete",
        "watchers-v0.0.2",
        "--yes",
    ] in state["calls"]
    assert [
        "gh",
        "release",
        "delete",
        "watchers-v0.0.2",
        "--yes",
        "--cleanup-tag",
    ] not in state["calls"]
    assert state["created_target"] == RELEASE_SHA
    assert set(state["release_assets"]) == WATCHERS_TEST_ASSETS


def test_publisher_resumes_an_untagged_draft_from_the_current_commit(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        release_exists=True,
        release_draft=True,
        release_target=RELEASE_SHA,
        tag_exists=False,
        release_assets=["watchers-intel13-obsolete"],
    )

    assert result.returncode == 0, result.stderr
    assert state["release_draft"] is False
    assert not any(
        call[1:3] == ["release", "create"] for call in state["calls"]
    )
    assert [
        "gh",
        "release",
        "delete-asset",
        "watchers-v0.0.2",
        "watchers-intel13-obsolete",
        "--yes",
    ] in state["calls"]
    assert set(state["release_assets"]) == WATCHERS_TEST_ASSETS


def test_publisher_rejects_a_published_release_without_a_matching_tag(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        release_exists=True,
        release_draft=False,
        release_assets=sorted(WATCHERS_TEST_ASSETS),
        tag_exists=False,
    )

    assert result.returncode != 0
    assert "is published but has no matching git tag" in result.stderr
    assert not any(
        call[1:3] == ["release", "upload"] for call in state["calls"]
    )


def test_publisher_creates_and_publishes_a_draft_only_for_current_main(tmp_path):
    result, state = run_publish_script(tmp_path)

    assert result.returncode == 0, result.stderr
    assert state["created_target"] == RELEASE_SHA
    assert state["release_draft"] is False
    assert set(state["release_assets"]) == WATCHERS_TEST_ASSETS
    upload = next(call for call in state["calls"] if call[1:3] == ["release", "upload"])
    assert "--clobber" in upload
    assert any(call[1:3] == ["release", "edit"] for call in state["calls"])


def test_publisher_retries_draft_release_replication_lag(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        draft_lag_views=1,
        draft_lag_uploads=1,
        draft_lag_edits=1,
    )

    assert result.returncode == 0, result.stderr
    assert state["release_draft"] is False
    assert set(state["release_assets"]) == WATCHERS_TEST_ASSETS
    assert state["draft_lag_views"] == 0
    assert state["draft_lag_uploads"] == 0
    assert state["draft_lag_edits"] == 0


def test_publisher_removes_stale_assets_from_an_existing_draft(tmp_path):
    result, state = run_publish_script(
        tmp_path,
        release_exists=True,
        release_draft=True,
        release_assets=["watchers-intel13-obsolete", "watchers-intel13-watchers"],
        tag_exists=True,
    )

    assert result.returncode == 0, result.stderr
    assert [
        "gh",
        "release",
        "delete-asset",
        "watchers-v0.0.2",
        "watchers-intel13-obsolete",
        "--yes",
    ] in state["calls"]
    assert set(state["release_assets"]) == WATCHERS_TEST_ASSETS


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
    assert 'echo "$tag is published but has no matching git tag"' in publish_script
    assert 'Removing stale untagged draft $tag from' in publish_script
    assert 'git fetch --no-tags origin "refs/tags/$tag"' in publish_script
    assert "tag_commit=$(git rev-parse 'FETCH_HEAD^{commit}')" in publish_script
    assert 'if [[ "$tag_commit" != "$GITHUB_SHA" ]]; then' in publish_script


def test_release_dependency_caches_do_not_hash_the_workspace_during_cleanup():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    for job_name in ("build", "test"):
        cache_steps = [
            step
            for step in workflow["jobs"][job_name]["steps"]
            if step.get("uses", "").startswith("actions/cache@")
        ]
        assert cache_steps
        assert all(
            "hashFiles(" not in json.dumps(step.get("with", {})) for step in cache_steps
        )

        for cache_name in ("Restore Go module cache", "Restore Cargo registry cache"):
            step = next(step for step in cache_steps if step.get("name") == cache_name)
            assert step["with"]["key"].endswith("${{ github.sha }}")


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
    assert set(extended_events) == {
        "workflow_dispatch",
        "workflow_run",
        "push",
        "pull_request",
    }
    assert "libs/common-qt/**" in extended_events["push"]["paths"]
    assert "tests/python/test_release_workflow.py" in extended_events["push"]["paths"]
    assert "style-debugger/**" in extended_events["push"]["paths"]
    assert "style-debugger-py/**" in extended_events["push"]["paths"]
    assert "style-debugger/**" in extended_events["pull_request"]["paths"]
    assert "style-debugger-py/**" in extended_events["pull_request"]["paths"]
    for job in extended["jobs"].values():
        assert "github.event.workflow_run.conclusion == 'success'" in job["if"]
        assert (
            "secrets.GHCR_TOKEN || secrets.GITHUB_TOKEN"
            in job["container"]["credentials"]["password"]
        )

    image = yaml.safe_load((workflow_dir / "common-qt-image.yml").read_text())
    image_events = image.get("on", image.get(True, {}))
    assert set(image_events) == {"push", "workflow_dispatch"}
    assert ".github/docker/common-qt/**" in image_events["push"]["paths"]
    login = next(
        step
        for step in image["jobs"]["publish"]["steps"]
        if step.get("name") == "Log in to GHCR"
    )
    assert "vars.GHCR_USERNAME" in login["with"]["username"]
    assert "secrets.GHCR_TOKEN" in login["with"]["password"]
    workflow = yaml.safe_load(WORKFLOW.read_text())
    assert workflow["permissions"] == {"contents": "read"}
    assert workflow["jobs"]["publish"]["permissions"] == {"contents": "write"}


def test_workflows_use_current_node24_action_releases():
    minimum_majors = {
        "actions/checkout": 7,
        "actions/cache": 6,
        "actions/setup-go": 7,
        "actions/upload-artifact": 7,
        "actions/download-artifact": 8,
        "actions/setup-python": 7,
        "docker/setup-buildx-action": 4,
        "docker/login-action": 4,
        "docker/build-push-action": 7,
    }
    uses_pattern = re.compile(r"^\s*(?:-\s*)?uses:\s*([^@\s]+)@v(\d+)", re.MULTILINE)
    found: dict[str, set[int]] = {}
    for workflow_path in sorted((APP_ROOT / ".github/workflows").glob("*.yml")):
        text = workflow_path.read_text(encoding="utf-8")
        for action, major in uses_pattern.findall(text):
            found.setdefault(action, set()).add(int(major))

    assert found
    for action, majors in found.items():
        assert action in minimum_majors, f"add a version policy for {action}"
        assert min(majors) >= minimum_majors[action], (
            f"{action}@{sorted(majors)} predates the Node 24 action release"
        )


def test_safecxx_check_is_an_isolated_parallel_workflow():
    workflow_path = WORKFLOW.parent / "safecxx.yml"
    workflow = yaml.safe_load(workflow_path.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))
    assert "workflow_dispatch" in events
    for event_name in ("push", "pull_request"):
        assert events[event_name]["branches"] == ["main"]
        paths = events[event_name]["paths"]
        assert ".github/workflows/safecxx.yml" in paths
        assert "cmake/**" in paths
        assert "scripts/safecxx-check.py" in paths
        assert "scripts/check-safecxx-unsafes.py" in paths
        assert "scripts/install-safecxx.sh" in paths
        assert "libs/**" in paths
    assert workflow["permissions"] == {"contents": "read"}
    assert workflow["concurrency"]["group"].startswith("safecxx-")
    # The runner context is not available to workflow-level env expressions.
    assert all(
        "${{ runner." not in str(value) for value in workflow.get("env", {}).values()
    )
    job = workflow["jobs"]["safecxx"]
    assert "needs" not in job
    script = "\n".join(step.get("run", "") for step in job["steps"])
    assert "scripts/check-safecxx-unsafes.py" in script
    assert "scripts/install-safecxx.sh" in script
    assert "scripts/safecxx-check.py --build-dir build-safecxx" in script
    assert "SAFECXX" in "\n".join(str(step.get("env", {})) for step in job["steps"])

    # The build, test, and release workflows never depend on or run this check.
    for other in ("release.yml", "common-qt-ci.yml", "common-qt-image.yml"):
        text = (WORKFLOW.parent / other).read_text(encoding="utf-8")
        assert "safecxx" not in text.lower()
        assert "Safe C++" not in text
        other_workflow = yaml.safe_load(text)
        for other_job in other_workflow.get("jobs", {}).values():
            assert "safecxx" not in str(other_job.get("needs", "")).lower()
        workflow_run = other_workflow.get("on", other_workflow.get(True, {})).get(
            "workflow_run"
        )
        if isinstance(workflow_run, dict):
            assert "Safe C++ checks" not in workflow_run.get("workflows", [])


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
            step for step in job["steps"] if step.get("name", "").startswith(step_name)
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
    assert "scripts/ci_release_plan.py" in plan_step["run"]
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


def test_wails_package_installs_are_lockfile_only_and_use_shared_binary_install():
    makefile = (APP_ROOT / "style-debugger-wails/Makefile").read_text(encoding="utf-8")
    assert "pnpm install --frozen-lockfile ||" not in makefile
    assert "$(PNPM) install --frozen-lockfile" in makefile
    install_target = makefile.split("install: build\n", 1)[1].split("\n\n", 1)[0]
    assert "$(call install_binary," in install_target
    assert 'CGO_CFLAGS="$(CFLAGS)" CGO_CXXFLAGS="$(CXXFLAGS)"' in makefile


def test_ci_prefers_qt6_tools_for_qml_tests():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    for job_name in ("build", "test"):
        steps = workflow["jobs"][job_name]["steps"]
        qt_path = next(
            step for step in steps if step.get("name") == "Prefer Qt 6 tools"
        )
        assert "/usr/lib/qt6/bin" in qt_path["run"]


def test_musicplayer_qml_tests_install_their_plasma_runtime_modules():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    install_step = next(
        step
        for step in workflow["jobs"]["test"]["steps"]
        if step.get("name") == "Install app test toolchains and system libraries"
    )

    assert "plasma-workspace plasma5support" in install_step["run"]


def test_musicplayer_plasmoid_tests_import_the_shared_qml_module():
    makefile = (APP_ROOT / "make/musicplayer.mk").read_text(encoding="utf-8")

    assert "QML_MODULE_IMPORT_DIR ?= $(APP_ROOT)/libs/common-qt-qml" in makefile
    assert "$(QML_MODULE_IMPORT_ARG) $(QML_NATIVE_IMPORT_ARG)" in makefile


def test_release_jobs_expose_component_versions_for_installer_status():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    plan_script = next(
        step["run"]
        for step in workflow["jobs"]["plan"]["steps"]
        if step.get("id") == "plan"
    )

    assert workflow["jobs"]["build"]["name"] == (
        "Build ${{ needs.plan.outputs.build_label }} (${{ matrix.cpu }})"
    )
    assert workflow["jobs"]["test"]["name"] == (
        "Test ${{ matrix.release_label }} (${{ matrix.name }})"
    )
    assert workflow["jobs"]["plan"]["outputs"]["publish_matrix"] == (
        "${{ steps.plan.outputs.publish_matrix }}"
    )
    assert workflow["jobs"]["publish"]["name"] == "Publish ${{ matrix.release_label }}"
    assert workflow["jobs"]["publish"]["strategy"]["matrix"]["include"] == (
        "${{ fromJSON(needs.plan.outputs.publish_matrix) }}"
    )
    assert "scripts/ci_release_plan.py" in plan_script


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
    assert license_step["if"] == "needs.plan.outputs.build_uses_rust == 'true'"
    plan = next(
        step for step in workflow["jobs"]["plan"]["steps"] if step.get("id") == "plan"
    )
    assert "scripts/ci_release_plan.py" in plan["run"]
    test_names = {step.get("name") for step in workflow["jobs"]["test"]["steps"]}
    assert "Install cargo-about for Rust dependency notices" not in test_names
