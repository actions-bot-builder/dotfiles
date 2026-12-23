from __future__ import annotations

import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path


APP_DIR = Path(__file__).resolve().parents[1]
BUNDLER = APP_DIR / "scripts" / "bundle_runtime.py"


class RuntimeBundleTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temporary = tempfile.TemporaryDirectory(prefix="style-debugger-runtime-")
        self.root = Path(self.temporary.name)
        self.app_qml = self.root / "app-qml"
        self.common_qml = self.root / "common-ui-qml"
        self.common_native = self.root / "common-ui-native" / "CommonUi"
        self.watchers = self.root / "watchers" / "Watchers"
        self.archive = self.root / "runtime.zip"

        self._file(self.app_qml / "Main.qml", "import CommonUi\n")
        self._file(self.common_qml / "qmldir", "module CommonUi\n")
        for module, plugin in (
            ("Helpers", "libcommonui_helpers.so"),
            ("ThemeBridge", "libcommonui_theme_bridge.so"),
        ):
            self._file(self.common_native / module / "qmldir", f"plugin {module}\n")
            self._file(self.common_native / module / plugin, "synthetic plugin")
        self._file(self.watchers / "Native" / "qmldir", "plugin watchersnativeplugin\n")
        self._file(self.watchers / "Native" / "libwatchersnativeplugin.so", "synthetic plugin")

    def tearDown(self) -> None:
        self.temporary.cleanup()

    @staticmethod
    def _file(path: Path, contents: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(contents, encoding="utf-8")

    def _run_bundler(self) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [
                sys.executable,
                str(BUNDLER),
                "--output",
                str(self.archive),
                "--app-qml",
                str(self.app_qml),
                "--common-ui-qml",
                str(self.common_qml),
                "--common-ui-native-module",
                str(self.common_native),
                "--watchers-module",
                str(self.watchers),
            ],
            capture_output=True,
            text=True,
            check=False,
        )

    def test_bundles_qml_and_all_native_modules_at_import_paths(self) -> None:
        result = self._run_bundler()
        self.assertEqual(result.returncode, 0, result.stderr)

        with zipfile.ZipFile(self.archive) as archive:
            names = set(archive.namelist())
        self.assertIn("CommonUi/qmldir", names)
        self.assertIn("CommonUi/Helpers/libcommonui_helpers.so", names)
        self.assertIn("CommonUi/ThemeBridge/libcommonui_theme_bridge.so", names)
        self.assertIn("Watchers/Native/libwatchersnativeplugin.so", names)

    def test_fails_when_a_native_qml_module_is_missing(self) -> None:
        (self.common_native / "Helpers" / "libcommonui_helpers.so").unlink()

        result = self._run_bundler()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("CommonUi/Helpers/libcommonui_helpers.so", result.stderr)


if __name__ == "__main__":
    unittest.main()
