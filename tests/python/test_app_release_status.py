import importlib.util
import json
from pathlib import Path

import pytest


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts" / "app_release_status.py"
SPEC = importlib.util.spec_from_file_location("app_release_status", SCRIPT)
app_release_status = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(app_release_status)


RUN_URL = "https://github.com/actions-bot-builder/dotfiles/actions/runs/12345"


def test_release_notes_include_a_machine_readable_test_result_and_link():
    notes = app_release_status.render_release_notes(
        "Built from abc123.",
        component="mymedia",
        version="v0.0.2",
        result="failure",
        url=RUN_URL,
        repo="actions-bot-builder/dotfiles",
    )

    assert "CI tests: **failed**" in notes
    assert f"[open test run]({RUN_URL})" in notes
    marker = notes.split("<!-- commonui-ci-tests: ", 1)[1].split(" -->", 1)[0]
    assert json.loads(marker) == {
        "schema_version": 1,
        "component": "mymedia",
        "version": "v0.0.2",
        "result": "failure",
        "url": RUN_URL,
    }


def test_updating_the_result_replaces_old_status_without_growing_notes():
    initial = app_release_status.render_release_notes(
        "Built from abc123.",
        component="mymedia",
        version="v0.0.2",
        result="pending",
        url=RUN_URL,
        repo="actions-bot-builder/dotfiles",
    )
    final = app_release_status.render_release_notes(
        initial,
        component="mymedia",
        version="v0.0.2",
        result="success",
        url=RUN_URL,
        repo="actions-bot-builder/dotfiles",
    )

    assert final.count("CI tests:") == 1
    assert final.count("commonui-ci-tests:") == 1
    assert "CI tests: **passed**" in final
    assert "CI tests: **running**" not in final
    assert "Built from abc123." in final


@pytest.mark.parametrize(
    ("component", "version", "result", "url"),
    [
        ("../bad", "v0.0.1", "success", RUN_URL),
        ("mymedia", "v0.0.01", "success", RUN_URL),
        ("mymedia", "v0.0.1", "cancelled", RUN_URL),
        ("mymedia", "v0.0.1", "success", "https://evil.example/actions/runs/123"),
        (
            "mymedia",
            "v0.0.1",
            "success",
            "https://github.com/other/repo/actions/runs/123",
        ),
    ],
)
def test_release_notes_reject_invalid_status_metadata(component, version, result, url):
    with pytest.raises(ValueError):
        app_release_status.render_release_notes(
            "Built from abc123.",
            component=component,
            version=version,
            result=result,
            url=url,
            repo="actions-bot-builder/dotfiles",
        )
