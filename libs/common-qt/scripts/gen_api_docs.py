#!/usr/bin/env python3
"""Generate a token-dense Markdown digest of the common-qt public headers.

The goal is to hand an LLM the *interface* of the library, not its
implementation: doc comments, types, enums, public/protected members and Qt
signals/slots survive, while method bodies, private plumbing and boilerplate
(#pragma once, includes, Q_OBJECT macros) are removed.

The digest is an index plus one shard per header: ``API.md`` maps every header
to a one-line summary and ``api/<stem>.md``, and an agent reads only the shard
it needs instead of the whole library. ``API.md`` is committed; the shards are
gitignored and recreated on demand, so ``--check`` verifies them only when the
shard directory exists. Everything is discovered by walking ``--include-dir``;
there is no list of files or components to maintain. Standard library only.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
from pathlib import Path

# Macros that carry no interface information for an LLM.
BOILERPLATE_MACROS = re.compile(
    r"^\s*(Q_OBJECT|Q_GADGET|Q_DECLARE_METATYPE\s*\(.*\)|"
    r"Q_DISABLE_COPY\s*\(.*\)|Q_DISABLE_COPY_MOVE\s*\(.*\)|"
    r"Q_ENUM\s*\(.*\)|Q_ENUM_NS\s*\(.*\)|Q_NAMESPACE|Q_FLAG\s*\(.*\))\s*$"
)

INCLUDE_GUARD = re.compile(r"^\s*#\s*(?:ifndef|define)\s+([A-Z0-9_]+_H)\s*$")
TYPE_KEYWORDS = re.compile(r"\b(class|struct|enum|union|namespace)\b")

# Qt macros that are pure moc metadata. Some span several lines (Q_PROPERTY),
# so they must be removed as balanced invocations rather than single lines.
QT_MACROS = re.compile(
    r"\b(Q_OBJECT|Q_GADGET|Q_NAMESPACE|Q_PROPERTY|Q_CLASSINFO|"
    r"Q_DECLARE_METATYPE|Q_DECLARE_INTERFACE|Q_ENUM|Q_ENUM_NS|Q_FLAG|Q_FLAGS|"
    r"Q_DISABLE_COPY|Q_DISABLE_COPY_MOVE)\b"
)

TOKEN_SPEC = [
    ("LINE_COMMENT", r"//[^\n]*"),
    ("BLOCK_COMMENT", r"/\*[\s\S]*?\*/"),
    ("PREPROCESSOR", r"#[^\n]*"),
    ("RAW_STRING", r'R"(?:.|\n)*?"'),
    ("STRING", r'"(?:\\.|[^"\\\n])*"'),
    ("CHAR", r"'(?:\\.|[^'\\\n])*'"),
    ("IDENT", r"[A-Za-z_]\w*"),
    ("NUMBER", r"\d+(?:\.\d+)?[A-Za-z_]*"),
    ("SYMBOL", r"[{}();:,<>=+\-*/&|~!^%\[\]?\.]"),
    ("SPACE", r"\s+"),
]
TOKEN_RE = re.compile(
    "|".join(f"(?P<{name}>{pattern})" for name, pattern in TOKEN_SPEC)
)


def strip_qt_macros(text: str) -> str:
    """Removes moc metadata macros, including multi-line parenthesized ones.

    Newlines are preserved so diagnostics and the line filter keep working.
    """
    pieces: list[str] = []
    position = 0
    while True:
        match = QT_MACROS.search(text, position)
        if not match:
            pieces.append(text[position:])
            break
        pieces.append(text[position : match.start()])
        end = match.end()
        lookahead = end
        while lookahead < len(text) and text[lookahead].isspace():
            lookahead += 1
        if lookahead < len(text) and text[lookahead] == "(":
            depth = 0
            while lookahead < len(text):
                character = text[lookahead]
                if character == "(":
                    depth += 1
                elif character == ")":
                    depth -= 1
                    if depth == 0:
                        lookahead += 1
                        break
                lookahead += 1
            end = lookahead
        removed = text[match.start() : end]
        pieces.append("\n" * removed.count("\n"))
        position = end
    return "".join(pieces)


def strip_file_boilerplate(text: str) -> str:
    """Drops pragma once, includes, include guards and Qt boilerplate macros."""
    text = strip_qt_macros(text)
    lines = text.splitlines()
    guard_name = None
    for line in lines:
        match = INCLUDE_GUARD.match(line)
        if match:
            guard_name = match.group(1)
            break

    # The guard's closing #endif is the last non-empty line of the file. Only
    # that one is structural; #endif lines ending conditional blocks stay.
    guard_endif_index = None
    if guard_name:
        for index in range(len(lines) - 1, -1, -1):
            trimmed = lines[index].strip()
            if not trimmed:
                continue
            if trimmed == "#endif":
                guard_endif_index = index
            break

    kept: list[str] = []
    for index, line in enumerate(lines):
        trimmed = line.strip()
        if trimmed == "#pragma once" or trimmed.startswith("#include"):
            continue
        if INCLUDE_GUARD.match(line) or BOILERPLATE_MACROS.match(line):
            continue
        if index == guard_endif_index:
            continue
        kept.append(line)
    return "\n".join(kept)


def tokens(code: str):
    for match in TOKEN_RE.finditer(code):
        kind = match.lastgroup
        if kind == "SPACE":
            continue
        yield kind, match.group()


def statement_is_type(stmt: str) -> bool:
    """True for `class Foo : public Bar`, `enum class X`, `namespace ...`."""
    if not TYPE_KEYWORDS.search(stmt):
        return False
    # A member function named `struct`/`class` is not a thing; a statement that
    # ends in a qualified function signature is a function, not a type.
    if re.search(r"\)\s*(?:const|noexcept|override|final|mutable)?\s*$", stmt):
        return False
    return True


def default_access(stmt: str) -> str:
    # `class` members are private by default; structs/unions/enums/namespaces
    # are public. An anonymous namespace is namespace-scope (public here).
    if re.search(r"\bclass\b", stmt) and not re.search(r"\benum\b", stmt):
        return "private"
    return "public"


def _is_word_char(character: str) -> bool:
    return character.isalnum() or character == "_"


def append_token(statement: list[str], value: str) -> None:
    """Append a token, keeping declarations readable without retaining the
    original source whitespace (which doubles the token count)."""
    if statement:
        previous = statement[-1][-1]
        if _is_word_char(value[0]):
            if _is_word_char(previous) or previous in ")>]":
                statement.append(" ")
        elif value[0] in "&*" and _is_word_char(previous):
            statement.append(" ")
    statement.append(value)


ACCESS_LABEL = re.compile(
    r"^(public|protected|private|signals|public slots|protected slots|"
    r"private slots|Q_SIGNALS|Q_SLOTS):$"
)


def clean_interface(code: str) -> str:
    code = strip_file_boilerplate(code)

    output: list[str] = []
    statement: list[str] = []
    comments: list[str] = []
    scopes: list[dict[str, object]] = []
    brace_depth = 0
    function_depth = 0
    initializer_depth = 0
    emit_function_semicolon = True

    enum_items: list[tuple[str, str | None, str | None]] = []
    current_enum_tokens: list[str] = []
    current_enum_trailing: str | None = None
    current_enum_leading: str | None = None

    def flush_comments() -> None:
        nonlocal comments
        if comments:
            output.append("\n" + "\n".join(comments))
            comments = []

    def current_access() -> str:
        return str(scopes[-1]["access"]) if scopes else "public"

    def is_private_scope() -> bool:
        return current_access() in ("private", "private slots")

    def in_enum() -> bool:
        return bool(scopes) and scopes[-1]["kind"] == "enum"

    def paren_balance() -> int:
        return statement.count("(") - statement.count(")")

    for kind, value in tokens(code):
        if in_enum():
            if kind in ("LINE_COMMENT", "BLOCK_COMMENT"):
                comment_text = value.rstrip()
                is_trailing = (
                    comment_text.startswith("///<")
                    or comment_text.startswith("//<")
                    or (current_enum_tokens and not current_enum_trailing)
                )
                if is_trailing and enum_items and enum_items[-1][1] is None:
                    # Attach as trailing comment to the previous item
                    last_text, _, last_leading = enum_items[-1]
                    enum_items[-1] = (last_text, comment_text, last_leading)
                elif current_enum_tokens:
                    current_enum_trailing = comment_text
                else:
                    current_enum_leading = comment_text
                continue

            if value == "}":
                item_str = "".join(current_enum_tokens).strip()
                if item_str:
                    enum_items.append(
                        (item_str, current_enum_trailing, current_enum_leading)
                    )
                    current_enum_tokens = []
                    current_enum_trailing = None
                    current_enum_leading = None

                # Format and output enum items
                for text, trailing_cmt, leading_cmt in enum_items:
                    if leading_cmt:
                        output.append("  " + leading_cmt)
                    line = "  " + text
                    if trailing_cmt:
                        line += " " + trailing_cmt
                    output.append(line)
                enum_items = []

                brace_depth -= 1
                if scopes and scopes[-1]["depth"] == brace_depth:
                    scopes.pop()
                output.append("}")
                continue

            if value == ",":
                current_enum_tokens.append(value)
                item_str = "".join(current_enum_tokens).strip()
                if item_str:
                    enum_items.append(
                        (item_str, current_enum_trailing, current_enum_leading)
                    )
                    current_enum_tokens = []
                    current_enum_trailing = None
                    current_enum_leading = None
                continue

            append_token(current_enum_tokens, value)
            continue

        if kind in ("LINE_COMMENT", "BLOCK_COMMENT"):
            if function_depth == 0 and initializer_depth == 0:
                comments.append(value.rstrip())
            continue

        if kind == "PREPROCESSOR":
            if function_depth == 0 and initializer_depth == 0:
                output.append(value.rstrip())
            continue

        if initializer_depth > 0:
            if value == "{":
                initializer_depth += 1
            elif value == "}":
                initializer_depth -= 1
            continue

        if function_depth > 0:
            if value == "{":
                function_depth += 1
            elif value == "}":
                function_depth -= 1
                if function_depth == 0:
                    if emit_function_semicolon:
                        output.append(";")
                    statement = []
                    comments = []
            continue

        if value == "{":
            stmt = "".join(statement).strip()
            if statement_is_type(stmt):
                is_enum = stmt.startswith("enum")
                if is_private_scope() and not comments:
                    emit_function_semicolon = False
                    statement = []
                    function_depth = 1
                    continue
                scopes.append(
                    {
                        "kind": "enum" if is_enum else "type",
                        "access": "public" if is_enum else default_access(stmt),
                        "depth": brace_depth,
                    }
                )
                brace_depth += 1
                flush_comments()
                output.append(stmt + " {")
                statement = []
            elif paren_balance() > 0 or (statement and statement[-1] == "="):
                # A braced default argument such as `= {}`: drop the payload
                # or member initializer: drop the payload but keep the declaration going.
                statement.append("{}")
                initializer_depth = 1
            else:
                # Function/method body: keep the declaration, drop the body.
                if is_private_scope() and not comments:
                    emit_function_semicolon = False
                else:
                    emit_function_semicolon = True
                    flush_comments()
                    signature = re.sub(r"\)\s*:\s*[^{]+$", ")", stmt).strip()
                    output.append(signature)
                statement = []
                function_depth = 1
            continue

        if value == "}":
            brace_depth -= 1
            if scopes and scopes[-1]["depth"] == brace_depth:
                scopes.pop()
            stmt = "".join(statement).strip()
            if stmt:
                flush_comments()
                output.append(stmt)
                statement = []
            output.append("}")
            continue

        if value == ":":
            candidate = "".join(statement).strip() + ":"
            access_match = ACCESS_LABEL.match(candidate)
            if access_match and scopes:
                label = access_match.group(1)
                label = {"Q_SIGNALS": "signals", "Q_SLOTS": "public slots"}.get(
                    label, label
                )
                scopes[-1]["access"] = label
                output.append("\n" + label + ":")
                statement = []
                comments = []
                continue
            append_token(statement, value)
            continue

        if value == ";":
            statement.append(value)
            stmt = "".join(statement).strip()

            if is_private_scope() and not comments:
                statement = []
                continue

            flush_comments()
            output.append(stmt)
            statement = []
            continue

        append_token(statement, value)

    result = "\n".join(output)
    result = re.sub(r"[ \t]+\n", "\n", result)
    result = re.sub(r"\n{3,}", "\n\n", result)
    # Join a closing brace with the semicolon that ends the declaration. Only
    # horizontal whitespace: `\s` would swallow whole declarations.
    result = re.sub(r"\n[ \t]*;", ";", result)
    # Collapse empty access sections left behind by dropped private members.
    result = re.sub(
        r"\n(?:public|protected|private|signals)(?: slots)?:\s*"
        r"(?=\n(?:public|protected|private|signals)(?: slots)?:|};|})",
        "",
        result,
    )
    return result.strip()


def doc_block_at(lines: list[str], index: int) -> str:
    """Joins the `///` block that starts at line `index`."""
    summary: list[str] = []
    position = index
    while position < len(lines) and lines[position].strip().startswith("///"):
        summary.append(lines[position].strip()[3:].strip())
        position += 1
    return " ".join(part for part in summary if part)


def doc_block_above(lines: list[str], index: int) -> str:
    """Joins the `///` block directly above line `index`, if any."""
    start = index - 1
    while start >= 0 and lines[start].strip().startswith("///"):
        start -= 1
    return doc_block_at(lines, start + 1)


def first_doc_comment(content: str, stem: str) -> str:
    """The doc comment of the type the header is named after, else the first one.

    Headers open with `#pragma once`, includes and a `namespace`, so a
    file-level summary is almost never present. The documented type that shares
    the header's name (`button_group.h` -> `ButtonGroup`) is the best answer;
    the first `///` block is the fallback for headers without one.
    """
    lines = content.splitlines()
    type_name = "".join(part.capitalize() for part in stem.split("_"))
    declaration = re.compile(
        rf"^\s*(?:class|struct|enum(?:\s+class|\s+struct)?)\s+{re.escape(type_name)}\b"
    )
    for index, line in enumerate(lines):
        if declaration.match(line):
            if text := doc_block_above(lines, index):
                return text

    for index, line in enumerate(lines):
        if line.strip().startswith("///"):
            if text := doc_block_at(lines, index):
                return text
    return ""


# Umbrella headers, widest last. They are also the split static libraries, so
# a header belongs to the narrowest umbrella that pulls it in.
GROUP_ORDER = ("prelude", "widgets", "core", "ui", "code", "media")
SHARD_DIR_NAME = "api"
SUMMARY_LIMIT = 160


def discover_groups(include_dir: Path) -> dict[str, str]:
    """Maps each header file name to the narrowest umbrella that includes it."""
    members: dict[str, set[str]] = {}
    for group in GROUP_ORDER:
        umbrella = include_dir / f"{group}.h"
        if umbrella.is_file():
            members[group] = set(
                re.findall(
                    r"#include <common-qt/([^>]+)>",
                    umbrella.read_text(encoding="utf-8"),
                )
            )

    groups: dict[str, str] = {}
    for path in sorted(include_dir.rglob("*.h")):
        name = path.relative_to(include_dir).as_posix()
        if path.stem in members:
            groups[name] = path.stem
            continue
        candidates = [group for group, names in members.items() if name in names]
        groups[name] = min(candidates, key=lambda group: (len(members[group]), group)) if candidates else "other"
    return groups


def collect_sections(include_dir: Path) -> list[dict[str, object]]:
    """One record per public header, in path order."""
    headers = sorted(include_dir.rglob("*.h"))
    if not headers:
        raise SystemExit(f"No .h files found under {include_dir}")

    # `include_dir` is <app>/include/common-qt, so the implementation root is
    # two levels up. One header maps to at most one same-named .cpp;
    # header-only umbrella headers simply have no source line.
    common_qt_root = include_dir.parent.parent
    sources_by_stem: dict[str, Path] = {}
    source_dir = common_qt_root / "src"
    if source_dir.is_dir():
        for source in sorted(source_dir.rglob("*.cpp")):
            sources_by_stem.setdefault(source.stem, source)

    groups = discover_groups(include_dir)
    sections: list[dict[str, object]] = []
    for path in headers:
        content = path.read_text(encoding="utf-8")
        name = path.relative_to(include_dir).as_posix()
        source = sources_by_stem.get(path.stem)
        sections.append(
            {
                "name": name,
                "stem": path.stem,
                "group": groups[name],
                "loc": len(content.splitlines()),
                "summary": first_doc_comment(content, path.stem),
                "source": source.relative_to(common_qt_root).as_posix() if source else "",
                "interface": clean_interface(content),
            }
        )
    return sections


def clip(text: str, limit: int = SUMMARY_LIMIT) -> str:
    """Keeps index rows to one screenful without cutting mid-word."""
    if len(text) <= limit:
        return text
    cut = text[:limit].rsplit(" ", 1)[0].rstrip(",.;:")
    return f"{cut} …"


def render_index(sections: list[dict[str, object]], shard_link: str) -> str:
    lines = [
        "# CommonQt API Reference",
        "",
        "> Auto-generated by `scripts/gen_api_docs.py`. Do not edit.",
        "> This file is an index. Read one shard under `api/`, not the whole directory.",
        "> Interface only: method bodies and uncommented private internals are stripped.",
        "",
        "| Header | Group | LOC | Summary |",
        "|---|---|---|---|",
    ]
    for section in sections:
        summary = clip(str(section["summary"])).replace("|", "\\|") or "—"
        lines.append(
            f"| [`{section['name']}`]({shard_link}/{section['stem']}.md) "
            f"| {section['group']} | {section['loc']} | {summary} |"
        )
    return "\n".join(lines).rstrip() + "\n"


def render_shard(section: dict[str, object], back_link: str) -> str:
    lines = [f"# `{section['name']}`", ""]
    meta = [f"Group: {section['group']}", f"{section['loc']} lines"]
    lines.append(f"> {' · '.join(meta)} · [back to index]({back_link})")
    lines.append("")
    if section["summary"]:
        lines.extend([f"> {section['summary']}", ""])
    if section["source"]:
        lines.extend([f"> Source: `{section['source']}`", ""])
    if section["interface"]:
        lines.extend(["```cpp", str(section["interface"]), "```", ""])
    else:
        lines.extend(["> Header-only: no declarations of its own.", ""])
    return "\n".join(lines).rstrip() + "\n"


def render(include_dir: Path, output: Path, shard_dir: Path) -> dict[Path, str]:
    """Renders the index and every shard; the index is keyed by `output`."""
    sections = collect_sections(include_dir)

    by_stem: dict[str, list[str]] = {}
    for section in sections:
        by_stem.setdefault(str(section["stem"]), []).append(str(section["name"]))
    collisions = {stem: names for stem, names in by_stem.items() if len(names) > 1}
    if collisions:
        pairs = "; ".join(f"{stem}: {', '.join(names)}" for stem, names in sorted(collisions.items()))
        raise SystemExit(f"error: header stems collide, shard names would clash: {pairs}")

    shard_link = Path(os.path.relpath(shard_dir, output.parent)).as_posix()
    back_link = Path(os.path.relpath(output, shard_dir)).as_posix()

    files = {output: render_index(sections, shard_link)}
    for section in sections:
        files[shard_dir / f"{section['stem']}.md"] = render_shard(section, back_link)
    return files


def main() -> int:
    # This script lives in <package>/scripts, so its parent is the package root
    # both in this repository and in an extracted common-qt checkout.
    repo_root = Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(
        description="Extract a concise C++/Qt API Markdown digest for LLM context."
    )
    parser.add_argument(
        "--include-dir",
        type=Path,
        default=repo_root / "include" / "common-qt",
        help="root folder of public headers",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=repo_root / "API.md",
        help="index Markdown file; shards live in --shard-dir",
    )
    parser.add_argument(
        "--shard-dir",
        type=Path,
        default=None,
        help="per-header shards (default: <output dir>/api)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="fail when the index or a shard is missing, stale or orphaned",
    )
    args = parser.parse_args()

    include_dir = args.include_dir.resolve()
    if not include_dir.is_dir():
        print(f"error: include directory not found: {include_dir}", file=sys.stderr)
        return 1

    output = args.output.resolve()
    shard_dir = args.shard_dir.resolve() if args.shard_dir else output.parent / SHARD_DIR_NAME
    files = render(include_dir, output, shard_dir)
    shards = {path: text for path, text in files.items() if path != output}

    if args.check:
        # A fresh checkout that never ran the target has no api/ directory: the
        # index is still verifiable, the shards are not.
        verify = files.items() if shard_dir.is_dir() else [(output, files[output])]
        problems = [
            path
            for path, text in verify
            if not path.exists() or path.read_text(encoding="utf-8") != text
        ]
        known = set(files)
        # The shards are generated on demand and gitignored: a fresh checkout
        # has no api/ directory to verify until the target has run once.
        stale = sorted(path for path in shard_dir.glob("*.md") if path not in known) if shard_dir.is_dir() else []
        if problems or stale:
            for path in problems:
                print(f"error: {path} is out of date", file=sys.stderr)
            for path in stale:
                print(f"error: {path} has no matching header (stale shard)", file=sys.stderr)
            print("run `make docs`", file=sys.stderr)
            return 1
        generated = " and shards" if shard_dir.is_dir() else " (shards not generated)"
        print(f"ok: {output.name} is up to date{generated}")
        return 0

    for path, text in files.items():
        # Atomic replace: concurrent builds may regenerate these files, and a
        # reader must never see a half-written digest.
        if path.exists() and path.read_text(encoding="utf-8") == text:
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        temporary = path.with_name(path.name + f".tmp.{os.getpid()}")
        temporary.write_text(text, encoding="utf-8")
        os.replace(temporary, path)

    for path in sorted(shard_dir.glob("*.md")) if shard_dir.is_dir() else []:
        if path not in files:
            path.unlink()
            print(f"Removed stale shard {path}")

    print(f"Generated {output} (index) and {len(shards)} shard(s) in {shard_dir}.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
