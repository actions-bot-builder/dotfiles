#!/usr/bin/env python3
"""Generate third-party license notices from a pnpm production dependency graph."""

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
from urllib.parse import urlparse


Component = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]*\Z")
LEGAL_FILE = re.compile(r"^(?:license|licence|copying|notice|copyright)(?:[._-].*)?$", re.IGNORECASE)

MIT_LICENSE_TEMPLATE = """MIT License

Copyright (c) {copyright}

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the \"Software\"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
"""

# These exact production packages are missing license files from their npm
# package contents. Their package metadata declares MIT; keeping complete MIT
# notices here avoids build-time network access. A new version must be reviewed
# before inheriting one of these mappings.
MISSING_LICENSES: dict[tuple[str, str], tuple[str, str]] = {
    ("@wailsio/runtime", "3.1.0"): (
        "2018-Present Lea Anthony",
        "https://github.com/wailsapp/wails/blob/v3.1.0/LICENSE",
    ),
    ("is-reference", "3.0.3"): (
        "Rich Harris",
        "https://github.com/Rich-Harris/is-reference",
    ),
    ("locate-character", "3.0.0"): (
        "Rich Harris",
        "https://gitlab.com/Rich-Harris/locate-character",
    ),
}


@dataclass
class LicenseEntry:
    title: str
    text: str
    used_by: set[str] = field(default_factory=set)
    sources: set[str] = field(default_factory=set)


def generation_command(executable: str) -> list[str]:
    """Return pnpm's local-only production license inventory command."""
    return [executable, "licenses", "list", "--json", "--prod"]


def _legal_files(root: Path) -> list[Path]:
    if not root.is_dir():
        raise ValueError(f"npm package directory does not exist: {root}")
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
        entry = LicenseEntry(title=title, text=normalized)
        entries[key] = entry
    entry.used_by.add(used_by)
    if source:
        entry.sources.add(source)


def _license_report(data: Any) -> list[tuple[str, str, str, Path]]:
    """Validate pnpm's grouped report and return (name, version, license, path)."""
    if not isinstance(data, dict) or not data:
        raise ValueError("pnpm returned an empty or non-object license report")
    packages: list[tuple[str, str, str, Path]] = []
    for group_license, records in data.items():
        if not isinstance(group_license, str) or not group_license.strip():
            raise ValueError("pnpm license report has an unnamed license group")
        if not isinstance(records, list):
            raise ValueError(f"pnpm license group {group_license!r} is not a list")
        for index, record in enumerate(records, start=1):
            if not isinstance(record, dict):
                raise ValueError(f"pnpm license group {group_license!r} entry {index} is not an object")
            name = record.get("name")
            license_value = record.get("license")
            versions = record.get("versions")
            paths = record.get("paths")
            if not isinstance(name, str) or not name.strip():
                raise ValueError(f"pnpm license group {group_license!r} has an unnamed package")
            if not isinstance(license_value, str) or not license_value.strip():
                raise ValueError(f"pnpm package {name} has no declared license")
            if license_value != group_license:
                raise ValueError(f"pnpm package {name} license disagrees with group {group_license!r}")
            if not isinstance(versions, list) or not versions or any(not isinstance(item, str) or not item for item in versions):
                raise ValueError(f"pnpm package {name} has no complete version list")
            if not isinstance(paths, list) or not paths or any(not isinstance(item, str) or not item for item in paths):
                raise ValueError(f"pnpm package {name} has no installed package paths")
            if len(versions) != len(paths):
                raise ValueError(f"pnpm package {name} versions and package paths do not match")
            for version, path in zip(versions, paths, strict=True):
                packages.append((name, version, license_value, Path(path).resolve()))
    if not packages:
        raise ValueError("pnpm returned no production dependencies")
    return packages


def _package_metadata(root: Path, expected_name: str, expected_version: str, expected_license: str) -> None:
    manifest_path = root / "package.json"
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError(f"could not read npm package metadata {manifest_path}: {error}") from error
    if not isinstance(manifest, dict):
        raise ValueError(f"npm package metadata is not an object: {manifest_path}")
    if manifest.get("name") != expected_name or manifest.get("version") != expected_version:
        raise ValueError(
            f"pnpm inventory does not match package metadata at {root}: "
            f"expected {expected_name}@{expected_version}"
        )
    license_value = manifest.get("license")
    if isinstance(license_value, dict):
        license_value = license_value.get("type")
    if isinstance(license_value, str) and license_value.strip() != expected_license:
        raise ValueError(
            f"package metadata for {expected_name}@{expected_version} declares "
            f"{license_value!r}, but pnpm reported {expected_license!r}"
        )


def collect_licenses(report: Any, *, workspace_root: Path) -> list[LicenseEntry]:
    """Read notices for only the production package paths reported by pnpm."""
    workspace_root = workspace_root.resolve()
    packages = _license_report(report)
    entries: dict[str, LicenseEntry] = {}
    seen: set[tuple[str, str, Path]] = set()

    for name, version, license_value, root in sorted(
        packages, key=lambda item: (item[0].casefold(), item[1], str(item[3]))
    ):
        key = (name, version, root)
        if key in seen:
            continue
        seen.add(key)
        if not _is_relative_to(root, workspace_root):
            raise ValueError(f"pnpm package path escapes its workspace: {root}")
        _package_metadata(root, name, version, license_value)
        attribution = f"{name} {version} ({license_value})"
        files = _legal_files(root)
        if files:
            for path in files:
                _merge_entry(
                    entries,
                    title=path.name,
                    text=_read_license(path),
                    used_by=attribution,
                    source=_package_source(root / "package.json"),
                )
            continue

        fallback = MISSING_LICENSES.get((name, version))
        if fallback is None or license_value != "MIT":
            raise ValueError(
                f"npm dependency {name}@{version} declares {license_value} but ships no root license text; "
                "add a reviewed offline mapping or restore its license file"
            )
        copyright, source = fallback
        _merge_entry(
            entries,
            title="MIT License (vendored package notice)",
            text=MIT_LICENSE_TEMPLATE.format(copyright=copyright),
            used_by=attribution,
            source=source,
        )

    return sorted(entries.values(), key=lambda entry: (entry.title.casefold(), entry.text))


def _is_relative_to(path: Path, parent: Path) -> bool:
    try:
        path.relative_to(parent)
        return True
    except ValueError:
        return False


def _package_source(manifest_path: Path) -> str | None:
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError):
        return None
    repository = manifest.get("repository") if isinstance(manifest, dict) else None
    if isinstance(repository, dict):
        repository = repository.get("url")
    if not isinstance(repository, str):
        homepage = manifest.get("homepage") if isinstance(manifest, dict) else None
        repository = homepage if isinstance(homepage, str) else None
    if not repository:
        return None
    if repository.startswith("git+"):
        repository = repository[4:]
    parsed = urlparse(repository)
    if parsed.scheme not in {"http", "https"} or not parsed.netloc:
        return None
    return repository.removesuffix(".git")


def _workspace_root(package_dir: Path) -> Path:
    for parent in (package_dir, *package_dir.parents):
        if (parent / "pnpm-workspace.yaml").is_file():
            return parent.resolve()
    raise ValueError(f"no pnpm-workspace.yaml found above {package_dir}")


def render_notice(component: str, licenses: list[LicenseEntry]) -> str:
    """Render complete license texts with npm package/version attribution."""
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
        "  <p>Generated from pnpm's production dependency graph.</p>",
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
            parts.append(f"        <li>{html.escape(used_by)}</li>")
        parts.extend(["      </ul>", "      <h3>License text</h3>", f"      <pre>{html.escape(entry.text)}</pre>"])
        for source in sorted(entry.sources):
            parts.append(f"      <p>License source: <a href=\"{html.escape(source, quote=True)}\">{html.escape(source)}</a></p>")
        parts.append("    </section>")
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
    package_dir: Path,
    output_path: Path,
    *,
    pnpm: str = "pnpm",
    runner: Callable[..., subprocess.CompletedProcess[str]] = subprocess.run,
) -> Path:
    """Generate and atomically write production dependency license notices."""
    if not Component.fullmatch(component):
        raise ValueError(f"invalid component id: {component!r}")
    package_dir = package_dir.expanduser().resolve()
    output_path = output_path.expanduser().resolve()
    if not (package_dir / "package.json").is_file():
        raise ValueError(f"npm package manifest is missing: {package_dir / 'package.json'}")
    workspace_root = _workspace_root(package_dir)
    if not _is_relative_to(package_dir, workspace_root):
        raise ValueError(f"npm package directory is outside its pnpm workspace: {package_dir}")

    environment = os.environ.copy()
    environment.update({"npm_config_offline": "true", "npm_config_update_notifier": "false"})
    result = runner(
        generation_command(pnpm),
        cwd=package_dir,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        detail = (result.stderr or result.stdout).strip()
        raise RuntimeError(f"pnpm license inventory failed for {component}: {detail or result.returncode}")
    try:
        report = json.loads(result.stdout)
    except json.JSONDecodeError as error:
        raise ValueError(f"pnpm returned invalid license JSON for {component}: {error}") from error

    licenses = collect_licenses(report, workspace_root=workspace_root)
    _atomic_write(output_path, render_notice(component, licenses))
    return output_path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--component", required=True)
    parser.add_argument("--package-dir", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--pnpm", default="pnpm")
    args = parser.parse_args(argv)

    try:
        generate_notice_file(args.component, args.package_dir, args.output, pnpm=args.pnpm)
    except (OSError, RuntimeError, ValueError) as error:
        print(f"license-notices-node: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
