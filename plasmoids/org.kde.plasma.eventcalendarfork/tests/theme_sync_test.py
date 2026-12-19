import os
import subprocess
import tempfile
import unittest
from pathlib import Path


PACKAGE_ROOT = Path(__file__).resolve().parents[1]
APP_ROOT = PACKAGE_ROOT.parents[1]
SYNC_SCRIPT = PACKAGE_ROOT / "sync-theme.sh"
THEME_FILES = (
    "Tokens.qml",
    "Theme.qml",
    "ThemeAliases.js",
    "Button.qml",
    "CheckBox.qml",
    "ComboBox.qml",
    "ScrollBar.qml",
    "TextArea.qml",
    "TextField.qml",
    "ToolTip.qml",
    "EditorUnderline.qml",
)


class ThemeSyncTests(unittest.TestCase):
    def test_install_copies_shared_theme_into_the_matching_plasmoid_id(self):
        with tempfile.TemporaryDirectory() as temporary:
            data_home = Path(temporary)
            environment = {
                **os.environ,
                "APP_ROOT": str(APP_ROOT),
                "XDG_DATA_HOME": str(data_home),
            }
            result = subprocess.run(
                [str(SYNC_SCRIPT), "--install"],
                check=False,
                capture_output=True,
                text=True,
                env=environment,
            )

            self.assertEqual(result.returncode, 0, result.stderr)
            installed_theme = (
                data_home
                / "plasma"
                / "plasmoids"
                / "org.kde.plasma.eventcalendarfork"
                / "contents"
                / "ui"
                / "theme"
            )
            source_theme = APP_ROOT / "libs" / "common-qt-qml" / "CommonUi"
            package_theme = PACKAGE_ROOT / "contents" / "ui" / "theme"
            for name in THEME_FILES:
                with self.subTest(file=name):
                    self.assertEqual(
                        (installed_theme / name).read_bytes(),
                        (source_theme / name).read_bytes(),
                    )
                    self.assertEqual(
                        (package_theme / name).read_bytes(),
                        (source_theme / name).read_bytes(),
                    )
            self.assertFalse(
                (
                    data_home
                    / "plasma"
                    / "plasmoids"
                    / "org.kde.plasma.eventcalendarforkfork"
                ).exists()
            )


if __name__ == "__main__":
    unittest.main()
