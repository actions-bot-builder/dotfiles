#!/usr/bin/env python3
"""Keep the CI test result and workflow link in a component release's notes."""

from __future__ import annotations

import argparse
import json
import re
import sys
from urllib.parse import urlsplit


VERSION_RE = re.compile(r"^v0\.0\.(0|[1-9][0-9]*)$")
COMPONENT_RE = re.compile(r"^[A-Za-z0-9][A-Za-z0-9_-]*$")
REPO_RE = re.compile(r"^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")
RESULTS = {"pending", "success", "failure", "skipped"}
MARKER_RE = re.compile(r"(?m)^<!-- commonui-ci-tests: [^\r\n]* -->[ \t]*\r?\n?")
SUMMARY_RE = re.compile(
    r"(?m)^CI tests: \*\*(?:running|passed|failed|skipped)\*\* — "
    r"\[open test run\]\(https://github\.com/[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+"
    r"/actions/runs/[0-9]+\)\.[ \t]*\r?\n?"
)


def validate_run_url(repo: str, url: str) -> None:
    if not REPO_RE.fullmatch(repo) or any(part in {".", ".."} for part in repo.split("/", 1)):
        raise ValueError("repository must use owner/name form")
    owner, name = repo.split("/", 1)
    if any(
        character.isspace() or ord(character) < 0x20 or ord(character) == 0x7F
        for character in url
    ):
        raise ValueError("test URL must point to a workflow run in the configured repository")
    parsed = urlsplit(url)
    prefix = f"/{owner}/{name}/actions/runs/"
    if (
        parsed.scheme != "https"
        or parsed.hostname != "github.com"
        or parsed.username is not None
        or parsed.password is not None
        or parsed.port is not None
        or not parsed.path.startswith(prefix)
        or not re.fullmatch(r"[0-9]+", parsed.path[len(prefix) :])
        or "?" in url
        or "#" in url
        or parsed.query
        or parsed.fragment
    ):
        raise ValueError("test URL must point to a workflow run in the configured repository")


def render_release_notes(
    body: str,
    *,
    component: str,
    version: str,
    result: str,
    url: str,
    repo: str,
) -> str:
    if not COMPONENT_RE.fullmatch(component):
        raise ValueError("component id is invalid")
    if not VERSION_RE.fullmatch(version):
        raise ValueError("release version is invalid")
    if result not in RESULTS:
        raise ValueError("test result is invalid")
    validate_run_url(repo, url)

    body = MARKER_RE.sub("", body)
    body = SUMMARY_RE.sub("", body).strip()
    metadata = {
        "schema_version": 1,
        "component": component,
        "version": version,
        "result": result,
        "url": url,
    }
    labels = {
        "pending": "running",
        "success": "passed",
        "failure": "failed",
        "skipped": "skipped",
    }
    summary = f"CI tests: **{labels[result]}** — [open test run]({url})."
    marker = "<!-- commonui-ci-tests: " + json.dumps(
        metadata, separators=(",", ":"), sort_keys=True
    ) + " -->"
    parts = [part for part in (body, summary, marker) if part]
    return "\n\n".join(parts) + "\n"


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", required=True)
    parser.add_argument("--component", required=True)
    parser.add_argument("--version", required=True)
    parser.add_argument("--result", required=True, choices=sorted(RESULTS))
    parser.add_argument("--url", required=True)
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        notes = render_release_notes(
            sys.stdin.read(),
            component=args.component,
            version=args.version,
            result=args.result,
            url=args.url,
            repo=args.repo,
        )
    except ValueError as error:
        print(f"app-release-status: {error}", file=sys.stderr)
        return 2
    sys.stdout.write(notes)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
