from __future__ import annotations

import json
import os
import tempfile
import unittest
from pathlib import Path
from typing import Callable
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import QProcess, Qt
from PySide6.QtNetwork import QNetworkReply
from PySide6.QtWidgets import QApplication, QLabel, QPushButton

from commonui_installer import model
from commonui_installer.main import InstallerWindow, parse_args


APPS_ROOT = Path(__file__).resolve().parents[2]


class InstallerWindowStatusTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.application = QApplication.instance() or QApplication([])

    def test_release_refresh_controls_have_outer_margins(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                controls = window.centralWidget().layout().itemAt(0).layout()
                margins = controls.contentsMargins()
                self.assertEqual((margins.left(), margins.top(), margins.right(), margins.bottom()), (8, 4, 8, 4))
                self.assertEqual(controls.spacing(), 8)
            finally:
                window.close()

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

    def test_bulk_buttons_select_only_missing_and_outdated_apps(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch(
            "commonui_installer.main.shutil.which", return_value="/usr/bin/gh"
        ):
            root = Path(temporary)
            data_home = root / "data"
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=data_home,
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                app_ids = [component["id"] for component in window.applications]
                self.assertGreaterEqual(len(app_ids), 5)
                selected_cpu = window.cpu_combo.currentText()
                other_cpu = next(cpu for cpu in window.cpus if cpu != selected_cpu)
                by_id = {component["id"]: component for component in window.applications}
                installed = {
                    app_ids[0]: {
                        "version": by_id[app_ids[0]]["version"],
                        "cpu": selected_cpu,
                        "repo": window.repo,
                    },
                    app_ids[1]: {
                        "version": "v0.0.0",
                        "cpu": selected_cpu,
                        "repo": window.repo,
                    },
                    app_ids[2]: {
                        "version": by_id[app_ids[2]]["version"],
                        "cpu": other_cpu,
                        "repo": window.repo,
                    },
                    app_ids[3]: {
                        "version": by_id[app_ids[3]]["version"],
                        "cpu": selected_cpu,
                        "repo": "another/repo",
                    },
                }
                state_path = model.installed_state_path(data_home)
                state_path.parent.mkdir(parents=True, exist_ok=True)
                state_path.write_text(json.dumps(installed), encoding="utf-8")

                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = {
                    app_id: {selected_cpu} for app_id in app_ids
                }
                window.refresh_rows()

                self.assertEqual(window._bulk_action_app_ids("install"), app_ids[4:])
                self.assertEqual(window._bulk_action_app_ids("update"), app_ids[1:4])
                self.assertTrue(window.install_all_button.isEnabled())
                self.assertTrue(window.update_all_button.isEnabled())
                self.assertIn("3 installed apps", window.update_all_button.toolTip())

                window.available_release_cpus.pop(app_ids[1])
                window.refresh_rows()
                self.assertEqual(window._bulk_action_app_ids("update"), app_ids[2:4])
            finally:
                window.close()

    def test_bulk_install_runs_serially_and_continues_after_an_app_fails(self) -> None:
        class Signal:
            def __init__(self) -> None:
                self.callbacks: list[Callable[..., None]] = []

            def connect(self, callback: Callable[..., None]) -> None:
                self.callbacks.append(callback)

            def emit(self, *args: object) -> None:
                for callback in self.callbacks:
                    callback(*args)

        class FakeProcess:
            started: list[tuple[str, ...]] = []
            ExitStatus = QProcess.ExitStatus
            ProcessError = QProcess.ProcessError

            def __init__(self, _parent: object) -> None:
                self.finished = Signal()
                self.errorOccurred = Signal()
                self.program = ""
                self.arguments: list[str] = []

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def start(self) -> None:
                self.started.append((self.program, *self.arguments))

            def deleteLater(self) -> None:
                pass

        with tempfile.TemporaryDirectory() as temporary, patch(
            "commonui_installer.main.shutil.which", return_value="/usr/bin/gh"
        ), patch("commonui_installer.main.QProcess", FakeProcess), patch(
            "commonui_installer.main.model.ReleaseBackend"
        ) as backend_type, patch(
            "commonui_installer.main.model.restart_services_for_installs",
            return_value="No app services need restarting.",
        ) as restart_services:
            root = Path(temporary)
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                FakeProcess.started.clear()
                selected_cpu = window.cpu_combo.currentText()
                first, second = [component["id"] for component in window.applications[:2]]
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = {
                    first: {selected_cpu},
                    second: {selected_cpu},
                }
                backend_type.return_value.command.side_effect = lambda app_id, _cpu: [
                    "python",
                    app_id,
                ]
                with patch.object(window, "sync_desktop_entries", return_value=[]):
                    window._start_install_queue([first, second], "Test install queue")
                    self.assertEqual(FakeProcess.started, [("python", first)])
                    self.assertFalse(window.install_all_button.isEnabled())

                    window.install_process.finished.emit(
                        0, QProcess.ExitStatus.NormalExit
                    )
                    self.assertEqual(
                        FakeProcess.started,
                        [("python", first), ("python", second)],
                    )
                    window.install_process.finished.emit(
                        1, QProcess.ExitStatus.NormalExit
                    )

                self.assertIsNone(window.install_process)
                self.assertEqual(window.install_queue, [])
                self.assertIn("Installed 1 of 2 apps", window.statusBar().currentMessage())
                self.assertIn(second, window.statusBar().currentMessage())
                restart_services.assert_called_once_with([first], window.manifest)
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

    def test_latest_release_prefers_current_manifest_version_over_older_release(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest_path = root / "release-components.json"
            manifest_path.write_text(
                json.dumps(
                    {
                        "schema_version": 1,
                        "tag_format": "{component}-v0.0.{sequence}",
                        "cpu_targets": {"native": {}, "intel13": {}},
                        "components": [
                            {
                                "id": "sample-app",
                                "name": "Sample App",
                                "version": "v0.0.3",
                                "release": True,
                                "install": "binary",
                                "artifact": "{app}/sample-app",
                                "depends_on": [],
                            }
                        ],
                    }
                ),
                encoding="utf-8",
            )
            data_home = root / "data"
            state_path = model.installed_state_path(data_home)
            state_path.parent.mkdir(parents=True, exist_ok=True)
            state_path.write_text(
                json.dumps(
                    {
                        "sample-app": {
                            "version": "v0.0.1",
                            "cpu": "intel13",
                            "repo": "actions-bot-builder/dotfiles",
                        }
                    }
                ),
                encoding="utf-8",
            )
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=data_home,
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                manifest_path=manifest_path,
                check_remote=False,
            )
            try:
                row = 0
                asset = {"name": "sample-app-intel13-sample-app", "state": "uploaded"}
                releases = [
                    {"tag_name": "sample-app-v0.0.2", "draft": False, "assets": [asset]},
                    {"tag_name": "sample-app-v0.0.3", "draft": False, "assets": [asset]},
                ]
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = model.decode_github_releases_response(
                    json.dumps(releases).encode(), window.manifest
                )
                window.refresh_rows()
                self.assertEqual(window.table.item(row, 1).text(), "v0.0.3")
                self.assertEqual(window.table.item(row, 2).text(), "v0.0.1")
                self.assertEqual(window.table.item(row, 4).text(), "Update available")

                releases[1]["assets"] = []
                window.available_release_cpus = model.decode_github_releases_response(
                    json.dumps(releases).encode(), window.manifest
                )
                window.refresh_rows()
                self.assertEqual(window.table.item(row, 1).text(), "Unavailable")
                self.assertEqual(window.table.item(row, 4).text(), "Release unavailable")
            finally:
                window.close()

    def test_selected_cpu_without_published_releases_shows_callout(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                callout = window.findChild(QLabel, "cpuTargetCallout")
                self.assertIsNotNone(callout)
                selected_cpu = window.cpu_combo.currentText()
                app_ids = [component["id"] for component in window.applications]
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = {
                    app_id: {"different-cpu"} for app_id in app_ids
                }
                window.refresh_rows()
                self.assertIn(selected_cpu, callout.text())
                self.assertIn("not available", callout.text())
                self.assertFalse(callout.isHidden())

                window.available_release_cpus = {
                    app_id: {selected_cpu} for app_id in app_ids
                }
                window.refresh_rows()
                self.assertEqual(callout.text(), "")
                self.assertTrue(callout.isHidden())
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

    def test_setup_plasmoids_button_links_widgets_into_data_home(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch.dict(
            os.environ,
            {"XDG_CONFIG_HOME": str(Path(temporary) / "config")},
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
                button = window.findChild(QPushButton, "setupPlasmoidsButton")
                self.assertIsNotNone(button)
                button.click()
                self.assertIn("Plasma widgets", window.statusBar().currentMessage())
                link = (
                    root
                    / "data"
                    / "plasma"
                    / "plasmoids"
                    / "org.commonui.musicplayer-control"
                )
                self.assertTrue(link.is_symlink())
                self.assertEqual(
                    link.resolve(),
                    (
                        APPS_ROOT
                        / "musicplayer/plasmoids/org.commonui.musicplayer-control"
                    ).resolve(),
                )
            finally:
                window.close()

    def test_command_line_can_request_an_app_selection(self) -> None:
        self.assertEqual(parse_args(["--app", "zettelkasten-app"]).app, "zettelkasten-app")


if __name__ == "__main__":
    unittest.main()
