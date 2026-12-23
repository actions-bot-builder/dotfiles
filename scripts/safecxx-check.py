#!/usr/bin/env python3
"""Run Safe C++ syntax checks for the translation units in a manifest."""

from __future__ import annotations

import argparse
import json
import os
import shlex
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any


REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_MANIFEST = REPO_ROOT / "cmake/safecxx-checked-files.txt"
CPP_COMPILE_GUARD = REPO_ROOT / "scripts/cxx-compile-guard.sh"

LAUNCHERS = {
    "ccache",
    "sccache",
    "distcc",
    "icecc",
    "cxx-compile-guard.sh",
}
OUTPUT_FLAGS_WITH_ARGUMENT = {"-o", "-MF", "-MT", "-MQ", "-MJ", "-serialize-diagnostics"}
OUTPUT_FLAGS_WITHOUT_ARGUMENT = {"-c", "-S", "-MD", "-MMD", "-MP"}
GCC_ONLY_FLAGS = {"-mno-direct-extern-access", "-Wno-sfinae-incomplete"}
CLANG_ANALYSIS_FLAGS = {
    "-Wlifetime-safety-permissive",
    "-Wlifetime-safety-validations",
}
SYSTEM_INCLUDE_OPTIONS = ("-isystem-after", "-cxx-isystem", "-idirafter", "-isystem")
APINOTES_BY_INCLUDE_DIRECTORY = {
    "QtCore": "Qt6Core.apinotes",
    "QtGui": "Qt6Gui.apinotes",
    "QtWidgets": "Qt6Widgets.apinotes",
    "KSyntaxHighlighting": "KF6SyntaxHighlighting.apinotes",
}
APINOTES_DIRECTORY = REPO_ROOT / "cmake/apinotes"


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--build-dir",
        required=True,
        help="CMake build directory containing compile_commands.json",
    )
    parser.add_argument(
        "--manifest",
        default=str(DEFAULT_MANIFEST),
        help="newline-delimited, repository-relative C++ source paths",
    )
    parser.add_argument(
        "--compiler",
        default=os.environ.get("SAFECXX", "safec++"),
        help="Safe C++ compiler command (default: SAFECXX or safec++)",
    )
    return parser.parse_args()


def rooted_path(value: str) -> Path:
    path = Path(value)
    if not path.is_absolute():
        path = REPO_ROOT / path
    return path.resolve()


def read_manifest(path: Path) -> list[Path]:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise ValueError(f"cannot read manifest {path}: {error}") from error

    sources: list[Path] = []
    seen: set[Path] = set()
    for line_number, raw_line in enumerate(lines, start=1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue

        listed_path = Path(line)
        if listed_path.is_absolute():
            raise ValueError(
                f"{path}:{line_number}: manifest entries must be repository-relative"
            )

        source = (REPO_ROOT / listed_path).resolve()
        try:
            source.relative_to(REPO_ROOT)
        except ValueError as error:
            raise ValueError(
                f"{path}:{line_number}: source path escapes the repository: {line}"
            ) from error

        if source.suffix not in {".cc", ".cpp", ".cxx"}:
            raise ValueError(
                f"{path}:{line_number}: expected a C++ translation unit, got {line}"
            )
        if not source.is_file():
            raise ValueError(f"{path}:{line_number}: source file does not exist: {line}")
        if source in seen:
            raise ValueError(f"{path}:{line_number}: duplicate source path: {line}")

        sources.append(source)
        seen.add(source)

    if not sources:
        raise ValueError(
            f"{path} has no checked translation units; add a source after its initial "
            "Safe C++ check"
        )
    return sources


def compile_source(entry: dict[str, Any], database_path: Path) -> Path:
    source = Path(entry["file"])
    if not source.is_absolute():
        directory = Path(entry["directory"])
        if not directory.is_absolute():
            directory = database_path.parent / directory
        source = directory / source
    return source.resolve()


def entry_arguments(entry: dict[str, Any]) -> list[str]:
    if isinstance(entry.get("arguments"), list):
        arguments = entry["arguments"]
        if all(isinstance(argument, str) for argument in arguments):
            return list(arguments)
        raise ValueError("compile database entry has non-string arguments")

    command = entry.get("command")
    if isinstance(command, str):
        return shlex.split(command)
    raise ValueError("compile database entry has neither arguments nor command")


def compiler_index(arguments: list[str]) -> int:
    index = 0
    while index < len(arguments) and Path(arguments[index]).name in LAUNCHERS:
        index += 1
    if index >= len(arguments) or arguments[index].startswith("-"):
        raise ValueError(
            "cannot identify the compiler in a compile command; remove unsupported "
            "compiler wrappers from the CMake compile database"
        )
    if Path(arguments[index]).name == "env":
        raise ValueError(
            "env-wrapped compile commands are unsupported; configure CMake without "
            "an env compiler wrapper"
        )
    return index


def safe_arguments(arguments: list[str], index: int) -> list[str]:
    rewritten: list[str] = []
    position = index + 1
    while position < len(arguments):
        argument = arguments[position]

        if argument in OUTPUT_FLAGS_WITH_ARGUMENT:
            if position + 1 >= len(arguments):
                raise ValueError(f"compile command ends after {argument}")
            position += 2
            continue
        if argument == "-o=" or argument.startswith("-o="):
            position += 1
            continue
        if argument in OUTPUT_FLAGS_WITHOUT_ARGUMENT:
            position += 1
            continue

        # These are emitted by the repository's GCC configuration but are not
        # Clang options. Drop only these known-incompatible flags; other flags
        # are kept so a future mismatch fails visibly instead of losing
        # semantics.
        if argument in GCC_ONLY_FLAGS:
            position += 1
            continue
        # Safe C++ is a separate analysis pass. Preserve the target's language,
        # definitions, include paths, and code-generation options, but leave
        # Clang's own lifetime warnings to the normal Clang build.
        if argument in CLANG_ANALYSIS_FLAGS:
            position += 1
            continue

        rewritten.append(argument)
        position += 1

    return rewritten


def system_include_directories(
    arguments: list[str], index: int, working_directory: Path
) -> list[Path]:
    directories: list[Path] = []
    position = index + 1
    while position < len(arguments):
        argument = arguments[position]
        include_path: str | None = None

        for option in SYSTEM_INCLUDE_OPTIONS:
            if argument == option:
                if position + 1 >= len(arguments):
                    raise ValueError(f"compile command ends after {option}")
                include_path = arguments[position + 1]
                position += 2
                break
            if argument.startswith(option) and len(argument) > len(option):
                include_path = argument[len(option):]
                if include_path.startswith("="):
                    include_path = include_path[1:]
                position += 1
                break
        else:
            position += 1

        if include_path is None:
            continue

        directory = Path(include_path)
        if not directory.is_absolute():
            directory = working_directory / directory
        # Keep symlink spellings from the compile command: Clang searches the
        # include path as written, and the VFS overlay must use that same path.
        directory = Path(os.path.abspath(directory))
        if directory.is_dir() and directory not in directories:
            directories.append(directory)

    return directories


def apinotes_overlay_entries(
    arguments: list[str], index: int, working_directory: Path
) -> list[dict[str, str]]:
    """Map central notes to sidecars beside matching system include directories."""
    overlay_files: dict[Path, Path] = {}
    for include_directory in system_include_directories(
        arguments, index, working_directory
    ):
        note_name = APINOTES_BY_INCLUDE_DIRECTORY.get(include_directory.name)
        if note_name is None:
            continue

        note_source = APINOTES_DIRECTORY / note_name
        if not note_source.is_file():
            continue

        overlay_files[include_directory / "APINotes.apinotes"] = note_source.resolve()

    return [
        {
            "type": "file",
            "name": str(virtual_path),
            "external-contents": str(external_path),
        }
        for virtual_path, external_path in sorted(overlay_files.items())
    ]


def run_with_apinotes_overlay(
    command: list[str], working_directory: Path, overlay_files: list[dict[str, str]]
) -> subprocess.CompletedProcess[bytes]:
    if not overlay_files:
        return subprocess.run(command, cwd=working_directory, check=False)

    overlay = {"version": 0, "case-sensitive": "true", "roots": overlay_files}
    with tempfile.TemporaryDirectory(prefix="safecxx-apinotes-") as temporary_directory:
        overlay_path = Path(temporary_directory) / "overlay.json"
        overlay_path.write_text(
            json.dumps(overlay, indent=2) + "\n", encoding="utf-8"
        )
        return subprocess.run(
            [*command, "-ivfsoverlay", str(overlay_path)],
            cwd=working_directory,
            check=False,
        )


def compiler_command(value: str) -> list[str]:
    try:
        command = shlex.split(value)
    except ValueError as error:
        raise ValueError(f"invalid compiler command {value!r}: {error}") from error
    if not command:
        raise ValueError("the Safe C++ compiler command is empty")

    executable = command[0]
    resolved = shutil.which(executable)
    if resolved is None:
        candidate = Path(executable)
        if not candidate.is_file() or not os.access(candidate, os.X_OK):
            raise ValueError(f"Safe C++ compiler is not executable: {executable}")
        resolved = str(candidate.resolve())
    command[0] = resolved
    return command


def main() -> int:
    args = parse_args()
    try:
        build_dir = rooted_path(args.build_dir)
        database_path = build_dir / "compile_commands.json"
        if not database_path.is_file():
            raise ValueError(
                f"{database_path} is missing; configure the CMake tree first"
            )

        manifest_path = rooted_path(args.manifest)
        sources = read_manifest(manifest_path)
        compiler = compiler_command(args.compiler)
        try:
            database = json.loads(database_path.read_text(encoding="utf-8"))
        except (OSError, json.JSONDecodeError) as error:
            raise ValueError(f"cannot read compile database {database_path}: {error}") from error
        if not isinstance(database, list):
            raise ValueError(f"{database_path} must contain a JSON array")

        commands_by_source: dict[Path, list[dict[str, Any]]] = {}
        for entry in database:
            if not isinstance(entry, dict) or "file" not in entry or "directory" not in entry:
                raise ValueError(f"invalid compile command entry in {database_path}")
            source = compile_source(entry, database_path)
            commands_by_source.setdefault(source, []).append(entry)

        missing = [source for source in sources if source not in commands_by_source]
        if missing:
            paths = ", ".join(str(source.relative_to(REPO_ROOT)) for source in missing)
            raise ValueError(f"manifest sources have no compile commands: {paths}")

        jobs = [(source, entry) for source in sources for entry in commands_by_source[source]]
        print(f"Checking {len(sources)} source file(s) in {len(jobs)} compile command(s)")
        failures = 0
        for job_number, (source, entry) in enumerate(jobs, start=1):
            working_directory = Path(entry["directory"])
            if not working_directory.is_absolute():
                working_directory = database_path.parent / working_directory
            working_directory = working_directory.resolve()
            if not working_directory.is_dir():
                raise ValueError(
                    f"compile working directory does not exist: {working_directory}"
                )

            original = entry_arguments(entry)
            index = compiler_index(original)
            command = [
                str(CPP_COMPILE_GUARD),
                *compiler,
                *safe_arguments(original, index),
            ]
            command.extend(["-fsyntax-only", "-fsafe-cxx", "-fapinotes"])
            overlay_files = apinotes_overlay_entries(
                original, index, working_directory
            )

            source_label = source.relative_to(REPO_ROOT)
            print(f"[{job_number}/{len(jobs)}] {source_label}", flush=True)
            result = run_with_apinotes_overlay(
                command, working_directory, overlay_files
            )
            if result.returncode != 0:
                failures += 1

        if failures:
            print(f"Safe C++ failed for {failures} compile command(s)", file=sys.stderr)
            return 1
        print("Safe C++ checks passed")
        return 0
    except (OSError, ValueError, KeyError) as error:
        print(f"safecxx-check: error: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
