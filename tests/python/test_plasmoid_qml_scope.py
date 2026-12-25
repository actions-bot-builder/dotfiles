"""Guards against plasmoid QML regressions that crash plasmashell."""

import re
from pathlib import Path

import pytest

REPO_ROOT = Path(__file__).resolve().parents[2]
PLASMOID_ROOT = REPO_ROOT / "plasmoids"
REPRESENTATION_PROPERTIES = ("fullRepresentation", "compactRepresentation", "toolTipItem")


def strip_comments(text):
    """Remove QML comments while keeping strings and line structure."""
    result = []
    index = 0
    quote = None
    while index < len(text):
        char = text[index]
        following = text[index + 1] if index + 1 < len(text) else ""
        if quote is not None:
            result.append(char)
            if char == "\\" and index + 1 < len(text):
                result.append(following)
                index += 2
                continue
            if char == quote:
                quote = None
            index += 1
            continue
        if char in ('"', "'"):
            quote = char
            result.append(char)
            index += 1
            continue
        if char == "/" and following == "/":
            while index < len(text) and text[index] != "\n":
                index += 1
            continue
        if char == "/" and following == "*":
            index += 2
            while index + 1 < len(text) and not (text[index] == "*" and text[index + 1] == "/"):
                result.append("\n" if text[index] == "\n" else " ")
                index += 1
            index += 2
            continue
        result.append(char)
        index += 1
    return "".join(result)


def main_qml_files():
    return sorted(
        path
        for path in PLASMOID_ROOT.glob("*/contents/ui/main.qml")
        if path.is_file() and not path.is_symlink() and path.parents[2].is_dir()
    )


def package_ui_files(main_qml):
    return sorted(main_qml.parent.rglob("*.qml"))


def line_depths(text):
    """Return (line, brace depth before the line, leading spaces) tuples."""
    rows = []
    depth = 0
    for line in text.splitlines():
        rows.append((line, depth, len(line) - len(line.lstrip(" "))))
        cleaned = re.sub(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'', "", line)
        depth += cleaned.count("{") - cleaned.count("}")
    return rows


def nested_representation_ids(main_qml):
    """Find ids declared inside representation blocks of main.qml."""
    text = strip_comments(main_qml.read_text(encoding="utf-8"))
    rows = line_depths(text)
    ids = set()
    inside = False
    for line, depth, _indent in rows:
        if depth == 1 and re.match(
            r"\s*(?:" + "|".join(REPRESENTATION_PROPERTIES) + r")\s*:", line
        ):
            inside = True
        if inside and depth >= 2:
            match = re.match(r"\s*id\s*:\s*([A-Za-z_][A-Za-z0-9_]*)", line)
            if match:
                ids.add(match.group(1))
        if inside and depth <= 1 and not re.match(
            r"\s*(?:" + "|".join(REPRESENTATION_PROPERTIES) + r")\s*:", line
        ):
            inside = False
    return ids


@pytest.mark.parametrize(
    "main_qml", main_qml_files(), ids=lambda path: path.parents[2].name
)
def test_plasmoid_aliases_target_existing_ids(main_qml: Path) -> None:
    text = strip_comments(main_qml.read_text(encoding="utf-8"))
    ids = set(re.findall(r"\bid\s*:\s*([A-Za-z_][A-Za-z0-9_]*)", text))
    aliases = re.findall(
        r"\bproperty\s+alias\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*"
        r"([A-Za-z_][A-Za-z0-9_]*)",
        text,
    )
    for alias, target in aliases:
        assert target in ids, f"{main_qml}: alias {alias} targets missing id {target}"


@pytest.mark.parametrize(
    "main_qml", main_qml_files(), ids=lambda path: path.parents[2].name
)
def test_renamed_impl_ids_keep_public_alias_used_by_children(main_qml: Path) -> None:
    text = strip_comments(main_qml.read_text(encoding="utf-8"))
    ids = set(re.findall(r"\bid\s*:\s*([A-Za-z_][A-Za-z0-9_]*)", text))
    aliases = dict(
        re.findall(
            r"\bproperty\s+alias\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*"
            r"([A-Za-z_][A-Za-z0-9_]*)",
            text,
        )
    )
    properties = set(
        re.findall(
            r"\b(?:readonly\s+)?property\s+(?:alias\s+)?[\w.]+\s+"
            r"([A-Za-z_][A-Za-z0-9_]*)\s*:",
            text,
        )
    )
    children = {
        path: strip_comments(path.read_text(encoding="utf-8"))
        for path in package_ui_files(main_qml)
        if path != main_qml
    }
    for impl_id in sorted(identifier for identifier in ids if identifier.endswith("Impl")):
        base = impl_id[: -len("Impl")]
        if not any(re.search(rf"\b{re.escape(base)}\b", body) for body in children.values()):
            continue
        assert base in properties, (
            f"{main_qml}: child QML uses {base}, but root id {impl_id} "
            f"does not expose a {base} alias/property"
        )
        if base in aliases:
            assert aliases[base] == impl_id


@pytest.mark.parametrize(
    "main_qml", main_qml_files(), ids=lambda path: path.parents[2].name
)
def test_root_properties_do_not_reference_representation_scoped_ids(main_qml: Path) -> None:
    nested_ids = nested_representation_ids(main_qml)
    if not nested_ids:
        return
    text = strip_comments(main_qml.read_text(encoding="utf-8"))
    rows = line_depths(text)
    for index, (line, depth, indent) in enumerate(rows):
        if depth != 1 or not re.match(r"\s*(?:readonly\s+)?property\b", line):
            continue
        declaration = [line]
        following = index + 1
        while following < len(rows):
            next_line, next_depth, next_indent = rows[following]
            if next_line.strip() and next_depth <= 1 and next_indent <= indent:
                break
            declaration.append(next_line)
            following += 1
        body = "\n".join(declaration)
        for identifier in nested_ids:
            assert not re.search(rf"\b{re.escape(identifier)}\b", body), (
                f"{main_qml}: root property references representation-scoped id "
                f"{identifier!r}:\n{body}"
            )
