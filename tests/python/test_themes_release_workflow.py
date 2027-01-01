from pathlib import Path

import yaml

ROOT = Path(__file__).resolve().parents[2]
WORKFLOW = ROOT / ".github/workflows/themes-release.yml"


def test_themes_release_workflow_triggers_and_permissions() -> None:
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    events = workflow.get("on", workflow.get(True, {}))

    for event_name in ("push", "pull_request"):
        paths = events[event_name]["paths"]
        assert "libs/design-tokens/**" in paths
        assert "libs/schemas/**" in paths
        assert "scripts/gen-design-tokens.sh" in paths
        assert ".github/workflows/themes-release.yml" in paths

    assert workflow["permissions"] == {"contents": "read"}
    assert workflow["jobs"]["publish"]["permissions"] == {"contents": "write"}


def test_themes_release_workflow_bundles_all_themes_and_updates_rolling_tag() -> None:
    workflow = yaml.safe_load(WORKFLOW.read_text(encoding="utf-8"))
    jobs = workflow["jobs"]
    build_run = "\n".join(
        step.get("run", "") for step in jobs["build"]["steps"] if isinstance(step, dict)
    )
    assert "./scripts/gen-design-tokens.sh --check" in build_run
    assert "commonui-themes.tar.gz" in build_run
    assert "sha256sum commonui-themes.tar.gz > commonui-themes.tar.gz.sha256" in build_run
    assert "themes-manifest.json" in build_run
    for target in ("kde", "zed", "winc", "vscode", "chrome"):
        assert target in build_run

    publish_run = "\n".join(
        step.get("run", "") for step in jobs["publish"]["steps"] if isinstance(step, dict)
    )
    assert "commonui-themes-latest" in publish_run
    assert 'test -s "dist/$asset.sha256"' in publish_run
    assert '(cd dist && sha256sum -c "$asset.sha256")' in publish_run
    assert "github.event_name == 'push'" in jobs["publish"]["if"]
