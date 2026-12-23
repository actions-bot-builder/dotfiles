#!/usr/bin/env python3
"""Generate release workflow metadata and the build dependency matrix.

Sources:
  release-components.json          component paths used for workflow path filters
  release-build-dependencies.json  package groups, workflow extras, component rows

Generated outputs:
  .github/workflows/release.yml    path-filter and pacman-install blocks between
                                   `# BEGIN GENERATED` / `# END GENERATED` markers
  .github/workflows/common-qt-ci.yml   Common Qt push and PR path filters
  .github/workflows/safecxx.yml        Safe C++ path-filter blocks
  CMakeLists.txt                   native C++ add_subdirectory block
  make/native-cpp-apps.mk          native C++ superbuild app list
  docs/build-dependencies.md       the complete dependency matrix

Usage:
    python3 scripts/gen-release-automation.py            # write what changed
    python3 scripts/gen-release-automation.py --check    # fail if stale
"""

from __future__ import annotations

import argparse
import json
import re
import shlex
import sys
from pathlib import Path
from typing import Any


REPO_ROOT = Path(__file__).resolve().parent.parent
MANIFEST_PATH = REPO_ROOT / "release-components.json"
DEPENDENCIES_PATH = REPO_ROOT / "release-build-dependencies.json"
WORKFLOW_PATH = REPO_ROOT / ".github/workflows/release.yml"
COMMON_QT_WORKFLOW_PATH = REPO_ROOT / ".github/workflows/common-qt-ci.yml"
SAFECXX_WORKFLOW_PATH = REPO_ROOT / ".github/workflows/safecxx.yml"
CMAKE_PATH = REPO_ROOT / "CMakeLists.txt"
NATIVE_CPP_APPS_PATH = REPO_ROOT / "make/native-cpp-apps.mk"
DOCS_PATH = REPO_ROOT / "docs/build-dependencies.md"
GENERATOR_REL = "scripts/gen-release-automation.py"

# Directories use a trailing slash. Git and GitHub receive different syntax.
SDK_INPUTS = (
    "libs/common-qt/", "libs/common-qt-qml/", "libs/design-tokens/", "libs/schemas/",
    "commonui-sdk/", "style-debugger/", "style-debugger-py/", "cmake/",
    "pie_menu/src/mediahubclient.cpp", "pie_menu/src/mediahubclient.h",
    "pie_menu/src/mediamenuwindow_mpris.cpp", "pie_menu/src/mediamenuwindow_mpv.cpp",
    "include/", "Makefile",
    "scripts/gen-design-tokens.sh",
    "scripts/check_commonui_sdk.py", "tests/python/test_commonui_sdk_check.py",
    "tests/snapshots/style-debugger/",
)
EXTENDED_QT_INPUTS = (
    ".github/workflows/common-qt-ci.yml", GENERATOR_REL,
    "tests/python/test_style_debugger*.py", "tests/python/test_release_workflow.py",
)


def github_paths(paths: tuple[str, ...]) -> tuple[str, ...]:
    return tuple(path + "**" if path.endswith("/") else path for path in paths)


FIXED_RELEASE_PATHS = (
    ".github/workflows/release.yml",
    ".github/workflows/common-qt-ci.yml",
    "CMakeLists.txt",
    "Makefile",
    "docs/common-qt-qml-parity-matrix.md",
    "tests/snapshots/style-debugger/**",
    "tests/python/test_gen_repo_map.py",
    "tests/python/test_commonui_sdk_check.py",
    "tests/python/test_commonui_codegen.py",
    "scripts/app_layout.py",
    "scripts/write_build_info.py",
    "scripts/gen-design-tokens.sh",
    "release-components.json",
    "release-build-dependencies.json",
    "**/VERSION",
    "docs/build-dependencies.md",
    "make/**",
    "cmake/**",
    "LICENSES/about.toml",
    "scripts/license-notices-*.py",
    "scripts/run-isolated-cpp-test.sh",
    "scripts/app_build.py",
    "scripts/ci_release_plan.py",
    "scripts/app-update.sh",
    "scripts/ensure-eventcalendar-test-deps.sh",
    "scripts/app_release.py",
    "scripts/app_release_status.py",
    "scripts/setup_symlinks.py",
    "scripts/check_commonui_sdk.py",
    "scripts/collect_snapshot_artifacts.py",
    "scripts/contract-revision.sh",
    "scripts/gen-cmake-sources.py",
    "scripts/gen-cpp-json-fields.py",
    "scripts/gen-release-automation.py",
    "scripts/gen-repo-map.py",
    "scripts/manifest-version.py",
    "installer/**",
    "plasmoids/**",
    "tests/python/test_app_release_*.py",
    "tests/python/test_gen_cmake_sources.py",
    "tests/python/test_gen_release_automation.py",
    "tests/python/test_gen_cpp_json_fields.py",
    "tests/python/test_manifest_version.py",
    "tests/python/test_setup_symlinks.py",
    "tests/python/test_snapshot_artifacts.py",
    "tests/python/test_apps_plasma_metadata.py",
    "tests/python/test_mytoolbox_plasmoid_contract.py",
    "tests/python/test_plasmoid_theme_contract.py",
    "tests/python/test_release_workflow.py",
    "tests/python/test_update_notices.py",
    "tests/python/test_watchlist_api_contract.py",
    "tests/shell/**",
    "tests/python/**",
)

FIXED_SAFECXX_PATHS = (
    ".github/workflows/safecxx.yml",
    "CMakeLists.txt",
    "cmake/**",
    "make/native-cpp-apps.mk",
    "release-components.json",
    "scripts/gen-release-automation.py",
    "scripts/safecxx-check.py",
    "scripts/check-safecxx-unsafes.py",
    "scripts/install-safecxx.sh",
    "scripts/cxx-compile-guard.sh",
    "libs/**",
)


def component_watch_path(component_path: str) -> str:
    """Collapse a manifest component path to the GitHub path filter it owns."""
    path = Path(component_path)
    parts = path.parts
    if not parts:
        raise ValueError("empty component path")
    if parts[0] in {"libs", "userscripts"}:
        return f"{parts[0]}/**"
    if len(parts) == 1:
        return f"{parts[0]}/**"
    if path.suffix:
        return f"{parts[0]}/**"
    return f"{parts[0]}/{parts[1]}/**"


def load_inputs() -> tuple[dict[str, Any], dict[str, Any]]:
    manifest = json.loads(MANIFEST_PATH.read_text(encoding="utf-8"))
    dependencies = json.loads(DEPENDENCIES_PATH.read_text(encoding="utf-8"))
    validate(manifest, dependencies)
    return manifest, dependencies


def validate(manifest: dict[str, Any], dependencies: dict[str, Any]) -> None:
    if dependencies.get("schema_version") != 1:
        raise SystemExit("release-build-dependencies.json must use schema_version 1")

    groups = dependencies.get("package_groups")
    if not isinstance(groups, list) or not groups:
        raise SystemExit("release-build-dependencies.json needs package_groups")
    group_names: list[str] = []
    seen_packages: dict[str, str] = {}
    for group in groups:
        name = group.get("name")
        packages = group.get("packages")
        purpose = group.get("purpose")
        if not isinstance(name, str) or not name:
            raise SystemExit("every package group needs a name")
        if name in group_names:
            raise SystemExit(f"duplicate package group: {name}")
        if not isinstance(packages, list) or not packages or not all(
            isinstance(package, str) and package for package in packages
        ):
            raise SystemExit(f"package group {name} needs non-empty packages")
        if not isinstance(purpose, str) or not purpose:
            raise SystemExit(f"package group {name} needs a purpose")
        group_names.append(name)
        for package in packages:
            if package in seen_packages:
                raise SystemExit(
                    f"package {package} appears in both {seen_packages[package]} and {name}"
                )
            seen_packages[package] = name

    workflow = dependencies.get("workflow")
    if not isinstance(workflow, dict):
        raise SystemExit("release-build-dependencies.json needs a workflow object")
    for key in ("container_provided", "shared_extra", "test_extra"):
        values = workflow.get(key)
        if not isinstance(values, list) or not all(
            isinstance(value, str) and value for value in values
        ):
            raise SystemExit(f"workflow.{key} must be a list of package names")
    for key in ("shared_extra", "test_extra"):
        for package in workflow[key]:
            if package in seen_packages:
                raise SystemExit(
                    f"workflow.{key} package {package} duplicates group {seen_packages[package]}"
                )
            seen_packages[package] = f"workflow.{key}"
    for package in workflow["container_provided"]:
        if package not in {p for group in groups for p in group["packages"]}:
            raise SystemExit(
                f"workflow.container_provided package {package} is not in any package group"
            )

    sdk_smoke = workflow.get("sdk_smoke")
    if (not isinstance(sdk_smoke, list) or not sdk_smoke
            or any(not isinstance(package, str) or package not in seen_packages
                   for package in sdk_smoke)
            or len(sdk_smoke) != len(set(sdk_smoke))):
        raise SystemExit("workflow.sdk_smoke must list distinct packages from the release baseline")

    components = dependencies.get("components")
    if not isinstance(components, dict) or not components:
        raise SystemExit("release-build-dependencies.json needs component rows")
    manifest_ids = [component["id"] for component in manifest["components"]]
    configured_ids = list(components)
    missing = [identifier for identifier in manifest_ids if identifier not in components]
    extra = [identifier for identifier in configured_ids if identifier not in manifest_ids]
    if missing:
        raise SystemExit(
            "release-build-dependencies.json is missing component rows: "
            + ", ".join(missing)
        )
    if extra:
        raise SystemExit(
            "release-build-dependencies.json has stale component rows: "
            + ", ".join(extra)
        )
    for identifier, row in components.items():
        component_groups = row.get("groups") if isinstance(row, dict) else None
        runtime = row.get("runtime") if isinstance(row, dict) else None
        if not isinstance(component_groups, list) or not component_groups:
            raise SystemExit(f"component {identifier} needs package groups")
        unknown = [group for group in component_groups if group not in group_names]
        if unknown:
            raise SystemExit(
                f"component {identifier} references unknown package groups: "
                + ", ".join(unknown)
            )
        if not isinstance(runtime, str):
            raise SystemExit(f"component {identifier} needs a runtime note")


def release_paths(manifest: dict[str, Any]) -> list[str]:
    paths = list(FIXED_RELEASE_PATHS)
    for component in manifest["components"]:
        watch_path = component_watch_path(component["path"])
        if watch_path not in paths:
            paths.append(watch_path)
    return list(dict.fromkeys((*paths, *github_paths(SDK_INPUTS))))


def render_sdk_diff_paths(indent: str) -> str:
    paths = (*SDK_INPUTS, ".github/workflows/release.yml", GENERATOR_REL)
    return "\n".join([
        f"{indent}# BEGIN GENERATED: sdk-diff-paths ({GENERATOR_REL})",
        f"{indent}sdk_paths=(",
        *(f"{indent}  {shlex.quote(path)}" for path in paths),
        f"{indent})",
        f"{indent}# END GENERATED: sdk-diff-paths",
    ])


def render_extended_qt_workflow(workflow: str) -> str:
    marker = "common-qt-paths"

    def render(indent: str) -> str:
        return "\n".join([
            f"{indent}# BEGIN GENERATED: {marker} ({GENERATOR_REL})",
            f"{indent}paths:",
            *(f"{indent}  - {json.dumps(path)}"
              for path in github_paths(EXTENDED_QT_INPUTS + SDK_INPUTS)),
            f"{indent}# END GENERATED: {marker}",
        ])

    return _replace_region(workflow, marker, render, expected_count=2,
                           source=COMMON_QT_WORKFLOW_PATH)


def native_cpp_components(manifest: dict[str, Any]) -> list[dict[str, Any]]:
    """Return explicit root superbuild members in manifest order."""
    apps = []
    directories = set()
    for component in manifest["components"]:
        membership = component.get("superbuild", False)
        if not isinstance(membership, bool):
            raise SystemExit(f"{component['id']}: superbuild must be a boolean")
        if not membership:
            continue
        path = component["path"]
        if (component["language"] != "cpp"
                or not re.fullmatch(r"[a-zA-Z0-9_-]+(?:/[a-zA-Z0-9_-]+)*", path)
                or path in directories):
            raise SystemExit(f"{component['id']}: invalid superbuild member {path!r}")
        directories.add(path)
        apps.append(component)
    if not apps:
        raise SystemExit("release-components.json defines no native C++ apps")
    return apps


def native_cpp_apps(manifest: dict[str, Any]) -> list[str]:
    return [component["id"] for component in native_cpp_components(manifest)]


def render_native_cpp_apps(manifest: dict[str, Any]) -> str:
    apps = native_cpp_apps(manifest)
    lines = [
        "# Generated by scripts/gen-release-automation.py -- do not edit.",
        "# Native C++ applications in the shared CMake superbuild.",
        "NATIVE_CPP_APPS := \\",
    ]
    for index, app in enumerate(apps):
        suffix = " \\" if index < len(apps) - 1 else ""
        lines.append(f"\t{app}{suffix}")
    return "\n".join(lines) + "\n"


def render_cmake_apps(manifest: dict[str, Any], indent: str = "") -> str:
    lines = [
        f"{indent}# BEGIN GENERATED: native-cpp-apps ({GENERATOR_REL})",
    ]
    for component in native_cpp_components(manifest):
        lines.append(f"{indent}add_subdirectory({component['path']})")
    lines.append(f"{indent}# END GENERATED: native-cpp-apps")
    return "\n".join(lines)


def release_packages(dependencies: dict[str, Any], *, test: bool) -> list[str]:
    workflow = dependencies["workflow"]
    excluded = set(workflow["container_provided"])
    packages: list[str] = []
    for group in dependencies["package_groups"]:
        for package in group["packages"]:
            if package not in excluded and package not in packages:
                packages.append(package)
    for package in workflow["shared_extra"]:
        if package not in packages:
            packages.append(package)
    if test:
        for package in workflow["test_extra"]:
            if package not in packages:
                packages.append(package)
    return packages


def render_release_paths(manifest: dict[str, Any], indent: str = "    ") -> str:
    lines = [
        f"{indent}# BEGIN GENERATED: release-paths ({GENERATOR_REL})",
        f"{indent}paths:",
    ]
    for path in release_paths(manifest):
        lines.append(f"{indent}  - {json.dumps(path)}")
    lines.append(f"{indent}# END GENERATED: release-paths")
    return "\n".join(lines)


def _wrapped_package_lines(packages: list[str], width: int = 120) -> list[str]:
    lines: list[str] = []
    current = ""
    for package in packages:
        candidate = package if not current else f"{current} {package}"
        if current and len(candidate) + 14 > width:
            lines.append(current)
            current = package
        else:
            current = candidate
    if current:
        lines.append(current)
    return lines


def render_safecxx_paths(manifest: dict[str, Any], indent: str = "    ") -> str:
    paths = list(FIXED_SAFECXX_PATHS)
    for component in native_cpp_components(manifest):
        watch_path = f"{component['path']}/**"
        if watch_path not in paths:
            paths.append(watch_path)
    lines = [
        f"{indent}# BEGIN GENERATED: safecxx-paths ({GENERATOR_REL})",
        f"{indent}paths:",
    ]
    for path in paths:
        lines.append(f"{indent}  - {json.dumps(path)}")
    lines.append(f"{indent}# END GENERATED: safecxx-paths")
    return "\n".join(lines)


def render_package_block(
    marker: str, packages: list[str], indent: str = "          "
) -> str:
    lines = [
        f"{indent}# BEGIN GENERATED: {marker} ({GENERATOR_REL})",
        f"{indent}pacman -Syu --noconfirm --needed \\",
    ]
    wrapped = _wrapped_package_lines(packages)
    for index, line in enumerate(wrapped):
        suffix = " \\" if index < len(wrapped) - 1 else ""
        lines.append(f"{indent}  {line}{suffix}")
    lines.append(f"{indent}# END GENERATED: {marker}")
    return "\n".join(lines)


def _replace_region(
    text: str,
    marker: str,
    renderer: Any,
    *,
    expected_count: int,
    source: Path | None = None,
) -> str:
    pattern = re.compile(
        rf"(?m)^(?P<indent>[ \t]*)# BEGIN GENERATED: {re.escape(marker)}[^\n]*\n"
        rf".*?^(?P=indent)# END GENERATED: {re.escape(marker)}[^\n]*$",
        re.DOTALL,
    )
    matches = list(pattern.finditer(text))
    if len(matches) != expected_count:
        location = source.relative_to(REPO_ROOT) if source else "workflow"
        raise SystemExit(
            f"expected {expected_count} generated region(s) for {marker}, "
            f"found {len(matches)} in {location}"
        )
    return pattern.sub(
        lambda match: renderer(indent=match.group("indent")), text
    )


def render_workflow(
    workflow: str, manifest: dict[str, Any], dependencies: dict[str, Any]
) -> str:
    updated = _replace_region(
        workflow,
        "release-paths",
        lambda *, indent: render_release_paths(manifest, indent),
        expected_count=2,
        source=WORKFLOW_PATH,
    )
    updated = _replace_region(
        updated,
        "build-packages",
        lambda *, indent: render_package_block(
            "build-packages", release_packages(dependencies, test=False), indent
        ),
        expected_count=1,
        source=WORKFLOW_PATH,
    )
    updated = _replace_region(
        updated,
        "test-packages",
        lambda *, indent: render_package_block(
            "test-packages", release_packages(dependencies, test=True), indent
        ),
        expected_count=1,
        source=WORKFLOW_PATH,
    )
    updated = _replace_region(
        updated,
        "sdk-smoke-packages",
        lambda *, indent: render_package_block(
            "sdk-smoke-packages", dependencies["workflow"]["sdk_smoke"], indent
        ),
        expected_count=1,
        source=WORKFLOW_PATH,
    )
    return _replace_region(updated, "sdk-diff-paths", render_sdk_diff_paths,
                           expected_count=1, source=WORKFLOW_PATH)


def render_safecxx_workflow(workflow: str, manifest: dict[str, Any]) -> str:
    return _replace_region(
        workflow,
        "safecxx-paths",
        lambda *, indent: render_safecxx_paths(manifest, indent),
        expected_count=2,
        source=SAFECXX_WORKFLOW_PATH,
    )


def render_cmake(manifest: dict[str, Any], cmake: str) -> str:
    return _replace_region(
        cmake,
        "native-cpp-apps",
        lambda *, indent: render_cmake_apps(manifest, indent),
        expected_count=1,
        source=CMAKE_PATH,
    )


def _cell(text: str) -> str:
    return text.replace("|", "\\|")


def render_docs(
    manifest: dict[str, Any], dependencies: dict[str, Any]
) -> str:
    workflow = dependencies["workflow"]
    shared_extra = ", ".join(f"`{package}`" for package in workflow["shared_extra"])
    test_extra = ", ".join(f"`{package}`" for package in workflow["test_extra"])
    lines = [
        "<!-- Generated by scripts/gen-release-automation.py from release-build-dependencies.json. Do not edit. -->",
        "",
        "# Build and runtime dependencies",
        "",
        "This matrix describes the Arch Linux package names used by the release build",
        "and the extra packages needed by each component. CachyOS uses the same package",
        "names. Other distributions need equivalent compiler, Qt/KDE, and system-library",
        "development packages; use the component README for additional configuration.",
        "",
        "The release workflow installs a shared package baseline for build and test",
        "jobs; the test job adds additional runtime and test packages. It does not build",
        "every component: `release-components.json` selects the changed component and",
        "its reverse dependents. Packages marked **runtime** are also needed to launch",
        "the corresponding app or load its plugin. Shared-library requirements should be",
        "checked on the actual release artifacts before a public release. Both this",
        "document and the workflow package lists are generated from",
        "`release-build-dependencies.json`; package recipes remain authoritative for",
        "their exact build dependencies.",
        "",
        "## Package groups",
        "",
        "| Group | Arch/CachyOS packages | Used for |",
        "|---|---|---|",
    ]
    for group in dependencies["package_groups"]:
        packages = " ".join(group["packages"])
        lines.append(
            f"| `{group['name']}` | `{_cell(packages)}` | {_cell(group['purpose'])} |"
        )
    lines.extend(
        [
            "",
            "The release build and test workflow installs the groups above plus",
            f"{shared_extra}. Its test job adds {test_extra}.",
            "The SDK package recipe",
            "declares its additional packages in `commonui-sdk/PKGBUILD`; every one of",
            "them is included in the release workflow package baseline as well, and",
            "package builds still resolve any missing prerequisites with",
            "`makepkg --syncdeps`. The installer package itself declares its runtime",
            "and build dependencies in `installer/PKGBUILD`.",
            "",
            "`base-devel` is supplied by the workflow's `archlinux:base-devel` container.",
            "For selected Rust releases the workflow installs cargo-about 0.9.3. Release",
            "staging generates complete third-party notices from the selected Rust, Go,",
            "and Node production dependency graphs and places them beside the binary",
            "assets. The `kde` and `media` groups contain build packages; apps that link",
            "the corresponding shared libraries need those packages at runtime too.",
            "",
            "## Component matrix",
            "",
            "Rows include transitive build requirements from the release manifest. “README”",
            "means the component's own README documents optional features, configuration,",
            "and installation details beyond this package matrix.",
            "",
            "| Component | Groups | Runtime notes |",
            "|---|---|---|",
        ]
    )
    for component in manifest["components"]:
        identifier = component["id"]
        row = dependencies["components"][identifier]
        groups = ", ".join(f"`{group}`" for group in row["groups"])
        lines.append(
            f"| `{identifier}` | {groups} | {_cell(row['runtime'])} |"
        )
    lines.extend(
        [
            "",
            "For supported CPU variants and the `v0.0.N` release contract, see the",
            "[app build API](../README.md). C++ and Rust release binaries target exactly the",
            "CPU named by the asset. Go release binaries use the compatibility levels below.",
            "",
            "| Release CPU | C++ architecture | Rust architecture | Go compatibility |",
            "|---|---|---|---|",
            *(
                f"| `{cpu}` | `{target['cxx']}` | `{target['rust']}` | `GOAMD64={target['goamd64']}` |"
                for cpu, target in manifest["cpu_targets"].items()
            ),
            "",
        ]
    )
    return "\n".join(lines)


def write_if_changed(path: Path, content: str, check: bool) -> bool:
    current = path.read_text(encoding="utf-8") if path.exists() else None
    if current == content:
        return False
    if check:
        print(f"stale: {path.relative_to(REPO_ROOT)}", file=sys.stderr)
        return True
    path.write_text(content, encoding="utf-8")
    print(f"wrote {path.relative_to(REPO_ROOT)}")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument(
        "--check", action="store_true", help="fail when generated files are stale"
    )
    args = parser.parse_args()

    manifest, dependencies = load_inputs()
    workflow = WORKFLOW_PATH.read_text(encoding="utf-8")
    generated_workflow = render_workflow(workflow, manifest, dependencies)
    safecxx_workflow = SAFECXX_WORKFLOW_PATH.read_text(encoding="utf-8")
    generated_safecxx = render_safecxx_workflow(safecxx_workflow, manifest)
    common_qt_workflow = render_extended_qt_workflow(
        COMMON_QT_WORKFLOW_PATH.read_text(encoding="utf-8")
    )
    cmake = CMAKE_PATH.read_text(encoding="utf-8")
    generated_cmake = render_cmake(manifest, cmake)
    generated_apps = render_native_cpp_apps(manifest)
    generated_docs = render_docs(manifest, dependencies)

    changed = write_if_changed(WORKFLOW_PATH, generated_workflow, args.check)
    changed |= write_if_changed(COMMON_QT_WORKFLOW_PATH, common_qt_workflow, args.check)
    changed |= write_if_changed(SAFECXX_WORKFLOW_PATH, generated_safecxx, args.check)
    changed |= write_if_changed(CMAKE_PATH, generated_cmake, args.check)
    changed |= write_if_changed(NATIVE_CPP_APPS_PATH, generated_apps, args.check)
    changed |= write_if_changed(DOCS_PATH, generated_docs, args.check)
    if args.check and changed:
        print("Run: make generate-release-automation", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
