import unittest
from pathlib import Path


PACKAGE_ROOT = Path(__file__).resolve().parents[1]


class SharedUiImportTests(unittest.TestCase):
    def test_widget_imports_the_installed_module(self):
        imports = [line.strip() for path in (PACKAGE_ROOT / "contents/ui").rglob("*.qml")
                   for line in path.read_text().splitlines() if line.strip().startswith("import ")
                   and " as UI" in line]
        self.assertTrue(imports)
        self.assertEqual(set(imports), {"import CommonUi 1.0 as UI"})

    def test_package_has_no_copied_common_ui_theme(self):
        self.assertFalse((PACKAGE_ROOT / "contents" / "ui" / "theme").exists())
        self.assertFalse((PACKAGE_ROOT / "sync-theme.sh").exists())


if __name__ == "__main__":
    unittest.main()
