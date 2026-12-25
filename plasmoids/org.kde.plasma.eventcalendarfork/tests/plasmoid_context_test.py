"""Regression tests for the eventcalendar plasmoid's root QML context."""

import re
import unittest
from pathlib import Path

PLASMOID_ROOT = Path(__file__).resolve().parents[1]
UI_ROOT = PLASMOID_ROOT / "contents" / "ui"
MAIN_QML = UI_ROOT / "main.qml"


def strip_comments(text):
    """Remove QML line and block comments while preserving string contents."""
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
                if text[index] == "\n":
                    result.append("\n")
                index += 1
            index += 2
            continue
        result.append(char)
        index += 1
    return "".join(result)


class PlasmoidContextTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.main_text = strip_comments(MAIN_QML.read_text(encoding="utf-8"))
        cls.ids = set(re.findall(r"\bid\s*:\s*([A-Za-z_][A-Za-z0-9_]*)", cls.main_text))
        cls.aliases = dict(
            re.findall(
                r"\bproperty\s+alias\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*"
                r"([A-Za-z_][A-Za-z0-9_]*)",
                cls.main_text,
            )
        )
        cls.root_properties = set(
            re.findall(r"\bproperty\s+(?:[\w.]+\s+)?([A-Za-z_][A-Za-z0-9_]*)\s*:", cls.main_text)
        )
        cls.properties = set(
            re.findall(
                r"\b(?:readonly\s+)?property\s+(?:alias\s+)?[\w.]+\s+"
                r"([A-Za-z_][A-Za-z0-9_]*)\s*:",
                cls.main_text,
            )
        )
        cls.child_texts = {
            path: strip_comments(path.read_text(encoding="utf-8"))
            for path in sorted(UI_ROOT.rglob("*.qml"))
            if path != MAIN_QML
        }

    def test_every_root_alias_targets_an_existing_id(self):
        for alias, target in self.aliases.items():
            with self.subTest(alias=alias, target=target):
                self.assertIn(target, self.ids)

    def test_time_model_alias_stays_exposed_to_child_qml(self):
        # b153aae renamed the root id to timeModelImpl without exposing the old
        # name, so every child QML file failed with "timeModel is not defined"
        # and plasmashell crash-looped at login.
        self.assertEqual(self.aliases.get("timeModel"), "timeModelImpl")
        self.assertEqual(self.aliases.get("eventModel"), "eventModelImpl")
        self.assertIn("timeModel", self.properties)
        self.assertIn("timeModel", self.aliases)
        for path, text in self.child_texts.items():
            if re.search(r"\btimeModel\b", text):
                self.assertIn("timeModel", self.root_properties, str(path))

    def test_impl_ids_keep_their_public_alias_when_children_use_it(self):
        impl_ids = {identifier for identifier in self.ids if identifier.endswith("Impl")}
        for impl_id in impl_ids:
            base = impl_id[: -len("Impl")]
            referenced = [
                path
                for path, text in self.child_texts.items()
                if re.search(rf"\b{re.escape(base)}\b", text)
            ]
            if not referenced:
                continue
            with self.subTest(identifier=impl_id):
                self.assertIn(base, self.properties)
                if base in self.aliases:
                    self.assertEqual(self.aliases[base], impl_id)
                self.assertIn(base, self.root_properties)


if __name__ == "__main__":
    unittest.main()
