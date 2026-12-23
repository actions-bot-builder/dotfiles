#!/usr/bin/env python3
"""Keep VERSION and pyproject.toml's version in step.

VERSION supplies the CMake project version. This script checks the static copy
in pyproject.toml against it.

    python scripts/check_version.py            # verify, exit 1 on drift
    python scripts/check_version.py --check    # same, explicit
    python scripts/check_version.py --print    # the version alone, for scripts
    python scripts/check_version.py --set 0.0.42

The root app version command calls --set when Common Qt's version changes.
The release workflow verifies the metadata before publishing app binaries.

The format check is deliberate. SemVer forbids leading zeros in a numeric
identifier, so "0.0.012" is not a version a package manager will accept, and a
release tag that CMake rewrites into something else is worse than a hard failure
here.
"""

from __future__ import annotations

import argparse
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
VERSION_FILE = ROOT / "VERSION"
PYPROJECT_FILE = ROOT / "pyproject.toml"
PYTHON_BINDINGS_FILE = ROOT / "bindings" / "python_commonui.py"

# major.minor.patch, no leading zeros (0 itself is fine).
SEMVER = re.compile(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)")
PYPROJECT_VERSION = re.compile(r'^version = "([^"]+)"$', re.MULTILINE)
PYTHON_BINDINGS_VERSION = re.compile(r'^__version__ = "([^"]+)"$', re.MULTILINE)


def read_version() -> str:
    return VERSION_FILE.read_text(encoding="utf-8").strip()


def read_pyproject_version() -> str:
    match = PYPROJECT_VERSION.search(PYPROJECT_FILE.read_text(encoding="utf-8"))
    if match is None:
        raise SystemExit(f"{PYPROJECT_FILE}: no static 'version = \"...\"' line")
    return match.group(1)


def read_python_bindings_version() -> str:
    match = PYTHON_BINDINGS_VERSION.search(
        PYTHON_BINDINGS_FILE.read_text(encoding="utf-8")
    )
    if match is None:
        raise SystemExit(f'{PYTHON_BINDINGS_FILE}: no __version__ = "..." line')
    return match.group(1)


def validate(version: str) -> str:
    if not SEMVER.fullmatch(version):
        raise SystemExit(
            f"{version!r} is not major.minor.patch without leading zeros "
            '(SemVer rejects "0.0.012"); the release tag would not survive a '
            "round trip through CMake and the wheel metadata"
        )
    return version


def set_version(version: str) -> None:
    validate(version)
    text = PYPROJECT_FILE.read_text(encoding="utf-8")
    text, substitutions = PYPROJECT_VERSION.subn(f'version = "{version}"', text, count=1)
    if substitutions != 1:
        raise SystemExit(f"{PYPROJECT_FILE}: could not rewrite the version line")
    PYPROJECT_FILE.write_text(text, encoding="utf-8")

    # The bindings carry their own __version__ for consumers that import the
    # module directly; leaving it behind made a wheel report two versions.
    bindings = PYTHON_BINDINGS_FILE.read_text(encoding="utf-8")
    bindings, substitutions = PYTHON_BINDINGS_VERSION.subn(
        f'__version__ = "{version}"', bindings, count=1
    )
    if substitutions != 1:
        raise SystemExit(f"{PYTHON_BINDINGS_FILE}: could not rewrite __version__")
    PYTHON_BINDINGS_FILE.write_text(bindings, encoding="utf-8")

    VERSION_FILE.write_text(version + "\n", encoding="utf-8")


def check() -> int:
    version = validate(read_version())
    pyproject = read_pyproject_version()
    bindings = read_python_bindings_version()
    if pyproject == version and bindings == version:
        print(f"ok: VERSION, pyproject.toml and the bindings all say {version}")
        return 0
    if pyproject != version:
        print(
            f"VERSION says {version} but pyproject.toml says {pyproject}; "
            "run scripts/check_version.py --set <version>",
            file=sys.stderr,
        )
    if bindings != version:
        print(
            f"VERSION says {version} but bindings/python_commonui.py says {bindings}; "
            "run scripts/check_version.py --set <version>",
            file=sys.stderr,
        )
    return 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    group = parser.add_mutually_exclusive_group()
    group.add_argument("--check", action="store_true", help="verify (the default)")
    group.add_argument("--print", action="store_true", help="print VERSION and exit")
    group.add_argument("--set", metavar="X.Y.Z", help="write the version to both files")
    args = parser.parse_args()

    if args.print:
        print(validate(read_version()))
        return 0
    if args.set:
        set_version(args.set)
        print(f"version set to {args.set}")
        return 0
    return check()


if __name__ == "__main__":
    sys.exit(main())
