#!/usr/bin/env python3
"""Build, test, version, and plan releases for manifest-owned artifacts.

Use ``make version APP=<component>`` to bump a component and automatically
cascade the patch bump to every transitive release component that depends on
it. Versions remain in the ``v0.0.N`` sequence and are incremented automatically.
``make release-plan`` previews the affected tests and artifacts; ``BASE``
defaults to the checked-out commit and ``HEAD`` to the working tree, so local
uncommitted changes are included. The release workflow publishes newly versioned
artifacts from pushes to main.
``make release-build`` and ``make release-test`` run the selected plan locally.

The supported version/release procedure is documented in the root README and
the root Makefile. ``app_release.py`` only downloads and installs releases; it
does not create versions or publish artifacts.
"""

from __future__ import annotations

import argparse
import copy
import json
import os
import pwd
import re
import shutil
import stat
from string import Formatter
import subprocess
import sys
import tempfile
import zipfile
import zlib
from contextlib import ExitStack
from pathlib import Path
from pathlib import PurePosixPath
from typing import Any, Iterable


SCRIPT_ROOT = Path(__file__).resolve().parent
APP_ROOT_CANDIDATES = (SCRIPT_ROOT.parent, SCRIPT_ROOT.parent.parent)
APPS_ROOT = next((path for path in APP_ROOT_CANDIDATES if (path / "release-components.json").is_file()), None)
if APPS_ROOT is None:
    raise RuntimeError("could not find release-components.json beside the app build scripts")


def _git_root(path: Path) -> Path:
    try:
        result = subprocess.run(
            ["git", "rev-parse", "--show-toplevel"],
            cwd=path,
            capture_output=True,
            text=True,
        )
    except FileNotFoundError:
        # The release installer imports this module on machines that only have
        # Python and gh. Build and version commands still report their missing
        # git dependency at the point where they actually need it.
        return path.resolve()
    if result.returncode == 0:
        return Path(result.stdout.strip()).resolve()
    return path.resolve()


# REPO_ROOT is the Git top-level containing APPS_ROOT: a standalone checkout
# resolves to APPS_ROOT itself, independent of the directory name used when
# cloning the repository. Legacy nested apps/ checkouts resolve to the parent.
REPO_ROOT = _git_root(APPS_ROOT)
MANIFEST_PATH = APPS_ROOT / "release-components.json"
VERSION_RE = re.compile(r"^v0\.0\.(0|[1-9][0-9]*)$")
CARGO_TARGET_TRIPLE = "x86_64-unknown-linux-gnu"


def load_manifest(path: Path = MANIFEST_PATH) -> dict[str, Any]:
    manifest = json.loads(path.read_text(encoding="utf-8"))
    validate_manifest(manifest)
    return manifest


def validate_manifest(manifest: dict[str, Any], *, require_complete_notices: bool = True) -> None:
    if manifest.get("schema_version") != 1:
        raise ValueError("unsupported release manifest schema_version")
    cpus = manifest.get("cpu_targets")
    if not isinstance(cpus, dict) or not cpus:
        raise ValueError("release manifest must define cpu_targets")
    for cpu_name, cpu_profile in cpus.items():
        if not isinstance(cpu_profile, dict):
            raise ValueError(f"cpu target {cpu_name} must be an object")
        for field in ("cxx", "rust", "goamd64"):
            if not isinstance(cpu_profile.get(field), str) or not cpu_profile[field]:
                raise ValueError(f"cpu target {cpu_name} must define {field}")
    tag_format = manifest.get("tag_format")
    if not isinstance(tag_format, str):
        raise ValueError("release manifest tag_format must include {component} and {sequence}")
    try:
        tag_fields = {
            field_name
            for _, field_name, _, _ in Formatter().parse(tag_format)
            if field_name is not None
        }
    except ValueError as error:
        raise ValueError("release manifest tag_format has invalid braces") from error
    if not {"component", "sequence"} <= tag_fields:
        raise ValueError("release manifest tag_format must include {component} and {sequence}")
    if tag_fields - {"component", "version", "sequence"}:
        raise ValueError("release manifest tag_format has unsupported placeholders")

    components = manifest.get("components")
    if not isinstance(components, list) or not components:
        raise ValueError("release manifest must define components")
    by_id: dict[str, dict[str, Any]] = {}
    all_runtime_install_paths: dict[str, str] = {}
    all_plasmoid_install_paths: dict[str, str] = {}

    def register_install_path(path: str, owner: str, kind: str) -> None:
        candidate = PurePosixPath(path).parts
        for existing, existing_owner in {
            **all_runtime_install_paths,
            **all_plasmoid_install_paths,
        }.items():
            existing_parts = PurePosixPath(existing).parts
            if (
                candidate == existing_parts
                or candidate[: len(existing_parts)] == existing_parts
                or existing_parts[: len(candidate)] == candidate
            ):
                raise ValueError(
                    f"{owner} {kind} install path {path!r} collides with "
                    f"{existing_owner} install path {existing!r}"
                )
        if kind == "runtime asset":
            all_runtime_install_paths[path] = owner
        else:
            all_plasmoid_install_paths[path] = owner

    for component in components:
        identifier = component.get("id")
        if not isinstance(identifier, str) or not re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_-]*", identifier):
            raise ValueError(f"invalid component id: {identifier!r}")
        if identifier in by_id:
            raise ValueError(f"duplicate component id: {identifier}")
        version = component.get("version")
        if not isinstance(version, str) or not VERSION_RE.fullmatch(version):
            raise ValueError(f"{identifier} version must be a v0.0.N semver release")
        if not isinstance(component.get("release"), bool):
            raise ValueError(f"{identifier} must declare whether it produces a release artifact")
        if not isinstance(component.get("depends_on"), list):
            raise ValueError(f"{identifier} depends_on must be a list")
        supported_languages = {"cpp", "rust", "go", "python", "javascript"}
        language = component.get("language")
        if not isinstance(language, str) or language not in supported_languages:
            raise ValueError(f"{identifier} language must be a supported language")
        compile_languages = component.get("compile_languages")
        if compile_languages is not None and (
            not isinstance(compile_languages, list)
            or not compile_languages
            or not all(
                isinstance(value, str) and value in supported_languages
                for value in compile_languages
            )
        ):
            raise ValueError(
                f"{identifier} compile_languages must be a list of supported languages"
            )
        bump_on_dependency_change = component.get("bump_on_dependency_change", False)
        if not isinstance(bump_on_dependency_change, bool):
            raise ValueError(f"{identifier} bump_on_dependency_change must be a boolean")
        version_file_format = component.get("version_file_format")
        if version_file_format not in (None, "semver-patch"):
            raise ValueError(f"{identifier} has unsupported version_file_format {version_file_format!r}")
        if version_file_format and not component.get("version_file"):
            raise ValueError(f"{identifier} version_file_format needs version_file")
        version_file = component.get("version_file")
        if version_file is not None:
            if not isinstance(version_file, str) or not version_file:
                raise ValueError(f"{identifier} version_file must be a non-empty path")
            version_path = Path(version_file)
            if version_path.is_absolute() or ".." in version_path.parts or version_file.endswith("/"):
                raise ValueError(
                    f"{identifier} version_file must be a safe repository-relative path"
                )
        pkgver_file = component.get("pkgver_file")
        if pkgver_file is not None:
            if (
                not isinstance(pkgver_file, str)
                or not pkgver_file
                or Path(pkgver_file).is_absolute()
                or ".." in Path(pkgver_file).parts
            ):
                raise ValueError(f"{identifier} pkgver_file must be a safe repository-relative path")
            if not component.get("version_file"):
                raise ValueError(f"{identifier} pkgver_file requires version_file")
        if component.get("release") and (not component.get("path") or not component.get("target")):
            raise ValueError(f"release component {identifier} needs path and target")
        if component.get("release"):
            artifact = component.get("artifact")
            artifacts = component.get("artifacts")
            if artifact is not None and (not isinstance(artifact, str) or not artifact):
                raise ValueError(f"{identifier} artifact must be a non-empty path")
            if artifacts is not None and (
                not isinstance(artifacts, list)
                or not artifacts
                or not all(isinstance(value, str) and value for value in artifacts)
            ):
                raise ValueError(f"{identifier} artifacts must be a non-empty list of paths")
            if artifact is None and artifacts is None:
                raise ValueError(f"release component {identifier} needs an artifact path")
            for field_name, values in (
                ("artifact", [artifact] if artifact is not None else []),
                ("artifacts", artifacts or []),
            ):
                for value in values:
                    path = Path(value)
                    if (
                        path.is_absolute()
                        or ".." in path.parts
                        or value.endswith("/")
                        or not path.name
                        or path.name in {".", ".."}
                    ):
                        raise ValueError(
                            f"{identifier} {field_name} must be a safe artifact path"
                        )
        artifact_packaging = component.get("artifact_packaging")
        if artifact_packaging is not None:
            if artifact_packaging != "userscripts-zip":
                raise ValueError(
                    f"{identifier} has unsupported artifact_packaging {artifact_packaging!r}"
                )
            if (
                language != "javascript"
                or not component.get("release")
                or component.get("artifacts") is not None
                or not isinstance(component.get("artifact"), str)
                or not component["artifact"].startswith("{app}/dist/")
                or not component["artifact"].endswith(".zip")
            ):
                raise ValueError(
                    f"{identifier} userscripts-zip packaging needs one JavaScript ZIP artifact "
                    "under {app}/dist"
                )
        install_mode = component.get("install")
        if install_mode not in (None, "binary", "plugin"):
            raise ValueError(f"{identifier} install must be 'binary' or 'plugin' when present")
        plugin_files = component.get("plugin_files")
        if install_mode == "plugin":
            if not component.get("release"):
                raise ValueError(f"{identifier} plugin install needs a release component")
            artifact_values = component.get("artifacts") or [component.get("artifact")]
            artifact_names = {
                Path(value).name for value in artifact_values if isinstance(value, str) and value
            }
            if (
                not isinstance(plugin_files, list)
                or not plugin_files
                or not all(isinstance(item, dict) for item in plugin_files)
            ):
                raise ValueError(f"{identifier} plugin install needs plugin_files")
            plugin_artifact_names: set[str] = set()
            plugin_install_paths: set[str] = set()
            for item in plugin_files:
                artifact = item.get("artifact")
                install_path = item.get("install")
                if not isinstance(artifact, str) or artifact not in artifact_names:
                    raise ValueError(
                        f"{identifier} plugin_files artifact must name a release artifact"
                    )
                if artifact in plugin_artifact_names:
                    raise ValueError(f"{identifier} plugin_files repeats artifact {artifact!r}")
                if (
                    not isinstance(install_path, str)
                    or not install_path
                    or "\\" in install_path
                    or Path(install_path).is_absolute()
                    or any(part in {"", ".", ".."} for part in install_path.split("/"))
                ):
                    raise ValueError(
                        f"{identifier} plugin_files install must be a safe relative path"
                    )
                if install_path in plugin_install_paths:
                    raise ValueError(
                        f"{identifier} plugin_files repeats install path {install_path!r}"
                    )
                plugin_artifact_names.add(artifact)
                plugin_install_paths.add(install_path)
            if plugin_artifact_names != artifact_names:
                raise ValueError(
                    f"{identifier} plugin_files must install every release artifact"
                )
        elif plugin_files is not None:
            raise ValueError(f"{identifier} plugin_files require install='plugin'")
        license_expression = component.get("license")
        if license_expression is not None and (
            not isinstance(license_expression, str) or not license_expression.strip()
        ):
            raise ValueError(f"{identifier} license must be a non-empty SPDX expression")
        license_files = component.get("license_files")
        if license_files is not None and (
            not isinstance(license_files, list)
            or not license_files
            or not all(
                isinstance(value, str)
                and value
                and not Path(value).is_absolute()
                and ".." not in Path(value).parts
                for value in license_files
            )
        ):
            raise ValueError(f"{identifier} license_files must be safe repository-relative paths")
        rust_license_manifests = component.get("rust_license_manifests")
        if rust_license_manifests is not None and (
            not isinstance(rust_license_manifests, list)
            or not rust_license_manifests
            or not all(
                isinstance(value, str)
                and value.endswith("Cargo.toml")
                and not Path(value).is_absolute()
                and ".." not in Path(value).parts
                for value in rust_license_manifests
            )
        ):
            raise ValueError(f"{identifier} rust_license_manifests must be safe Cargo.toml paths")
        if (
            require_complete_notices
            and component.get("release")
            and component.get("install") in {"binary", "plugin"}
            and (
                component.get("language") == "rust"
                or "rust" in component.get("compile_languages", [])
            )
            and not rust_license_manifests
        ):
            raise ValueError(f"{identifier} must declare rust_license_manifests for bundled Rust code")
        go_license_packages = component.get("go_license_packages")
        if go_license_packages is not None and (
            not isinstance(go_license_packages, list)
            or not go_license_packages
            or not all(isinstance(value, str) and value.strip() for value in go_license_packages)
        ):
            raise ValueError(f"{identifier} go_license_packages must be a non-empty list of package patterns")
        go_license_tags = component.get("go_license_tags", [])
        if not isinstance(go_license_tags, list) or not all(
            isinstance(value, str) and value.strip() for value in go_license_tags
        ):
            raise ValueError(f"{identifier} go_license_tags must be a list of non-empty build tags")
        go_license_cgo = component.get("go_license_cgo")
        if go_license_cgo is not None and not isinstance(go_license_cgo, bool):
            raise ValueError(f"{identifier} go_license_cgo must be a boolean")
        if (
            require_complete_notices
            and component.get("release")
            and component.get("install") in {"binary", "plugin"}
            and (
                component.get("language") == "go"
                or "go" in component.get("compile_languages", [])
            )
            and not go_license_packages
        ):
            raise ValueError(f"{identifier} must declare go_license_packages for bundled Go code")
        node_license_package_dir = component.get("node_license_package_dir")
        if node_license_package_dir is not None and (
            not isinstance(node_license_package_dir, str)
            or not node_license_package_dir
            or Path(node_license_package_dir).is_absolute()
            or ".." in Path(node_license_package_dir).parts
        ):
            raise ValueError(f"{identifier} node_license_package_dir must be a safe relative path")
        runtime_assets = component.get("runtime_assets")
        if runtime_assets is not None:
            if not isinstance(runtime_assets, list) or not all(isinstance(item, dict) for item in runtime_assets):
                raise ValueError(f"{identifier} runtime_assets must be a list of asset mappings")
            if runtime_assets and not (
                component.get("release") and component.get("install") in {"binary", "plugin"}
            ):
                raise ValueError(
                    f"{identifier} runtime_assets require an installable binary or plugin release"
                )
            runtime_install_paths: set[str] = set()
            runtime_env_names: set[str] = set()
            for asset in runtime_assets:
                for key in ("source", "install"):
                    value = asset.get(key)
                    if (
                        not isinstance(value, str)
                        or not value
                        or "\\" in value
                        or Path(value).is_absolute()
                        or any(part in {"", ".", ".."} for part in value.split("/"))
                    ):
                        raise ValueError(f"{identifier} runtime asset {key} must be a safe relative path")
                source_placeholders = re.findall(r"\{([^{}]+)\}", asset["source"])
                if any(name not in {"app", "superbuild", "cargo", "build"} for name in source_placeholders):
                    raise ValueError(f"{identifier} runtime asset source has an unknown build path")
                if "archive" in asset and not isinstance(asset["archive"], bool):
                    raise ValueError(f"{identifier} runtime asset archive must be a boolean")
                introduced_in = asset.get("introduced_in")
                if introduced_in is not None and (
                    not isinstance(introduced_in, str)
                    or not VERSION_RE.fullmatch(introduced_in)
                    or version_sequence(introduced_in) > version_sequence(version)
                ):
                    raise ValueError(
                        f"{identifier} runtime asset introduced_in must be a release version no newer than {version}"
                    )
                if asset.get("archive") and not asset.get("env"):
                    raise ValueError(f"{identifier} runtime archive needs an environment variable")
                install_path = PurePosixPath(asset["install"]).as_posix()
                if install_path in runtime_install_paths:
                    raise ValueError(f"{identifier} has duplicate runtime asset install path {install_path!r}")
                runtime_install_paths.add(install_path)
                register_install_path(install_path, identifier, "runtime asset")
                env_name = asset.get("env")
                if env_name is not None and (
                    not isinstance(env_name, str)
                    or not re.fullmatch(r"[A-Z_][A-Z0-9_]*", env_name)
                ):
                    raise ValueError(f"{identifier} runtime asset env must be an environment variable name")
                if env_name is not None and env_name in runtime_env_names:
                    raise ValueError(f"{identifier} has duplicate runtime asset environment variable {env_name!r}")
                if env_name is not None:
                    runtime_env_names.add(env_name)
        plasmoid_bundle = component.get("plasmoid_bundle")
        if plasmoid_bundle is not None:
            if not (component.get("release") and component.get("install") == "binary"):
                raise ValueError(f"{identifier} plasmoid_bundle requires an installable binary release")
            if not isinstance(plasmoid_bundle, dict):
                raise ValueError(f"{identifier} plasmoid_bundle must be an object")
            roots = plasmoid_bundle.get("roots")
            if (
                not isinstance(roots, list)
                or not roots
                or not all(
                    isinstance(value, str)
                    and value
                    and "\\" not in value
                    and not Path(value).is_absolute()
                    and all(part not in {"", ".", ".."} for part in value.split("/"))
                    for value in roots
                )
            ):
                raise ValueError(f"{identifier} plasmoid_bundle roots must be safe relative paths")
            install = plasmoid_bundle.get("install")
            if (
                not isinstance(install, str)
                or not install
                or "\\" in install
                or Path(install).is_absolute()
                or any(part in {"", ".", ".."} for part in install.split("/"))
            ):
                raise ValueError(f"{identifier} plasmoid_bundle install must be a safe relative path")
            register_install_path(
                PurePosixPath(install).as_posix(), identifier, "plasmoid bundle"
            )
        source_build = component.get("source_build")
        if source_build is not None:
            if not (component.get("release") and component.get("install") == "plugin"):
                raise ValueError(
                    f"{identifier} source_build requires an installable plugin release"
                )
            if component.get("plasmoid_bundle"):
                raise ValueError(
                    f"{identifier} source_build cannot be combined with plasmoid_bundle"
                )
            if not isinstance(source_build, dict):
                raise ValueError(f"{identifier} source_build must be an object")
            roots = source_build.get("roots")
            if (
                not isinstance(roots, list)
                or not roots
                or not all(
                    isinstance(value, str)
                    and value
                    and "\\" not in value
                    and not Path(value).is_absolute()
                    and all(part not in {"", ".", ".."} for part in value.split("/"))
                    for value in roots
                )
            ):
                raise ValueError(f"{identifier} source_build roots must be safe relative paths")
            source_dir = source_build.get("source_dir")
            if (
                not isinstance(source_dir, str)
                or not source_dir
                or "\\" in source_dir
                or Path(source_dir).is_absolute()
                or any(part in {"", ".", ".."} for part in source_dir.split("/"))
            ):
                raise ValueError(f"{identifier} source_build source_dir must be a safe relative path")
            abi_check = source_build.get("abi_check")
            if abi_check is not None:
                if not isinstance(abi_check, dict):
                    raise ValueError(f"{identifier} source_build abi_check must be an object")
                abi_plugin = abi_check.get("plugin")
                abi_kind = abi_check.get("kind")
                if (
                    not isinstance(abi_plugin, str)
                    or not abi_plugin
                    or "\\" in abi_plugin
                    or Path(abi_plugin).is_absolute()
                    or any(part in {"", ".", ".."} for part in abi_plugin.split("/"))
                ):
                    raise ValueError(
                        f"{identifier} source_build abi_check plugin must be a safe relative path"
                    )
                if abi_kind != "kwin-effect-plugin-factory":
                    raise ValueError(
                        f"{identifier} source_build abi_check kind is unsupported: {abi_kind!r}"
                    )
        if component.get("install") == "binary" and not (
            component.get("release") and (component.get("artifact") or component.get("artifacts"))
        ):
            raise ValueError(f"{identifier} binary installer needs release artifacts")
        run_artifact = component.get("run_artifact")
        if run_artifact is not None:
            if not isinstance(run_artifact, str) or not run_artifact:
                raise ValueError(f"{identifier} run_artifact must be a non-empty artifact name")
            artifact_values = component.get("artifacts") or [component.get("artifact")]
            artifact_names = {Path(value).name for value in artifact_values if value}
            if run_artifact not in artifact_names:
                raise ValueError(f"{identifier} run_artifact must match one of its artifact names")
            if component.get("install") != "binary":
                raise ValueError(f"{identifier} run_artifact requires install='binary'")
        staged_asset_sources: dict[str, str] = {}

        def register_staged_asset(name: str, source: str) -> None:
            if name in staged_asset_sources:
                raise ValueError(
                    f"{identifier} has duplicate staged release asset {name!r} "
                    f"from {staged_asset_sources[name]} and {source}"
                )
            staged_asset_sources[name] = source

        if component.get("source_build"):
            register_staged_asset(
                source_bundle_asset_name(identifier), "source bundle"
            )
        else:
            artifact_values = component.get("artifacts") or [component.get("artifact")]
            for artifact_value in artifact_values:
                if artifact_value:
                    register_staged_asset(
                        staged_artifact_name(identifier, "cpu", Path(artifact_value)),
                        "artifact",
                    )
            for runtime_asset in runtime_assets or []:
                register_staged_asset(
                    runtime_asset_name(identifier, "cpu", runtime_asset), "runtime asset"
                )
            if component.get("plasmoid_bundle"):
                register_staged_asset(
                    plasmoid_bundle_asset_name(identifier, "cpu"), "plasmoid bundle"
                )
        by_id[identifier] = component

    for identifier, component in by_id.items():
        install_requires = component.get("install_requires", [])
        if not isinstance(install_requires, list) or not all(
            isinstance(dependency, str) for dependency in install_requires
        ):
            raise ValueError(f"{identifier} install_requires must be a list of component ids")
        for dependency in component["depends_on"]:
            if dependency not in by_id:
                raise ValueError(f"{identifier} depends on unknown component {dependency}")
        for dependency in install_requires:
            if dependency not in by_id:
                raise ValueError(f"{identifier} installs unknown component {dependency}")
            required = by_id[dependency]
            if not required.get("release") or required.get("install") != "binary":
                raise ValueError(f"{identifier} install dependency {dependency} is not an installable binary")

    visiting: set[str] = set()
    visited: set[str] = set()

    def visit(identifier: str) -> None:
        if identifier in visiting:
            raise ValueError(f"dependency cycle includes {identifier}")
        if identifier in visited:
            return
        visiting.add(identifier)
        for dependency in by_id[identifier]["depends_on"]:
            visit(dependency)
        visiting.remove(identifier)
        visited.add(identifier)

    for identifier in by_id:
        visit(identifier)

    visiting.clear()
    visited.clear()

    def visit_install(identifier: str) -> None:
        if identifier in visiting:
            raise ValueError(f"install dependency cycle includes {identifier}")
        if identifier in visited:
            return
        visiting.add(identifier)
        for dependency in by_id[identifier].get("install_requires", []):
            visit_install(dependency)
        visiting.remove(identifier)
        visited.add(identifier)

    for identifier in by_id:
        visit_install(identifier)

    dependency_nodes = manifest.get("dependency_nodes", [])
    if not isinstance(dependency_nodes, list):
        raise ValueError("release manifest dependency_nodes must be a list")
    graph_nodes: dict[str, dict[str, Any]] = {}
    for node in dependency_nodes:
        if not isinstance(node, dict):
            raise ValueError("dependency_nodes entries must be objects")
        node_id = node.get("id")
        if (
            not isinstance(node_id, str)
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", node_id)
        ):
            raise ValueError(f"invalid dependency node id: {node_id!r}")
        if node_id in by_id or node_id in graph_nodes:
            raise ValueError(f"duplicate dependency node id: {node_id}")
        kind = node.get("kind")
        if not isinstance(kind, str) or kind not in {"plasmoid", "userscript", "runtime"}:
            raise ValueError(f"{node_id} has an unsupported dependency node kind")
        if not isinstance(node.get("label"), str) or not node["label"].strip():
            raise ValueError(f"{node_id} needs a non-empty label")
        path = node.get("path")
        if (
            not isinstance(path, str)
            or not path
            or Path(path).is_absolute()
            or ".." in Path(path).parts
        ):
            raise ValueError(f"{node_id} path must be a safe repository-relative path")
        dependencies = node.get("depends_on", [])
        if not isinstance(dependencies, list) or not all(
            isinstance(value, str) for value in dependencies
        ):
            raise ValueError(f"{node_id} depends_on must be a list of node ids")
        if len(set(dependencies)) != len(dependencies):
            raise ValueError(f"{node_id} repeats a dependency")
        owner = node.get("owner")
        distributed_by = node.get("distributed_by")
        if owner is not None and (not isinstance(owner, str) or owner not in by_id):
            raise ValueError(f"{node_id} owner must name a release component")
        if distributed_by is not None and (
            not isinstance(distributed_by, str) or not distributed_by.strip()
        ):
            raise ValueError(f"{node_id} distributed_by must be a non-empty label")
        if owner is not None and distributed_by is not None:
            raise ValueError(f"{node_id} cannot have both owner and distributed_by")
        graph_nodes[node_id] = node

    all_node_ids = set(by_id) | set(graph_nodes)
    graph_dependencies: dict[str, set[str]] = {
        identifier: set(component["depends_on"])
        for identifier, component in by_id.items()
    }
    graph_dependencies.update({
        identifier: set(node.get("depends_on", []))
        for identifier, node in graph_nodes.items()
    })
    for identifier, node in graph_nodes.items():
        for dependency in node.get("depends_on", []):
            if dependency not in all_node_ids:
                raise ValueError(f"{identifier} depends on unknown component or node {dependency}")
            if dependency == node.get("owner"):
                raise ValueError(f"{identifier} cannot depend on its owning component")
        owner = node.get("owner")
        if owner is not None:
            graph_dependencies[owner].add(identifier)

    graph_visiting: set[str] = set()
    graph_visited: set[str] = set()

    def visit_graph(identifier: str) -> None:
        if identifier in graph_visiting:
            raise ValueError(f"dependency graph cycle includes {identifier}")
        if identifier in graph_visited:
            return
        graph_visiting.add(identifier)
        for dependency in graph_dependencies[identifier]:
            visit_graph(dependency)
        graph_visiting.remove(identifier)
        graph_visited.add(identifier)

    for identifier in graph_dependencies:
        visit_graph(identifier)


def binary_install_order(identifier: str, manifest: dict[str, Any]) -> list[str]:
    """Return the explicitly required executable components in install order."""
    validate_manifest(manifest)
    components = _index(manifest)
    try:
        component = components[identifier]
    except KeyError as error:
        raise ValueError(f"unknown component {identifier!r}") from error
    if not component.get("release") or component.get("install") not in {"binary", "plugin"}:
        raise ValueError(
            f"{identifier} has no supported installer; use its app-specific installation steps"
        )

    order: list[str] = []
    visited: set[str] = set()

    def add_dependencies_first(current: str) -> None:
        if current in visited:
            return
        visited.add(current)
        for dependency in components[current].get("install_requires", []):
            add_dependencies_first(dependency)
        order.append(current)

    add_dependencies_first(identifier)
    return order


def version_sequence(version: str) -> int:
    match = VERSION_RE.fullmatch(version)
    if not match:
        raise ValueError(f"invalid app version {version!r}; expected v0.0.N")
    return int(match.group(1))


def _index(manifest: dict[str, Any]) -> dict[str, dict[str, Any]]:
    return {component["id"]: component for component in manifest["components"]}


SYNC_DEPENDENT_COMPONENT_IDS = frozenset({
    "watchlistd",
    "mymedia",
    "mytoolbox",
    "watchers",
})


def component_requires_sync_repo(component: dict[str, Any]) -> bool:
    """Return whether a component launch depends on the shared dotfiles-sync repo."""
    if component.get("id") in SYNC_DEPENDENT_COMPONENT_IDS:
        return True
    requirements = component.get("env_requirements", [])
    if not isinstance(requirements, list):
        return False
    return any(
        isinstance(requirement, dict)
        and requirement.get("name") == "DOTFILES_SYNC_REPO"
        for requirement in requirements
    )


def release_plan(base: dict[str, Any] | None, head: dict[str, Any]) -> dict[str, Any]:
    """Select version-changed components and all their reverse dependents."""
    validate_manifest(head)
    if base is not None:
        # Older commits predate dependency-license graph fields. Those fields
        # affect artifact staging for the head, not version comparisons against
        # a historical base manifest.
        validate_manifest(base, require_complete_notices=False)
    before = _index(base) if base is not None else {}
    after = _index(head)
    roots: set[str] = set()
    release_contract_fields = (
        "release",
        "language",
        "compile_languages",
        "path",
        "target",
        "build_dir",
        "version_file",
        "version_file_format",
        "artifact",
        "artifacts",
        "artifact_packaging",
        "run_artifact",
        "install",
        "plugin_files",
        "install_requires",
        "depends_on",
        "pkgver_file",
        "runtime_assets",
        "plasmoid_bundle",
        "source_build",
        "env_requirements",
        "test_target",
        "experimental",
    )

    for identifier, component in after.items():
        old = before.get(identifier)
        if old is None:
            roots.add(identifier)
            continue
        old_number = version_sequence(old["version"])
        new_number = version_sequence(component["version"])
        if new_number < old_number:
            raise ValueError(f"{identifier} version must increase, not decrease")
        if new_number != old_number:
            roots.add(identifier)
        elif old.get("plasmoid_bundle") != component.get("plasmoid_bundle"):
            raise ValueError(
                f"{identifier} plasmoid bundle changed without a version bump"
            )
        elif (old.get("release") or component.get("release")) and any(
            old.get(field) != component.get(field) for field in release_contract_fields
        ):
            changed_fields = [
                field
                for field in release_contract_fields
                if old.get(field) != component.get(field)
            ]
            raise ValueError(
                f"{identifier} release metadata changed without a version bump: "
                + ", ".join(changed_fields)
            )

    nodes_after = {node["id"]: node for node in manifest_dependency_nodes(head)}
    affected = reverse_dependents(after, roots, nodes_after.values())
    missing_bumps = sorted(
        identifier for identifier in affected - roots if after[identifier]["release"]
    )
    if missing_bumps:
        raise ValueError(
            "release dependents need a version bump: " + ", ".join(missing_bumps)
            + "; use make version APP=<component> to apply the cascade"
        )
    missing_package_bumps = sorted(
        identifier
        for identifier in affected - roots
        if after[identifier].get("bump_on_dependency_change", False)
    )
    if missing_package_bumps:
        raise ValueError(
            "versioned source packages need a version bump: "
            + ", ".join(missing_package_bumps)
            + "; use make version APP=<component> to apply the cascade"
        )

    ordered = dependency_order(after, sorted(affected))

    build_components = [identifier for identifier in ordered if after[identifier]["release"]]
    test_components = [identifier for identifier in ordered if after[identifier].get("test_target")]
    return {
        "changed_components": sorted(roots),
        "affected_components": ordered,
        "build_components": build_components,
        "test_components": test_components,
        "versions": {identifier: after[identifier]["version"] for identifier in build_components},
        "tags": {identifier: release_tag(after[identifier], head) for identifier in build_components},
    }


def selected_build_components(
    plan: dict[str, Any], manifest: dict[str, Any], components_json: str | None = None
) -> list[str]:
    """Return the dependency-ordered build set, honoring workflow recovery lists."""
    if components_json is None:
        return list(plan["build_components"])
    try:
        requested = json.loads(components_json)
    except json.JSONDecodeError as error:
        raise ValueError("selected build components must be a JSON array") from error
    if not isinstance(requested, list) or not all(
        isinstance(identifier, str) and identifier for identifier in requested
    ):
        raise ValueError("selected build components must be a JSON array of component IDs")
    if len(set(requested)) != len(requested):
        raise ValueError("selected build components must not contain duplicates")

    components = _index(manifest)
    for identifier in requested:
        component = components.get(identifier)
        if component is None or not component.get("release"):
            raise ValueError(f"selected build component is not a release target: {identifier}")

    return dependency_order(components, requested)


def dependency_order(
    components: dict[str, dict[str, Any]], identifiers: list[str]
) -> list[str]:
    """Order selected components after their selected dependencies."""
    selected = set(identifiers)
    ordered: list[str] = []
    visited: set[str] = set()

    def add_dependencies_first(identifier: str) -> None:
        if identifier in visited:
            return
        visited.add(identifier)
        for dependency in components[identifier]["depends_on"]:
            if dependency in selected:
                add_dependencies_first(dependency)
        ordered.append(identifier)

    for identifier in identifiers:
        add_dependencies_first(identifier)
    return ordered


def manifest_dependency_nodes(manifest: dict[str, Any]) -> list[dict[str, Any]]:
    """Return explicit graph nodes plus plasmoids shipped by app bundles."""
    nodes = copy.deepcopy(manifest.get("dependency_nodes", []))
    for component in manifest["components"]:
        bundle = component.get("plasmoid_bundle")
        if not bundle:
            continue
        for root in bundle["roots"]:
            path = Path(root)
            metadata_path = path / "metadata.json"
            plugin_id = path.name
            kind = "runtime"
            label = f"{component['id']} shared widget assets"
            if metadata_path.is_file():
                try:
                    metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
                    plugin = metadata.get("KPlugin", {})
                    plugin_id = plugin.get("Id", plugin_id)
                    label = plugin.get("Name", label)
                    kind = "plasmoid"
                except (OSError, json.JSONDecodeError, AttributeError):
                    pass
            node_id = (
                f"plasmoid-{plugin_id}"
                if metadata_path.is_file()
                else f"bundle-{component['id']}-{path.name}"
            )
            nodes.append({
                "id": node_id,
                "kind": kind,
                "label": label,
                "path": root,
                "owner": component["id"],
                "depends_on": [],
            })
    ids = [node.get("id") for node in nodes]
    if len(set(ids)) != len(ids):
        raise ValueError("dependency graph contains duplicate artifact ids")
    return nodes


def reverse_dependents(
    components: dict[str, dict[str, Any]],
    roots: set[str],
    dependency_nodes: Iterable[dict[str, Any]] = (),
) -> set[str]:
    """Return release components reached through component and artifact edges."""
    component_ids = set(components)
    dependencies: dict[str, set[str]] = {
        name: set(component.get("depends_on", []))
        for name, component in components.items()
    }
    for node in dependency_nodes:
        node_id = node["id"]
        dependencies[node_id] = set(node.get("depends_on", []))
        owner = node.get("owner")
        if owner in components:
            dependencies[owner].add(node_id)
    affected = set(roots)
    while True:
        dependents = {
            name for name, required in dependencies.items()
            if name not in affected and affected.intersection(required)
        }
        if not dependents:
            return affected & component_ids
        affected.update(dependents)


def resolve_version_owner(manifest: dict[str, Any], identifier: str) -> str:
    """Map a graph artifact id or Plasma plugin id to its versioned owner."""
    components = _index(manifest)
    if identifier in components:
        return identifier
    for node in manifest_dependency_nodes(manifest):
        plugin_id = node["id"].removeprefix("plasmoid-")
        if identifier in {node["id"], plugin_id, node.get("path")}:
            owner = node.get("owner")
            if owner is None:
                raise ValueError(
                    f"{identifier} is distributed by {node.get('distributed_by', 'the repository')} "
                    "and has no independently versioned release owner"
                )
            return owner
    raise ValueError(f"unknown component or dependency node {identifier!r}")


def cascade_version_bump(
    manifest: dict[str, Any],
    identifier: str,
    new_version: str | None = None,
    *,
    base: dict[str, Any] | None = None,
) -> tuple[dict[str, Any], list[str]]:
    """Bump the changed component and release versions of its dependents.

    When ``base`` is supplied (normally the committed manifest), components
    already ahead of that base are left alone so sequential version commands
    in one change never bump a shared dependent twice.
    """
    validate_manifest(manifest)
    components = copy.deepcopy(_index(manifest))
    identifier = resolve_version_owner(manifest, identifier)
    base_versions = (
        {
            component["id"]: version_sequence(component["version"])
            for component in base["components"]
        }
        if base is not None
        else {}
    )
    already_bumped = {
        name
        for name, component in components.items()
        if name in base_versions
        and version_sequence(component["version"]) > base_versions[name]
    }
    old_number = version_sequence(components[identifier]["version"])
    if new_version is None:
        new_version = f"v0.0.{old_number + 1}"
    if version_sequence(new_version) <= old_number:
        raise ValueError(f"{identifier} version must increase beyond {components[identifier]['version']}")

    changed = {identifier}
    affected = reverse_dependents(
        components, changed, manifest_dependency_nodes(manifest)
    )

    if identifier in already_bumped:
        changed.discard(identifier)
    else:
        components[identifier]["version"] = new_version
    for dependent in sorted(affected - {identifier}):
        component = components[dependent]
        if not component["release"] and not component.get("bump_on_dependency_change", False):
            continue
        if dependent in already_bumped:
            continue
        next_number = version_sequence(component["version"]) + 1
        component["version"] = f"v0.0.{next_number}"
        changed.add(dependent)

    result = copy.deepcopy(manifest)
    for component in result["components"]:
        component["version"] = components[component["id"]]["version"]
    return result, sorted(changed)


def cascade_release_version_bump(
    manifest: dict[str, Any], *, skip: Iterable[str] = ()
) -> tuple[dict[str, Any], list[str]]:
    """Bump each release component once, applying dependent cascades only once."""
    validate_manifest(manifest)
    original = _index(manifest)
    skipped = set(skip)
    unknown = skipped - original.keys()
    if unknown:
        raise ValueError("unknown components in --skip: " + ", ".join(sorted(unknown)))
    release_ids = [
        component["id"]
        for component in manifest["components"]
        if component.get("release") and component["id"] not in skipped
    ]
    if not release_ids:
        raise ValueError("the manifest declares no release components to bump")

    updated = copy.deepcopy(manifest)
    changed: set[str] = set()
    for identifier in release_ids:
        if identifier in changed:
            continue
        previous = _index(updated)
        candidate, affected = cascade_version_bump(updated, identifier)
        candidate_components = _index(candidate)
        # A component reached by an earlier release's cascade has already
        # received its one required bump. Skipped components retain the version
        # supplied in the manifest, even when they are downstream dependents.
        for already_bumped in changed:
            candidate_components[already_bumped]["version"] = previous[already_bumped]["version"]
        for skipped_id in skipped:
            candidate_components[skipped_id]["version"] = original[skipped_id]["version"]
        updated = candidate
        changed.update(set(affected) - changed - skipped)

    return updated, sorted(changed)


def _read_manifest_at(revision: str) -> dict[str, Any]:
    relative = MANIFEST_PATH.relative_to(REPO_ROOT).as_posix()
    result = subprocess.run(
        ["git", "show", f"{revision}:{relative}"],
        cwd=REPO_ROOT,
        check=True,
        capture_output=True,
        text=True,
    )
    manifest = json.loads(result.stdout)
    validate_manifest(manifest, require_complete_notices=False)
    return manifest


def _current_version_file(component: dict[str, Any]) -> str | None:
    version_file = component.get("version_file")
    expected = version_file_value(component)
    value: str | None = None
    if version_file:
        path = APPS_ROOT / version_file
        value = path.read_text(encoding="utf-8").strip()
        if value != expected:
            raise ValueError(
                f"{version_file} has {value!r}, but the release manifest expects {expected!r} "
                f"for {component['version']!r}"
            )
    pkgver_file = component.get("pkgver_file")
    if pkgver_file:
        pkgbuild = (APPS_ROOT / pkgver_file).read_text(encoding="utf-8")
        matches = list(re.finditer(r"(?m)^pkgver=([A-Za-z0-9._+-]+)\s*$", pkgbuild))
        if len(matches) != 1 or matches[0].group(1) != expected:
            raise ValueError(
                f"{pkgver_file} must contain exactly one literal pkgver={expected!r} "
                f"for {component['version']!r}"
            )
    return value


def _inline_json_object(value: dict[str, Any]) -> str:
    encoded = json.dumps(value, ensure_ascii=False, separators=(", ", ": "))
    return "{ " + encoded[1:-1] + " }"


def _serialize_manifest(manifest: dict[str, Any]) -> str:
    """Keep the checked-in manifest's one-entry-per-line layout."""
    lines = ["{"]
    entries = list(manifest.items())
    for index, (key, value) in enumerate(entries):
        comma = "," if index < len(entries) - 1 else ""
        key_text = json.dumps(key, ensure_ascii=False)
        if key == "cpu_targets" and isinstance(value, dict):
            lines.append(f"  {key_text}: {{")
            targets = list(value.items())
            for target_index, (target, settings) in enumerate(targets):
                target_comma = "," if target_index < len(targets) - 1 else ""
                target_text = json.dumps(target, ensure_ascii=False)
                if isinstance(settings, dict):
                    settings_text = _inline_json_object(settings)
                else:
                    settings_text = json.dumps(
                        settings, ensure_ascii=False, separators=(", ", ": ")
                    )
                lines.append(f"    {target_text}: {settings_text}{target_comma}")
            lines.append(f"  }}{comma}")
        elif key == "components" and isinstance(value, list):
            lines.append(f"  {key_text}: [")
            for component_index, component in enumerate(value):
                component_comma = "," if component_index < len(value) - 1 else ""
                if isinstance(component, dict):
                    component_text = _inline_json_object(component)
                else:
                    component_text = json.dumps(
                        component, ensure_ascii=False, separators=(", ", ": ")
                    )
                lines.append(f"    {component_text}{component_comma}")
            lines.append(f"  ]{comma}")
        elif key == "dependency_nodes" and isinstance(value, list):
            lines.append(f"  {key_text}: [")
            for node_index, node in enumerate(value):
                node_comma = "," if node_index < len(value) - 1 else ""
                if isinstance(node, dict):
                    node_text = _inline_json_object(node)
                else:
                    node_text = json.dumps(
                        node, ensure_ascii=False, separators=(", ", ": ")
                    )
                lines.append(f"    {node_text}{node_comma}")
            lines.append(f"  ]{comma}")
        else:
            value_text = json.dumps(value, ensure_ascii=False, separators=(", ", ": "))
            lines.append(f"  {key_text}: {value_text}{comma}")
    lines.append("}")
    return "\n".join(lines) + "\n"


def version_file_value(component: dict[str, Any]) -> str:
    """Map the release version to the owning project's version format."""
    if component.get("version_file_format") == "semver-patch":
        return f"0.0.{version_sequence(component['version'])}"
    return component["version"].removeprefix("v")


def _load_revision_manifest(revision: str) -> dict[str, Any] | None:
    if revision == "INITIAL":
        return None
    if revision in {"WORKTREE", "worktree"}:
        manifest = load_manifest()
        for component in manifest["components"]:
            _current_version_file(component)
        return manifest
    commit = subprocess.run(
        ["git", "rev-parse", "--verify", f"{revision}^{{commit}}"],
        cwd=REPO_ROOT,
        check=True,
        capture_output=True,
        text=True,
    ).stdout.strip()
    relative_manifest = MANIFEST_PATH.relative_to(REPO_ROOT).as_posix()
    has_manifest = subprocess.run(
        ["git", "cat-file", "-e", f"{commit}:{relative_manifest}"],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
    )
    if has_manifest.returncode != 0:
        # A first migration push can target a repository with existing history
        # but no app manifest. Treat that base like INITIAL so the first release
        # builds the complete inventory once.
        return None

    manifest = _read_manifest_at(commit)
    for component in manifest["components"]:
        version_file = component.get("version_file")
        if not version_file:
            continue
        relative = (APPS_ROOT / version_file).relative_to(REPO_ROOT).as_posix()
        result = subprocess.run(
            ["git", "show", f"{revision}:{relative}"],
            cwd=REPO_ROOT,
            check=True,
            capture_output=True,
            text=True,
        )
        value = result.stdout.strip()
        expected = version_file_value(component)
        if value != expected:
            raise ValueError(f"{revision}:{relative} disagrees with the manifest version")
    return manifest


def _cpu_environment(
    cpu: str,
    component: dict[str, Any],
    manifest: dict[str, Any],
    *,
    for_tests: bool = False,
) -> dict[str, str]:
    try:
        target = manifest["cpu_targets"][cpu]
    except KeyError as error:
        raise ValueError(f"unknown CPU target {cpu!r}; choose from {', '.join(manifest['cpu_targets'])}") from error

    env = os.environ.copy()
    languages = component.get("compile_languages", [component["language"]])
    if "cpp" in languages and not for_tests:
        arch = target["cxx"]
        flag = "-march=native" if arch == "native" else f"-march={arch}"
        env["CFLAGS"] = " ".join(filter(None, [env.get("CFLAGS", ""), flag]))
        env["CXXFLAGS"] = " ".join(filter(None, [env.get("CXXFLAGS", ""), flag]))
    if "rust" in languages:
        arch = "x86-64" if for_tests else target["rust"]
        flag = f"-C target-cpu={arch}"
        env["RUSTFLAGS"] = " ".join(filter(None, [env.get("RUSTFLAGS", ""), flag]))
        # RUSTFLAGS otherwise applies to host build scripts and proc macros,
        # too. Those binaries execute on the generic CI runner, so compiling
        # them for a release CPU can make Cargo itself crash with SIGILL. The
        # generic test CPU also keeps app tests portable across CI hosts.
        env["CARGO_BUILD_TARGET"] = CARGO_TARGET_TRIPLE
    if "go" in languages:
        env["GOAMD64"] = "v1" if for_tests else target["goamd64"]
    env["CMAKE_BUILD_TYPE"] = "Release"
    return env


def _ram_build_disabled() -> bool:
    return os.environ.get("RAM_BUILD", "1").strip().lower() in {"0", "false", "no"}


def _ram_build_root() -> Path:
    configured = os.environ.get("APPS_BUILD_ROOT") or os.environ.get("RAM_BUILD_ROOT")
    if configured:
        return Path(configured).expanduser()
    if os.environ.get("CI"):
        return Path(os.environ.get("RUNNER_TEMP", tempfile.gettempdir())) / "dotfiles-apps-build"
    if _ram_build_disabled():
        return REPO_ROOT / "dotfiles-apps" / "app-builds"
    user = pwd.getpwuid(os.getuid()).pw_name
    return Path("/tmp") / "ram-build" / f"{user}-dotfiles"


def _build_root(cpu: str) -> Path:
    return _ram_build_root() / cpu


def _ensure_ram_build_marker() -> None:
    if os.environ.get("CI") or _ram_build_disabled():
        return
    root = _ram_build_root()
    root.mkdir(parents=True, exist_ok=True)
    (root / ".dotfiles-build-root").write_text(
        f"Repository: {REPO_ROOT}\n"
        f"Build root: {root}\n"
        "Purpose: project-owned CMake build tree\n",
        encoding="utf-8",
    )


def _artifacts_root() -> Path:
    configured = os.environ.get("APP_ARTIFACTS_ROOT")
    if configured:
        return Path(configured).expanduser()
    return APPS_ROOT / ".build" / "artifacts"


def _publish_staged_directory(staging: Path, destination: Path) -> None:
    """Replace one component's staged files as a complete, recoverable set."""
    backup_container: Path | None = None
    backup: Path | None = None
    try:
        if os.path.lexists(destination):
            if destination.is_symlink() or not destination.is_dir():
                raise ValueError(f"staged artifact directory must be a regular directory: {destination}")
            backup_container = Path(
                tempfile.mkdtemp(prefix=f".{destination.name}-backup-", dir=destination.parent)
            )
            backup = backup_container / destination.name
            os.replace(destination, backup)
            try:
                os.replace(staging, destination)
            except BaseException:
                os.replace(backup, destination)
                raise
            shutil.rmtree(backup_container)
            backup_container = None
        else:
            os.replace(staging, destination)
        directory_fd = os.open(destination.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
    finally:
        if backup_container is not None:
            if backup is not None and os.path.lexists(backup) and not os.path.lexists(destination):
                os.replace(backup, destination)
            shutil.rmtree(backup_container, ignore_errors=True)


def _make_arguments(
    component: dict[str, Any],
    cpu: str,
    build_root: Path,
    *,
    testing: bool = False,
    dev: bool = False,
) -> list[str]:
    arguments = ["CMAKE_BUILD_TYPE=Release"]
    if dev:
        arguments.append("DEV=1")
    language = component["language"]
    if language == "cpp" or "cpp" in component.get("compile_languages", []):
        arguments.append(f"SUPERBUILD_DIR={build_root / 'cmake'}")
    if language == "rust" or "rust" in component.get("compile_languages", []):
        arguments.append(f"CARGO_TARGET_DIR={build_root / 'cargo' / component['id']}")
    if language == "rust":
        if component["id"] == "style-debugger-rust":
            arguments.append(f"COMMON_UI_NATIVE_BUILD={build_root / 'common-ui-native'}")
    if component["id"] == "common-qt-qml":
        arguments.append(f"NATIVE_BUILD_DIR={build_root / 'common-qt-qml'}")
    if component["id"] in {"common-qt-qml", "style-debugger-rust"}:
        arguments.append(f"NATIVE_BUILD_TESTING={'ON' if testing else 'OFF'}")
    if testing and component["id"] == "musicplayer":
        arguments.append(f"QML_NATIVE_IMPORT_DIR={build_root / 'common-qt-qml'}")
    if component.get("build_dir"):
        arguments.append(f"BUILD_DIR={build_root / component['build_dir']}")
    return arguments


def staged_artifact_name(identifier: str, cpu: str, source: Path) -> str:
    return f"{identifier}-{cpu}-{source.name}"


def runtime_asset_name(identifier: str, cpu: str, asset: dict[str, str]) -> str:
    if asset.get("archive"):
        asset_path = Path(asset["source"]).name
    else:
        asset_path = Path(asset["install"]).as_posix().replace("/", "-")
    return f"{identifier}-{cpu}-runtime-{asset_path}"


def plasmoid_bundle_asset_name(identifier: str, cpu: str) -> str:
    return f"{identifier}-{cpu}-runtime-plasmoids.zip"


def source_bundle_asset_name(identifier: str) -> str:
    return f"{identifier}-source.zip"


def release_tag(component: dict[str, Any], manifest: dict[str, Any]) -> str:
    version = component["version"]
    return manifest["tag_format"].format(
        component=component["id"],
        version=version,
        sequence=version.removeprefix("v0.0."),
    )


def expected_public_assets(component: dict[str, Any], cpus: Iterable[str]) -> set[str]:
    """Return all public filenames for the selected release manifest."""
    identifier = component["id"]
    if component.get("source_build"):
        return {source_bundle_asset_name(identifier)}
    names = []
    for cpu in cpus:
        names.extend(staged_artifact_name(identifier, cpu, Path(source))
                     for source in (component.get("artifacts") or [component["artifact"]]))
        names.extend(runtime_asset_name(identifier, cpu, asset)
                     for asset in component.get("runtime_assets", []))
        if component.get("plasmoid_bundle"):
            names.append(plasmoid_bundle_asset_name(identifier, cpu))
    if len(set(names)) != len(names):
        raise ValueError(f"{identifier} has colliding public asset names")
    return set(names)


def stage_source_bundle(
    identifier: str,
    component: dict[str, Any],
    staged_directory: Path,
) -> list[Path]:
    """Stage a deterministic source archive for components built on the host."""
    spec = component.get("source_build")
    if not isinstance(spec, dict):
        return []
    apps_root = APPS_ROOT.resolve()
    entries: dict[str, Path] = {}
    ignored_dirs = {"build", "tests", "__pycache__", ".git"}
    for relative_root in spec["roots"]:
        raw_source = APPS_ROOT / relative_root
        if raw_source.is_symlink():
            raise ValueError(f"source bundle entry must not be a symlink: {raw_source}")
        resolved = raw_source.resolve()
        if not resolved.is_relative_to(apps_root) or not resolved.exists():
            raise FileNotFoundError(
                f"missing source bundle path for {identifier}: {raw_source}"
            )
        if resolved.is_file():
            entries[PurePosixPath(relative_root).as_posix()] = resolved
            continue
        if not resolved.is_dir():
            raise ValueError(f"source bundle entry is not a file or directory: {raw_source}")
        for path in sorted(resolved.rglob("*")):
            rel_inside = path.relative_to(resolved)
            if any(part in ignored_dirs for part in rel_inside.parts):
                continue
            if path.is_symlink():
                raise ValueError(f"source bundle contains a symlink: {path}")
            if not path.is_file():
                continue
            relative = (PurePosixPath(relative_root) / rel_inside.as_posix()).as_posix()
            entries[relative] = path
    if not entries:
        raise FileNotFoundError(f"source bundle for {identifier} contains no files")
    destination = staged_directory / source_bundle_asset_name(identifier)
    with zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name in sorted(entries):
            file_path = entries[name]
            mode = 0o755 if file_path.stat().st_mode & 0o111 else 0o644
            info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (mode & 0xFFFF) << 16
            archive.writestr(info, file_path.read_bytes())
    return [destination]


def stage_plasmoid_bundle(
    identifier: str,
    cpu: str,
    component: dict[str, Any],
    staged_directory: Path,
) -> list[Path]:
    """Stage the component's Plasma widget tree and its minimum SDK version."""
    bundle = component.get("plasmoid_bundle")
    if not isinstance(bundle, dict):
        return []
    apps_root = APPS_ROOT.resolve()
    entries: dict[str, Path] = {}
    for relative_root in bundle["roots"]:
        raw_source_root = APPS_ROOT / relative_root
        if raw_source_root.is_symlink():
            raise ValueError(f"plasmoid bundle source must not be a symlink: {raw_source_root}")
        source_root = raw_source_root.resolve()
        if not source_root.is_relative_to(apps_root) or not source_root.is_dir():
            raise FileNotFoundError(
                f"missing plasmoid bundle source for {identifier}: {APPS_ROOT / relative_root}"
            )
        for path in sorted(source_root.rglob("*")):
            relative_inside_root = path.relative_to(source_root)
            if "tests" in relative_inside_root.parts or "__pycache__" in relative_inside_root.parts:
                continue
            if path.is_symlink():
                common_ui = apps_root / "libs" / "common-qt-qml" / "CommonUi"
                if (
                    path.name == "common-ui"
                    and path.parent.name == "plasmoids"
                    and path.resolve(strict=False) == common_ui.resolve(strict=False)
                ):
                    # Ignore legacy development links.
                    continue
                raise ValueError(f"plasmoid bundle contains a symlink: {path}")
            if not path.is_file():
                continue
            relative = (Path(relative_root) / path.relative_to(source_root)).as_posix()
            entries[relative] = path
    if not entries:
        raise FileNotFoundError(f"plasmoid bundle for {identifier} contains no files")
    entries["commonui-sdk.required"] = apps_root / "commonui-sdk/VERSION"
    destination = staged_directory / plasmoid_bundle_asset_name(identifier, cpu)
    with zipfile.ZipFile(destination, "w", compression=zipfile.ZIP_DEFLATED) as archive:
        for name in sorted(entries):
            info = zipfile.ZipInfo(name, date_time=(1980, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (0o644 & 0xFFFF) << 16
            archive.writestr(info, entries[name].read_bytes())
    return [destination]


def read_runtime_archive(source: Path) -> list[tuple[Path, bytes]]:
    """Read and validate a runtime zip without writing any files."""
    entries: list[tuple[Path, bytes]] = []
    seen: set[Path] = set()
    try:
        with zipfile.ZipFile(source) as archive:
            for info in archive.infolist():
                if info.is_dir():
                    continue
                raw_parts = info.filename.split("/")
                mode = (info.external_attr >> 16) & 0xFFFF
                if (
                    info.filename.startswith("/")
                    or "\\" in info.filename
                    or ":" in raw_parts[0]
                    or any(part in {"", ".", ".."} for part in raw_parts)
                    or stat.S_ISLNK(mode)
                ):
                    raise ValueError(
                        f"runtime archive contains an unsafe entry: {info.filename!r}"
                    )
                relative = Path(*PurePosixPath(info.filename).parts)
                if relative in seen:
                    raise ValueError(f"runtime archive repeats an entry: {info.filename!r}")
                seen.add(relative)
                entries.append((relative, archive.read(info)))
    except (OSError, zipfile.BadZipFile, zlib.error) as error:
        raise ValueError(f"runtime archive is not a valid zip: {source}") from error
    if not entries:
        raise ValueError(f"runtime archive is empty: {source}")
    return entries


def extract_runtime_archive(source: Path, destination: Path) -> None:
    """Extract validated runtime files into an app-owned directory."""
    for relative, content in read_runtime_archive(source):
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(content)
        target.chmod(0o644)


def runtime_run_plan(identifier: str, manifest: dict[str, Any]) -> tuple[list[str], str]:
    """Return the build order and executable name for a runnable binary app."""
    order = binary_install_order(identifier, manifest)
    component = _index(manifest)[identifier]
    artifacts = component.get("artifacts") or [component.get("artifact")]
    artifact_names = [Path(value).name for value in artifacts if value]
    selected = component.get("run_artifact")
    if selected is None:
        if len(artifact_names) != 1:
            raise ValueError(
                f"{identifier} has {len(artifact_names)} executable artifacts; "
                "set run_artifact in the release manifest"
            )
        selected = artifact_names[0]
    return order, selected


def component_license_inputs(identifier: str, manifest: dict[str, Any]) -> list[tuple[str, str]]:
    """List the declared license texts for an app and its transitive dependencies."""
    validate_manifest(manifest)
    components = _index(manifest)
    if identifier not in components:
        raise ValueError(f"unknown component {identifier!r}")
    order: list[str] = []
    visited: set[str] = set()

    def add_dependencies_first(current: str) -> None:
        if current in visited:
            return
        visited.add(current)
        for dependency in components[current]["depends_on"]:
            add_dependencies_first(dependency)
        order.append(current)

    add_dependencies_first(identifier)
    inputs: list[tuple[str, str]] = []
    seen: set[str] = set()
    for component_id in order:
        for license_file in components[component_id].get("license_files", []):
            if license_file not in seen:
                seen.add(license_file)
                inputs.append((component_id, license_file))
    return inputs


def stage_component_licenses(
    identifier: str, cpu: str, manifest: dict[str, Any], staged_directory: Path
) -> list[Path]:
    """Copy component and dependency license texts beside staged release assets."""
    staged: list[Path] = []
    for owner, relative in component_license_inputs(identifier, manifest):
        source = APPS_ROOT / relative
        if not source.is_file():
            raise FileNotFoundError(f"missing declared license text for {owner}: {source}")
        relative_slug = Path(relative).as_posix().replace("/", "-")
        destination = staged_directory / f"{identifier}-{cpu}-license-{owner}-{relative_slug}"
        shutil.copy2(source, destination)
        staged.append(destination)
    return staged


def stage_rust_license_notices(
    identifier: str,
    cpu: str,
    component: dict[str, Any],
    staged_directory: Path,
) -> list[Path]:
    """Generate and stage full dependency notices for bundled Rust crates."""
    staged: list[Path] = []
    generator = APPS_ROOT / "scripts" / "license-notices-rust.py"
    for relative_manifest in component.get("rust_license_manifests", []):
        manifest_path = APPS_ROOT / relative_manifest
        if not manifest_path.is_file():
            raise FileNotFoundError(f"missing Rust license manifest for {identifier}: {manifest_path}")
        crate_name = manifest_path.parent.name
        destination = staged_directory / (
            f"{identifier}-{cpu}-license-third-party-rust-{crate_name}.html"
        )
        subprocess.run(
            [
                sys.executable,
                str(generator),
                "--component",
                identifier,
                "--manifest-path",
                str(manifest_path),
                "--output",
                str(destination),
            ],
            cwd=APPS_ROOT,
            check=True,
        )
        if not destination.is_file():
            raise FileNotFoundError(f"Rust license generator produced no notice for {identifier}: {destination}")
        staged.append(destination)
    return staged


def stage_go_license_notices(
    identifier: str,
    cpu: str,
    component: dict[str, Any],
    staged_directory: Path,
) -> list[Path]:
    """Generate and stage the selected binary's Go dependency license notice."""
    packages = component.get("go_license_packages", [])
    if not packages:
        return []
    module_dir = (APPS_ROOT / component["path"]).resolve()
    if not module_dir.is_relative_to(APPS_ROOT.resolve()):
        raise ValueError(f"Go license module for {identifier} escapes the apps root")
    destination = staged_directory / f"{identifier}-{cpu}-license-third-party-go.html"
    command = [
        sys.executable,
        str(APPS_ROOT / "scripts" / "license-notices-go.py"),
        "--component",
        identifier,
        "--module-dir",
        str(module_dir),
        "--output",
        str(destination),
        "--goos",
        "linux",
        "--goarch",
        "amd64",
        "--first-party-license",
        str(APPS_ROOT / "LICENSES" / "Apache-2.0.txt"),
    ]
    for package in packages:
        command.extend(("--package", package))
    for tag in component.get("go_license_tags", []):
        command.extend(("--tag", tag))
    cgo = component.get("go_license_cgo")
    if cgo is not None:
        command.extend(("--cgo", "enabled" if cgo else "disabled"))
    subprocess.run(command, cwd=APPS_ROOT, check=True)
    if not destination.is_file():
        raise FileNotFoundError(f"Go license generator produced no notice for {identifier}: {destination}")
    return [destination]


def stage_node_license_notices(
    identifier: str,
    cpu: str,
    component: dict[str, Any],
    staged_directory: Path,
) -> list[Path]:
    """Generate and stage the pnpm production dependency license notice."""
    package_dir_relative = component.get("node_license_package_dir")
    if package_dir_relative is None:
        return []
    package_dir = (APPS_ROOT / component["path"] / package_dir_relative).resolve()
    if not package_dir.is_relative_to(APPS_ROOT.resolve()):
        raise ValueError(f"Node license package for {identifier} escapes the apps root")
    destination = staged_directory / f"{identifier}-{cpu}-license-third-party-node.html"
    subprocess.run(
        [
            sys.executable,
            str(APPS_ROOT / "scripts" / "license-notices-node.py"),
            "--component",
            identifier,
            "--package-dir",
            str(package_dir),
            "--output",
            str(destination),
        ],
        cwd=APPS_ROOT,
        check=True,
    )
    if not destination.is_file():
        raise FileNotFoundError(f"Node license generator produced no notice for {identifier}: {destination}")
    return [destination]


def stage_runtime_assets(
    identifier: str,
    cpu: str,
    component: dict[str, Any],
    staged_directory: Path,
    source_roots: dict[str, Path],
) -> list[Path]:
    """Stage non-executable runtime files named in a component's manifest."""
    staged: list[Path] = []
    apps_root = APPS_ROOT.resolve()
    for asset in component.get("runtime_assets", []):
        expanded = asset["source"]
        for name, root in source_roots.items():
            expanded = expanded.replace(f"{{{name}}}", str(root))
        source = Path(expanded)
        if not source.is_absolute():
            source = APPS_ROOT / component["path"] / source
        if (
            not source.is_file()
            or not (
                source.resolve().is_relative_to(apps_root)
                or any(source.resolve().is_relative_to(root.resolve()) for root in source_roots.values())
            )
        ):
            raise FileNotFoundError(f"missing runtime asset for {identifier}: {source}")
        destination = staged_directory / runtime_asset_name(identifier, cpu, asset)
        shutil.copy2(source, destination)
        staged.append(destination)
    return staged


def package_userscripts_artifact(
    source_directory: Path,
    archive_path: Path,
    *,
    env: dict[str, str] | None = None,
) -> None:
    """Package every discovered userscript bundle as one release artifact."""
    packager = APPS_ROOT / "watchers/scripts/bundle_userscripts.py"
    subprocess.run(
        [
            sys.executable,
            str(packager),
            "--source",
            str(source_directory),
            "--output",
            str(archive_path),
        ],
        cwd=REPO_ROOT,
        env=env,
        check=True,
    )


def build_component(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    *,
    include_dependency_notices: bool = False,
    dev: bool = False,
) -> list[Path]:
    components = _index(manifest)
    try:
        component = components[identifier]
    except KeyError as error:
        raise ValueError(f"unknown component {identifier!r}") from error
    if not component.get("target"):
        raise ValueError(f"{identifier} is a shared contract with no standalone build target")
    _current_version_file(component)
    if cpu not in manifest["cpu_targets"]:
        raise ValueError(f"unknown CPU target {cpu!r}; choose from {', '.join(manifest['cpu_targets'])}")

    app_dir = APPS_ROOT / component["path"]
    language = component["language"]
    env = _cpu_environment(cpu, component, manifest)
    build_root = _build_root(cpu)
    superbuild = build_root / "cmake"
    cargo = build_root / "cargo" / identifier
    cargo_artifacts = cargo / env["CARGO_BUILD_TARGET"] if env.get("CARGO_BUILD_TARGET") else cargo
    target = component["target"]

    if language == "javascript":
        if identifier != "userscripts":
            raise ValueError(f"no standalone build adapter for {identifier}")
        generated_dependencies = build_root / "userscripts-generated"
        generated_dependencies.mkdir(parents=True, exist_ok=True)
        generated_api = generated_dependencies / "watchlist-api.js"
        generated_api_client = generated_dependencies / "api-client.js"
        generated_cpp = generated_dependencies / "watchlistapiclient.h"
        subprocess.run(
            [
                "make",
                "-C",
                str(APPS_ROOT / "watchlistd"),
                "generate-watchlist-userscript-api",
                f"USERSCRIPT_API_OUTPUT={generated_api}",
                f"USERSCRIPT_API_CLIENT_OUTPUT={generated_api_client}",
                f"CPP_API_OUTPUT={generated_cpp}",
            ],
            cwd=REPO_ROOT,
            env=env,
            check=True,
        )
        userscripts_build_root = build_root / "userscripts"
        userscripts_output = userscripts_build_root / "dist"
        if userscripts_output.exists():
            shutil.rmtree(userscripts_output)
        command = ["node", str(app_dir / "build.mjs"), str(userscripts_output)]
        env["WATCHLIST_OPENAPI_SPEC"] = str(APPS_ROOT / "watchlistd/openapi.yaml")
        env["USERSCRIPT_DEPENDENCY_DIRECTORY"] = str(generated_dependencies)
        artifact_values = component.get("artifacts") or [component.get("artifact")]
        artifact_root = userscripts_build_root
        subprocess.run(command, cwd=REPO_ROOT, env=env, check=True)
        if component.get("artifact_packaging") == "userscripts-zip":
            archive_path = Path(
                artifact_values[0].replace("{app}", str(userscripts_build_root))
            )
            package_userscripts_artifact(userscripts_output, archive_path, env=env)
    else:
        if not os.environ.get("CI") and not _ram_build_disabled():
            env["RAM_BUILD_ROOT"] = str(_ram_build_root())
            _ensure_ram_build_marker()
        command = ["make", "-C", str(app_dir), target]
        subprocess.run(
            command + _make_arguments(component, cpu, build_root, dev=dev),
            cwd=REPO_ROOT,
            env=env,
            check=True,
        )
        artifact_values = component.get("artifacts") or [component.get("artifact")]
        artifact_root = None
    artifact_values = [value for value in artifact_values if value]

    final_staged_directory = _artifacts_root() / cpu / identifier
    has_staged_output = bool(artifact_values or component.get("plasmoid_bundle"))
    staged_directory: Path | None = None
    if has_staged_output:
        if final_staged_directory.is_symlink():
            raise ValueError(f"staged artifact directory must not be a symlink: {final_staged_directory}")
        if os.path.lexists(final_staged_directory) and not final_staged_directory.is_dir():
            raise ValueError(f"staged artifact directory is not a directory: {final_staged_directory}")
        final_staged_directory.parent.mkdir(parents=True, exist_ok=True)
        staged_directory = Path(
            tempfile.mkdtemp(
                prefix=f".{identifier}-stage-", dir=final_staged_directory.parent
            )
        )
    staged: list[Path] = []
    candidates = {
        "app": artifact_root if language == "javascript" else app_dir,
        "superbuild": superbuild,
        "cargo": cargo_artifacts,
        "build": build_root / component.get("build_dir", identifier),
    }
    try:
        is_source_build = bool(component.get("source_build"))
        for artifact in artifact_values:
            if not artifact:
                continue
            expanded = artifact
            for key, value in candidates.items():
                expanded = expanded.replace(f"{{{key}}}", str(value))
            source = Path(expanded)
            if not source.is_absolute():
                source = (artifact_root or REPO_ROOT) / source
            if not source.is_file():
                raise FileNotFoundError(f"expected build artifact for {identifier}: {source}")
            if not is_source_build:
                assert staged_directory is not None
                destination = staged_directory / staged_artifact_name(identifier, cpu, source)
                shutil.copy2(source, destination)
                staged.append(destination)
    except BaseException:
        if staged_directory is not None and staged_directory.exists():
            shutil.rmtree(staged_directory, ignore_errors=True)
        raise

    try:
        if artifact_values:
            assert staged_directory is not None
            staged.extend(stage_component_licenses(identifier, cpu, manifest, staged_directory))
            if include_dependency_notices:
                staged.extend(stage_rust_license_notices(identifier, cpu, component, staged_directory))
                staged.extend(stage_go_license_notices(identifier, cpu, component, staged_directory))
                staged.extend(stage_node_license_notices(identifier, cpu, component, staged_directory))
            if not is_source_build:
                staged.extend(stage_runtime_assets(identifier, cpu, component, staged_directory, candidates))
        if is_source_build:
            assert staged_directory is not None
            staged.extend(stage_source_bundle(identifier, component, staged_directory))
        if component.get("plasmoid_bundle"):
            assert staged_directory is not None
            staged.extend(stage_plasmoid_bundle(identifier, cpu, component, staged_directory))
        if staged_directory is not None:
            _publish_staged_directory(staged_directory, final_staged_directory)
            staged = [final_staged_directory / path.name for path in staged]
    except BaseException:
        if staged_directory is not None and staged_directory.exists():
            shutil.rmtree(staged_directory, ignore_errors=True)
        raise

    print(f"Built {identifier} {component['version']} for {cpu}:")
    for path in staged:
        print(f"  {path}")
    if not staged:
        print("  no standalone binary artifact")
    return staged


def run_component(
    identifier: str,
    cpu: str,
    manifest: dict[str, Any],
    app_args: list[str],
    app_cwd: Path | None = None,
    *,
    dev: bool = False,
) -> int:
    """Build a runnable binary app and its declared runtime binaries, then launch it."""
    order, executable_name = runtime_run_plan(identifier, manifest)
    built: dict[str, list[Path]] = {}
    for component_id in order:
        if dev:
            built[component_id] = build_component(component_id, cpu, manifest, dev=True)
        else:
            built[component_id] = build_component(component_id, cpu, manifest)

    component = _index(manifest)[identifier]
    executable = next(
        (path for path in built[identifier] if path.name.endswith(f"-{executable_name}")),
        None,
    )
    if executable is None:
        raise FileNotFoundError(
            f"{identifier} build did not stage its selected executable {executable_name!r}"
        )

    env = _cpu_environment(cpu, component, manifest)
    runtime_bins = [str(path.parent) for component_id in order for path in built[component_id]]
    env["PATH"] = os.pathsep.join(dict.fromkeys([*runtime_bins, env.get("PATH", os.defpath)]))
    arguments = [str(executable), *app_args]
    print(f"Running {identifier} ({cpu}) from {executable}")
    with ExitStack() as stack:
        for asset in component.get("runtime_assets", []):
            env_name = asset.get("env")
            if not env_name or env_name in env:
                continue
            asset_name = runtime_asset_name(identifier, cpu, asset)
            staged_asset = next((path for path in built[identifier] if path.name == asset_name), None)
            if staged_asset is None:
                raise FileNotFoundError(f"{identifier} build did not stage runtime asset {asset_name!r}")
            if asset.get("archive"):
                runtime_directory = Path(
                    stack.enter_context(tempfile.TemporaryDirectory(prefix=f"{identifier}-runtime-"))
                )
                extract_runtime_archive(staged_asset, runtime_directory)
                env[env_name] = str(runtime_directory)
            else:
                env[env_name] = str(staged_asset)
        if component_requires_sync_repo(component):
            gate = SCRIPT_ROOT / "dotfiles_sync_gate.py"
            if gate.is_symlink() or not gate.is_file():
                print(
                    f"dotfiles-sync gate helper is missing: {gate}",
                    file=sys.stderr,
                )
                return 1
            gate_result = subprocess.run(
                [sys.executable, str(gate), "--app", identifier],
                cwd=app_cwd or Path.cwd(),
                env=env,
                check=False,
            )
            if gate_result.returncode != 0:
                return gate_result.returncode if gate_result.returncode > 0 else 1
        return subprocess.run(
            arguments, cwd=app_cwd or Path.cwd(), env=env, check=False
        ).returncode


def test_component(identifier: str, cpu: str, manifest: dict[str, Any]) -> None:
    components = _index(manifest)
    try:
        component = components[identifier]
    except KeyError as error:
        raise ValueError(f"unknown component {identifier!r}") from error
    if component.get("experimental"):
        print(f"Skipping tests for experimental component {identifier}", flush=True)
        return
    test_target = component.get("test_target") or component.get("local_test_target")
    if not test_target:
        raise ValueError(f"{identifier} has no test target in the release manifest")
    app_dir = APPS_ROOT / component["path"]
    env = _cpu_environment(cpu, component, manifest, for_tests=True)
    build_root = _build_root(cpu)
    if component["language"] == "javascript":
        tests = sorted(str(path) for path in (app_dir / "tests").glob("*.test.mjs"))
        if not tests:
            raise ValueError(f"{identifier} has no Node test files")
        env["WATCHLIST_OPENAPI_SPEC"] = str(APPS_ROOT / "watchlistd/openapi.yaml")
        subprocess.run(["node", "--test", *tests], cwd=REPO_ROOT, env=env, check=True)
        return
    command = ["make", "-C", str(app_dir), test_target]
    if component["language"] == "cpp" and "common-qt-qml" in component.get("depends_on", []):
        qml_module_dir = APPS_ROOT / "libs/common-qt-qml"
        subprocess.run(
            [
                "make",
                "-C",
                str(qml_module_dir),
                "build-native",
                f"NATIVE_BUILD_DIR={build_root / 'common-qt-qml'}",
                "NATIVE_BUILD_TESTING=OFF",
            ],
            cwd=REPO_ROOT,
            env=env,
            check=True,
        )
    subprocess.run(
        command + _make_arguments(component, cpu, build_root, testing=True),
        cwd=REPO_ROOT,
        env=env,
        check=True,
    )


def test_all_components(cpu: str, manifest: dict[str, Any]) -> None:
    identifiers = [
        component["id"]
        for component in manifest["components"]
        if component.get("test_target") or component.get("local_test_target")
    ]
    if not identifiers:
        raise ValueError("the manifest declares no local component test targets")
    print(f"Testing all {len(identifiers)} components with local test targets", flush=True)
    for identifier in identifiers:
        print(f"=== Testing {identifier} ===", flush=True)
        test_component(identifier, cpu, manifest)
    print(f"All {len(identifiers)} component test targets passed", flush=True)


def _write_sdk_installer_requirement(version: str) -> None:
    path = APPS_ROOT / "installer-rs/PKGBUILD"
    if not path.is_file():
        return
    contents = path.read_text(encoding="utf-8")
    updated_contents, count = re.subn(
        r"(?m)^(  'commonui-sdk>=)[0-9]+\.[0-9]+\.[0-9]+(:[^'\n]*)'$",
        rf"\g<1>{version}\g<2>'",
        contents,
        count=1,
    )
    if count != 1:
        raise ValueError(
            "installer-rs/PKGBUILD must declare the commonui-sdk optdepend version requirement"
        )
    if updated_contents != contents:
        path.write_text(updated_contents, encoding="utf-8")


def _write_version_files(updated: dict[str, Any], changed: list[str]) -> None:
    if not changed:
        print("No version changes: selected components were already bumped in this change")
        return
    updated_components = _index(updated)
    if "common-qt" in changed:
        subprocess.run(
            [sys.executable, str(APPS_ROOT / "libs/common-qt/scripts/check_version.py"),
             "--set", version_file_value(updated_components["common-qt"])],
            check=True,
        )
    for name in changed:
        version_file = updated_components[name].get("version_file")
        if version_file and name != "common-qt":
            (APPS_ROOT / version_file).write_text(
                version_file_value(updated_components[name]) + "\n",
                encoding="utf-8",
            )
        pkgver_file = updated_components[name].get("pkgver_file")
        if pkgver_file:
            path = APPS_ROOT / pkgver_file
            contents = path.read_text(encoding="utf-8")
            expected = version_file_value(updated_components[name])
            matches = list(
                re.finditer(r"(?m)^pkgver=[A-Za-z0-9._+-]+\s*$", contents)
            )
            if len(matches) != 1:
                raise ValueError(f"{pkgver_file} must have one literal pkgver assignment")
            updated_contents, count = re.subn(
                r"(?m)^pkgver=[A-Za-z0-9._+-]+\s*$",
                f"pkgver={expected}",
                contents,
                count=1,
            )
            if count != 1:
                raise ValueError(f"{pkgver_file} must have one literal pkgver assignment")
            path.write_text(updated_contents, encoding="utf-8")
    if "commonui-sdk" in changed:
        _write_sdk_installer_requirement(
            version_file_value(updated_components["commonui-sdk"])
        )
    MANIFEST_PATH.write_text(_serialize_manifest(updated), encoding="utf-8")
    print("Updated release versions: " + ", ".join(
        f"{name}={updated_components[name]['version']}" for name in changed
    ))


def _head_manifest_for_version_bump() -> dict[str, Any] | None:
    try:
        return _read_manifest_at("HEAD")
    except (OSError, ValueError, subprocess.CalledProcessError):
        return None


def _refresh_common_qt_docs() -> None:
    common_qt_dir = APPS_ROOT / "libs/common-qt"
    script = common_qt_dir / "scripts/gen_api_docs.py"
    if not script.is_file():
        return
    subprocess.run(
        [
            sys.executable,
            str(script),
            "--include-dir",
            str(common_qt_dir / "include/common-qt"),
            "--output",
            str(common_qt_dir / "API.md"),
            "--shard-dir",
            str(common_qt_dir / "api"),
        ],
        check=True,
    )


def _write_version(identifier: str) -> None:
    manifest = load_manifest()
    updated, changed = cascade_version_bump(
        manifest, identifier, base=_head_manifest_for_version_bump()
    )
    _write_version_files(updated, changed)


def _write_release_versions(skip: Iterable[str] = ()) -> None:
    manifest = load_manifest()
    updated, changed = cascade_release_version_bump(manifest, skip=skip)
    _write_version_files(updated, changed)


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    subparsers = parser.add_subparsers(dest="command", required=True)
    list_parser = subparsers.add_parser("list", help="list buildable release components")
    list_parser.add_argument(
        "--all",
        action="store_true",
        help="include components without a build target, such as versioned source packages",
    )
    subparsers.add_parser("check-version-files", help="verify manifest versions match owned source files")

    plan_parser = subparsers.add_parser("plan", help="select version-changed components and dependents")
    plan_parser.add_argument("--base", default="HEAD", help="base Git ref (default: HEAD)")
    plan_parser.add_argument("--head", default="WORKTREE", help="head Git ref or WORKTREE (default)")
    plan_parser.add_argument("--format", choices=("text", "json"), default="text")

    verify_assets = subparsers.add_parser("verify-release-assets")
    verify_assets.add_argument("--app", required=True)
    verify_assets.add_argument("--directory", required=True, type=Path)

    build_parser = subparsers.add_parser("build", help="build one or more components")
    build_parser.add_argument(
        "--app", action="append", required=True, help="component id (repeat for multiple components)"
    )
    build_parser.add_argument("--cpu", default="native")
    build_parser.add_argument(
        "--dev",
        action="store_true",
        help="compile opt-in development build markers (titles, daemon toasts, dev manifest)",
    )

    run_parser = subparsers.add_parser("run", help="build and run one executable app")
    run_parser.add_argument("--app", required=True)
    run_parser.add_argument("--cpu", default="native")
    run_parser.add_argument(
        "--dev",
        action="store_true",
        help="compile opt-in development build markers for the run",
    )
    run_parser.add_argument("--cwd", type=Path, default=None)
    run_parser.add_argument("app_args", nargs=argparse.REMAINDER)

    selected_parser = subparsers.add_parser("build-selected", help="build components selected by a version diff")
    selected_parser.add_argument("--base", default="HEAD", help="base Git ref (default: HEAD)")
    selected_parser.add_argument("--head", default="WORKTREE")
    selected_parser.add_argument("--cpu", required=True)
    selected_parser.add_argument(
        "--app",
        action="append",
        dest="apps",
        help="explicit release component id (repeatable; skips version-diff selection)",
    )
    selected_parser.add_argument(
        "--components-json",
        help="optional dependency-ordered component list from a release workflow plan",
    )
    selected_parser.add_argument(
        "--keep-going",
        action="store_true",
        help="attempt every selected component and report failures after staging successes",
    )

    test_parser = subparsers.add_parser("test", help="run one or more components' tests")
    test_parser.add_argument(
        "--app", action="append", required=True, help="component id (repeat for multiple components)"
    )
    test_parser.add_argument("--cpu", default="native")

    test_all_parser = subparsers.add_parser(
        "test-all", help="run every component's locally declared test target"
    )
    test_all_parser.add_argument("--cpu", default="native")

    test_selected_parser = subparsers.add_parser("test-selected", help="test components selected by a version diff")
    test_selected_parser.add_argument("--base", default="HEAD", help="base Git ref (default: HEAD)")
    test_selected_parser.add_argument("--head", default="WORKTREE")
    test_selected_parser.add_argument("--cpu", required=True)
    test_selected_parser.add_argument(
        "--app",
        action="append",
        dest="apps",
        help="explicit component id (repeatable; skips version-diff selection)",
    )

    version_parser = subparsers.add_parser("set-version", help="advance an app release version")
    version_parser.add_argument("--app", required=True)

    release_versions_parser = subparsers.add_parser(
        "bump-releases",
        help="advance every release component once, respecting dependent version cascades",
    )
    release_versions_parser.add_argument(
        "--skip",
        nargs="*",
        default=[],
        help="release component ids already bumped in this change",
    )

    args = parser.parse_args(argv)
    try:
        manifest = load_manifest()
        if args.command == "list":
            for component in manifest["components"]:
                if args.all or component.get("target"):
                    category = "release" if component["release"] else "build-only"
                    print(f"{component['id']}\t{category}\t{component['version']}\t{component['language']}")
            return 0
        if args.command == "check-version-files":
            for component in manifest["components"]:
                _current_version_file(component)
            return 0
        if args.command == "plan":
            result = release_plan(_load_revision_manifest(args.base), _load_revision_manifest(args.head))
            if args.format == "json":
                print(json.dumps(result, indent=2))
            else:
                print("Version changes: " + (", ".join(result["changed_components"]) or "none"))
                print("Build in dependency order: " + (", ".join(result["build_components"]) or "none"))
                for identifier, tag in result["tags"].items():
                    print(f"{identifier}: {tag}")
            return 0
        if args.command == "verify-release-assets":
            component = _index(manifest).get(args.app)
            if component is None or not component["release"]:
                raise ValueError(f"{args.app} has no published release")
            expected = expected_public_assets(component, manifest["cpu_targets"])
            actual = {path.name for path in args.directory.iterdir() if path.is_file()}
            if actual != expected:
                raise ValueError(
                    f"{args.app} staged public assets differ from the manifest. "
                    f"Missing: {sorted(expected - actual)}. Extra: {sorted(actual - expected)}"
                )
            return 0
        if args.command == "build":
            for identifier in args.app:
                if args.dev:
                    build_component(identifier, args.cpu, manifest, dev=True)
                else:
                    build_component(identifier, args.cpu, manifest)
            return 0
        if args.command == "run":
            app_args = args.app_args[1:] if args.app_args[:1] == ["--"] else args.app_args
            if args.dev:
                return run_component(
                    args.app, args.cpu, manifest, app_args, args.cwd, dev=True
                )
            return run_component(args.app, args.cpu, manifest, app_args, args.cwd)
        if args.command == "build-selected":
            if args.apps and args.components_json:
                raise ValueError("--app cannot be combined with --components-json")
            if args.apps:
                selected = selected_build_components(
                    {"build_components": []}, manifest, json.dumps(args.apps)
                )
            else:
                result = release_plan(
                    _load_revision_manifest(args.base),
                    _load_revision_manifest(args.head),
                )
                selected = selected_build_components(
                    result, manifest, args.components_json
                )
            failures: list[str] = []
            for identifier in selected:
                if not args.keep_going:
                    build_component(identifier, args.cpu, manifest, include_dependency_notices=True)
                    continue
                try:
                    build_component(identifier, args.cpu, manifest, include_dependency_notices=True)
                except Exception as error:
                    failures.append(identifier)
                    print(f"app-build: {identifier} build failed: {error}", file=sys.stderr)
            if failures:
                raise ValueError("build failed for: " + ", ".join(failures))
            return 0
        if args.command == "test":
            for identifier in args.app:
                test_component(identifier, args.cpu, manifest)
            return 0
        if args.command == "test-all":
            test_all_components(args.cpu, manifest)
            return 0
        if args.command == "test-selected":
            if args.apps:
                if len(set(args.apps)) != len(args.apps):
                    raise ValueError("selected test components must not contain duplicates")
                components = _index(manifest)
                for identifier in args.apps:
                    if identifier not in components:
                        raise ValueError(f"unknown component {identifier!r}")
                selected_tests = args.apps
            else:
                result = release_plan(
                    _load_revision_manifest(args.base),
                    _load_revision_manifest(args.head),
                )
                selected_tests = result["test_components"]
            for identifier in selected_tests:
                test_component(identifier, args.cpu, manifest)
            return 0
        if args.command == "set-version":
            _write_version(args.app)
            return 0
        if args.command == "bump-releases":
            _write_release_versions(args.skip)
            return 0
    except (OSError, ValueError, subprocess.CalledProcessError, json.JSONDecodeError) as error:
        print(f"app-build: {error}", file=sys.stderr)
        return 2
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
