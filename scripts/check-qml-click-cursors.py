#!/usr/bin/env python3
"""Fail when a clickable QML element offers no pointing cursor.

A ``TapHandler`` or a clickable ``MouseArea`` is a page declaring "this is
clickable". Without a pointing cursor the pointer gives no feedback, so a
clickable label silently reads as plain text. The shared components (``Button``,
``ListRow``, ``ClickableText``, ``ClickableArea``, the controls) carry the
cursor; page code should use one of those or pair its handler with a sibling
``HoverHandler { cursorShape: ... }``.

A tap that is deliberately not an affordance (a panel background that refreshes
on click, a dismiss surface) opts out with a ``click-cursor: exempt`` comment on
the element.

Run it from the repository root; ``make lint-qml`` runs it before ``qmllint``.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from dataclasses import dataclass, field
from pathlib import Path


APPS_ROOT = Path(__file__).resolve().parents[1]
from app_layout import repository_root_for_app_tree

REPO_ROOT = repository_root_for_app_tree(APPS_ROOT)
AUDITED_ROOTS = (
    APPS_ROOT / "libs/common-qt-qml/CommonUi",
    APPS_ROOT / "plasmoids",
)
# The maintained Event Calendar fork is linted by scripts/lint-qml.sh, but its
# upstream clickable markup is exempt from this cursor audit. common-ui is the
# module symlink, already covered by the shared-module root.
EXCLUDED_DIRECTORIES = {"org.kde.plasma.eventcalendarfork", "common-ui", "build", "tests"}
CLICK_SIGNALS = ("onClicked", "onDoubleClicked", "onPressed", "onReleased", "onTapped")
IDENTIFIER = re.compile(r"([A-Za-z_][A-Za-z0-9_.]*)\s*:?\s*$")
EXEMPTION = "click-cursor: exempt"


@dataclass
class Block:
    header: str
    start: int
    parent: "Block | None"
    children: list["Block"] = field(default_factory=list)
    end: int = -1


def sanitized(source: str) -> str:
    """Blank comments and string literals while keeping every offset stable."""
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
            end = length if end < 0 else end
            blank(index, end)
            index = end
            continue
        if source.startswith("/*", index):
            end = source.find("*/", index + 2)
            end = length if end < 0 else end + 2
            blank(index, end)
            index = end
            continue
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


def parse_blocks(code: str) -> list[Block]:
    blocks: list[Block] = []
    stack: list[Block] = []
    for index, character in enumerate(code):
        if character == "{":
            before = code[max(0, index - 200) : index]
            match = IDENTIFIER.search(before)
            block = Block(
                header=match.group(1) if match else "",
                start=index,
                parent=stack[-1] if stack else None,
            )
            if stack:
                stack[-1].children.append(block)
            blocks.append(block)
            stack.append(block)
        elif character == "}" and stack:
            stack.pop().end = index
    return blocks


def direct_text(code: str, block: Block) -> str:
    """The block's own properties, with its child objects blanked out."""
    if block.end < 0:
        return ""
    pieces: list[str] = []
    cursor = block.start + 1
    for child in block.children:
        pieces.append(code[cursor : child.start])
        cursor = child.end + 1
    pieces.append(code[cursor : block.end])
    return "".join(pieces)


def base_name(header: str) -> str:
    return header.split(".")[-1]


def exempt(source: str, block: Block) -> bool:
    return EXEMPTION in source[max(0, block.start - 400) : block.start]


def line_number(code: str, offset: int) -> int:
    return code.count("\n", 0, offset) + 1


def has_pointer_sibling(code: str, block: Block) -> bool:
    parent = block.parent
    if parent is None:
        return False
    if "cursorShape" in direct_text(code, parent):
        return True
    return any(
        child is not block
        and base_name(child.header) == "HoverHandler"
        and "cursorShape" in direct_text(code, child)
        for child in parent.children
    )


def audit_file(path: Path) -> list[str]:
    source = path.read_text(encoding="utf-8")
    code = sanitized(source)
    findings: list[str] = []
    for block in parse_blocks(code):
        name = base_name(block.header)
        own = direct_text(code, block)
        found: list[str] = []
        if name == "TapHandler" and not exempt(source, block):
            if not has_pointer_sibling(code, block):
                found.append(
                    "TapHandler has no pointing cursor: add a sibling "
                    "HoverHandler { cursorShape: Qt.PointingHandCursor }, use the "
                    "shared ClickableText/ClickableArea/ListRow, or mark it "
                    f"'{EXEMPTION}'"
                )
        elif name == "MouseArea":
            clickable = any(signal in own for signal in CLICK_SIGNALS)
            delegated = "Qt.NoButton" in own
            if (
                clickable
                and not delegated
                and "cursorShape" not in own
                and not exempt(source, block)
            ):
                found.append(
                    "clickable MouseArea has no cursorShape: bind it to "
                    "Qt.PointingHandCursor, use the shared ClickableArea, or "
                    f"mark it '{EXEMPTION}'"
                )
        for message in found:
            findings.append(
                f"{path.relative_to(REPO_ROOT)}:{line_number(code, block.start)}: {message}"
            )
    return findings


def qml_files(extra_roots: tuple[Path, ...] = ()) -> list[Path]:
    files: list[Path] = []
    for root in (*AUDITED_ROOTS, *extra_roots):
        if not root.is_dir():
            continue
        for current, directories, filenames in os.walk(root, followlinks=False):
            directories[:] = sorted(
                name for name in directories if name not in EXCLUDED_DIRECTORIES
            )
            for filename in filenames:
                if filename.endswith(".qml"):
                    files.append(Path(current) / filename)
    return sorted(set(files))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--quiet-success",
        action="store_true",
        help="print nothing when every clickable element carries a cursor",
    )
    parser.add_argument(
        "--include-root-plasmoids",
        action="store_true",
        help="also inspect the legacy nested checkout's top-level plasmoids directory",
    )
    args = parser.parse_args()

    findings: list[str] = []
    extra_roots = (REPO_ROOT / "plasmoids",) if args.include_root_plasmoids else ()
    files = qml_files(extra_roots)
    for path in files:
        try:
            findings.extend(audit_file(path))
        except (OSError, UnicodeError) as error:
            print(f"error: cannot read {path}: {error}", file=sys.stderr)
            return 2

    if findings:
        print("QML clickable affordances without a pointing cursor:", file=sys.stderr)
        for finding in findings:
            print(f"  {finding}", file=sys.stderr)
        return 1

    if not args.quiet_success:
        print(f"QML click cursors: {len(files)} file(s) checked, all clickable elements covered")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
