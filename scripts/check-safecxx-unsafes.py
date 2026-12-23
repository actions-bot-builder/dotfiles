#!/usr/bin/env python3
"""Enforce a per-file ceiling on Safe C++ ``__unsafe`` source occurrences.

Comments and string/character literals are ignored. When an intentional new
escape hatch has been reviewed, pass ``--update-baseline`` to record the
current per-file counts. Removing an escape hatch needs no baseline edit: the
smaller live count is reported as progress. Updating the baseline later resets
the ceiling to the current count and removes entries whose count reached zero.
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from pathlib import Path


APPS_ROOT = Path(__file__).resolve().parents[1]
REPO_ROOT = APPS_ROOT
DEFAULT_BASELINE = APPS_ROOT / "cmake/safecxx-unsafes.txt"
CPP_EXTENSIONS = {
    ".C",
    ".cc",
    ".cpp",
    ".cppm",
    ".cxx",
    ".c++",
    ".h",
    ".hh",
    ".hpp",
    ".hxx",
    ".h++",
    ".ipp",
    ".inl",
    ".tpp",
    ".ixx",
    ".mm",
}
# SAFE_CXX_VOUCHED is the checked-in spelling of Safe C++'s trusted escape
# annotation for stock compilers. Count it alongside native __unsafe blocks so
# the ratchet covers both spellings.
TOKEN = re.compile(
    r"(?<![A-Za-z0-9_])(?:__unsafe|SAFE_CXX_VOUCHED)(?![A-Za-z0-9_])"
)


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--baseline",
        type=Path,
        default=DEFAULT_BASELINE,
        help="tab-separated, per-file occurrence ceilings",
    )
    parser.add_argument(
        "--update-baseline",
        action="store_true",
        help="replace the baseline with the current source inventory",
    )
    return parser.parse_args()


EXCLUDED_DIRS = {
    ".git",
    ".cache",
    ".build",
    ".pytest_cache",
    ".ruff_cache",
    ".venv",
    "Testing",
    "__pycache__",
    "build",
    "dist",
    "gen",
    "generated",
    "node_modules",
    "target",
}


def is_generated_or_build_dir(name: str) -> bool:
    return (
        name in EXCLUDED_DIRS
        or name.startswith("build-")
        or name.startswith("cmake-build-")
        or name.endswith("_autogen")
        or name.endswith("-autogen")
    )


def walk_source_files() -> list[Path]:
    files: list[Path] = []
    for current, directories, filenames in os.walk(APPS_ROOT, followlinks=False):
        parent = Path(current)
        directories[:] = sorted(
            name
            for name in directories
            if not is_generated_or_build_dir(name)
            and not (parent / name / ".git").exists()
        )
        for filename in filenames:
            path = parent / filename
            if path.suffix in CPP_EXTENSIONS and path.is_file():
                files.append(path)
    return sorted(files)


def source_files() -> list[Path]:
    try:
        result = subprocess.run(
            ["git", "ls-files", "--cached", "--others", "--exclude-standard", "-z"],
            cwd=APPS_ROOT,
            check=True,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
        )
    except (OSError, subprocess.CalledProcessError):
        return walk_source_files()

    files: list[Path] = []
    for raw_path in result.stdout.split(b"\0"):
        if not raw_path:
            continue
        relative = Path(os.fsdecode(raw_path))
        if any(is_generated_or_build_dir(part) for part in relative.parts[:-1]):
            continue
        path = APPS_ROOT / relative
        if path.suffix in CPP_EXTENSIONS and path.is_file():
            files.append(path)
    return sorted(files)


def code_without_comments_or_literals(source: str) -> str:
    """Blank comments and literals while preserving C++ tokens and positions."""
    result = list(source)
    index = 0
    length = len(source)

    def blank(start: int, end: int) -> None:
        for offset in range(start, end):
            if result[offset] not in "\r\n":
                result[offset] = " "

    while index < length:
        if source.startswith("//", index):
            end = source.find("\n", index + 2)
            if end < 0:
                end = length
            blank(index, end)
            index = end
            continue

        if source.startswith("/*", index):
            end = source.find("*/", index + 2)
            end = length if end < 0 else end + 2
            blank(index, end)
            index = end
            continue

        # The `R"delimiter(... )delimiter"` introducer may follow a u8/u/U/L
        # prefix. Finding it at the R handles all of those without treating
        # text inside the raw body as a token.
        if source.startswith('R"', index):
            delimiter_end = source.find("(", index + 2, min(length, index + 19))
            if delimiter_end >= 0:
                delimiter = source[index + 2 : delimiter_end]
                terminator = ")" + delimiter + '"'
                end = source.find(terminator, delimiter_end + 1)
                end = length if end < 0 else end + len(terminator)
                blank(index, end)
                index = end
                continue

        if source[index] in {'"', "'"}:
            quote = source[index]
            end = index + 1
            while end < length:
                if source[end] == "\\":
                    end += 2
                    continue
                if source[end] == quote:
                    end += 1
                    break
                end += 1
            blank(index, min(end, length))
            index = end
            continue

        index += 1

    return "".join(result)


def inventory() -> dict[str, int]:
    occurrences: dict[str, int] = {}
    for source_path in source_files():
        try:
            source = source_path.read_text(encoding="utf-8")
        except (OSError, UnicodeError) as error:
            relative_path = source_path.relative_to(REPO_ROOT)
            raise ValueError(f"cannot read {relative_path}: {error}") from error

        code = code_without_comments_or_literals(source)
        count = 0
        for line in code.splitlines():
            # SAFE_CXX_VOUCHED expands to __unsafe for safec++, but its macro
            # definition is compatibility plumbing rather than a trust boundary.
            if re.match(r"\s*#\s*define\s+SAFE_CXX_VOUCHED\b", line):
                continue
            count += len(TOKEN.findall(line))
        if count:
            relative_path = source_path.relative_to(REPO_ROOT).as_posix()
            occurrences[relative_path] = count
    return occurrences


def read_baseline(path: Path) -> dict[str, int]:
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError as error:
        raise ValueError(f"cannot read baseline {path}: {error}") from error

    baseline: dict[str, int] = {}
    for line_number, raw_line in enumerate(lines, start=1):
        line = raw_line.strip()
        if not line or line.startswith("#"):
            continue

        fields = raw_line.split("\t")
        if len(fields) != 2 or not fields[0] or not fields[1].isdigit():
            raise ValueError(
                f"{path}:{line_number}: expected repository-relative path<TAB>count"
            )

        relative_path, raw_count = fields
        source_path = Path(relative_path)
        if (
            source_path.is_absolute()
            or source_path.as_posix() != relative_path
            or ".." in source_path.parts
            or source_path.suffix not in CPP_EXTENSIONS
        ):
            raise ValueError(
                f"{path}:{line_number}: invalid C++ source path {relative_path!r}"
            )
        if relative_path in baseline:
            raise ValueError(f"{path}:{line_number}: duplicate path {relative_path}")

        count = int(raw_count)
        if count == 0:
            raise ValueError(
                f"{path}:{line_number}: omit zero counts; they are not a ceiling"
            )
        baseline[relative_path] = count

    return baseline


def update_baseline(path: Path, occurrences: dict[str, int]) -> None:
    header = (
        "# Safe C++ escape-hatch occurrence ceiling by C++ source file.\n"
        "# Format: apps-root-relative path, a tab, then the maximum occurrence count.\n"
        "# Lower live counts are allowed; keep this ceiling to make shrinkage visible.\n"
        "# After reviewing an intentional increase, run:\n"
        "#   python3 scripts/check-safecxx-unsafes.py --update-baseline\n"
    )
    rows = "".join(
        f"{source_path}\t{count}\n" for source_path, count in sorted(occurrences.items())
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(header + rows, encoding="utf-8")


def main() -> int:
    args = parse_args()
    baseline_path = args.baseline
    if not baseline_path.is_absolute():
        baseline_path = REPO_ROOT / baseline_path

    try:
        occurrences = inventory()
        if args.update_baseline:
            update_baseline(baseline_path, occurrences)
            try:
                display_path = baseline_path.relative_to(REPO_ROOT)
            except ValueError:
                display_path = baseline_path
            print(
                f"Updated {display_path} with "
                f"{sum(occurrences.values())} escape-hatch occurrence(s) in "
                f"{len(occurrences)} file(s)."
            )
            return 0

        baseline = read_baseline(baseline_path)
    except (OSError, ValueError) as error:
        print(f"error: {error}", file=sys.stderr)
        return 2

    increases = [
        (source_path, allowed, found)
        for source_path, found in sorted(occurrences.items())
        if found > (allowed := baseline.get(source_path, 0))
    ]
    if increases:
        print("Safe C++ __unsafe ratchet exceeded:", file=sys.stderr)
        for source_path, allowed, found in increases:
            print(
                f"  {source_path}: baseline {allowed}, found {found} "
                f"(+{found - allowed})",
                file=sys.stderr,
            )
        print(
            "Review each new use, then update the ceiling with "
            "`python3 scripts/check-safecxx-unsafes.py --update-baseline`.",
            file=sys.stderr,
        )
        return 1

    reductions = [
        (source_path, allowed, occurrences.get(source_path, 0))
        for source_path, allowed in sorted(baseline.items())
        if occurrences.get(source_path, 0) < allowed
    ]
    if reductions:
        print("Safe C++ __unsafe ratchet passed; reduced usage:")
        for source_path, allowed, found in reductions:
            print(f"  {source_path}: {allowed} -> {found}")
    else:
        total = sum(occurrences.values())
        print(
            f"Safe C++ __unsafe ratchet passed: {total} occurrence(s) "
            f"across {len(occurrences)} file(s)."
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
