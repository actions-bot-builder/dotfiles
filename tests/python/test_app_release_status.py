import importlib.util
import io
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


@pytest.mark.parametrize(
    ("repo", "url"),
    [
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/actions-bot-builder/dotfiles/actions/runs/1",
            id="canonical",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "HTTPS://GitHub.com/actions-bot-builder/dotfiles/actions/runs/000123",
            id="uppercase-host-and-leading-zero-run-id",
        ),
        pytest.param(
            "example/app",
            "https://github.com/example/app/actions/runs/999999999999999999999",
            id="other-repository-large-run-id",
        ),
    ],
)
def test_validate_run_url_accepts_repository_workflow_runs(repo, url):
    app_release_status.validate_run_url(repo, url)


@pytest.mark.parametrize(
    "repo",
    [
        pytest.param("owner", id="missing-name"),
        pytest.param("owner/name/extra", id="extra-segment"),
        pytest.param("owner/..", id="dot-segment"),
        pytest.param("../dotfiles", id="leading-dot-segment"),
    ],
)
def test_validate_run_url_rejects_invalid_repository_names(repo):
    with pytest.raises(ValueError, match="repository must use owner/name form"):
        app_release_status.validate_run_url(repo, RUN_URL)


@pytest.mark.parametrize(
    ("repo", "url"),
    [
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL.replace("https://", "http://"),
            id="http-scheme",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://evil.example/actions-bot-builder/dotfiles/actions/runs/1",
            id="wrong-host",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://user@github.com/actions-bot-builder/dotfiles/actions/runs/1",
            id="userinfo",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://user:password@github.com/actions-bot-builder/dotfiles/actions/runs/1",
            id="password-userinfo",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com:443/actions-bot-builder/dotfiles/actions/runs/1",
            id="explicit-port",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL + "?foo=bar",
            id="query-string",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL + "?",
            id="empty-query-marker",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL + "#fragment",
            id="fragment",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL + "#",
            id="empty-fragment-marker",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/other/repo/actions/runs/12345",
            id="different-repository",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/actions-bot-builder/dotfiles/actions/runs/12345/extra",
            id="trailing-path-segment",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL + "/",
            id="trailing-slash",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/actions-bot-builder/dotfiles/actions/runs/",
            id="empty-run-id",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/actions-bot-builder/dotfiles/actions/runs/abc",
            id="non-numeric-run-id",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/actions-bot-builder/dotfiles/actions/runs/\u0661\u0662\u0663",
            id="unicode-digit-run-id",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/actions-bot-builder/dotfiles/actions/runs/%31",
            id="percent-encoded-run-id",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL + "\n",
            id="trailing-newline",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "\n" + RUN_URL,
            id="leading-newline",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL.replace("actions/runs", "actions/runs\t"),
            id="embedded-tab",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            " " + RUN_URL,
            id="leading-space",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            RUN_URL + " ",
            id="trailing-space",
        ),
        pytest.param(
            "actions-bot-builder/dotfiles",
            "https://github.com/actions-bot-builder/dotfiles/actions/workflows/1",
            id="not-a-run-url",
        ),
    ],
)
def test_validate_run_url_table_driven_rejections(repo, url):
    with pytest.raises(ValueError, match="test URL must point to a workflow run"):
        app_release_status.validate_run_url(repo, url)


@pytest.mark.parametrize(
    ("result", "label"),
    [
        ("pending", "running"),
        ("success", "passed"),
        ("failure", "failed"),
        ("skipped", "skipped"),
    ],
)
def test_release_notes_table_driven_result_labels(result, label):
    notes = app_release_status.render_release_notes(
        "",
        component="mymedia",
        version="v0.0.2",
        result=result,
        url=RUN_URL,
        repo="actions-bot-builder/dotfiles",
    )

    assert f"CI tests: **{label}** — [open test run]({RUN_URL})." in notes
    marker = notes.split("<!-- commonui-ci-tests: ", 1)[1].split(" -->", 1)[0]
    assert json.loads(marker)["result"] == result


@pytest.mark.parametrize(
    ("body", "cleaned_body"),
    [
        ("", ""),
        ("   \n\n", ""),
        ("Built from abc123.", "Built from abc123."),
        ("Built from abc123.\n\n", "Built from abc123."),
        ("Line one\n\nLine two", "Line one\n\nLine two"),
    ],
)
def test_release_notes_table_driven_body_normalization(body, cleaned_body):
    notes = app_release_status.render_release_notes(
        body,
        component="mymedia",
        version="v0.0.2",
        result="success",
        url=RUN_URL,
        repo="actions-bot-builder/dotfiles",
    )

    expected_prefix = f"{cleaned_body}\n\n" if cleaned_body else ""
    assert notes.startswith(
        expected_prefix
        + f"CI tests: **passed** — [open test run]({RUN_URL}).\n\n"
        + "<!-- commonui-ci-tests: "
    )
    assert notes.endswith(" -->\n")
    assert notes.count("CI tests:") == 1
    assert notes.count("commonui-ci-tests:") == 1


def test_release_notes_removes_all_previous_markers_and_keeps_extra_body():
    old_marker = (
        '<!-- commonui-ci-tests: {"component":"mymedia","result":"failure",'
        '"schema_version":1,"url":"' + RUN_URL + '","version":"v0.0.2"} -->'
    )
    body = (
        "Intro line\n\n"
        "CI tests: **failed** — [old run](https://example.invalid).\n\n"
        f"{old_marker}\n\n"
        "Middle line\n"
        f"{old_marker}\n"
        "Final line\n"
    )

    notes = app_release_status.render_release_notes(
        body,
        component="mymedia",
        version="v0.0.2",
        result="success",
        url=RUN_URL,
        repo="actions-bot-builder/dotfiles",
    )

    assert "Intro line" in notes
    assert "Middle line" in notes
    assert "Final line" in notes
    assert "old run" not in notes
    assert "failure" not in notes
    assert notes.count("CI tests:") == 1
    assert notes.count("commonui-ci-tests:") == 1
    assert notes.endswith(" -->\n")


@pytest.mark.parametrize(
    ("args", "expected_code", "expected_output"),
    [
        pytest.param(
            [
                "--repo",
                "actions-bot-builder/dotfiles",
                "--component",
                "mymedia",
                "--version",
                "v0.0.2",
                "--result",
                "success",
                "--url",
                RUN_URL,
            ],
            0,
            "CI tests: **passed**",
            id="success",
        ),
        pytest.param(
            [
                "--repo",
                "actions-bot-builder/dotfiles",
                "--component",
                "../bad",
                "--version",
                "v0.0.2",
                "--result",
                "success",
                "--url",
                RUN_URL,
            ],
            2,
            "app-release-status: component id is invalid",
            id="invalid-component",
        ),
        pytest.param(
            [
                "--repo",
                "actions-bot-builder/dotfiles",
                "--component",
                "mymedia",
                "--version",
                "v0.0.2",
                "--result",
                "success",
                "--url",
                RUN_URL + "\n",
            ],
            2,
            "app-release-status: test URL must point to a workflow run",
            id="invalid-url",
        ),
    ],
)
def test_release_status_cli_table_driven(args, expected_code, expected_output, capsys, monkeypatch):
    monkeypatch.setattr(app_release_status.sys, "stdin", io.StringIO("Built from abc123.\n"))

    code = app_release_status.main(args)

    captured = capsys.readouterr()
    assert code == expected_code
    if expected_code == 0:
        assert expected_output in captured.out
        assert "Built from abc123." in captured.out
    else:
        assert expected_output in captured.err
