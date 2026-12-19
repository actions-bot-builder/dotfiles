import unittest
from pathlib import Path


PACKAGE_ROOT = Path(__file__).resolve().parents[1]
PLASMOIDS_ROOT = PACKAGE_ROOT.parent
COMMON_UI_LINK = PLASMOIDS_ROOT / "common-ui"


class SharedUiImportTests(unittest.TestCase):
    def test_widget_imports_resolve_through_the_shared_module_link(self):
        qml_root = PACKAGE_ROOT / "contents" / "ui"
        imports = []
        for path in qml_root.rglob("*.qml"):
            for line in path.read_text(encoding="utf-8").splitlines():
                if 'import "' not in line or " as UI" not in line:
                    continue
                import_path = line.split('import "', 1)[1].split('"', 1)[0]
                imports.append((path, import_path))

        self.assertTrue(imports, "Event Calendar should use shared CommonUi controls")
        for path, import_path in imports:
            with self.subTest(path=path.relative_to(PACKAGE_ROOT)):
                self.assertEqual(
                    (path.parent / import_path).resolve(),
                    COMMON_UI_LINK.resolve(),
                )

    def test_package_has_no_copied_common_ui_theme(self):
        self.assertFalse((PACKAGE_ROOT / "contents" / "ui" / "theme").exists())
        self.assertFalse((PACKAGE_ROOT / "sync-theme.sh").exists())


if __name__ == "__main__":
    unittest.main()
