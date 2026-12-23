#!/usr/bin/env python3
"""Suggest minimal `make version APP=...` commands from git history, tags, and working tree."""

import json
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import app_build  # noqa: E402

SKIP_DIRS = {"docs", "tests", ".github", ".githooks"}
SKIP_SUFFIXES = (".md", "_test.go", ".test.js", ".test.mjs", ".test.cjs", ".test.ts")
TAG_RE = re.compile(r"^(.+)-v0\.0\.(\d+)$")


def git(*args: str) -> str:
    return subprocess.run(
        ["git", *args],
        cwd=app_build.REPO_ROOT,
        capture_output=True,
        text=True,
        check=True,
    ).stdout


def try_git(*args: str) -> str | None:
    result = subprocess.run(
        ["git", *args],
        cwd=app_build.REPO_ROOT,
        capture_output=True,
        text=True,
    )
    if result.returncode != 0:
        return None
    return result.stdout


def latest_tags() -> dict[str, tuple[int, str]]:
    tags: dict[str, tuple[int, str]] = {}
    for line in git("tag", "-l", "*-v0.0.*").splitlines():
        if m := TAG_RE.fullmatch(line.strip()):
            cid, seq = m.group(1), int(m.group(2))
            if cid not in tags or seq > tags[cid][0]:
                tags[cid] = (seq, line.strip())
    return tags


def upstream_ref() -> str | None:
    for args in (
        ("rev-parse", "--abbrev-ref", "--symbolic-full-name", "@{upstream}"),
        ("rev-parse", "--verify", "--quiet", "origin/main"),
    ):
        output = try_git(*args)
        if output is not None and output.strip():
            return output.strip()
    return None


def manifest_versions_at(ref: str, manifest_rel: str) -> dict[str, int] | None:
    raw = try_git("show", f"{ref}:{manifest_rel}")
    if raw is None:
        return None
    try:
        document = json.loads(raw)
    except json.JSONDecodeError:
        return None
    if not isinstance(document, dict) or not isinstance(document.get("components"), list):
        return None
    versions: dict[str, int] = {}
    for comp in document["components"]:
        if (
            isinstance(comp, dict)
            and isinstance(comp.get("id"), str)
            and isinstance(comp.get("version"), str)
        ):
            try:
                versions[comp["id"]] = app_build.version_sequence(comp["version"])
            except ValueError:
                continue
    return versions


def _parse_cat_file_manifest_batch(
    data: bytes, commits: list[str]
) -> dict[str, dict[str, str]]:
    result: dict[str, dict[str, str]] = {}
    pos = 0
    for sha in commits:
        nl = data.find(b"\n", pos)
        if nl < 0:
            break
        header = data[pos:nl].decode("utf-8", errors="replace")
        pos = nl + 1
        if header.endswith(" missing"):
            continue
        parts = header.split()
        if len(parts) < 3 or not parts[2].isdigit():
            break
        size = int(parts[2])
        blob = data[pos : pos + size]
        pos += size + 1
        if parts[1] != "blob":
            continue
        try:
            document = json.loads(blob.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            continue
        if isinstance(document, dict) and isinstance(document.get("components"), list):
            result[sha] = {
                comp["id"]: comp["version"]
                for comp in document["components"]
                if isinstance(comp, dict)
                and isinstance(comp.get("id"), str)
                and isinstance(comp.get("version"), str)
            }
    return result


def find_version_commits(
    targets: dict[str, str], manifest_rel: str
) -> dict[str, str]:
    if not targets:
        return {}
    log_output = try_git("log", "--format=%H", "--", manifest_rel)
    if not log_output:
        return {}
    commits = [line.strip() for line in log_output.splitlines() if line.strip()]
    if not commits:
        return {}
    remaining = dict(targets)
    last_matching: dict[str, str] = {}
    batch_size = 50
    for offset in range(0, len(commits), batch_size):
        if not remaining:
            break
        chunk = commits[offset : offset + batch_size]
        batch_input = "".join(f"{sha}:{manifest_rel}\n" for sha in chunk).encode("utf-8")
        proc = subprocess.run(
            ["git", "cat-file", "--batch"],
            cwd=app_build.REPO_ROOT,
            input=batch_input,
            capture_output=True,
            check=True,
        )
        versions_by_sha = _parse_cat_file_manifest_batch(proc.stdout, chunk)
        for sha in chunk:
            comp_versions = versions_by_sha.get(sha)
            for cid in list(remaining):
                if comp_versions is not None and comp_versions.get(cid) == remaining[cid]:
                    last_matching[cid] = sha
                elif cid in last_matching:
                    remaining.pop(cid)
    return last_matching


def is_releasable(path: str) -> bool:
    p = Path(path)
    return not (
        any(d in SKIP_DIRS for d in p.parts[:-1]) or path.endswith(SKIP_SUFFIXES)
    )


def own_paths(comp: dict) -> list[str]:
    paths = [comp["path"], *(comp.get("plasmoid_bundle") or {}).get("roots", [])]
    return [
        str((app_build.APPS_ROOT / p).relative_to(app_build.REPO_ROOT)) for p in paths
    ]


def changed_since(ref: str, paths: list[str]) -> bool:
    diff = [
        path
        for path in git("diff", "--name-only", "-z", ref, "--", *paths).split("\0")
        if path
    ]
    new = [
        path
        for path in git("ls-files", "-z", "--others", "--exclude-standard", "--", *paths).split("\0")
        if path
    ]
    return any(is_releasable(f) for f in diff + new)


def main() -> int:
    manifest = app_build.load_manifest(app_build.MANIFEST_PATH)
    comps = app_build._index(manifest)
    nodes = app_build.manifest_dependency_nodes(manifest)
    tags = latest_tags()
    manifest_rel = app_build.MANIFEST_PATH.relative_to(app_build.REPO_ROOT).as_posix()
    upstream = upstream_ref()
    upstream_versions = (
        manifest_versions_at(upstream, manifest_rel) if upstream else None
    )

    baselines: dict[str, str] = {}
    need_version_commit: dict[str, str] = {}
    for cid, comp in comps.items():
        if not (comp.get("release") or comp.get("bump_on_dependency_change")):
            continue
        comp_seq = app_build.version_sequence(comp["version"])
        if upstream_versions is not None:
            if cid not in upstream_versions:
                continue  # newly added locally, not yet pushed
            if comp_seq > upstream_versions[cid]:
                continue  # already bumped relative to upstream (pending push/CI)
        else:
            if cid not in tags:
                continue
            if comp_seq > tags[cid][0]:
                continue  # already bumped (pending CI)

        tag_info = tags.get(cid)
        if tag_info is not None and tag_info[0] == comp_seq:
            baselines[cid] = tag_info[1]
        else:
            need_version_commit[cid] = comp["version"]

    if need_version_commit:
        version_commits = find_version_commits(need_version_commit, manifest_rel)
        for cid in need_version_commit:
            baseline = version_commits.get(cid) or upstream
            if baseline:
                baselines[cid] = baseline

    diff_cache: dict[tuple[str, str], bool] = {}
    changed: set[str] = set()
    for cid, baseline in baselines.items():
        # Check self + transitive deps against this component's baseline.
        stack, seen = [cid], set()
        while stack:
            cur = stack.pop()
            if cur in seen or cur not in comps:
                continue
            seen.add(cur)
            key = (baseline, cur)
            if key not in diff_cache:
                diff_cache[key] = changed_since(baseline, own_paths(comps[cur]))
            if diff_cache[key]:
                changed.add(cur)
            stack.extend(comps[cur].get("depends_on", []))

    covered = {
        dep
        for cid in changed
        for dep in app_build.reverse_dependents(comps, {cid}, nodes) - {cid}
    }
    roots = sorted(changed - covered)

    if not roots:
        print("Nothing to release.")
        return 0
    for cid in roots:
        print(f"make version APP={cid}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
