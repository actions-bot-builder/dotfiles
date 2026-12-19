from __future__ import annotations

import base64
import io
import json
import os
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from pathlib import Path
from typing import Callable
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import QProcess, QUrl, Qt
from PySide6.QtNetwork import QNetworkReply
from PySide6.QtWidgets import QApplication, QLabel, QPlainTextEdit, QPushButton

from commonui_installer.installer_logging import InstallerLog
from commonui_installer import model, self_update
from commonui_installer.main import InstallerSingleInstance, InstallerWindow, installer_icon, parse_args


APPS_ROOT = Path(__file__).resolve().parents[2]


class _FakeNetworkReply:
    def property(self, _name: str) -> None:
        return None

    def url(self) -> QUrl:
        return QUrl("https://api.github.com/repos/actions-bot-builder/dotfiles/releases")

    def rawHeader(self, _name: str) -> bytes:
        return b""


class InstallerWindowStatusTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls) -> None:
        cls.application = QApplication.instance() or QApplication([])

    def test_installer_has_a_custom_icon(self) -> None:
        self.assertFalse(installer_icon().isNull())

    def test_installer_log_writes_to_stdout_and_private_file(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "installer.log"
            output = io.StringIO()
            log = InstallerLog(path, stdout=output)

            log.write("error", "install failed\nrelease helper stderr")

            contents = path.read_text(encoding="utf-8")
            self.assertIn("ERROR", contents)
            self.assertIn("install failed", contents)
            self.assertIn("release helper stderr", contents)
            self.assertEqual(contents, output.getvalue())
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o600)

    def test_logs_button_shows_full_log_and_updates_while_open(self) -> None:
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
                window._log("INFO", "first log entry")
                window._log("ERROR", "captured command error")
                with patch("commonui_installer.main.QDialog.exec", return_value=0):
                    window.show_logs()

                viewer = window.findChild(QPlainTextEdit, "installerLogsText")
                self.assertIsNotNone(viewer)
                self.assertIn("first log entry", viewer.toPlainText())
                self.assertIn("captured command error", viewer.toPlainText())
                self.assertIsNotNone(window.findChild(QPushButton, "installerLogsButton"))

                window._log("PROCESS", "musicplayer install stderr: later output")
                self.assertIn("later output", viewer.toPlainText())
            finally:
                window.close()

    def test_second_launch_activates_the_primary_and_lock_can_be_reacquired(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            kwargs = {
                "server_name": f"commonui-installer-test-{os.getpid()}",
                "lock_path": root / "installer.lock",
            }
            primary = InstallerSingleInstance(**kwargs)
            try:
                self.assertTrue(primary.is_primary)
                activated: list[str | None] = []
                primary.set_activation_handler(activated.append)
                secondary = InstallerSingleInstance(**kwargs)
                self.assertFalse(secondary.is_primary)
                script = """
import sys
from pathlib import Path
from commonui_installer.main import InstallerSingleInstance
instance = InstallerSingleInstance(server_name=sys.argv[1], lock_path=Path(sys.argv[2]))
if instance.is_primary or not instance.notify_existing(sys.argv[3]):
    raise SystemExit(1)
"""
                notifier = subprocess.Popen(
                    [
                        sys.executable,
                        "-c",
                        script,
                        kwargs["server_name"],
                        str(kwargs["lock_path"]),
                        "mymedia",
                    ],
                    env=os.environ.copy(),
                )
                while notifier.poll() is None:
                    self.application.processEvents()
                    time.sleep(0.01)
                self.application.processEvents()
                self.assertEqual(notifier.returncode, 0)
                self.assertEqual(activated, ["mymedia"])
            finally:
                primary.release()

            restarted = InstallerSingleInstance(**kwargs)
            try:
                self.assertTrue(restarted.is_primary)
            finally:
                restarted.release()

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

    def test_changed_installer_revision_starts_package_update(self) -> None:
        class Reply(_FakeNetworkReply):
            def __init__(self, revision: str) -> None:
                self.body = json.dumps({"sha": revision}).encode()

            def attribute(self, _attribute: object) -> int:
                return 200

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return self.body

            def deleteLater(self) -> None:
                pass

        installed_revision = "a" * 40
        latest_revision = "b" * 40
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
                with patch(
                    "commonui_installer.main.self_update.installed_revision",
                    return_value=installed_revision,
                ), patch(
                    "commonui_installer.main.self_update.sdk_health_issue",
                    return_value=None,
                ) as sdk_health, patch.object(window, "_start_installer_update") as start_update:
                    window._installer_revision_finished(Reply(latest_revision))  # noqa: SLF001
                    start_update.assert_called_once_with(latest_revision)

                    start_update.reset_mock()
                    window._installer_revision_finished(Reply(installed_revision))  # noqa: SLF001
                    start_update.assert_not_called()
                    self.assertEqual(window.installer_update_status, "")

                    sdk_health.return_value = "CommonUI SDK QML runtime files are missing"
                    window._installer_revision_finished(Reply(installed_revision))
                    start_update.assert_called_once_with(installed_revision)

                    start_update.reset_mock()
                    sdk_health.return_value = (
                        "earlier QML import paths shadow the installed SDK"
                    )
                    window._installer_revision_finished(Reply(installed_revision))
                    start_update.assert_not_called()
                    self.assertIn("manual attention", window.installer_update_status)
            finally:
                window.close()

    def test_installer_update_progress_remains_visible_after_rows_refresh(self) -> None:
        class Signal:
            def connect(self, _callback: Callable[..., object]) -> None:
                pass

        class FakeProcess:
            last_started: FakeProcess | None = None

            def __init__(self, _parent: object) -> None:
                self.finished = Signal()
                self.errorOccurred = Signal()
                self.program = ""
                self.arguments: list[str] = []
                FakeProcess.last_started = self

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def start(self) -> None:
                pass

            def terminate(self) -> None:
                self.terminated = True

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
                with patch("commonui_installer.main.QProcess", FakeProcess):
                    window._start_installer_update("b" * 40)  # noqa: SLF001

                progress = (
                    "Updating the installer: preparing the CommonUI SDK and building. "
                    "A first SDK build may take several minutes; authorization may be requested."
                )
                self.assertFalse(window.centralWidget().isEnabled())
                self.assertFalse(window.installer_update_status_label.isHidden())
                self.assertFalse(window.cancel_installer_update_button.isHidden())
                self.assertTrue(window.cancel_installer_update_button.isEnabled())
                self.assertEqual(window.installer_update_status_label.text(), progress)
                self.assertEqual(window.statusBar().currentMessage(), progress)

                # The revision check refreshes rows immediately after starting
                # the child process. That refresh must not hide its progress.
                window.refresh_rows()
                self.assertEqual(window.statusBar().currentMessage(), progress)
                self.assertEqual(window.installer_update_status_label.text(), progress)

                window._update_installer_build_progress(  # noqa: SLF001
                    "STATUS: Building CommonUI SDK 0.0.5"
                )
                window._update_installer_build_progress(  # noqa: SLF001
                    "[90/234] Building CXX object commonui-style-objects"
                )
                self.assertEqual(
                    window.installer_update_status_label.text(),
                    "Building CommonUI SDK: 90/234 steps",
                )

                process = FakeProcess.last_started
                self.assertIsNotNone(process)
                window.cancel_installer_update_button.click()
                self.assertTrue(process.terminated)
                self.assertFalse(window.cancel_installer_update_button.isEnabled())
                self.assertEqual(window.cancel_installer_update_button.text(), "Cancelling…")
                window._finish_installer_update(  # noqa: SLF001
                    process,
                    "Installer update failed or was cancelled. The current installer remains open.",
                )
                self.assertTrue(window.centralWidget().isEnabled())
                self.assertTrue(window.cancel_installer_update_button.isHidden())
                self.assertTrue(window.cancel_installer_update_button.isEnabled())
                self.assertEqual(
                    window.installer_update_status_label.text(),
                    "Installer update failed or was cancelled. The current installer remains open.",
                )
                self.assertEqual(
                    window.statusBar().currentMessage(),
                    "Installer update failed or was cancelled. The current installer remains open.",
                )
            finally:
                window.close()

    def test_failed_installer_restart_keeps_the_current_window_open(self) -> None:
        class FakeProcess:
            ExitStatus = QProcess.ExitStatus
            ProcessError = QProcess.ProcessError

            def __init__(self, _parent: object) -> None:
                self.program = ""
                self.arguments: list[str] = []

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def startDetached(self) -> tuple[bool, int]:
                return False, 0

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
                process = FakeProcess(window)
                window.installer_update_process = process  # noqa: SLF001
                window.installer_update_in_progress = True
                with patch("commonui_installer.main.QProcess", FakeProcess):
                    window._installer_update_finished(  # noqa: SLF001
                        process, 0, QProcess.ExitStatus.NormalExit
                    )
                self.assertIsNone(window.installer_update_process)
                self.assertIn("could not be restarted", window.installer_update_status)
                self.assertTrue(window.centralWidget().isEnabled())
            finally:
                window.close()

    def test_successful_installer_restart_waits_for_this_window_to_exit(self) -> None:
        class FakeProcess:
            ExitStatus = QProcess.ExitStatus
            ProcessError = QProcess.ProcessError
            last_started: FakeProcess | None = None

            def __init__(self, _parent: object) -> None:
                self.program = ""
                self.arguments: list[str] = []
                FakeProcess.last_started = self

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def startDetached(self) -> tuple[bool, int]:
                return True, 1234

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
                restart_args=["--skip-release-check", "--app", "musicplayer"],
            )
            try:
                process = FakeProcess(window)
                window.installer_update_process = process  # noqa: SLF001
                with patch("commonui_installer.main.QProcess", FakeProcess), patch.object(
                    self_update, "process_start_time", return_value="98765"
                ), patch.object(window, "close") as close_window, patch(
                    "commonui_installer.main.QApplication.exit"
                ) as exit_application:
                    window._installer_update_finished(  # noqa: SLF001
                        process, 0, QProcess.ExitStatus.NormalExit
                    )

                restart = FakeProcess.last_started
                self.assertIsNotNone(restart)
                self.assertEqual(restart.program, sys.executable)
                self.assertEqual(
                    restart.arguments,
                    [
                        "-m",
                        "commonui_installer.self_update",
                        "--restart-after-pid",
                        str(os.getpid()),
                        "--restart-start-time",
                        "98765",
                        "--restart-arg=--skip-release-check",
                        "--restart-arg=--app",
                        "--restart-arg=musicplayer",
                    ],
                )
                close_window.assert_called_once_with()
                exit_application.assert_called_once_with(0)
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
                self.assertEqual(window.environment_status.text(), "")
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
                self.assertTrue(window.install_update_button.isEnabled())
                self.assertIn(
                    f"Install {len(app_ids[4:])} new apps and update 3 installed apps",
                    window.install_update_button.toolTip(),
                )

                window.available_release_cpus.pop(app_ids[1])
                window.refresh_rows()
                self.assertEqual(window._bulk_action_app_ids("update"), app_ids[2:4])
            finally:
                window.close()

    def test_table_orders_new_apps_then_updates_then_current_apps(self) -> None:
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
                app_ids = [component["id"] for component in window.applications]
                selected_cpu = window.cpu_combo.currentText()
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
                        "cpu": selected_cpu,
                        "repo": window.repo,
                    },
                }
                state_path = model.installed_state_path(window.data_home)
                state_path.parent.mkdir(parents=True, exist_ok=True)
                state_path.write_text(json.dumps(installed), encoding="utf-8")
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = {
                    app_id: {selected_cpu} for app_id in app_ids
                }
                window.refresh_rows()

                shown_ids = [
                    window.table.item(row, 0).data(Qt.ItemDataRole.UserRole)
                    for row in range(window.table.rowCount())
                ]
                self.assertEqual(
                    shown_ids,
                    [*app_ids[3:], app_ids[1], app_ids[0], app_ids[2]],
                )
            finally:
                window.close()

    def test_up_to_date_app_has_a_reinstall_action(self) -> None:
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
                component = window.applications[0]
                app_id = component["id"]
                selected_cpu = window.cpu_combo.currentText()
                state_path = model.installed_state_path(window.data_home)
                state_path.parent.mkdir(parents=True, exist_ok=True)
                state_path.write_text(
                    json.dumps({
                        app_id: {
                            "version": component["version"],
                            "cpu": selected_cpu,
                            "repo": window.repo,
                        }
                    }),
                    encoding="utf-8",
                )
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = {app_id: {selected_cpu}}
                window.refresh_rows()

                row = next(
                    index
                    for index in range(window.table.rowCount())
                    if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole) == app_id
                )
                action = window.table.cellWidget(row, 6)
                self.assertIsInstance(action, QPushButton)
                self.assertEqual(action.text(), "Reinstall")
                self.assertIn("current release", action.toolTip())
                with patch.object(window, "install_app") as install:
                    action.click()
                install.assert_called_once_with(app_id)
            finally:
                window.close()

    def test_combined_action_queues_missing_apps_and_updates_before_widget_setup(self) -> None:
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
                with patch.object(
                    window,
                    "_bulk_action_app_ids",
                    side_effect=lambda operation: {
                        "install": ["new-app"],
                        "update": ["old-app"],
                    }[operation],
                ), patch.object(window, "_start_install_queue") as start_queue:
                    window.install_update_apps_and_plasmoids()

                start_queue.assert_called_once_with(
                    ["new-app", "old-app"],
                    "Installing and updating apps",
                    setup_plasmoids_after=True,
                )
            finally:
                window.close()

    def test_combined_action_does_not_claim_unavailable_releases_are_up_to_date(self) -> None:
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
                with patch.object(window, "_release_actions_ready", return_value=True), patch.object(
                    window, "_setup_plasmoids_summary", return_value="Plasma widgets are up to date."
                ):
                    window.install_update_apps_and_plasmoids()

                message = window.statusBar().currentMessage()
                self.assertIn("No app installs or updates are available for this CPU", message)
                self.assertNotIn("All apps are up to date", message)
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
                self.readyReadStandardOutput = Signal()
                self.readyReadStandardError = Signal()
                self.stdout_buffer = bytearray()
                self.stderr_buffer = bytearray()
                self.program = ""
                self.arguments: list[str] = []

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def start(self) -> None:
                self.started.append((self.program, *self.arguments))

            def readAllStandardOutput(self) -> bytes:
                output = bytes(self.stdout_buffer)
                self.stdout_buffer.clear()
                return output

            def readAllStandardError(self) -> bytes:
                output = bytes(self.stderr_buffer)
                self.stderr_buffer.clear()
                return output

            def deleteLater(self) -> None:
                pass

        with tempfile.TemporaryDirectory() as temporary, patch(
            "commonui_installer.main.shutil.which", return_value="/usr/bin/gh"
        ), patch("commonui_installer.main.QProcess", FakeProcess), patch(
            "commonui_installer.main.model.ReleaseBackend"
        ) as backend_type:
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
                def prepare_command(
                    app_id: str, _cpu: str, _release_version: str | None = None
                ) -> list[str]:
                    return ["python", app_id]

                backend_type.return_value.command.side_effect = prepare_command
                with patch.object(
                    window,
                    "sync_desktop_entries",
                    return_value=[],
                ), patch.object(
                    window,
                    "_setup_plasmoids_summary",
                    return_value="Plasma widgets: up to date",
                ) as setup_widgets, patch.object(
                    window,
                    "_restart_installed_services",
                    return_value="No app services need restarting.",
                ) as restart_services:
                    window._start_install_queue(
                        [first, second],
                        "Test install queue",
                        setup_plasmoids_after=True,
                    )
                    self.assertEqual(FakeProcess.started, [("python", first)])
                    self.assertFalse(window.install_update_button.isEnabled())
                    window.install_process.stdout_buffer.extend(b"download started\n")
                    window.install_process.readyReadStandardOutput.emit()

                    window.install_process.finished.emit(
                        0, QProcess.ExitStatus.NormalExit
                    )
                    self.assertEqual(
                        FakeProcess.started,
                        [("python", first), ("python", second)],
                    )
                    window.install_process.stderr_buffer.extend(
                        b"simulated release install failure\n"
                    )
                    window.install_process.readyReadStandardError.emit()
                    window.install_process.finished.emit(
                        1, QProcess.ExitStatus.NormalExit
                    )

                self.assertIsNone(window.install_process)
                self.assertEqual(window.install_queue, [])
                self.assertIn("Installed 1 of 2 apps", window.statusBar().currentMessage())
                self.assertIn("Plasma widgets: up to date", window.statusBar().currentMessage())
                self.assertIn(second, window.statusBar().currentMessage())
                self.assertIn("download started", window.log.read_all())
                self.assertIn("simulated release install failure", window.log.read_all())
                restart_services.assert_called_once_with([first, second])
                setup_widgets.assert_called_once_with(force_restart=False)
            finally:
                window.close()

    def test_install_queue_passes_selected_fallback_release_version_to_backend(self) -> None:
        class Signal:
            def connect(self, _callback: Callable[..., None]) -> None:
                pass

        class FakeProcess:
            def __init__(self, _parent: object) -> None:
                self.finished = Signal()
                self.errorOccurred = Signal()
                self.readyReadStandardOutput = Signal()
                self.readyReadStandardError = Signal()

            def setProgram(self, _program: str) -> None:
                pass

            def setArguments(self, _arguments: list[str]) -> None:
                pass

            def start(self) -> None:
                pass

        with tempfile.TemporaryDirectory() as temporary, patch(
            "commonui_installer.main.shutil.which", return_value="/usr/bin/gh"
        ), patch("commonui_installer.main.QProcess", FakeProcess), patch(
            "commonui_installer.main.model.ReleaseBackend"
        ) as backend_type:
            root = Path(temporary)
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                app_id = "audio-editor"
                selected_cpu = window.cpu_combo.currentText()
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_versions = {
                    app_id: {selected_cpu: "v0.0.3"}
                }
                window.available_release_cpus = {app_id: {selected_cpu}}
                backend_type.return_value.command.return_value = [
                    "/usr/bin/python3",
                    "app-release",
                ]

                window.install_app(app_id)

                backend_type.return_value.command.assert_called_once_with(
                    app_id, selected_cpu, "v0.0.3"
                )
            finally:
                window.close()

    def test_release_asset_check_uses_qt_header_name_and_exposes_errors(self) -> None:
        class Reply(_FakeNetworkReply):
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

    def test_latest_release_uses_newest_complete_release_at_or_below_manifest(self) -> None:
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
                native_asset = {
                    "name": "sample-app-native-sample-app",
                    "state": "uploaded",
                }
                releases = [
                    {
                        "tag_name": "sample-app-v0.0.2",
                        "draft": False,
                        "assets": [asset, native_asset],
                    },
                    {
                        "tag_name": "sample-app-v0.0.3",
                        "draft": False,
                        "assets": [asset, native_asset],
                    },
                ]
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_versions = model.decode_github_release_versions(
                    json.dumps(releases).encode(), window.manifest
                )
                window.available_release_cpus = {
                    app_id: set(cpu_versions)
                    for app_id, cpu_versions in window.available_release_versions.items()
                }
                window.refresh_rows()
                self.assertEqual(window.table.item(row, 1).text(), "v0.0.3")
                self.assertEqual(window.table.item(row, 2).text(), "v0.0.1")
                self.assertEqual(window.table.item(row, 4).text(), "Update available")

                releases[1]["assets"] = []
                window.available_release_versions = model.decode_github_release_versions(
                    json.dumps(releases).encode(), window.manifest
                )
                window.available_release_cpus = {
                    app_id: set(cpu_versions)
                    for app_id, cpu_versions in window.available_release_versions.items()
                }
                window.refresh_rows()
                self.assertEqual(window.table.item(row, 1).text(), "v0.0.2")
                self.assertEqual(window.table.item(row, 4).text(), "Update available")
            finally:
                window.close()

    def test_audio_editor_and_osd_overlay_show_the_latest_published_release(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            repo = "actions-bot-builder/dotfiles"
            manifest = {
                "schema_version": 1,
                "tag_format": "{component}-v0.0.{sequence}",
                "cpu_targets": {"native": {}, "intel13": {}},
                "components": [
                    {
                        "id": "audio-editor",
                        "name": "Audio Editor",
                        "version": "v0.0.4",
                        "release": True,
                        "install": "binary",
                        "artifact": "{app}/audioeditor",
                        "runtime_assets": [
                            {
                                "source": "audioeditor-mue.xml",
                                "install": "mime/packages/audioeditor-mue.xml",
                                "introduced_in": "v0.0.4",
                            }
                        ],
                    },
                    {
                        "id": "osd-overlay",
                        "name": "OSD Overlay",
                        "version": "v0.0.4",
                        "release": True,
                        "install": "binary",
                        "artifact": "{app}/osd-overlay",
                    },
                ],
            }
            manifest_path = root / "release-components.json"
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            data_home = root / "data"
            state_path = model.installed_state_path(data_home)
            state_path.parent.mkdir(parents=True, exist_ok=True)
            state_path.write_text(
                json.dumps(
                    {
                        app_id: {
                            "version": "v0.0.3",
                            "cpu": "intel13",
                            "repo": repo,
                        }
                        for app_id in ("audio-editor", "osd-overlay")
                    }
                ),
                encoding="utf-8",
            )
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=data_home,
                install_dir=root / "bin",
                repo=repo,
                manifest_path=manifest_path,
                check_remote=False,
            )
            try:
                releases = [
                    {
                        "tag_name": "audio-editor-v0.0.3",
                        "draft": False,
                        "assets": [
                            {"name": "audio-editor-intel13-audioeditor"},
                            {"name": "audio-editor-native-audioeditor"},
                        ],
                    },
                    {
                        "tag_name": "osd-overlay-v0.0.3",
                        "draft": False,
                        "assets": [
                            {"name": "osd-overlay-intel13-osd-overlay"},
                            {"name": "osd-overlay-native-osd-overlay"},
                        ],
                    },
                ]
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_versions = model.decode_github_release_versions(
                    json.dumps(releases).encode(), window.manifest
                )
                window.available_release_cpus = {
                    app_id: set(cpu_versions)
                    for app_id, cpu_versions in window.available_release_versions.items()
                }
                # The selected CPU depends on the CI host; pin the same target
                # used by this test's installed state and published assets.
                window.cpu_combo.setCurrentText("intel13")
                window.refresh_rows()

                for app_id in ("audio-editor", "osd-overlay"):
                    row = next(
                        index
                        for index in range(window.table.rowCount())
                        if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole)
                        == app_id
                    )
                    self.assertEqual(window.table.item(row, 1).text(), "v0.0.3")
                    self.assertEqual(window.table.item(row, 4).text(), "Up to date")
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

    def test_pending_release_shows_an_info_icon_without_changing_install_status(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                app_id = "mytoolbox"
                selected_cpu = "intel13"
                component = next(
                    item for item in window.applications if item["id"] == app_id
                )
                component["version"] = "v0.0.9"
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_versions = {
                    app_id: {selected_cpu: "v0.0.7"}
                }
                window.available_release_cpus = {app_id: {selected_cpu}}
                window.cpu_combo.setCurrentText(selected_cpu)
                window.refresh_rows()

                row = next(
                    index
                    for index in range(window.table.rowCount())
                    if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole)
                    == app_id
                )
                status_item = window.table.item(row, 4)
                self.assertEqual(status_item.text(), "Not installed")
                self.assertFalse(status_item.icon().isNull())
                self.assertIn("v0.0.9 is declared", status_item.toolTip())
                self.assertIn("v0.0.7", status_item.toolTip())
                self.assertEqual(window.table.item(row, 1).text(), "v0.0.7")

                window.release_build_versions = {app_id: "v0.0.9"}
                window.refresh_rows()
                status_item = window.table.item(row, 4)
                self.assertIn("Release build in progress", status_item.toolTip())
            finally:
                window.close()

    def test_development_binary_is_identified_separately_from_published_release(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            install_dir = root / "bin"
            install_dir.mkdir()
            metadata = install_dir / "mytoolbox.commonui-build-info.json"
            metadata.write_text(
                json.dumps(
                    {
                        "app_id": "mytoolbox",
                        "channel": "development",
                        "commit": "a" * 40 + "-dirty",
                        "branch": "feature/test",
                        "dirty": True,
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
                        "mytoolbox": {
                            "version": "v0.0.8",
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
                install_dir=install_dir,
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                app_id = "mytoolbox"
                selected_cpu = "intel13"
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_versions = {
                    app_id: {selected_cpu: "v0.0.7"}
                }
                window.available_release_cpus = {app_id: {selected_cpu}}
                window.cpu_combo.setCurrentText(selected_cpu)
                window.refresh_rows()

                row = next(
                    index
                    for index in range(window.table.rowCount())
                    if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole)
                    == app_id
                )
                self.assertEqual(window.table.item(row, 1).text(), "v0.0.7")
                self.assertEqual(window.table.item(row, 2).text(), "Development")
                self.assertEqual(window.table.item(row, 3).text(), "local")
                self.assertEqual(window.table.item(row, 4).text(), "Development build")
                self.assertIn("feature/test", window.table.item(row, 4).toolTip())
                action = window.table.cellWidget(row, 6)
                self.assertEqual(action.text(), "Update")
                self.assertTrue(action.isEnabled())
                self.assertIn("replaces this executable", action.toolTip())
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

    def test_github_reply_recovers_from_missing_cache_and_401_retry(self) -> None:
        url = "https://api.github.com/repos/actions-bot-builder/dotfiles/releases"

        class Reply(_FakeNetworkReply):
            def __init__(self, status: int) -> None:
                self.status = status

            def attribute(self, _attribute: object) -> int:
                return self.status

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def property(self, name: str) -> object:
                if name == "commonui-request-url":
                    return url
                return None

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
                with patch.object(window, "_github_cached_response", return_value=None), patch.object(
                    window, "_github_fetch_uncached", return_value=b"fresh"
                ) as fetch:
                    self.assertEqual(window._github_reply_payload(Reply(304)), b"fresh")  # noqa: SLF001
                    fetch.assert_called_once_with(url, 8_000)

                window.github_token = "secret"
                window.pending_installer_revision_check = False
                window.pending_manifest_check = False
                with patch("commonui_installer.main.QTimer.singleShot") as single_shot:
                    with self.assertRaises(Exception) as raised:
                        window._github_reply_payload(Reply(401))  # noqa: SLF001
                self.assertEqual(type(raised.exception).__name__, "_GitHubRetryPending")
                self.assertEqual(window.github_token, "")
                self.assertTrue(window.pending_installer_revision_check)
                self.assertTrue(window.pending_manifest_check)
                single_shot.assert_called_once()
            finally:
                window.close()

    def test_manifest_refresh_decodes_and_caches_the_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = {
                "schema_version": 1,
                "tag_format": "{component}-v0.0.{sequence}",
                "cpu_targets": {"native": {}, "intel13": {}, "amd5700u": {}},
                "components": [
                    {
                        "id": "sample-app",
                        "name": "Sample App",
                        "version": "v0.0.4",
                        "release": True,
                        "install": "binary",
                        "artifact": "{app}/sample-app",
                    }
                ],
            }
            encoded = json.dumps(
                {
                    "encoding": "base64",
                    "content": base64.b64encode(json.dumps(manifest).encode()).decode(),
                }
            ).encode()

            class Reply(_FakeNetworkReply):
                def attribute(self, _attribute: object) -> int:
                    return 200

                def error(self) -> QNetworkReply.NetworkError:
                    return QNetworkReply.NetworkError.NoError

                def readAll(self) -> bytes:
                    return encoded

                def deleteLater(self) -> None:
                    pass

            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                with patch.object(window, "_check_latest_release_assets") as check_assets:
                    window.release_checking = True
                    window._latest_manifest_finished(Reply())  # noqa: SLF001
                check_assets.assert_called_once_with()
                self.assertTrue(window.release_verified)
                self.assertFalse(window.release_assets_verified)
                self.assertEqual(window.release_check_error, "")
                self.assertEqual([item["id"] for item in window.applications], ["sample-app"])
                self.assertEqual(window.cpu_combo.count(), 3)
                self.assertEqual(window.cpu_combo.itemText(0), "intel13")
                self.assertEqual(window.cpu_combo.itemText(2), "native")
                self.assertIn(
                    "generic x86-64-v1",
                    window.cpu_combo.itemData(2, Qt.ItemDataRole.ToolTipRole).lower(),
                )
                self.assertEqual(
                    json.loads(window.manifest_path.read_text(encoding="utf-8"))["components"][0][
                        "version"
                    ],
                    "v0.0.4",
                )
            finally:
                window.close()

    def test_installer_defaults_to_native_when_host_cpu_has_no_optimized_match(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch.object(
            model, "detect_cpu_target", return_value="native"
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
                self.assertEqual(window.cpu_combo.currentText(), "native")
                self.assertIn("native", [
                    window.cpu_combo.itemText(index)
                    for index in range(window.cpu_combo.count())
                ])
            finally:
                window.close()

    def test_installer_does_not_select_x86_target_on_unsupported_architecture(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch.object(
            model, "detect_cpu_target", return_value=""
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
                self.assertEqual(window.cpu_combo.currentText(), "")
                callout = window.findChild(QLabel, "cpuTargetCallout")
                self.assertIsNotNone(callout)
                self.assertIn("No compatible x86-64", callout.text())
            finally:
                window.close()

    def test_network_errors_invalidate_releases_and_refresh_actions(self) -> None:
        class Reply(_FakeNetworkReply):
            def __init__(self, *, status: int = 200, body: bytes = b"[]") -> None:
                self.status = status
                self.body = body

            def attribute(self, _attribute: object) -> int:
                return self.status

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return self.body

            def rawHeader(self, _header: str) -> bytes:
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
                window._latest_manifest_finished(Reply(status=500))  # noqa: SLF001
                self.assertFalse(window.release_verified)
                self.assertFalse(window.release_assets_verified)
                self.assertIn("latest release manifest", window.release_check_error)
                self.assertIn("Could not verify", window.statusBar().currentMessage())

                window.release_checking = True
                window._latest_manifest_finished(Reply(body=b"not-json"))  # noqa: SLF001
                self.assertFalse(window.release_verified)
                self.assertIn("latest release manifest", window.release_check_error)

                window.release_checking = True
                window._latest_release_assets_finished(Reply(body=b"not-json"))  # noqa: SLF001
                self.assertFalse(window.release_assets_verified)
                self.assertIn("invalid published release page", window.release_check_error)

                window.release_checking = True
                window._latest_release_assets_finished(Reply(body=b"{}"))  # noqa: SLF001
                self.assertFalse(window.release_assets_verified)
                self.assertIn("invalid published release page", window.release_check_error)
            finally:
                window.close()

    def test_release_asset_pagination_combines_pages_and_rejects_repeats(self) -> None:
        class Reply(_FakeNetworkReply):
            def __init__(self, page: list[dict], link: str = "") -> None:
                self.page = page
                self.link = link

            def attribute(self, _attribute: object) -> int:
                return 200

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return json.dumps(self.page).encode()

            def rawHeader(self, header: str) -> bytes:
                return self.link.encode() if header == "Link" else b""

            def deleteLater(self) -> None:
                pass

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            manifest = {
                "schema_version": 1,
                "tag_format": "{component}-v0.0.{sequence}",
                "cpu_targets": {"native": {}, "intel13": {}},
                "components": [
                    {
                        "id": "sample-app",
                        "version": "v0.0.4",
                        "release": True,
                        "install": "binary",
                        "artifact": "{app}/sample-app",
                    }
                ],
            }
            manifest_path = root / "release-components.json"
            manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                manifest_path=manifest_path,
                check_remote=False,
            )
            try:
                initial_url = model.github_releases_url(window.repo)
                next_url = "https://api.github.com/repos/actions-bot-builder/dotfiles/releases?page=2"
                release = {
                    "tag_name": "sample-app-v0.0.4",
                    "draft": False,
                    "assets": [
                        {"name": "sample-app-intel13-sample-app", "state": "uploaded"}
                    ],
                }
                window.release_pages = []
                window.release_page_urls = {initial_url}
                window.release_checking = True
                captured: list[str] = []
                with patch.object(
                    window,
                    "_request_release_page",
                    side_effect=lambda url, _sequence=None: captured.append(url),
                ):
                    window._latest_release_assets_finished(  # noqa: SLF001
                        Reply([release], f'<{next_url}>; rel="next"')
                    )
                    self.assertEqual(captured, [next_url])
                    self.assertTrue(window.release_checking)
                    self.assertFalse(window.release_assets_verified)

                    window._latest_release_assets_finished(Reply([]))  # noqa: SLF001
                self.assertFalse(window.release_checking)
                self.assertTrue(window.release_assets_verified)
                self.assertEqual(window.release_check_error, "")
                self.assertEqual(
                    window.available_release_cpus, {"sample-app": {"intel13"}}
                )

                window.release_page_urls = {initial_url, next_url}
                window.release_checking = True
                window._latest_release_assets_finished(  # noqa: SLF001
                    Reply([], f'<{next_url}>; rel="next"')
                )
                self.assertFalse(window.release_checking)
                self.assertFalse(window.release_assets_verified)
                self.assertIn("repeated release page", window.release_check_error)
            finally:
                window.close()

    def test_corrupt_installed_state_blocks_install_actions(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            data_home = root / "data"
            state_path = model.installed_state_path(data_home)
            state_path.parent.mkdir(parents=True)
            state_path.write_text("{not json", encoding="utf-8")
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=data_home,
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                self.assertIn("unreadable or invalid", window.state_error)
                window.release_verified = True
                window.release_assets_verified = True
                selected_cpu = window.cpu_combo.currentText()
                window.available_release_cpus = {
                    component["id"]: {selected_cpu} for component in window.applications
                }
                window.refresh_rows()
                self.assertIn("Install state", window.statusBar().currentMessage())
                for row in range(window.table.rowCount()):
                    self.assertFalse(window.table.cellWidget(row, 6).isEnabled())
            finally:
                window.close()

    def test_combined_install_button_sets_up_widgets_when_apps_need_no_changes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch.dict(
            os.environ,
            {"XDG_CONFIG_HOME": str(Path(temporary) / "config")},
        ):
            root = Path(temporary)
            common_ui_link = APPS_ROOT / "plasmoids" / "common-ui"
            previous_common_ui_target = (
                os.readlink(common_ui_link) if common_ui_link.is_symlink() else None
            )
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                button = window.findChild(
                    QPushButton,
                    "installUpdateAppsAndPlasmoidsButton",
                )
                self.assertIsNotNone(button)
                with patch.object(
                    window,
                    "_restart_plasmashell",
                    return_value="Restarted Plasma Shell after widget updates.",
                ) as restart:
                    button.click()
                restart.assert_not_called()
                self.assertIn("Plasma Shell was not restarted for the isolated data home", window.statusBar().currentMessage())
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
                        / "plasmoids/org.commonui.musicplayer-control"
                    ).resolve(),
                )
            finally:
                window.close()
                if previous_common_ui_target is None:
                    if common_ui_link.is_symlink():
                        common_ui_link.unlink()
                elif (
                    common_ui_link.is_symlink()
                    and os.readlink(common_ui_link) != previous_common_ui_target
                ):
                    common_ui_link.unlink()
                    common_ui_link.symlink_to(
                        previous_common_ui_target,
                        target_is_directory=True,
                    )

    def test_plasmoid_source_update_restarts_plasma_shell(self) -> None:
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
                changed = model.PlasmoidSetupResult(
                    "Plasma widgets: 1 updated, 4 unchanged.", updated=True
                )
                with patch(
                    "commonui_installer.main.model.setup_plasmoids",
                    return_value=changed,
                ), patch.object(
                    window,
                    "_restart_plasmashell",
                    return_value="Restarted Plasma Shell after widget updates.",
                ) as restart:
                    summary = window._setup_plasmoids_summary()

                restart.assert_not_called()
                self.assertIn("1 updated", summary)
                self.assertIn("Plasma Shell was not restarted for the isolated data home", summary)
            finally:
                window.close()

    def test_command_line_can_request_an_app_selection(self) -> None:
        self.assertEqual(parse_args(["--app", "zettelkasten-app"]).app, "zettelkasten-app")


if __name__ == "__main__":
    unittest.main()
