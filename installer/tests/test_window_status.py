from __future__ import annotations

import os
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import Qt
from PySide6.QtNetwork import QNetworkReply
from PySide6.QtWidgets import QApplication, QLabel

from commonui_installer.main import InstallerWindow, parse_args


APPS_ROOT = Path(__file__).resolve().parents[2]


class InstallerWindowStatusTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.application = QApplication.instance() or QApplication([])

    def test_empty_paths_show_global_warning_and_unverified_releases(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch.dict(
            os.environ,
            {
                "DOTFILES_PRIVATE_REPO": "",
                "DOTFILES_SYNC_REPO": "",
                "ZETTELKASTEN_DIR": "",
            },
        ):
            root = Path(temporary)
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                status = window.environment_status.text()
                self.assertIn("Environment not ready", status)
                for variable in (
                    "DOTFILES_PRIVATE_REPO",
                    "DOTFILES_SYNC_REPO",
                    "ZETTELKASTEN_DIR",
                ):
                    self.assertIn(variable, status)

                row_by_id = {
                    window.table.item(row, 0).data(Qt.ItemDataRole.UserRole): row
                    for row in range(window.table.rowCount())
                }
                notes_row = row_by_id["zettelkasten-app"]
                self.assertIn("ZETTELKASTEN_DIR", window.table.item(notes_row, 5).text())
                audio_row = row_by_id["audio-editor"]
                self.assertEqual(window.table.item(audio_row, 5).text(), "Ready")
                self.assertEqual(window.table.item(audio_row, 1).text(), "Unavailable")
                self.assertEqual(window.table.item(audio_row, 4).text(), "Unverified")
            finally:
                window.close()

    def test_existing_paths_change_global_status_to_ready(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch.dict(
            os.environ,
            {
                "DOTFILES_PRIVATE_REPO": "",
                "DOTFILES_SYNC_REPO": "",
                "ZETTELKASTEN_DIR": "",
            },
        ):
            root = Path(temporary)
            paths = [root / "dotfiles", root / "dotfiles-sync", root / "notes"]
            for path in paths:
                path.mkdir()
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                window.private_path.setText(str(paths[0]))
                window.sync_path.setText(str(paths[1]))
                window.zettelkasten_path.setText(str(paths[2]))
                self.assertEqual(
                    window.environment_status.text(),
                    "Environment ready: all configured paths exist.",
                )
            finally:
                window.close()

    def test_install_action_requires_a_verified_release_for_the_selected_cpu(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch(
            "commonui_installer.main.shutil.which", return_value="/usr/bin/gh"
        ):
            root = Path(temporary)
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                row = next(
                    index
                    for index in range(window.table.rowCount())
                    if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole)
                    == "audio-editor"
                )
                button = window.table.cellWidget(row, 6)
                self.assertFalse(button.isEnabled())

                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = {"audio-editor": {window.cpu_combo.currentText()}}
                window.refresh_rows()
                self.assertTrue(window.table.cellWidget(row, 6).isEnabled())

                window.available_release_cpus = {"audio-editor": {"different-cpu"}}
                window.refresh_rows()
                self.assertFalse(window.table.cellWidget(row, 6).isEnabled())
                self.assertEqual(window.table.item(row, 1).text(), "Unavailable")
            finally:
                window.close()

    def test_release_asset_check_uses_qt_header_name_and_exposes_errors(self) -> None:
        class Reply:
            requested_header: str | None = None

            def attribute(self, _attribute: object) -> int:
                return 200

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return b"[]"

            def rawHeader(self, header_name: str) -> bytes:
                if not isinstance(header_name, str):
                    raise TypeError("rawHeader expects a string header name")
                self.requested_header = header_name
                return b""

            def deleteLater(self) -> None:
                pass

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                window.release_checking = True
                reply = Reply()
                window._latest_release_assets_finished(reply)  # noqa: SLF001

                self.assertEqual(reply.requested_header, "Link")
                self.assertTrue(window.release_assets_verified)
                self.assertFalse(window.release_checking)
                self.assertEqual(window.release_check_error, "")

                window.release_check_error = "GitHub did not return the published release assets"
                window.refresh_rows()
                self.assertEqual(window.statusBar().toolTip(), window.release_check_error)
            finally:
                window.close()

    def test_release_test_status_links_to_the_workflow_run(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                window.release_test_statuses = {
                    "audio-editor": {
                        "result": "failure",
                        "url": "https://github.com/actions-bot-builder/dotfiles/actions/runs/123",
                    }
                }
                window.refresh_rows()
                row = next(
                    index
                    for index in range(window.table.rowCount())
                    if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole)
                    == "audio-editor"
                )
                tests_link = window.table.cellWidget(row, 7)
                self.assertIsInstance(tests_link, QLabel)
                self.assertIn("Failed", tests_link.text())
                self.assertIn("actions/runs/123", tests_link.text())
                self.assertTrue(tests_link.openExternalLinks())
            finally:
                window.close()

    def test_requested_app_is_selected_for_release_management(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
                initial_app_id="mymedia",
            )
            try:
                selected_rows = window.table.selectionModel().selectedRows()
                self.assertEqual(len(selected_rows), 1)
                self.assertEqual(
                    window.table.item(selected_rows[0].row(), 0).data(Qt.ItemDataRole.UserRole),
                    "mymedia",
                )
                window.refresh_rows()
                self.assertEqual(
                    window.table.item(window.table.currentRow(), 0).data(Qt.ItemDataRole.UserRole),
                    "mymedia",
                )
            finally:
                window.close()

    def test_command_line_can_request_an_app_selection(self) -> None:
        self.assertEqual(parse_args(["--app", "zettelkasten-app"]).app, "zettelkasten-app")


if __name__ == "__main__":
    unittest.main()
