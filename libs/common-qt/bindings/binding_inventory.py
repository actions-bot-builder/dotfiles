#!/usr/bin/env python3
"""Derive Shiboken's CMake inputs from the selected XML typesystem."""
import argparse
from pathlib import Path
import xml.etree.ElementTree as ET


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("typesystem", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--without-syntax-highlighting", action="store_true")
    args = parser.parse_args()
    root = args.typesystem.parent
    tree = ET.parse(args.typesystem)
    namespace = tree.find("namespace-type")
    if namespace is None:
        parser.exit(1, f"{args.typesystem}: missing CommonUi namespace-type\n")
    typesystem = args.typesystem
    if args.without_syntax_highlighting:
        adapter = namespace.find("./object-type[@name='SyntaxHighlighterAdapter']")
        if adapter is None:
            parser.exit(1, f"{args.typesystem}: missing optional SyntaxHighlighterAdapter\n")
        namespace.remove(adapter)
        typesystem = args.output.with_name("typesystem_commonui.xml")
        tree.write(typesystem, encoding="utf-8", xml_declaration=True)

    # These inputs are required for declarations consumed indirectly by the
    # adapters. Nested wrapper outputs are emitted by Shiboken automatically.
    headers = {
        root / "../include/common-qt" / name
        for name in ("clipboard.h", "context_menu.h", "color_picker.h", "model_utils.h")
    }
    headers.update(root / name for name in ("python_adapters.h", "python_gallery_support.h"))
    for entry in tree.iter("include"):
        name = entry.attrib["file-name"]
        if name.startswith("common-qt/"):
            headers.add(root / "../include" / name)

    def wrapper_types(element, prefix):
        for child in element:
            if child.tag in {"object-type", "value-type"}:
                name = prefix + "_" + child.attrib["name"].replace("::", "_").lower()
                yield name
                yield from wrapper_types(child, name)

    types = set(wrapper_types(namespace, namespace.attrib["name"].lower()))

    paths = "\n".join(f'    "{path.as_posix()}"' for path in sorted(headers))
    wrappers = "\n".join(f"    {name}" for name in sorted(types))
    content = (f'set(commonui_typesystem "{typesystem.as_posix()}")\n'
               f"set(commonui_headers\n{paths}\n)\nset(commonui_types\n{wrappers}\n)\n")
    if not args.output.exists() or args.output.read_text() != content:
        args.output.write_text(content)


if __name__ == "__main__":
    main()
