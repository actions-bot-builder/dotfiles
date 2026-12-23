#!/usr/bin/env python3
"""Generate the README Mermaid dependency graph from release-components.json."""

from __future__ import annotations

import argparse
import html
import re
import sys
from pathlib import Path

import app_build


REPO_ROOT = Path(__file__).resolve().parents[1]
MANIFEST_PATH = REPO_ROOT / "release-components.json"
README_PATH = REPO_ROOT / "README.md"
START_MARKER = "<!-- BEGIN GENERATED DEPENDENCY GRAPH -->"
END_MARKER = "<!-- END GENERATED DEPENDENCY GRAPH -->"


def mermaid_id(prefix: str, identifier: str) -> str:
    safe = re.sub(r"[^A-Za-z0-9_]", "_", identifier)
    return f"{prefix}_{safe}"


def mermaid_label(value: str) -> str:
    return html.escape(value, quote=True).replace("[", "&#91;").replace("]", "&#93;")


def component_kind(component: dict[str, object]) -> str:
    identifier = str(component["id"])
    if identifier == "commonui-sdk":
        return "SDK"
    if component.get("release"):
        return "app"
    if identifier.endswith("-api") or identifier.endswith("-protocol"):
        return "API / protocol"
    return "shared library"


def render_graph(manifest: dict[str, object]) -> str:
    components = app_build._index(manifest)
    dependency_nodes = app_build.manifest_dependency_nodes(manifest)
    nodes_by_id = {node["id"]: node for node in dependency_nodes}
    if len(nodes_by_id) != len(dependency_nodes):
        raise ValueError("dependency graph contains duplicate artifact ids")

    lines = [
        "```mermaid",
        "flowchart LR",
        "    classDef sdk fill:#7346b5,color:#fff,stroke:#4c2b7c",
        "    classDef app fill:#286b9b,color:#fff,stroke:#174565",
        "    classDef library fill:#52745a,color:#fff,stroke:#34503b",
        "    classDef api fill:#8a6d35,color:#fff,stroke:#624b24",
        "    classDef artifact fill:#a05d43,color:#fff,stroke:#70402f",
        "    classDef script fill:#8b4d76,color:#fff,stroke:#623553",
        "    classDef installer fill:#555,color:#fff,stroke:#333",
    ]

    for identifier, component in components.items():
        kind = component_kind(component)
        class_name = {
            "SDK": "sdk",
            "app": "app",
            "shared library": "library",
            "API / protocol": "api",
        }[kind]
        node_id = mermaid_id("component", identifier)
        lines.append(
            f'    {node_id}["{mermaid_label(identifier)}<br/>{kind}"]:::{class_name}'
        )

    has_installer_distributed = any(
        node.get("distributed_by") == "commonui-installer"
        for node in dependency_nodes
    )
    if has_installer_distributed:
        lines.append(
            '    commonui_installer["CommonUI Installer"]:::installer'
        )

    all_ids = set(components) | set(nodes_by_id)
    for identifier, node in nodes_by_id.items():
        graph_id = mermaid_id("artifact", identifier)
        kind = "Plasma widget" if node["kind"] == "plasmoid" else str(node["kind"])
        class_name = "script" if node["kind"] == "userscript" else "artifact"
        lines.append(
            f'    {graph_id}(["{mermaid_label(str(node["label"]))}<br/>{kind}"]):::{class_name}'
        )
        owner = node.get("owner")
        if owner:
            lines.append(
                f'    {mermaid_id("component", str(owner))} -->|ships| {graph_id}'
            )
        distributed_by = node.get("distributed_by")
        if distributed_by == "commonui-installer":
            lines.append(f"    commonui_installer -->|installs| {graph_id}")
        for dependency in node.get("depends_on", []):
            if dependency not in all_ids:
                raise ValueError(f"{identifier} depends on unknown graph node {dependency}")
            source = (
                mermaid_id("component", dependency)
                if dependency in components
                else mermaid_id("artifact", dependency)
            )
            lines.append(f"    {source} -->|required by| {graph_id}")

    for identifier, component in components.items():
        for dependency in component.get("depends_on", []):
            lines.append(
                f"    {mermaid_id('component', dependency)} -->|required by| "
                f"{mermaid_id('component', identifier)}"
            )

    lines.extend([
        "    linkStyle default stroke:#818a99,stroke-width:1.5px",
        "```",
    ])
    return "\n".join(lines)


def replace_generated_block(readme: str, generated: str) -> str:
    start = readme.find(START_MARKER)
    end = readme.find(END_MARKER)
    if start < 0 or end < 0 or end <= start:
        raise ValueError("README.md is missing ordered dependency graph markers")
    if readme.find(START_MARKER, start + len(START_MARKER)) >= 0:
        raise ValueError("README.md contains duplicate dependency graph start markers")
    if readme.find(END_MARKER, end + len(END_MARKER)) >= 0:
        raise ValueError("README.md contains duplicate dependency graph end markers")
    return (
        readme[: start + len(START_MARKER)]
        + "\n"
        + generated
        + "\n"
        + readme[end:]
    )


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="report stale README output without writing")
    parser.add_argument("--readme", type=Path, default=README_PATH)
    args = parser.parse_args(argv)
    try:
        manifest = app_build.load_manifest(MANIFEST_PATH)
        readme = args.readme.read_text(encoding="utf-8")
        updated = replace_generated_block(readme, render_graph(manifest))
        if updated == readme:
            print("README dependency graph is up to date.")
            return 0
        if args.check:
            print("README dependency graph is stale; run make generate-dependency-graph.", file=sys.stderr)
            return 1
        args.readme.write_text(updated, encoding="utf-8")
        print(f"Updated dependency graph in {args.readme}.")
        return 0
    except (OSError, ValueError) as error:
        print(f"gen-dependency-graph: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
