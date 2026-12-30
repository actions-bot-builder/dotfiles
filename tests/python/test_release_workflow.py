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
INSTALLER_WORKFLOW = APP_ROOT / ".github/workflows/installer-rs.yml"
COMMON_QT_WORKFLOW = APP_ROOT / ".github/workflows/common-qt-ci.yml"
RELEASE_SHA = "a" * 40


def publish_script() -> str:
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    return next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the component release"
    )


def installer_plan_script() -> str:
    workflow = yaml.safe_load(INSTALLER_WORKFLOW.read_text(encoding="utf-8"))
    return next(
        step["run"]
        for step in workflow["jobs"]["plan"]["steps"]
        if step.get("id") == "plan"
    )


def run_installer_plan(
    tmp_path: Path,
    releases_json: str,
    release_views: dict[str, dict] | None = None,
) -> tuple[subprocess.CompletedProcess[str], Path]:
    fake_bin = tmp_path / "bin"
    fake_bin.mkdir()
    fake_commands = {
        "gh": """#!/usr/bin/env python3
import json
import os
import sys
if sys.argv[1:2] == ["api"]:
    print(os.environ["FAKE_RELEASES_JSON"])
elif sys.argv[1:3] == ["release", "view"]:
    views = json.loads(os.environ.get("FAKE_RELEASE_VIEWS_JSON", "{}"))
    tag = sys.argv[3] if len(sys.argv) > 3 else ""
    if tag not in views:
        print(f"release {tag} not found", file=sys.stderr)
        raise SystemExit(1)
    print(json.dumps(views[tag]))
else:
    raise SystemExit(f"unexpected gh command: {sys.argv[1:]}")
""",
        "git": "#!/bin/sh\nexit 2\n",
    }
    for name, contents in fake_commands.items():
        executable = fake_bin / name
        executable.write_text(contents, encoding="utf-8")
        executable.chmod(0o755)
    github_output = tmp_path / "github-output"
    github_output.touch()
    environment = {
        **os.environ,
        "EVENT_NAME": "push",
        "FAKE_RELEASES_JSON": releases_json,
        "FAKE_RELEASE_VIEWS_JSON": json.dumps(release_views or {}),
        "GITHUB_OUTPUT": str(github_output),
        "GITHUB_REPOSITORY": "actions-bot-builder/dotfiles",
        "GITHUB_SHA": RELEASE_SHA,
        "PATH": f"{fake_bin}:{os.environ['PATH']}",
        "RUNNER_TEMP": str(tmp_path),
    }
    result = subprocess.run(
        ["bash", "-euo", "pipefail", "-c", installer_plan_script()],
        cwd=APP_ROOT,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )
    return result, github_output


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
        "runtime-bash-completion-completions-watchers",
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


def test_sdk_build_and_publish_are_not_gated_by_tests_or_smoke():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    jobs = workflow["jobs"]

    assert jobs["ensure_commonui_sdk_tag"]["needs"] == ["plan"]
    ensure_script = next(
        step["run"]
        for step in jobs["ensure_commonui_sdk_tag"]["steps"]
        if step.get("name") == "Ensure the CommonUI SDK source tag exists"
    )
    assert "SDK_SMOKE_RESULT" not in ensure_script
    assert "SDK smoke test must pass" not in ensure_script

    build_job = jobs["build_commonui_sdk_package"]
    assert build_job["needs"] == ["plan", "ensure_commonui_sdk_tag"]
    assert "commonui_sdk_smoke" not in build_job["if"]
    assert "checks" not in build_job["if"]
    build_step = next(
        step
        for step in build_job["steps"]
        if step.get("name") == "Build the CommonUI SDK package"
    )
    assert "makepkg" in build_step["run"]
    assert "pacman -U" not in build_step["run"]
    smoke_step = next(
        step
        for step in build_job["steps"]
        if step.get("name") == "Smoke-test the installed SDK package (non-blocking)"
    )
    assert smoke_step["continue-on-error"] is True

    publish_job = jobs["publish_commonui_sdk_package"]
    assert publish_job["needs"] == [
        "plan",
        "ensure_commonui_sdk_tag",
        "build_commonui_sdk_package",
    ]
    assert "checks" not in publish_job["if"]
    assert "commonui_sdk_smoke" not in publish_job["if"]
    assert "needs.test.result" not in publish_job["if"]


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
        assert "plasmoids/**" in paths
        assert "tests/shell/**" in paths
    checks = workflow["jobs"]["checks"]
    run_step = next(
        step["run"]
        for step in checks["steps"]
        if "test-python-contracts" in step.get("run", "")
    )
    assert 'make PYTHON="$test_python" test-python-contracts' in run_step
    assert 'test_python="$RUNNER_TEMP/test-python/bin/python"' in run_step
    install_python_step = next(
        step["run"]
        for step in checks["steps"]
        if step.get("name") == "Install Python test dependencies"
    )
    assert 'python3 -m venv "$RUNNER_TEMP/test-python"' in install_python_step
    assert (
        '"$RUNNER_TEMP/test-python/bin/python" -m pip install'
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
        "test_plasmoid_theme_contract",
        "test_update_notices",
        "test_commonui_sdk_check",
    ):
        assert (APP_ROOT / "tests/python" / f"{name}.py").is_file()
    assert (
        APP_ROOT / "plasmoids/com.user.mytoolbox-widget/tests/tst_mytoolboxutils.qml"
    ).is_file()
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
    eventcalendar_target = makefile.split("test-eventcalendar:\n", 1)[1].split(
        "\n\n", 1
    )[0]
    assert "ensure-eventcalendar-test-deps.sh" in eventcalendar_target
    qml_target = makefile.split("test-eventcalendar-qml:\n", 1)[1].split(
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


def test_installer_workflow_republishes_for_widget_changes():
    workflow = yaml.safe_load(INSTALLER_WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))
    for event_name in ("push", "pull_request"):
        assert "plasmoids/**" in events[event_name]["paths"]
    assert '"plasmoids",' in installer_plan_script()
    publish_script = next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the versioned Rust daemon release"
    )
    assert '"plasmoids"' in publish_script
    build_script = next(
        step["run"]
        for step in workflow["jobs"]["build"]["steps"]
        if step.get("name") == "Build portable x86_64 release binary"
    )
    assert 'python3 install_payload.py .. "$payload"' in build_script
    assert 'tar -C "$payload" -czf "$out/commonui-installer-payload.tar.gz" .' in build_script


def test_installer_bootstrap_tag_tracks_the_current_release_commit():
    workflow = yaml.safe_load(INSTALLER_WORKFLOW.read_text(encoding="utf-8"))
    bootstrap_script = next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Update rolling bootstrap release"
    )

    retarget = 'gh api --method PATCH "repos/$GITHUB_REPOSITORY/git/refs/tags/$latest_tag"'
    assert retarget in bootstrap_script
    assert '-f "sha=$GITHUB_SHA" -F force=true' in bootstrap_script
    assert bootstrap_script.index(retarget) < bootstrap_script.index(
        'gh release upload "$latest_tag"'
    )
    stale_skip = (
        'echo "main moved to $current_main without changing installer-rs or payload '
        'files; skipping stale bootstrap release update"'
    )
    assert stale_skip in bootstrap_script
    assert bootstrap_script.index(stale_skip) < bootstrap_script.index(
        'latest_tag="commonui-installer-latest"'
    )
    assert (
        'gh release edit "$latest_tag" --target "$GITHUB_SHA"'
        in bootstrap_script
    )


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


def test_rust_app_makefiles_stamp_release_version_and_channel():
    manifest = json.loads(
        (APP_ROOT / "release-components.json").read_text(encoding="utf-8")
    )
    expected = {
        item["id"]: item
        for item in manifest["components"]
        if item.get("language") == "rust" and item.get("release")
    }
    assert expected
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
        cargo = (app_dir / "Cargo.toml").read_text(encoding="utf-8")
        assert 'rust-common = { path = "../libs/rust-common" }' in cargo
        source = "\n".join(
            path.read_text(encoding="utf-8", errors="replace")
            for path in sorted(app_dir.rglob("*.rs"))
            if "target" not in path.relative_to(app_dir).parts
        )
        assert "versioncheck::start_startup" in source
        assert f'Build::stamped("{component}")' in source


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
    assert "musicplayer" in json.loads(outputs["test_components"])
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
        if "make check-generated" in step.get("run", "")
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


def test_source_only_version_changes_still_run_their_selected_tests():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))

    jobs = workflow["jobs"]
    for job, output in (("build", "components"), ("test", "test_components")):
        condition = jobs[job]["if"]
        assert "github.event_name == 'push'" in condition
        assert "github.event_name == 'workflow_dispatch'" in condition
        assert "inputs.full_validation" in condition
        assert f"needs.plan.outputs.{output} != '[]'" in condition
    for job_name in ("build", "test"):
        assert "checks" not in jobs[job_name]["needs"]
    assert jobs["checks"]["continue-on-error"] is True
    assert jobs["test"]["continue-on-error"] is True
    assert jobs["commonui_sdk_smoke"]["continue-on-error"] is True
    assert jobs["commonui_sdk_smoke"]["needs"] == ["plan"]
    for job_name in (
        "ensure_commonui_sdk_tag",
        "build_commonui_sdk_package",
        "publish_commonui_sdk_package",
        "publish",
    ):
        assert "checks" not in jobs[job_name]["needs"]
        assert "commonui_sdk_smoke" not in jobs[job_name]["needs"]
    assert jobs["publish"]["needs"] == [
        "plan",
        "build",
        "publish_commonui_sdk_package",
    ]
    assert jobs["publish"]["strategy"]["fail-fast"] is False
    assert "!cancelled()" in jobs["publish"]["if"]
    assert "needs.plan.outputs.sdk_package_required != 'true'" in jobs["publish"]["if"]
    assert "needs.publish_commonui_sdk_package.result == 'success'" in jobs["publish"]["if"]
    assert "test" not in jobs["publish"]["needs"]
    assert "needs.test.result" not in jobs["publish"]["if"]
    assert "needs.checks.result" not in jobs["publish"]["if"]
    assert "needs.build.result" not in jobs["publish"]["if"]
    assert "needs.plan.outputs.components != '[]'" in jobs["publish"]["if"]
    build_upload = next(
        step
        for step in jobs["build"]["steps"]
        if step.get("with", {}).get("name", "").startswith("app-binaries-")
    )
    assert build_upload["if"] == "always()"
    assert build_upload["with"]["if-no-files-found"] == "warn"
    assert "test" in jobs["record_test_status"]["needs"]
    test_status_condition = jobs["record_test_status"]["if"]
    assert "needs.test.result" not in test_status_condition
    assert "needs.publish.result" not in test_status_condition
    assert (
        "!contains(github.event.head_commit.message, '[full-validation]')"
        in test_status_condition
    )
    assert "needs.plan.outputs.components != '[]'" in test_status_condition
    test_step = next(
        step
        for step in jobs["test"]["steps"]
        if step.get("name") == "Test selected apps on the runner CPU"
    )
    assert "TEST_RESULTS_FILE" in test_step["env"]
    assert "for component in $COMPONENTS" in test_step["run"]
    assert 'failures+=("$component")' in test_step["run"]
    upload_step = next(
        step
        for step in jobs["test"]["steps"]
        if step.get("name") == "Upload component test results"
    )
    assert upload_step["if"] == "always()"
    assert upload_step["with"]["name"] == "test-results-${{ matrix.name }}"
    record_script = next(
        step["run"]
        for step in jobs["record_test_status"]["steps"]
        if step.get("name") == "Record the test result for this release"
    )
    assert "scripts/app_release_status.py" in record_script
    assert "TEST_COMPONENTS" in jobs["record_test_status"]["steps"][-1]["env"]
    assert 'git fetch --no-tags origin "refs/tags/$tag"' in record_script
    assert "tag_commit=$(git rev-parse 'FETCH_HEAD^{commit}')" in record_script
    assert 'if [[ "$tag_commit" != "$GITHUB_SHA" ]]; then' in record_script
    assert record_script.index(
        'if [[ "$tag_commit" != "$GITHUB_SHA" ]]; then'
    ) < record_script.index('gh release view "$tag" --json body --jq .body')


def test_test_shard_records_each_component_and_continues_after_failure(tmp_path):
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    test_step = next(
        step
        for step in workflow["jobs"]["test"]["steps"]
        if step.get("name") == "Test selected apps on the runner CPU"
    )
    fake_bin = tmp_path / "bin"
    fake_bin.mkdir()
    call_log = tmp_path / "calls.log"
    fake_python = fake_bin / "python3"
    fake_python.write_text(
        """#!/bin/sh
printf '%s\n' "$*" >> "$CALL_LOG"
case "$*" in
  *"--app app-a"*) exit 1 ;;
esac
exit 0
""",
        encoding="utf-8",
    )
    fake_python.chmod(0o755)
    results_file = tmp_path / "runner-temp" / "test-results" / "cpp-apps.tsv"
    summary = tmp_path / "summary.md"
    environment = {
        **os.environ,
        "PATH": f"{fake_bin}{os.pathsep}{os.environ['PATH']}",
        "CALL_LOG": str(call_log),
        "COMPONENTS": "app-a app-b",
        "TMPDIR": str(tmp_path / "runner-temp" / "snapshot-tmp"),
        "TEST_RESULTS_FILE": str(results_file),
        "GITHUB_STEP_SUMMARY": str(summary),
    }

    result = subprocess.run(
        ["bash", "-c", test_step["run"]],
        cwd=tmp_path,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 0, result.stderr
    assert results_file.read_text(encoding="utf-8") == (
        "app-a\tfailure\napp-b\tsuccess\n"
    )
    calls = call_log.read_text(encoding="utf-8")
    assert "test --app app-a --cpu native" in calls
    assert "test --app app-b --cpu native" in calls
    assert "Tests failed for: app-a" in result.stdout
    assert "### Tests failed (non-blocking)" in summary.read_text(encoding="utf-8")


def test_wails_fluidui_tests_run_in_a_non_blocking_job():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    job = workflow["jobs"]["style_debugger_wails_fluidui_tests"]

    assert job["continue-on-error"] is True
    assert "needs" not in job
    setup_go = next(
        step
        for step in job["steps"]
        if step.get("uses", "").startswith("actions/setup-go@")
    )
    assert setup_go["with"]["go-version-file"] == "style-debugger-wails-fluidui/go.mod"
    test_step = next(
        step
        for step in job["steps"]
        if step.get("name") == "Run Wails FluidUI headless tests (non-blocking)"
    )
    assert test_step["continue-on-error"] is True
    assert "make -C style-debugger-wails-fluidui test-headless" in test_step["run"]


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
    raise SystemExit(0 if state.get("tag_exists", True) else 128)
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
state_path.write_text(json.dumps(state))
if args[:2] == ["release", "view"]:
    if not state.get("release_exists", True):
        raise SystemExit(1)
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
        "TEST_COMPONENTS": json.dumps(["app-a"]),
        "TEST_URL": "https://github.com/actions-bot-builder/dotfiles/actions/runs/12345",
        "RUNNER_TEMP": str(runner_temp),
    }
    results_dir = runner_temp / "all-test-results"
    results_dir.mkdir()
    (results_dir / "cpp-apps.tsv").write_text("app-a\tsuccess\n", encoding="utf-8")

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

    state_path.write_text(
        json.dumps({"tag_commit": tested_sha, "gh_calls": []}), encoding="utf-8"
    )
    (results_dir / "cpp-apps.tsv").write_text("app-a\tfailure\n", encoding="utf-8")
    failed_result = subprocess.run(
        ["bash", "-c", script],
        cwd=tmp_path,
        env=current_environment,
        capture_output=True,
        text=True,
        check=False,
    )
    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert failed_result.returncode == 0, failed_result.stderr
    assert "CI tests: **failed**" in state["updated_notes"]

    state_path.write_text(
        json.dumps({"tag_commit": tested_sha, "tag_exists": False, "gh_calls": []}),
        encoding="utf-8",
    )
    (results_dir / "cpp-apps.tsv").write_text("app-a\tsuccess\n", encoding="utf-8")
    missing_tag = subprocess.run(
        ["bash", "-c", script],
        cwd=tmp_path,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )
    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert missing_tag.returncode == 0, missing_tag.stderr
    assert "no published release tag exists" in missing_tag.stdout
    assert state["gh_calls"] == []
    assert "updated_notes" not in state

    state_path.write_text(
        json.dumps(
            {
                "tag_commit": tested_sha,
                "tag_exists": True,
                "release_exists": False,
                "gh_calls": [],
            }
        ),
        encoding="utf-8",
    )
    missing_release = subprocess.run(
        ["bash", "-c", script],
        cwd=tmp_path,
        env=current_environment,
        capture_output=True,
        text=True,
        check=False,
    )
    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert missing_release.returncode == 0, missing_release.stderr
    assert "no published release exists" in missing_release.stdout
    assert state["gh_calls"] == [["release", "view", "app-a-v0.0.5", "--json", "body", "--jq", ".body"]]
    assert "updated_notes" not in state

    state_path.write_text(
        json.dumps({"tag_commit": tested_sha, "gh_calls": []}), encoding="utf-8"
    )
    skipped_result = subprocess.run(
        ["bash", "-c", script],
        cwd=tmp_path,
        env={**current_environment, "TEST_COMPONENTS": json.dumps(["other-app"])},
        capture_output=True,
        text=True,
        check=False,
    )
    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert skipped_result.returncode == 0, skipped_result.stderr
    assert "CI tests: **skipped**" in state["updated_notes"]

    state_path.write_text(
        json.dumps({"tag_commit": tested_sha, "gh_calls": []}), encoding="utf-8"
    )
    (results_dir / "cpp-apps.tsv").unlink()
    missing_results = subprocess.run(
        ["bash", "-c", script],
        cwd=tmp_path,
        env=current_environment,
        capture_output=True,
        text=True,
        check=False,
    )
    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert missing_results.returncode == 0, missing_results.stderr
    assert "CI tests: **failed**" in state["updated_notes"]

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


def test_installer_plan_recovers_releases_missing_from_the_release_list(tmp_path):
    release_views = {
        f"commonui-installer-v0.1.{patch}": {
            "isDraft": False,
            "isPrerelease": False,
            "body": f"Built from {'b' * 40}.",
        }
        for patch in range(29)
    }
    result, github_output = run_installer_plan(
        tmp_path, "[[]]", release_views
    )

    assert result.returncode == 0, result.stderr
    assert github_output.read_text(encoding="utf-8").splitlines() == [
        "version=0.1.29",
        "tag=commonui-installer-v0.1.29",
        "publish_required=true",
    ]


def test_installer_plan_increments_past_a_tagless_published_base_version(tmp_path):
    release_views = {
        "commonui-installer-v0.1.0": {
            "isDraft": False,
            "isPrerelease": False,
            "body": f"Built from {'b' * 40}.",
        }
    }
    result, github_output = run_installer_plan(
        tmp_path, "[[]]", release_views
    )

    assert result.returncode == 0, result.stderr
    assert github_output.read_text(encoding="utf-8").splitlines() == [
        "version=0.1.1",
        "tag=commonui-installer-v0.1.1",
        "publish_required=true",
    ]


def test_installer_plan_does_not_skip_for_a_newer_release(tmp_path):
    releases = [
        [
            {
                "tag_name": "commonui-installer-v0.1.1",
                "draft": False,
                "prerelease": False,
            }
        ]
    ]
    result, github_output = run_installer_plan(tmp_path, json.dumps(releases))

    assert result.returncode == 0, result.stderr
    assert github_output.read_text(encoding="utf-8").splitlines() == [
        "version=0.1.2",
        "tag=commonui-installer-v0.1.2",
        "publish_required=true",
    ]


def test_installer_publish_creates_missing_release_tag():
    workflow = yaml.safe_load(INSTALLER_WORKFLOW.read_text(encoding="utf-8"))
    publish_step = next(
        step
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the versioned Rust daemon release"
    )
    publish_script = publish_step["run"]
    rolling_step = next(
        step
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Update rolling bootstrap release"
    )

    assert publish_step["id"] == "publish_installer_release"
    assert 'gh api --method POST "repos/$GITHUB_REPOSITORY/git/refs"' in publish_script
    assert 'gh release create "$TAG" --verify-tag --draft' in publish_script
    assert 'echo "skip_release=true" >> "$GITHUB_OUTPUT"' in publish_script
    assert publish_script.index("assert_current_main\ntag_exists=false") < publish_script.index(
        'gh api --method POST "repos/$GITHUB_REPOSITORY/git/refs"'
    )
    assert publish_script.index('echo "skip_release=true"') < publish_script.index(
        'gh api --method POST "repos/$GITHUB_REPOSITORY/git/refs"'
    )
    assert rolling_step["if"] == (
        "steps.publish_installer_release.outputs.skip_release != 'true'"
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
        "!contains(github.event.head_commit.message, '[full-validation]')"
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
    assert "test" not in workflow["jobs"]["publish"]["needs"]


def test_release_api_creates_new_tag_at_the_built_commit():
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    publisher = next(
        step["run"]
        for step in workflow["jobs"]["publish"]["steps"]
        if step.get("name") == "Publish the component release"
    )

    assert 'gh release create "$tag" --draft --target "$GITHUB_SHA"' in publisher
    assert 'git push origin "$GITHUB_SHA:refs/tags/$tag"' not in publisher
    assert 'echo "$tag is published but has no matching git tag"' in publisher
    assert 'Removing stale untagged draft $tag from' in publisher
    assert 'git fetch --no-tags origin "refs/tags/$tag"' in publisher
    assert "tag_commit=$(git rev-parse 'FETCH_HEAD^{commit}')" in publisher
    assert 'if [[ "$tag_commit" != "$GITHUB_SHA" ]]; then' in publisher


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


def test_mytoolbox_ci_runs_headless_race_tests_on_prs():
    workflow = yaml.safe_load(
        (APP_ROOT / ".github/workflows/mytoolbox-ci.yml").read_text(encoding="utf-8")
    )
    events = workflow.get("on", workflow.get(True, {}))
    assert "workflow_dispatch" in events
    for event_name in ("push", "pull_request"):
        assert events[event_name]["branches"] == ["main"]
        paths = events[event_name]["paths"]
        for required in (
            ".github/workflows/mytoolbox-ci.yml",
            "rclone-go/mytoolbox/**",
            "rclone-go/omnitray/**",
            "rclone-go/omnitray-plugin-api/**",
            "rclone-go/omnitray-rclone-plugin/**",
            "libs/**",
            "watchlistd/**",
        ):
            assert required in paths
    assert workflow["permissions"] == {"contents": "read"}
    assert workflow["concurrency"]["group"].startswith("mytoolbox-")
    job = workflow["jobs"]["test"]
    assert "continue-on-error" not in job
    step = next(
        step
        for step in job["steps"]
        if step.get("name") == "Run MyToolbox tests headless"
    )
    assert step["env"]["QT_QPA_PLATFORM"] == "offscreen"
    for variable in (
        "XDG_CONFIG_HOME",
        "XDG_CACHE_HOME",
        "XDG_DATA_HOME",
        "XDG_STATE_HOME",
        "TMPDIR",
        "DOTFILES_SYNC_REPO",
    ):
        assert variable in step["env"]
    assert "make -C rclone-go/mytoolbox test-race" in step["run"]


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
