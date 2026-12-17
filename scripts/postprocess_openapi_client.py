#!/usr/bin/env python3
"""Apply the small safety fixes needed by the generated Qt OpenAPI client."""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path


_CMAKE_MINIMUM = re.compile(
    r"(?m)^(?P<indent>[ \t]*)cmake_minimum_required\(VERSION "
    r"(?P<version>[0-9]+(?:\.[0-9]+)+)\)(?P<ending>\r?)$"
)
_SCALAR_MEMBER = re.compile(
    r"(?m)^(?P<indent>[ \t]*)(?P<type>bool|"
    r"(?:q?u?int(?:8|16|32|64)(?:_t)?|size_t|int|long|double|float))"
    r"(?P<spacing>[ \t]+)(?P<member>m_[A-Za-z0-9_]+);(?P<ending>\r?)$"
)
_DATE_FORMAT_MEMBER = re.compile(
    r"(?m)^(?P<indent>[ \t]*)Qt::DateFormat[ \t]+formatEnum"
    r"(?P<initializer>[ \t]*(?:=[ \t]*Qt::ISODate)?;)[ \t]*(?P<ending>\r?)$"
)
_TRAILING_WHITESPACE = re.compile(r"[ \t]+(?=\r?$)", re.MULTILINE)
# The Qt generator only serializes a container member when it is non-empty, so
# an explicit `tags: []` (clear every tag) never reaches the daemon: the model
# reports the field as set, but asJsonObject() drops it. The member's own _isSet
# flag is the contract callers already use, so guard on that instead.
_CONTAINER_GUARD = re.compile(
    r"(?m)^(?P<indent>[ \t]*)if \(m_(?P<member>[A-Za-z0-9_]+)\.size\(\) > 0\)"
    r" \{(?P<ending>\r?)$"
)
_CONTAINER_INSERT = re.compile(
    r"(?m)^(?P<indent>[ \t]*)obj\.insert\(QString\(\"(?P<property>[^\"]+)\"\),[ \t]*"
    r"(?:::OpenAPI::)?toJsonValue\(m_(?P<member>[A-Za-z0-9_]+)\)\);(?P<ending>\r?)$"
)


class PostprocessError(RuntimeError):
    """The generated output no longer has the shape this postprocessor expects."""


def _read(path: Path) -> str:
    with path.open("r", encoding="utf-8", newline="") as stream:
        return stream.read()


def _write_if_changed(path: Path, before: str, after: str) -> bool:
    if before == after:
        return False
    with path.open("w", encoding="utf-8", newline="") as stream:
        stream.write(after)
    return True


def _version_tuple(version: str) -> tuple[int, ...]:
    parts = tuple(int(part) for part in version.split("."))
    return parts + (0,) * max(0, 3 - len(parts))


def _raise_if_missing(path: Path) -> None:
    if not path.is_file():
        raise PostprocessError(f"Required generated file is missing: {path}")


def _serialize_explicit_empty_containers(cpp_path: Path, header_path: Path) -> str:
    """Let a request model carry an explicit empty list or map.

    Clearing a list field is a real edit (remove every tag), but the generated
    asJsonObject() only inserts a container when it has elements. The member's
    _isSet flag distinguishes "not sent" from "sent empty", so the serialized
    body keeps the caller's intent. Only asJsonObject() bodies are rewritten:
    the isSet() probes below them may keep their cheap emptiness check.
    """
    before = _read(cpp_path)
    header = _read(header_path)
    function = re.compile(
        r"(?ms)^QJsonObject OAI[A-Za-z0-9_]+::asJsonObject\(\) const \{.*?^\}"
    )

    def rewrite_function(match: re.Match[str]) -> str:
        body = match.group(0)
        pieces: list[str] = []
        consumed = 0
        for guard in _CONTAINER_GUARD.finditer(body):
            member = guard.group("member")
            newline = body.find("\n", guard.end())
            if newline < 0:
                raise PostprocessError(
                    f"{cpp_path.name}: container guard for m_{member} has no body"
                )
            # The map template leaves a blank line between the guard and the insert.
            position = newline + 1
            while True:
                insert = _CONTAINER_INSERT.match(body, position)
                if insert is not None:
                    break
                next_line = body.find("\n", position)
                if next_line < 0 or body[position:next_line].strip():
                    break
                position = next_line + 1
            if insert is None or insert.group("member") != member:
                raise PostprocessError(
                    f"{cpp_path.name}: unexpected body after the m_{member} "
                    "container guard"
                )
            if not re.search(rf"\bbool[ \t]+m_{re.escape(member)}_isSet\b", header):
                raise PostprocessError(
                    f"{header_path.name}: m_{member}_isSet is missing; cannot "
                    "serialize an explicitly empty container"
                )
            pieces.append(body[consumed : guard.start()])
            pieces.append(
                f"{guard.group('indent')}if (m_{member}_isSet) {{"
                f"{guard.group('ending')}"
            )
            consumed = guard.end()
        pieces.append(body[consumed:])
        return "".join(pieces)

    return function.sub(rewrite_function, before)


def postprocess_client(client_dir: Path) -> int:
    """Patch generated files in place; return the number of files changed.

    The edits are idempotent. Unexpected template drift fails loudly instead
    of silently producing a client with the original unsafe defaults.
    """
    cmake_file = client_dir / "CMakeLists.txt"
    helpers_file = client_dir / "OAIHelpers.cpp"
    media_file = client_dir / "OAIMediaItem.h"
    for path in (cmake_file, helpers_file, media_file):
        _raise_if_missing(path)

    changed_files: set[Path] = set()

    def write_if_changed(path: Path, before: str, after: str) -> None:
        if _write_if_changed(path, before, after):
            changed_files.add(path)

    cmake_before = _read(cmake_file)
    cmake_matches = list(_CMAKE_MINIMUM.finditer(cmake_before))
    if len(cmake_matches) != 1:
        raise PostprocessError(
            f"Expected one cmake_minimum_required declaration in {cmake_file}, "
            f"found {len(cmake_matches)}"
        )
    cmake_match = cmake_matches[0]
    if _version_tuple(cmake_match.group("version")) < (3, 16):
        cmake_after = _CMAKE_MINIMUM.sub(
            lambda match: (
                f"{match.group('indent')}cmake_minimum_required(VERSION 3.16)"
                f"{match.group('ending')}"
            ),
            cmake_before,
            count=1,
        )
        write_if_changed(cmake_file, cmake_before, cmake_after)

    for header in sorted(client_dir.glob("OAI*.h")):
        before = _read(header)

        def initialize_scalar(match: re.Match[str]) -> str:
            default = "false" if match.group("type") == "bool" else "0"
            return (
                f"{match.group('indent')}{match.group('type')}"
                f"{match.group('spacing')}{match.group('member')} = {default};"
                f"{match.group('ending')}"
            )

        after = _SCALAR_MEMBER.sub(initialize_scalar, before)
        write_if_changed(header, before, after)

    helpers_before = _read(helpers_file)
    date_matches = list(_DATE_FORMAT_MEMBER.finditer(helpers_before))
    if len(date_matches) != 1:
        raise PostprocessError(
            f"Expected one Qt::DateFormat formatEnum declaration in {helpers_file}, "
            f"found {len(date_matches)}"
        )
    date_match = date_matches[0]
    if date_match.group("initializer").strip() != "= Qt::ISODate;":
        helpers_after = _DATE_FORMAT_MEMBER.sub(
            lambda match: (
                f"{match.group('indent')}Qt::DateFormat formatEnum = Qt::ISODate;"
                f"{match.group('ending')}"
            ),
            helpers_before,
            count=1,
        )
        write_if_changed(helpers_file, helpers_before, helpers_after)

    media_text = _read(media_file)
    if not re.search(r"\bbool[ \t]+m_is_ignored[ \t]*=[ \t]*false;", media_text):
        raise PostprocessError(
            f"Expected m_is_ignored to have a safe false default in {media_file}"
        )

    uninitialized = []
    for header in sorted(client_dir.glob("OAI*.h")):
        for match in _SCALAR_MEMBER.finditer(_read(header)):
            uninitialized.append(f"{header.name}:{match.group('member')}")
    if uninitialized:
        raise PostprocessError(
            "Uninitialized scalar model members remain: " + ", ".join(uninitialized)
        )

    for source in sorted(client_dir.glob("OAI*.cpp")):
        header = source.with_suffix(".h")
        if not header.is_file():
            continue
        before = _read(source)
        write_if_changed(
            source, before, _serialize_explicit_empty_containers(source, header)
        )

    api_source = client_dir / "OAIDefaultApi.cpp"
    if api_source.is_file():
        before = _read(api_source)
        after = _TRAILING_WHITESPACE.sub("", before)
        write_if_changed(api_source, before, after)

    return len(changed_files)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("client_dir", type=Path, help="generated client directory")
    args = parser.parse_args()
    try:
        changed = postprocess_client(args.client_dir)
    except (OSError, PostprocessError) as error:
        print(f"OpenAPI client post-processing failed: {error}", file=sys.stderr)
        return 1
    print(f"OpenAPI client post-processing complete ({changed} file(s) changed).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
