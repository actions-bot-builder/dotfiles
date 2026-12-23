import importlib.util
import json
import subprocess
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts" / "what_to_release.py"
SPEC = importlib.util.spec_from_file_location("what_to_release", SCRIPT)
what_to_release = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(what_to_release)


def _git(cwd: Path, *args: str) -> str:
    return subprocess.run(
        ["git", *args],
        cwd=cwd,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()


def _commit_all(cwd: Path, message: str) -> str:
    _git(cwd, "add", "-A")
    _git(
        cwd,
        "-c",
        "user.name=Test",
        "-c",
        "user.email=test@example.invalid",
        "commit",
        "-q",
        "-m",
        message,
    )
    return _git(cwd, "rev-parse", "HEAD")


def _manifest(*components: dict) -> dict:
    return {
        "schema_version": 1,
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {
            "native": {"cxx": "x86-64", "rust": "x86-64", "goamd64": "v1"}
        },
        "components": list(components),
    }


def _write_manifest(repo: Path, manifest: dict) -> None:
    (repo / "release-components.json").write_text(
        json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
    )


def _point_to_repo(monkeypatch, repo: Path) -> None:
    monkeypatch.setattr(what_to_release.app_build, "APPS_ROOT", repo)
    monkeypatch.setattr(what_to_release.app_build, "REPO_ROOT", repo)
    monkeypatch.setattr(
        what_to_release.app_build, "MANIFEST_PATH", repo / "release-components.json"
    )


def _sample_manifest(mytoolbox_version: str = "v0.0.25") -> dict:
    return _manifest(
        {
            "id": "omnitray",
            "version": "v0.0.2",
            "release": False,
            "language": "go",
            "path": "rclone-go/omnitray",
            "target": None,
            "depends_on": [],
        },
        {
            "id": "mytoolbox",
            "version": mytoolbox_version,
            "release": True,
            "install": "binary",
            "language": "go",
            "path": "rclone-go/mytoolbox",
            "target": "build-release",
            "artifact": "{app}/mytoolbox",
            "go_license_packages": ["."],
            "depends_on": ["omnitray"],
        },
    )


def test_detects_committed_and_uncommitted_changes_when_remote_tag_not_fetched(
    tmp_path, monkeypatch, capsys
):
    remote = tmp_path / "remote.git"
    _git(tmp_path, "init", "--bare", "-q", str(remote))
    repo = tmp_path / "repo"
    _git(tmp_path, "clone", "-q", str(remote), str(repo))
    _git(repo, "checkout", "-q", "-b", "main")

    (repo / "rclone-go/omnitray").mkdir(parents=True)
    (repo / "rclone-go/omnitray/app.go").write_text("package omnitray\n", encoding="utf-8")
    (repo / "rclone-go/mytoolbox/updates").mkdir(parents=True)
    (repo / "rclone-go/mytoolbox/updates/checker.go").write_text(
        "package updates\n", encoding="utf-8"
    )
    _write_manifest(repo, _sample_manifest("v0.0.25"))
    _commit_all(repo, "v0.0.25")
    _git(repo, "tag", "mytoolbox-v0.0.25")

    # Push v0.0.26 to origin/main without creating/fetching mytoolbox-v0.0.26 locally.
    _write_manifest(repo, _sample_manifest("v0.0.26"))
    _commit_all(repo, "bump mytoolbox to v0.0.26")
    _git(repo, "push", "-q", "-u", "origin", "main")

    _point_to_repo(monkeypatch, repo)

    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "Nothing to release."

    # Test-only changes do not trigger a release.
    (repo / "rclone-go/mytoolbox/updates/updates_test.go").write_text(
        "package updates\n", encoding="utf-8"
    )
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "Nothing to release."

    # Releasable Go change in the working tree triggers mytoolbox.
    (repo / "rclone-go/mytoolbox/updates/checker.go").write_text(
        "package updates\n// changed\n", encoding="utf-8"
    )
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "make version APP=mytoolbox"

    # After committing the change locally (ahead of origin/main), it still triggers.
    _commit_all(repo, "update checker")
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "make version APP=mytoolbox"

    # Once bumped locally relative to origin/main, nothing else is needed.
    _write_manifest(repo, _sample_manifest("v0.0.27"))
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "Nothing to release."

    _commit_all(repo, "bump mytoolbox to v0.0.27")
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "Nothing to release."


def test_detects_dependency_changes_without_any_local_tags(tmp_path, monkeypatch, capsys):
    remote = tmp_path / "remote.git"
    _git(tmp_path, "init", "--bare", "-q", str(remote))
    repo = tmp_path / "repo"
    _git(tmp_path, "clone", "-q", str(remote), str(repo))
    _git(repo, "checkout", "-q", "-b", "main")

    (repo / "rclone-go/omnitray").mkdir(parents=True)
    (repo / "rclone-go/omnitray/app.go").write_text("package omnitray\n", encoding="utf-8")
    (repo / "rclone-go/mytoolbox/updates").mkdir(parents=True)
    (repo / "rclone-go/mytoolbox/updates/checker.go").write_text(
        "package updates\n", encoding="utf-8"
    )
    _write_manifest(repo, _sample_manifest("v0.0.26"))
    _commit_all(repo, "initial")
    _git(repo, "push", "-q", "-u", "origin", "main")

    (repo / "rclone-go/omnitray/app.go").write_text(
        "package omnitray\n// changed\n", encoding="utf-8"
    )
    _commit_all(repo, "change omnitray")

    _point_to_repo(monkeypatch, repo)
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "make version APP=omnitray"


def test_local_only_repo_uses_local_tags(tmp_path, monkeypatch, capsys):
    repo = tmp_path / "repo"
    (repo / "rclone-go/omnitray").mkdir(parents=True)
    (repo / "rclone-go/omnitray/app.go").write_text("package omnitray\n", encoding="utf-8")
    (repo / "rclone-go/mytoolbox/updates").mkdir(parents=True)
    (repo / "rclone-go/mytoolbox/updates/checker.go").write_text(
        "package updates\n", encoding="utf-8"
    )
    _write_manifest(repo, _sample_manifest("v0.0.26"))
    _git(repo, "init", "-q")
    _commit_all(repo, "v0.0.26")
    _git(repo, "tag", "mytoolbox-v0.0.26")

    (repo / "rclone-go/mytoolbox/updates/checker.go").write_text(
        "package updates\n// changed\n", encoding="utf-8"
    )
    _commit_all(repo, "change mytoolbox")

    _point_to_repo(monkeypatch, repo)
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "make version APP=mytoolbox"

    _write_manifest(repo, _sample_manifest("v0.0.27"))
    assert what_to_release.main() == 0
    assert capsys.readouterr().out.strip() == "Nothing to release."
