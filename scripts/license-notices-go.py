#!/usr/bin/env python3
"""Generate third-party license notices from the Go package build graph."""

from __future__ import annotations

import argparse
import html
import json
import os
import re
import subprocess
import sys
import tempfile
from dataclasses import dataclass, field
from hashlib import sha256
from pathlib import Path
from typing import Any, Callable


Component = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]*\Z")
LEGAL_FILE = re.compile(r"^(?:license|licence|copying|notice|copyright)(?:[._-].*)?$", re.IGNORECASE)
FIRST_PARTY_PREFIX = "github.com/actions-bot-builder/dotfiles/"
_GO_LICENSE_FALLBACKS = (Path("/usr/share/licenses/go/LICENSE"),)


@dataclass
class LicenseEntry:
    title: str
    text: str
    source: str | None = None
    used_by: set[str] = field(default_factory=set)


def generation_command(
    executable: str,
    packages: list[str],
    tags: list[str],
) -> list[str]:
    """Build the read-only Go dependency query for the requested build target."""
    command = [executable, "list", "-mod=readonly", "-deps", "-json"]
    if tags:
        command.extend(["-tags", ",".join(sorted(set(tags)))])
    command.extend(packages)
    return command


def _decode_package_stream(output: str) -> list[dict[str, Any]]:
    """Decode the concatenated JSON objects emitted by `go list -json`."""
    decoder = json.JSONDecoder()
    packages: list[dict[str, Any]] = []
    offset = 0
    while offset < len(output):
        while offset < len(output) and output[offset].isspace():
            offset += 1
        if offset == len(output):
            break
        try:
            package, offset = decoder.raw_decode(output, offset)
        except json.JSONDecodeError as error:
            raise ValueError(f"go list returned invalid package JSON at character {offset}: {error}") from error
        if not isinstance(package, dict):
            raise ValueError("go list returned a non-object package record")
        if package.get("Error"):
            error = package["Error"]
            detail = error.get("Err") if isinstance(error, dict) else error
            raise ValueError(f"go list reported a package error: {detail}")
        packages.append(package)
    if not packages:
        raise ValueError("go list returned no packages")
    return packages


def _is_relative_to(path: Path, parent: Path) -> bool:
    try:
        path.relative_to(parent)
        return True
    except ValueError:
        return False


def _legal_files(root: Path) -> list[Path]:
    if not root.is_dir():
        raise ValueError(f"dependency source directory does not exist: {root}")
    return sorted(
        (path for path in root.iterdir() if path.is_file() and LEGAL_FILE.fullmatch(path.name)),
        key=lambda path: path.name.casefold(),
    )


def _read_license(path: Path) -> str:
    try:
        text = path.read_text(encoding="utf-8").strip()
    except (OSError, UnicodeError) as error:
        raise ValueError(f"could not read license text {path}: {error}") from error
    if not text:
        raise ValueError(f"license text is empty: {path}")
    return text


def _standard_library_license_path(goroot: Path) -> Path:
    candidates = (goroot / "LICENSE", *_GO_LICENSE_FALLBACKS)
    for candidate in candidates:
        if candidate.is_file():
            return candidate
    checked = ", ".join(str(path) for path in candidates)
    raise ValueError(f"Go standard library license is missing; checked: {checked}")


def _merge_entry(
    entries: dict[str, LicenseEntry],
    *,
    title: str,
    text: str,
    used_by: str,
    source: str | None = None,
) -> None:
    normalized = text.replace("\r\n", "\n").replace("\r", "\n").strip()
    key = sha256(normalized.encode("utf-8")).hexdigest()
    entry = entries.get(key)
    if entry is None:
        entry = LicenseEntry(title=title, text=normalized, source=source)
        entries[key] = entry
    elif source and not entry.source:
        entry.source = source
    entry.used_by.add(used_by)


def _module_identity(module: dict[str, Any]) -> tuple[str, str, Path, bool, bool]:
    path = module.get("Path")
    if not isinstance(path, str) or not path.strip():
        raise ValueError("go list reported a non-standard package without a module path")

    replacement = module.get("Replace")
    selected = replacement if isinstance(replacement, dict) else module
    root = selected.get("Dir")
    if not isinstance(root, str) or not root.strip():
        raise ValueError(f"Go module {path} has no local source directory")
    version = module.get("Version")
    if not isinstance(version, str) or not version.strip():
        version = "local replacement" if isinstance(replacement, dict) else "local module"
    return path, version, Path(root).resolve(), bool(module.get("Main")), isinstance(replacement, dict)


def _add_directory_documents(
    entries: dict[str, LicenseEntry],
    *,
    root: Path,
    attribution: str,
    missing_message: str,
    source: str | None = None,
) -> bool:
    files = _legal_files(root)
    for path in files:
        _merge_entry(
            entries,
            title=path.name,
            text=_read_license(path),
            used_by=attribution,
            source=source,
        )
    if not files:
        if missing_message:
            raise ValueError(missing_message)
        return False
    return True


def _vendor_license_root(package_dir: Path, vendor_root: Path) -> Path | None:
    current = package_dir.resolve()
    vendor_root = vendor_root.resolve()
    while _is_relative_to(current, vendor_root) and current != vendor_root:
        if _legal_files(current):
            return current
        current = current.parent
    return None


def collect_licenses(
    package_records: list[dict[str, Any]],
    *,
    goroot: Path,
    go_version: str,
    first_party_license: Path | None = None,
    first_party_prefix: str = FIRST_PARTY_PREFIX,
) -> list[LicenseEntry]:
    """Collect notices for packages actually selected by `go list -deps`."""
    entries: dict[str, LicenseEntry] = {}
    modules: dict[tuple[str, str, Path], dict[str, Any]] = {}
    standard_packages: set[str] = set()
    vendored_packages: dict[Path, set[str]] = {}
    goroot = goroot.resolve()
    vendor_root = goroot / "src" / "vendor"

    for package in package_records:
        import_path = package.get("ImportPath")
        if not isinstance(import_path, str) or not import_path.strip():
            raise ValueError("go list returned a package without ImportPath")
        directory_value = package.get("Dir")
        directory = Path(directory_value).resolve() if isinstance(directory_value, str) and directory_value else None

        if package.get("Standard") is True:
            if directory is None:
                raise ValueError(f"Go standard package {import_path} has no source directory")
            standard_packages.add(import_path)
            if _is_relative_to(directory, vendor_root):
                license_root = _vendor_license_root(directory, vendor_root)
                if license_root is None:
                    raise ValueError(f"Go's vendored package {import_path} has no license text")
                vendored_packages.setdefault(license_root, set()).add(import_path)
            continue

        module = package.get("Module")
        if not isinstance(module, dict):
            raise ValueError(f"non-standard Go package {import_path} has no module metadata")
        module_path, version, root, is_main, is_replacement = _module_identity(module)
        key = (module_path, version, root)
        selected = modules.setdefault(
            key,
            {
                "path": module_path,
                "version": version,
                "root": root,
                "main": is_main,
                "replacement": is_replacement,
                "packages": set(),
            },
        )
        selected["packages"].add(import_path)

    for module in sorted(modules.values(), key=lambda item: (item["path"], item["version"], str(item["root"]))):
        label = f"{module['path']} {module['version']}"
        if module["replacement"]:
            label += " (local replacement)"
        if _legal_files(module["root"]):
            _add_directory_documents(
                entries,
                root=module["root"],
                attribution=label,
                missing_message="",
            )
            continue

        first_party = module["main"] or module["path"].startswith(first_party_prefix)
        if first_party and first_party_license is not None:
            _merge_entry(
                entries,
                title=first_party_license.name,
                text=_read_license(first_party_license),
                used_by=label,
            )
            continue

        raise ValueError(
            f"Go dependency {label} has no root license or notice text; "
            "add a reviewed offline mapping or restore its license file"
        )

    if standard_packages:
        stdlib_license = _standard_library_license_path(goroot)
        _merge_entry(
            entries,
            title="Go standard library LICENSE",
            text=_read_license(stdlib_license),
            used_by=f"Go {go_version.removeprefix('go')} standard library ({len(standard_packages)} linked packages)",
        )

    for root, packages in sorted(vendored_packages.items(), key=lambda item: str(item[0])):
        attribution = f"Go toolchain vendor package(s): {', '.join(sorted(packages))}"
        _add_directory_documents(
            entries,
            root=root,
            attribution=attribution,
            missing_message=f"Go vendored dependency at {root} has no license text",
        )

    return sorted(entries.values(), key=lambda entry: (entry.title.casefold(), entry.text))


def render_notice(component: str, go_version: str, licenses: list[LicenseEntry]) -> str:
    """Render complete license texts with module attribution as deterministic HTML."""
    title = html.escape(component)
    parts = [
        "<!doctype html>",
        '<html lang="en">',
        "<head>",
        '  <meta charset="utf-8">',
        '  <meta name="viewport" content="width=device-width, initial-scale=1">',
        f"  <title>Third-party licenses for {title}</title>",
        "  <style>",
        "    body { font-family: sans-serif; line-height: 1.5; margin: 2rem auto; max-width: 70rem; padding: 0 1rem; }",
        "    pre { overflow-wrap: anywhere; white-space: pre-wrap; }",
        "    section { border-top: 1px solid #888; margin-top: 2rem; padding-top: 1rem; }",
        "  </style>",
        "</head>",
        "<body>",
        f"  <h1>Third-party licenses for {title}</h1>",
        f"  <p>Generated from the Go {html.escape(go_version.removeprefix('go'))} package graph.</p>",
        "  <nav aria-label=\"License index\">",
        "    <h2>License index</h2>",
        "    <ul>",
    ]
    section_ids: list[str] = []
    for index, entry in enumerate(licenses, start=1):
        suffix = re.sub(r"[^a-z0-9-]+", "-", entry.title.lower()).strip("-")
        section_id = f"license-{index}-{suffix or 'terms'}"
        section_ids.append(section_id)
        parts.append(f"      <li><a href=\"#{section_id}\">{html.escape(entry.title)}</a></li>")

    parts.extend(["    </ul>", "  </nav>", "  <main>"])
    for section_id, entry in zip(section_ids, licenses, strict=True):
        parts.extend(
            [
                f"    <section id=\"{section_id}\">",
                f"      <h2>{html.escape(entry.title)}</h2>",
                "      <h3>Used by</h3>",
                "      <ul>",
            ]
        )
        for used_by in sorted(entry.used_by, key=str.casefold):
            if entry.source:
                link = html.escape(entry.source, quote=True)
                parts.append(
                    f"        <li><a href=\"{link}\">{html.escape(used_by)}</a></li>"
                )
            else:
                parts.append(f"        <li>{html.escape(used_by)}</li>")
        parts.extend(["      </ul>", "      <h3>License text</h3>", f"      <pre>{html.escape(entry.text)}</pre>", "    </section>"])
    parts.extend(["  </main>", "</body>", "</html>", ""])
    return "\n".join(parts)


def _atomic_write(path: Path, contents: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    descriptor, temporary_name = tempfile.mkstemp(
        prefix=f".{path.name}.", suffix=".tmp", dir=path.parent
    )
    temporary = Path(temporary_name)
    try:
        with os.fdopen(descriptor, "w", encoding="utf-8", newline="\n") as stream:
            stream.write(contents)
        temporary.chmod(0o644)
        os.replace(temporary, path)
    except BaseException:
        temporary.unlink(missing_ok=True)
        raise


def generate_notice_file(
    component: str,
    module_dir: Path,
    packages: list[str],
    output_path: Path,
    *,
    go: str = "go",
    tags: list[str] | None = None,
    goos: str | None = None,
    goarch: str | None = None,
    cgo_enabled: bool | None = None,
    first_party_license: Path | None = None,
    first_party_prefix: str = FIRST_PARTY_PREFIX,
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> Path:
    """Generate and atomically write notices for the selected Go binary graph."""
    if not Component.fullmatch(component):
        raise ValueError(f"invalid component id: {component!r}")
    module_dir = module_dir.expanduser().resolve()
    output_path = output_path.expanduser().resolve()
    if not (module_dir / "go.mod").is_file():
        raise ValueError(f"Go module is missing go.mod: {module_dir}")
    if not packages or any(not item.strip() for item in packages):
        raise ValueError("at least one non-empty Go package pattern is required")
    if first_party_license is not None:
        first_party_license = first_party_license.expanduser().resolve()
        if not first_party_license.is_file():
            raise ValueError(f"first-party license is missing: {first_party_license}")

    environment = os.environ.copy()
    environment.update({"GOPROXY": "off", "GOFLAGS": ""})
    if goos:
        environment["GOOS"] = goos
    if goarch:
        environment["GOARCH"] = goarch
    if cgo_enabled is not None:
        environment["CGO_ENABLED"] = "1" if cgo_enabled else "0"

    command = generation_command(go, packages, tags or [])
    result = runner(command, cwd=module_dir, env=environment, capture_output=True, text=True, check=False)
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip()
        raise RuntimeError(f"go list failed for {component}: {detail or result.returncode}")
    package_records = _decode_package_stream(result.stdout)

    goroot_result = runner(
        [go, "env", "GOROOT"], cwd=module_dir, env=environment, capture_output=True, text=True, check=False
    )
    if goroot_result.returncode != 0 or not goroot_result.stdout.strip():
        detail = (goroot_result.stderr or goroot_result.stdout).strip()
        raise RuntimeError(f"could not locate Go toolchain root: {detail or goroot_result.returncode}")
    version_result = runner(
        [go, "version"], cwd=module_dir, env=environment, capture_output=True, text=True, check=False
    )
    if version_result.returncode != 0:
        detail = (version_result.stderr or version_result.stdout).strip()
        raise RuntimeError(f"could not identify Go toolchain version: {detail or version_result.returncode}")
    version_match = re.search(r"\bgo version (\S+)", version_result.stdout)
    if version_match is None:
        raise RuntimeError(f"unrecognized Go version output: {version_result.stdout.strip()!r}")

    licenses = collect_licenses(
        package_records,
        goroot=Path(goroot_result.stdout.strip()),
        go_version=version_match.group(1),
        first_party_license=first_party_license,
        first_party_prefix=first_party_prefix,
    )
    _atomic_write(output_path, render_notice(component, version_match.group(1), licenses))
    return output_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--component", required=True)
    parser.add_argument("--module-dir", type=Path, required=True)
    parser.add_argument("--package", action="append", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--go", default="go")
    parser.add_argument("--tag", action="append", default=[])
    parser.add_argument("--goos")
    parser.add_argument("--goarch")
    parser.add_argument("--cgo", choices=("enabled", "disabled"))
    parser.add_argument("--first-party-license", type=Path)
    parser.add_argument("--first-party-prefix", default=FIRST_PARTY_PREFIX)
    args = parser.parse_args(argv)

    try:
        generate_notice_file(
            args.component,
            args.module_dir,
            args.package,
            args.output,
            go=args.go,
            tags=args.tag,
            goos=args.goos,
            goarch=args.goarch,
            cgo_enabled=None if args.cgo is None else args.cgo == "enabled",
            first_party_license=args.first_party_license,
            first_party_prefix=args.first_party_prefix,
        )
    except (OSError, RuntimeError, ValueError) as error:
        print(f"license-notices-go: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
