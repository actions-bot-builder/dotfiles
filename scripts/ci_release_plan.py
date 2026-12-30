"""Build the release workflow's job outputs from the plan and GitHub inventory."""
import argparse
import json
import re
import sys
from pathlib import Path

from app_build import dependency_order, expected_public_assets, load_manifest, release_tag

BUILT_FROM_RE = re.compile(r"Built from ([0-9a-f]{40})\.")


def parse_release_tags(path: Path) -> dict[str, str]:
    """Map tag name to its peeled commit from `git ls-remote --tags` output."""
    tags: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if len(fields) < 2:
            continue
        sha, ref = fields[0], fields[1]
        if not ref.startswith("refs/tags/"):
            continue
        name = ref.removeprefix("refs/tags/")
        if name.endswith("^{}"):
            tags[name[:-3]] = sha
        else:
            tags.setdefault(name, sha)
    return tags


def release_tag_issue(release: dict, tag: str, release_tags: dict[str, str] | None) -> str | None:
    if release_tags is None:
        return None
    if tag not in release_tags:
        return f"git tag {tag} is missing"
    body = release.get("body")
    match = BUILT_FROM_RE.search(body) if isinstance(body, str) else None
    if match:
        expected_commit = match.group(1)
        target = release_tags.get(tag)
        if target and target != expected_commit:
            return (
                f"git tag {tag} points at {target}, but the release was built from "
                f"{expected_commit}"
            )
    return None


def _recover_component(plan, component, tag):
    identifier = component["id"]
    if identifier not in plan["build_components"]:
        plan["build_components"].append(identifier)
        plan["versions"][identifier] = component["version"]
        plan["tags"][identifier] = tag
    if component.get("test_target") and identifier not in plan["test_components"]:
        plan["test_components"].append(identifier)


def recover_releases(plan, manifest, releases, release_tags=None):
    by_tag = {
        release["tag_name"]: release
        for release in releases
        if isinstance(release, dict) and isinstance(release.get("tag_name"), str)
    }
    for component in manifest["components"]:
        if not component["release"]:
            continue
        identifier = component["id"]
        tag = release_tag(component, manifest)
        release = by_tag.get(tag)
        if release is not None and release.get("draft") is not True and release.get("prerelease") is not True:
            expected = expected_public_assets(component, manifest["cpu_targets"])
            actual = {
                asset["name"] for asset in release.get("assets", [])
                if isinstance(asset, dict) and isinstance(asset.get("name"), str)
            }
            if actual != expected:
                raise ValueError(
                    f"published release {tag} has an incomplete or stale asset inventory. "
                    "Published releases are immutable"
                )
            issue = release_tag_issue(release, tag, release_tags)
            if issue is None:
                continue
            print(f"::warning::Recovering {tag}: {issue}", file=sys.stderr)
        _recover_component(plan, component, tag)


def print_outputs(base, plan, manifest):
    by_id = {component["id"]: component for component in manifest["components"]}
    for key in ("build_components", "test_components"):
        plan[key] = dependency_order(by_id, plan[key])

    def component_languages(component):
        return set(component.get("compile_languages") or [component["language"]])

    def test_shard(component):
        identifier = component["id"]
        if identifier in {"common-qt", "dotfiles-qt", "common-qt-qml", "style-debugger-py"}:
            return "cpp-libs"
        if component["language"] == "cpp":
            return "cpp-apps"
        if component["language"] == "rust":
            return "rust"
        return "go-web"

    build_languages = set()
    for identifier in plan["build_components"]:
        build_languages.update(component_languages(by_id[identifier]))

    shard_order = ["cpp-libs", "cpp-apps", "rust", "go-web"]
    shards = {name: [] for name in shard_order}
    for identifier in plan["test_components"]:
        component = by_id[identifier]
        shards[test_shard(component)].append(identifier)

    test_matrix = []
    for name in shard_order:
        identifiers = shards[name]
        if not identifiers:
            continue
        languages = set()
        for identifier in identifiers:
            languages.update(component_languages(by_id[identifier]))
        test_matrix.append({
            "name": name,
            "components": " ".join(identifiers),
            "release_label": " ".join(
                f"{identifier}@{by_id[identifier]['version'].removeprefix('v0.0.')}"
                for identifier in identifiers
            ),
            "uses_ccache": "true" if "cpp" in languages else "false",
            "uses_sccache": "true" if "rust" in languages else "false",
            "uses_go": "true" if "go" in languages else "false",
        })
    if not test_matrix:
        # A skipped matrix job still needs a valid, non-empty matrix.
        test_matrix = [{
            "name": "none",
            "components": "",
            "release_label": "",
            "uses_ccache": "false",
            "uses_sccache": "false",
            "uses_go": "false",
        }]

    print(f"base={base}")
    print("components=" + json.dumps(plan["build_components"], separators=(",", ":")))
    publish_matrix = [
        {
            "component": identifier,
            "version": plan["versions"][identifier],
            "release_label": (
                f"{identifier}@"
                f"{plan['versions'][identifier].removeprefix('v0.0.')}"
            ),
        }
        for identifier in plan["build_components"]
    ]
    print("publish_matrix=" + json.dumps(publish_matrix, separators=(",", ":")))
    print("build_label=" + " ".join(
        f"{identifier}@{by_id[identifier]['version'].removeprefix('v0.0.')}"
        for identifier in plan["build_components"]
    ))
    print("test_components=" + json.dumps(plan["test_components"], separators=(",", ":")))
    print("test_matrix=" + json.dumps(test_matrix, separators=(",", ":")))
    print("build_uses_go=" + ("true" if "go" in build_languages else "false"))
    print("build_uses_rust=" + ("true" if "rust" in build_languages else "false"))
    print("versions=" + json.dumps(plan["versions"], separators=(",", ":")))
    print("tags=" + json.dumps(plan["tags"], separators=(",", ":")))
    cpus = list(manifest["cpu_targets"])
    print("cpus=" + json.dumps(cpus, separators=(",", ":")))
    sdk = by_id.get("commonui-sdk")
    sdk_tag = (
        f"commonui-sdk-v{sdk['version'].removeprefix('v')}"
        if sdk else ""
    )
    print("commonui_sdk_tag=" + sdk_tag)
    print("commonui_sdk_pkgver=" + (sdk["version"].removeprefix("v") if sdk else ""))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--base", required=True)
    parser.add_argument("--plan", required=True, type=Path)
    parser.add_argument("--release-pages", type=Path)
    parser.add_argument("--release-tags", type=Path)
    args = parser.parse_args()
    manifest = load_manifest()
    plan = json.loads(args.plan.read_text())
    if args.release_pages:
        pages = json.loads(args.release_pages.read_text())
        release_tags = (
            parse_release_tags(args.release_tags) if args.release_tags else None
        )
        recover_releases(
            plan,
            manifest,
            (release for page in pages for release in page),
            release_tags,
        )
    print_outputs(args.base, plan, manifest)


if __name__ == "__main__":
    main()
