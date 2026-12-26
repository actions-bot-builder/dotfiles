from __future__ import annotations

import base64
import io
import json
import os
import shutil
import stat
import subprocess
import sys
import tempfile
import time
import unittest
from datetime import datetime, timedelta, timezone
from pathlib import Path
from typing import Callable
from unittest.mock import patch

os.environ.setdefault("QT_QPA_PLATFORM", "offscreen")

from PySide6.QtCore import QProcess, QUrl, Qt
from PySide6.QtGui import QColor, QPalette
from PySide6.QtNetwork import QNetworkReply
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QLabel,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QSpinBox,
)

from commonui_installer.installer_logging import DEFAULT_LOG_HOURS, InstallerLog
from commonui_installer import model, self_update
from commonui_installer.main import (
    InstallerSingleInstance,
    InstallerWindow,
    github_icon,
    installer_icon,
    main,
    parse_args,
)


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
        self.assertFalse(github_icon().isNull())

    def test_github_repo_button_opens_repository_and_removes_redundant_notes(self) -> None:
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
                button = window.findChild(QPushButton, "githubRepoButton")
                self.assertIsNotNone(button)
                self.assertEqual(button.text(), "actions-bot-builder/dotfiles")
                self.assertFalse(button.icon().isNull())
                self.assertIn(
                    "https://github.com/actions-bot-builder/dotfiles",
                    button.toolTip(),
                )
                with patch(
                    "commonui_installer.main.QDesktopServices.openUrl",
                    return_value=True,
                ) as open_url:
                    button.click()
                open_url.assert_called_once_with(
                    QUrl("https://github.com/actions-bot-builder/dotfiles")
                )
                labels = [label.text() for label in window.findChildren(QLabel)]
                self.assertFalse(
                    any("Binaries install to the selected bin" in text for text in labels)
                )
                self.assertFalse(
                    any("Configure private credentials" in text for text in labels)
                )
            finally:
                window.close()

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

    def test_installer_log_read_recent_filters_by_hours_and_keeps_continuations(
        self,
    ) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            path = Path(temporary) / "installer.log"
            now = datetime(2026, 12, 24, 16, 0, 0, tzinfo=timezone(timedelta(hours=1)))
            ts_30h = (now - timedelta(hours=30)).isoformat(timespec="seconds")
            ts_13h_utc = (
                (now - timedelta(hours=13))
                .astimezone(timezone.utc)
                .isoformat(timespec="seconds")
                .replace("+00:00", "Z")
            )
            ts_6h = (now - timedelta(hours=6)).isoformat(timespec="seconds")
            ts_2h_naive = (now - timedelta(hours=2)).replace(tzinfo=None).isoformat(timespec="seconds")
            path.write_text(
                f"{ts_30h} INFO    old entry\n"
                "old continuation\n"
                f"{ts_13h_utc} WARNING thirteen hours old\n"
                f"{ts_6h} ERROR   recent entry\n"
                "recent continuation\n"
                f"{ts_2h_naive} INFO    naive recent entry\n",
                encoding="utf-8",
            )
            log = InstallerLog(path)

            recent_12 = log.read_recent(12, now=now)
            self.assertNotIn("old entry", recent_12)
            self.assertNotIn("old continuation", recent_12)
            self.assertNotIn("thirteen hours old", recent_12)
            self.assertIn("recent entry", recent_12)
            self.assertIn("recent continuation", recent_12)
            self.assertIn("naive recent entry", recent_12)

            recent_24 = log.read_recent(24, now=now)
            self.assertNotIn("old entry", recent_24)
            self.assertIn("thirteen hours old", recent_24)
            self.assertIn("recent entry", recent_24)

            full = log.read_all()
            self.assertIn("old entry", full)
            self.assertIn("old continuation", full)

            with self.assertRaises(ValueError):
                log.read_recent(-1)

    def test_logs_dialog_defaults_to_12h_filter_and_reloads_on_spinbox_and_refresh(
        self,
    ) -> None:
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
                now = datetime.now().astimezone()
                old_ts = (now - timedelta(hours=20)).isoformat(timespec="seconds")
                recent_ts = (now - timedelta(hours=2)).isoformat(timespec="seconds")
                window.log.path.parent.mkdir(parents=True, exist_ok=True)
                window.log.path.write_text(
                    f"{old_ts} INFO    older than default\n"
                    f"{recent_ts} INFO    within default\n",
                    encoding="utf-8",
                )
                with patch("commonui_installer.main.QDialog.exec", return_value=0):
                    window.show_logs()

                hours_spin = window.findChild(QSpinBox, "installerLogsHoursSpin")
                viewer = window.findChild(QPlainTextEdit, "installerLogsText")
                self.assertIsNotNone(hours_spin)
                self.assertIsNotNone(viewer)
                self.assertEqual(hours_spin.value(), DEFAULT_LOG_HOURS)
                self.assertEqual(DEFAULT_LOG_HOURS, 12)
                self.assertNotIn("older than default", viewer.toPlainText())
                self.assertIn("within default", viewer.toPlainText())

                hours_spin.setValue(24)
                self.assertIn("older than default", viewer.toPlainText())
                self.assertIn("within default", viewer.toPlainText())

                hours_spin.setValue(1)
                self.assertEqual(viewer.toPlainText(), "")

                fresh_ts = now.isoformat(timespec="seconds")
                with window.log.path.open("a", encoding="utf-8") as stream:
                    stream.write(f"{fresh_ts} INFO    refreshed entry\n")
                refresh_button = next(
                    button
                    for button in window._logs_dialog.findChildren(QPushButton)
                    if button.text() == "Refresh"
                )
                refresh_button.click()
                self.assertIn("refreshed entry", viewer.toPlainText())
                self.assertNotIn("within default", viewer.toPlainText())
                self.assertNotIn("older than default", viewer.toPlainText())
            finally:
                window.close()

    def test_login_update_checkbox_is_right_of_logs_and_toggles_autostart(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            command = [
                "/usr/bin/commonui-installer",
                "--check-updates-after-login",
            ]
            with patch(
                "commonui_installer.model.default_login_update_check_command",
                return_value=command,
            ):
                window = InstallerWindow(
                    apps_root=APPS_ROOT,
                    data_home=root / "data",
                    install_dir=root / "bin",
                    repo="actions-bot-builder/dotfiles",
                    check_remote=False,
                )
                try:
                    checkbox = window.findChild(QCheckBox, "loginUpdateCheckBox")
                    self.assertIsNotNone(checkbox)
                    self.assertEqual(
                        checkbox.text(), "Check for updates after login"
                    )
                    controls = window.centralWidget().layout().itemAt(0).layout()
                    widgets = [
                        controls.itemAt(index).widget()
                        for index in range(controls.count())
                    ]
                    self.assertEqual(
                        widgets.index(checkbox),
                        widgets.index(window.logs_button) + 1,
                    )
                    self.assertFalse(checkbox.isChecked())
                    config = model.config_path(root / "data")
                    autostart = model.login_update_autostart_path(
                        root / "data" / "isolated-config-home"
                    )
                    self.assertFalse(autostart.exists())

                    checkbox.setChecked(True)
                    saved = json.loads(config.read_text(encoding="utf-8"))
                    self.assertTrue(saved[model.LOGIN_UPDATE_CHECK_FIELD])
                    self.assertEqual(
                        saved["data_revision"], model.CONFIG_DATA_REVISION
                    )
                    self.assertTrue(autostart.is_file())
                    contents = autostart.read_text(encoding="utf-8")
                    self.assertIn("/usr/bin/commonui-installer", contents)
                    self.assertIn(str(root / "data"), contents)

                    second = InstallerWindow(
                        apps_root=APPS_ROOT,
                        data_home=root / "data",
                        install_dir=root / "bin",
                        repo="actions-bot-builder/dotfiles",
                        check_remote=False,
                    )
                    try:
                        second_checkbox = second.findChild(
                            QCheckBox, "loginUpdateCheckBox"
                        )
                        self.assertTrue(second_checkbox.isChecked())
                        second_checkbox.setChecked(False)
                        saved = json.loads(config.read_text(encoding="utf-8"))
                        self.assertFalse(saved[model.LOGIN_UPDATE_CHECK_FIELD])
                        self.assertFalse(autostart.exists())
                    finally:
                        second.close()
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

                # A desktop-notification Update click forwards a command
                # request, not just an app selection.
                command_secondary = InstallerSingleInstance(**kwargs)
                self.assertFalse(command_secondary.is_primary)
                self.assertTrue(
                    command_secondary.notify_existing("install-updates")
                )
                deadline = time.monotonic() + 2.0
                while activated[-1:] != ["install-updates"] and time.monotonic() < deadline:
                    self.application.processEvents()
                    time.sleep(0.01)
                self.assertEqual(activated, ["mymedia", "install-updates"])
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

    def test_changed_installer_revision_waits_for_consent_before_updating(self) -> None:
        class Signal:
            def connect(self, callback: Callable[..., object]) -> None:
                callback()

        class Reply(_FakeNetworkReply):
            def __init__(self, payload: bytes) -> None:
                self.body = payload
                self.finished = Signal()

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
                ) as sdk_health, patch(
                    "commonui_installer.main.self_update.revision_check_runs_state",
                    side_effect=AssertionError(
                        "installer update must not wait on CI check runs"
                    ),
                ) as check_runs, patch(
                    "commonui_installer.main.self_update.sdk_version_at_revision",
                    return_value="0.0.31",
                ), patch(
                    "commonui_installer.main.self_update.sdk_release_is_published",
                    return_value=True,
                ), patch.object(window, "_start_installer_update") as start_update, patch.object(
                    window, "_send_installer_update_notification"
                ) as notify_update, patch.object(
                    window,
                    "_github_get",
                    return_value=Reply(json.dumps({
                        "status": "ahead",
                        "files": [
                            {"filename": "installer/commonui_installer/main.py"},
                            {"filename": "commonui-sdk/VERSION"},
                        ],
                    }).encode()),
                ):
                    # A newer revision never installs itself: it is only
                    # offered for explicit consent.
                    window._installer_revision_finished(Reply(json.dumps({"sha": latest_revision}).encode()))  # noqa: SLF001
                    start_update.assert_not_called()
                    notify_update.assert_called_once()
                    check_runs.assert_not_called()
                    self.assertEqual(window.installer_update_ready_revision, latest_revision)
                    self.assertFalse(window.install_installer_update_button.isHidden())

                    window.request_installer_update_now()
                    start_update.assert_called_once_with(latest_revision)
                    self.assertIsNone(window.installer_update_ready_revision)
                    self.assertTrue(window.install_installer_update_button.isHidden())
                    self.assertIn("--install-updates", window.restart_args)

                    start_update.reset_mock()
                    notify_update.reset_mock()
                    window._installer_revision_finished(Reply(json.dumps({"sha": installed_revision}).encode()))  # noqa: SLF001
                    start_update.assert_not_called()
                    self.assertIn(
                        "CommonUI SDK is installed and healthy",
                        window.installer_update_status,
                    )
                    self.assertEqual(
                        window.installer_update_status_label.palette().color(
                            QPalette.ColorRole.WindowText
                        ),
                        QColor(window.success_color),
                    )

                    sdk_health.return_value = "CommonUI SDK QML runtime files are missing"
                    window._installer_revision_finished(Reply(json.dumps({"sha": installed_revision}).encode()))
                    start_update.assert_not_called()
                    notify_update.assert_called_once()
                    self.assertEqual(window.installer_update_ready_revision, installed_revision)
                    self.assertEqual(window.installer_sdk_repair_revision, installed_revision)

                    window.request_installer_update_now()
                    start_update.assert_called_once_with(installed_revision)

                    start_update.reset_mock()
                    sdk_health.return_value = (
                        "earlier QML import paths shadow the installed SDK"
                    )
                    window._installer_revision_finished(Reply(json.dumps({"sha": installed_revision}).encode()))
                    start_update.assert_not_called()
                    self.assertIn("manual attention", window.installer_update_status)
                    self.assertEqual(
                        window.installer_update_status_label.palette().color(
                            QPalette.ColorRole.WindowText
                        ),
                        QColor(window.error_color),
                    )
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

                progress = "Updating installer…"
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
                    "Installer update failed; current version kept.",
                )
                self.assertTrue(window.centralWidget().isEnabled())
                self.assertTrue(window.cancel_installer_update_button.isHidden())
                self.assertTrue(window.cancel_installer_update_button.isEnabled())
                self.assertEqual(
                    window.installer_update_status_label.text(),
                    "Installer update failed; current version kept.",
                )
                self.assertEqual(
                    window.statusBar().currentMessage(),
                    "Installer update failed; current version kept.",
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
                self.assertIn("Missing directories", status)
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

                window.release_test_statuses_by_version = {
                    app_ids[2]: {
                        by_id[app_ids[2]]["version"]: {
                            "result": "failure",
                            "url": "https://github.com/actions-bot-builder/dotfiles/actions/runs/123",
                        }
                    }
                }
                window.refresh_rows()
                reordered_ids = [
                    window.table.item(row, 0).data(Qt.ItemDataRole.UserRole)
                    for row in range(window.table.rowCount())
                ]
                self.assertEqual(
                    reordered_ids,
                    [app_ids[2], *app_ids[3:], app_ids[1], app_ids[0]],
                )
                self.assertIn(
                    "Tests failed", window.table.cellWidget(0, 7).text()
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
                self.assertIn("No app installs or updates for this CPU", message)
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
                self.assertIn("Installed 1/2", window.statusBar().currentMessage())
                self.assertIn("Plasma widgets: up to date", window.statusBar().currentMessage())
                self.assertIn(second, window.statusBar().currentMessage())
                self.assertIn("download started", window.log.read_all())
                self.assertIn("simulated release install failure", window.log.read_all())
                restart_services.assert_called_once_with([first])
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

    def test_latest_failed_release_run_is_visible_with_workflow_link(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                status_label = window.findChild(QLabel, "releaseWorkflowStatus")
                self.assertIsNotNone(status_label)
                self.assertTrue(status_label.isHidden())

                window.latest_release_run = {
                    "id": 50529536666,
                    "status": "completed",
                    "conclusion": "failure",
                    "url": (
                        "https://github.com/actions-bot-builder/dotfiles/"
                        "actions/runs/50529536666"
                    ),
                    "head_sha": "a" * 40,
                }
                window.refresh_rows()

                self.assertFalse(status_label.isHidden())
                self.assertIn("Latest release workflow run failed", status_label.text())
                self.assertIn("actions/runs/50529536666", status_label.text())
                self.assertTrue(status_label.openExternalLinks())

                window.latest_release_run = {
                    "id": 50529536667,
                    "status": "completed",
                    "conclusion": "success",
                    "url": (
                        "https://github.com/actions-bot-builder/dotfiles/"
                        "actions/runs/50529536667"
                    ),
                    "head_sha": "b" * 40,
                }
                window.refresh_rows()
                self.assertTrue(status_label.isHidden())
            finally:
                window.close()

    def test_installer_update_ignores_failed_ci_test_check_runs(self) -> None:
        class Reply(_FakeNetworkReply):
            def __init__(self, payload: bytes) -> None:
                self.body = payload

            def attribute(self, _attribute: object) -> int:
                return 200

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return self.body

            def deleteLater(self) -> None:
                pass

        revision = "a" * 40
        compare_payload = json.dumps(
            {
                "status": "ahead",
                "files": [{"filename": "installer/commonui_installer/main.py"}],
            }
        ).encode()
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
                    "commonui_installer.main.self_update.revision_check_runs_state",
                    return_value="failed",
                ) as check_runs, patch.object(
                    window, "_start_installer_update"
                ) as start_update, patch.object(
                    window, "_send_installer_update_notification"
                ) as notify_update:
                    window._installer_revision_compare_finished(  # noqa: SLF001
                        revision, Reply(compare_payload)
                    )
                check_runs.assert_not_called()
                self.assertFalse(window.installer_ci_pending)
                self.assertFalse(window.installer_ci_failed)
                start_update.assert_not_called()
                notify_update.assert_called_once()
                self.assertEqual(window.installer_update_ready_revision, revision)
                self.assertIn("Installer update is ready", window.installer_update_status)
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
                self.assertEqual(
                    window.table.item(0, 0).data(Qt.ItemDataRole.UserRole),
                    "audio-editor",
                )
                tests_link = window.table.cellWidget(row, 7)
                self.assertIsInstance(tests_link, QLabel)
                self.assertIn("Tests failed", tests_link.text())
                self.assertIn("actions/runs/123", tests_link.text())
                self.assertIn(
                    f"color: {QColor(window.error_color).name()};",
                    tests_link.text(),
                )
                self.assertEqual(
                    tests_link.palette().color(QPalette.ColorRole.WindowText),
                    QColor(window.error_color),
                )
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
                expected_cache = (
                    root / "data" / model.CONFIG_DIRECTORY / "release-components.json"
                )
                self.assertFalse(window.manifest_path_is_explicit)
                self.assertEqual(window.manifest_path, expected_cache)
                self.assertEqual(
                    json.loads(window.manifest_path.read_text(encoding="utf-8"))["components"][0][
                        "version"
                    ],
                    "v0.0.4",
                )
            finally:
                window.close()

    def test_explicit_manifest_override_is_not_replaced_by_cached_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            explicit_manifest = root / "explicit-manifest.json"
            explicit_manifest.write_bytes((APPS_ROOT / "release-components.json").read_bytes())
            manifest = {
                "schema_version": 1,
                "tag_format": "{component}-v0.0.{sequence}",
                "cpu_targets": {"native": {}, "intel13": {}},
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
                manifest_path=explicit_manifest,
                check_remote=False,
            )
            try:
                with patch.object(window, "_check_latest_release_assets"):
                    window.release_checking = True
                    window._latest_manifest_finished(Reply())  # noqa: SLF001
                self.assertTrue(window.manifest_path_is_explicit)
                self.assertEqual(window.manifest_path, explicit_manifest)
                cached = root / "data" / model.CONFIG_DIRECTORY / "release-components.json"
                self.assertTrue(cached.is_file())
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

    def test_release_pagination_follows_github_repository_id_links_for_dolphin_plugin(
        self,
    ) -> None:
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
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                app_id = "dolphin-omnitray-rclone-plugin"
                component = window.components[app_id]
                version = component["version"]
                tag = model.release_tag(component, window.manifest)
                selected_cpu = window.cpu_combo.currentText()
                assets = [
                    {"name": name, "state": "uploaded"}
                    for name in sorted(
                        model.expected_release_assets(component, selected_cpu, version)
                    )
                ]
                run_url = "https://github.com/actions-bot-builder/dotfiles/actions/runs/98765"
                marker = "<!-- commonui-ci-tests: " + json.dumps(
                    {
                        "schema_version": 1,
                        "component": app_id,
                        "version": version,
                        "result": "success",
                        "url": run_url,
                    }
                ) + " -->"
                dolphin_release = {
                    "tag_name": tag,
                    "draft": False,
                    "assets": assets,
                    "body": f"Built from {'a' * 40}.\n\n{marker}",
                }
                page2_url = "https://api.github.com/repositories/123456789/releases?per_page=100&page=2"
                window.release_verified = True
                window.release_pages = []
                window.release_page_urls = {model.github_releases_url(window.repo)}
                window.release_checking = True
                requested: list[str] = []
                with patch.object(
                    window,
                    "_request_release_page",
                    side_effect=lambda url, _sequence=None: requested.append(url),
                ), patch.object(window, "_check_release_build_statuses"):
                    window._latest_release_assets_finished(  # noqa: SLF001
                        Reply([], f'<{page2_url}>; rel="next"')
                    )
                    self.assertEqual(requested, [page2_url])
                    window._latest_release_assets_finished(  # noqa: SLF001
                        Reply([dolphin_release])
                    )
                self.assertTrue(window.release_assets_verified)
                row = next(
                    index
                    for index in range(window.table.rowCount())
                    if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole)
                    == app_id
                )
                self.assertEqual(window.table.item(row, 1).text(), version)
                self.assertEqual(window.table.item(row, 4).text(), "Not installed")
                self.assertTrue(window.table.cellWidget(row, 6).isEnabled())
                self.assertIn("Passed", window.table.cellWidget(row, 7).text())
                self.assertIn(run_url, window.table.cellWidget(row, 7).text())
            finally:
                window.close()

    def test_installer_keeps_polling_on_pending_sdk_and_idle_head_changes(
        self,
    ) -> None:
        class Signal:
            def connect(self, callback: Callable[..., object]) -> None:
                callback()

        class Reply(_FakeNetworkReply):
            def __init__(self, payload: bytes) -> None:
                self.body = payload
                self.finished = Signal()

            def attribute(self, _attribute: object) -> int:
                return 200

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return self.body

            def deleteLater(self) -> None:
                pass

        old_revision = "a" * 40
        new_revision = "b" * 40
        compare_payload = json.dumps(
            {
                "status": "ahead",
                "files": [{"filename": "installer/commonui_installer/main.py"}],
            }
        ).encode()
        sdk_compare_payload = json.dumps(
            {
                "status": "ahead",
                "files": [
                    {"filename": "installer/commonui_installer/main.py"},
                    {"filename": "commonui-sdk/VERSION"},
                ],
            }
        ).encode()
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
                self.assertFalse(window.ci_poll_timer.isActive())
                self.assertEqual(window.ci_poll_timer.interval(), 60_000)

                window.check_remote = True
                # A pending SDK release keeps polling active without consulting test check runs.
                with patch.object(
                    window, "_start_installer_update"
                ) as start_update, patch(
                    "commonui_installer.main.self_update.sdk_version_at_revision",
                    return_value="0.0.31",
                ), patch(
                    "commonui_installer.main.self_update.sdk_release_is_published",
                    return_value=False,
                ):
                    window._installer_revision_compare_finished(  # noqa: SLF001
                        old_revision, Reply(sdk_compare_payload)
                    )
                    self.assertTrue(window.installer_ci_pending)
                    self.assertFalse(window.installer_ci_failed)
                    self.assertTrue(window.ci_poll_timer.isActive())
                    self.assertIn("waiting for the CommonUI SDK", window.installer_update_status)
                    start_update.assert_not_called()

                with patch.object(
                    window, "check_latest_manifest"
                ) as check_manifest, patch.object(
                    window, "check_installer_revision"
                ) as check_revision, patch.object(
                    window, "_can_self_update", return_value=True
                ):
                    window._poll_active_ci()  # noqa: SLF001
                check_manifest.assert_called_once_with()
                check_revision.assert_called_once_with(check_sdk_health=True)
                window.installer_ci_pending = False

                # Failed latest release run also keeps polling until a new run replaces it.
                failed_runs = json.dumps(
                    {
                        "workflow_runs": [
                            {
                                "id": 555,
                                "event": "push",
                                "head_branch": "main",
                                "status": "completed",
                                "conclusion": "failure",
                                "html_url": "https://github.com/actions-bot-builder/dotfiles/actions/runs/555",
                                "head_sha": old_revision,
                            }
                        ]
                    }
                ).encode()
                succeeded_runs = json.dumps(
                    {
                        "workflow_runs": [
                            {
                                "id": 777,
                                "event": "push",
                                "head_branch": "main",
                                "status": "completed",
                                "conclusion": "success",
                                "html_url": "https://github.com/actions-bot-builder/dotfiles/actions/runs/777",
                                "head_sha": new_revision,
                            }
                        ]
                    }
                ).encode()
                window.installer_ci_failed = False
                window.last_remote_revision = old_revision
                window.release_build_sequence = 1
                window._release_workflow_runs_finished(  # noqa: SLF001
                    Reply(failed_runs), 1, {}
                )
                self.assertTrue(window._has_failed_ci())  # noqa: SLF001
                self.assertTrue(window.ci_poll_timer.isActive())
                self.assertFalse(window.release_workflow_status.isHidden())
                self.assertIn("runs/555", window.release_workflow_status.text())

                # A failed run belonging to an older commit than remote HEAD is suppressed.
                window.last_remote_revision = new_revision
                window.refresh_rows()
                self.assertFalse(window._has_failed_ci())  # noqa: SLF001
                self.assertTrue(window.release_workflow_status.isHidden())
                window.last_remote_revision = old_revision
                window.refresh_rows()
                self.assertTrue(window._has_failed_ci())  # noqa: SLF001
                self.assertFalse(window.release_workflow_status.isHidden())

                with patch.object(
                    window, "check_latest_manifest"
                ) as check_manifest, patch.object(
                    window, "_check_remote_head"
                ) as check_head, patch.object(
                    window, "_can_self_update", return_value=False
                ):
                    window._poll_active_ci()  # noqa: SLF001
                check_manifest.assert_called_once_with()
                check_head.assert_called_once_with()

                # Once the new run succeeds, the old failure banner clears while HEAD watching stays on.
                window._release_workflow_runs_finished(  # noqa: SLF001
                    Reply(succeeded_runs), 1, {}
                )
                self.assertFalse(window._has_failed_ci())  # noqa: SLF001
                self.assertTrue(window.release_workflow_status.isHidden())
                self.assertTrue(window.ci_poll_timer.isActive())

                # Idle poll only checks commits/main (not full manifest/releases) until HEAD changes.
                with patch.object(
                    window, "check_latest_manifest"
                ) as check_manifest, patch.object(
                    window, "_check_remote_head"
                ) as check_head, patch.object(
                    window, "_can_self_update", return_value=False
                ):
                    window._poll_active_ci()  # noqa: SLF001
                check_manifest.assert_not_called()
                check_head.assert_called_once_with()

                # Same HEAD does not re-fetch releases; amended/new HEAD clears failed state and refreshes even if release_checking was True.
                window.last_remote_revision = old_revision
                window.installer_ci_failed = True
                window.installer_update_status = (
                    "Latest CI checks failed — installer update will retry when "
                    "CI passes on the latest revision."
                )
                window.release_checking = True
                with patch.object(window, "check_latest_manifest") as check_manifest:
                    window._remote_head_finished(  # noqa: SLF001
                        Reply(json.dumps({"sha": old_revision}).encode())
                    )
                    check_manifest.assert_not_called()
                    self.assertTrue(window.installer_ci_failed)
                    window._remote_head_finished(  # noqa: SLF001
                        Reply(json.dumps({"sha": new_revision}).encode())
                    )
                    check_manifest.assert_called_once_with()
                    self.assertEqual(window.last_remote_revision, new_revision)
                    self.assertFalse(window.installer_ci_failed)
                    self.assertEqual(window.installer_update_status, "")
                window.release_checking = False

                # Pending release or previous check error still triggers full manifest refresh on poll.
                window.release_check_error = "temporary error"
                with patch.object(
                    window, "check_latest_manifest"
                ) as check_manifest, patch.object(
                    window, "_check_remote_head"
                ) as check_head, patch.object(
                    window, "_can_self_update", return_value=False
                ):
                    window._poll_active_ci()  # noqa: SLF001
                check_manifest.assert_called_once_with()
                check_head.assert_called_once_with()
                window.release_check_error = ""

                # Background poll skips repeated QML SDK probes once verified for the installed revision.
                window.sdk_health_verified_revision = old_revision
                with patch(
                    "commonui_installer.main.self_update.installed_revision",
                    return_value=old_revision,
                ), patch(
                    "commonui_installer.main.self_update.sdk_health_issue",
                    return_value=None,
                ) as sdk_health:
                    window._installer_revision_finished(  # noqa: SLF001
                        Reply(json.dumps({"sha": old_revision}).encode()),
                        check_sdk_health=False,
                    )
                    sdk_health.assert_not_called()
                    window._installer_revision_finished(  # noqa: SLF001
                        Reply(json.dumps({"sha": old_revision}).encode()),
                        check_sdk_health=True,
                    )
                    sdk_health.assert_called_once_with(window.apps_root)

                # A newer revision is offered, not started.
                with patch.object(window, "_start_installer_update") as start_update, patch.object(
                    window, "_send_installer_update_notification"
                ):
                    window._installer_revision_compare_finished(  # noqa: SLF001
                        new_revision, Reply(compare_payload)
                    )
                    self.assertFalse(window.installer_ci_pending)
                    self.assertFalse(window.installer_ci_failed)
                    start_update.assert_not_called()
                    self.assertEqual(window.installer_update_ready_revision, new_revision)
                    self.assertFalse(window.install_installer_update_button.isHidden())

                # Disabling check_remote stops polling.
                window.check_remote = False
                window._poll_active_ci()  # noqa: SLF001
                self.assertFalse(window.ci_poll_timer.isActive())
            finally:
                window.close()

    def test_stale_installer_revision_and_compare_replies_are_ignored(self) -> None:
        class Reply(_FakeNetworkReply):
            def __init__(self, payload: bytes) -> None:
                self.body = payload

            def attribute(self, _attribute: object) -> int:
                return 200

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return self.body

            def deleteLater(self) -> None:
                pass

        old_revision = "a" * 40
        new_revision = "b" * 40
        compare_payload = json.dumps(
            {
                "status": "ahead",
                "files": [{"filename": "installer/commonui_installer/main.py"}],
            }
        ).encode()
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
                window.installer_revision_sequence = 2
                window.last_remote_revision = new_revision
                window.installer_update_status = "current"

                with patch.object(window, "check_latest_manifest") as check_manifest, patch.object(
                    window, "_start_installer_update"
                ) as start_update:
                    window._installer_revision_finished(  # noqa: SLF001
                        Reply(json.dumps({"sha": old_revision}).encode()),
                        sequence=1,
                    )
                    window._installer_revision_compare_finished(  # noqa: SLF001
                        old_revision, Reply(compare_payload), sequence=1
                    )
                check_manifest.assert_not_called()
                start_update.assert_not_called()
                self.assertEqual(window.last_remote_revision, new_revision)
                self.assertEqual(window.installer_update_status, "current")
                self.assertFalse(window.installer_ci_failed)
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
                self.assertIn("Plasma Shell not restarted (isolated data home)", window.statusBar().currentMessage())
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
                self.assertIn("Plasma Shell not restarted (isolated data home)", summary)
            finally:
                window.close()

    def test_plasmoid_setup_stops_and_restarts_plasmashell_when_migration_needs_it(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                install_dir=root / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            window.data_home_isolated = False
            try:
                needs_stop = model.PlasmoidSetupResult(
                    "Plasma widgets: 1 updated, 0 unchanged.",
                    updated=True,
                    migration_needs_plasmashell_stop=True,
                )
                migrated = model.PlasmoidSetupResult(
                    "Plasma widgets: 0 updated, 1 unchanged.",
                    updated=False,
                    migration_needs_plasmashell_stop=False,
                )
                with patch(
                    "commonui_installer.main.model.setup_plasmoids",
                    side_effect=[needs_stop, migrated],
                ) as setup_mock, patch.object(
                    window,
                    "_stop_plasmashell_for_migration",
                    return_value=True,
                ) as stop_mock, patch.object(
                    window,
                    "_restart_plasmashell",
                    return_value="Restarting Plasma Shell…",
                ) as restart_mock, patch.object(
                    window,
                    "_refresh_plasmoid_status",
                    return_value=None,
                ):
                    summary = window._setup_plasmoids_summary()

                self.assertEqual(setup_mock.call_count, 2)
                stop_mock.assert_called_once_with()
                restart_mock.assert_called_once_with()
                self.assertIn("Restarting Plasma Shell", summary)
            finally:
                window.close()

    def test_installer_health_check_runs_once_and_forwards_repair_flag_table_driven(
        self,
    ) -> None:
        class Signal:
            def connect(self, _callback: Callable[..., object]) -> None:
                pass

        class ReplySignal:
            def connect(self, callback: Callable[..., object]) -> None:
                callback()

        class FakeProcess:
            instances: list["FakeProcess"] = []

            def __init__(self, _parent: object) -> None:
                self.finished = Signal()
                self.errorOccurred = Signal()
                self.program = ""
                self.arguments: list[str] = []
                self.started = False
                FakeProcess.instances.append(self)

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def start(self) -> None:
                self.started = True

            def deleteLater(self) -> None:
                pass

        class Reply(_FakeNetworkReply):
            def __init__(self, revision: str | bytes) -> None:
                self.body = (
                    revision
                    if isinstance(revision, bytes)
                    else json.dumps({"sha": revision}).encode()
                )
                self.finished = ReplySignal()

            def attribute(self, _attribute: object) -> int:
                return 200

            def error(self) -> QNetworkReply.NetworkError:
                return QNetworkReply.NetworkError.NoError

            def readAll(self) -> bytes:
                return self.body

            def deleteLater(self) -> None:
                pass

        installed = "a" * 40
        latest = "b" * 40
        cases = (
            ("changed", latest, None, 0, True, False, ""),
            ("healthy", installed, None, 1, False, False, ""),
            (
                "repairable",
                installed,
                "CommonUI SDK QML runtime files are missing",
                1,
                True,
                True,
                "",
            ),
            (
                "shadowed",
                installed,
                "earlier QML import paths shadow the installed SDK",
                1,
                False,
                False,
                "manual attention",
            ),
        )
        for case, reply_revision, issue, health_calls, starts_on_consent, repaired, status in cases:
            with self.subTest(case=case), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                FakeProcess.instances.clear()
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
                        return_value=installed,
                    ), patch(
                        "commonui_installer.main.self_update.sdk_health_issue",
                        return_value=issue,
                    ) as health, patch(
                        "commonui_installer.main.self_update.revision_check_runs_state",
                        side_effect=AssertionError(
                            "installer update must not wait on CI check runs"
                        ),
                    ) as check_runs, patch(
                        "commonui_installer.main.QProcess", FakeProcess
                    ), patch.object(
                        window, "_send_installer_update_notification"
                    ), patch.object(
                        window,
                        "_github_get",
                        return_value=Reply(json.dumps({
                            "status": "ahead",
                            "files": [{"filename": "installer/commonui_installer/main.py"}],
                        }).encode()),
                    ):
                        window._installer_revision_finished(  # noqa: SLF001
                            Reply(reply_revision)
                        )
                    check_runs.assert_not_called()
                    self.assertEqual(health.call_count, health_calls)
                    # Nothing installs before the user consents.
                    self.assertFalse(FakeProcess.instances)
                    if status:
                        self.assertIn(status, window.installer_update_status)
                    expected_ready = {"changed": latest, "repairable": installed}.get(case)
                    self.assertEqual(window.installer_update_ready_revision, expected_ready)
                    if expected_ready is not None:
                        self.assertFalse(window.install_installer_update_button.isHidden())

                    FakeProcess.instances.clear()
                    with patch(
                        "commonui_installer.main.QProcess", FakeProcess
                    ), patch(
                        "commonui_installer.main.self_update.installed_revision",
                        return_value=installed,
                    ), patch(
                        "commonui_installer.main.self_update.sdk_health_issue",
                        return_value=issue,
                    ):
                        window.request_installer_update_now()
                    if starts_on_consent:
                        self.assertEqual(len(FakeProcess.instances), 1)
                        process = FakeProcess.instances[0]
                        self.assertTrue(process.started)
                        self.assertEqual(
                            "--repair-sdk" in process.arguments, repaired
                        )
                        self.assertIn("--use-stored-sudo", process.arguments)
                    else:
                        self.assertFalse(FakeProcess.instances)
                finally:
                    window.installer_update_process = None  # noqa: SLF001
                    window.installer_update_in_progress = False  # noqa: SLF001
                    window.close()

    def test_restart_plasmashell_failure_paths_table_driven(self) -> None:
        class Signal:
            def connect(self, _callback: Callable[..., object]) -> None:
                pass

        class FakeProcess:
            last: "FakeProcess | None" = None
            ProcessChannelMode = QProcess.ProcessChannelMode
            ExitStatus = QProcess.ExitStatus
            ProcessError = QProcess.ProcessError

            def __init__(self, _parent: object) -> None:
                self.finished = Signal()
                self.errorOccurred = Signal()
                self.program = ""
                self.arguments: list[str] = []
                self.started = False
                self.killed = False
                FakeProcess.last = self

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def setProcessChannelMode(self, _mode: object) -> None:
                pass

            def start(self) -> None:
                self.started = True

            def kill(self) -> None:
                self.killed = True

            def readAll(self) -> bytes:
                return b"denied\n"

            def errorString(self) -> str:
                return "simulated start failure"

            def deleteLater(self) -> None:
                pass

        cases = (
            "missing-systemctl",
            "success",
            "exit-failure",
            "start-failure",
            "timeout",
        )
        for case in cases:
            with self.subTest(case=case), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                FakeProcess.last = None
                window = InstallerWindow(
                    apps_root=APPS_ROOT,
                    data_home=root / "data",
                    install_dir=root / "bin",
                    repo="actions-bot-builder/dotfiles",
                    check_remote=False,
                )
                try:
                    window.statusBar().clearMessage()
                    with patch(
                        "commonui_installer.main.shutil.which",
                        return_value=None if case == "missing-systemctl" else "/usr/bin/systemctl",
                    ), patch("commonui_installer.main.QProcess", FakeProcess):
                        message = window._restart_plasmashell()  # noqa: SLF001
                        if case == "missing-systemctl":
                            self.assertIn("not restarted", message)
                            self.assertIsNone(FakeProcess.last)
                            continue
                        process = FakeProcess.last
                        self.assertIsNotNone(process)
                        self.assertTrue(process.started)
                        self.assertEqual(process.program, "/usr/bin/systemctl")
                        if case == "success":
                            window._plasmashell_restart_finished(  # noqa: SLF001
                                process, 0, QProcess.ExitStatus.NormalExit
                            )
                            self.assertEqual(
                                window.statusBar().currentMessage(),
                                "Plasma Shell restarted.",
                            )
                        elif case == "exit-failure":
                            window._plasmashell_restart_finished(  # noqa: SLF001
                                process, 1, QProcess.ExitStatus.NormalExit
                            )
                            self.assertEqual(
                                window.statusBar().currentMessage(),
                                "Could not restart Plasma Shell.",
                            )
                            self.assertIn("denied", window.log.read_all())
                        elif case == "start-failure":
                            window._plasmashell_restart_error(  # noqa: SLF001
                                process, QProcess.ProcessError.FailedToStart
                            )
                            self.assertEqual(
                                window.statusBar().currentMessage(),
                                "Could not restart Plasma Shell.",
                            )
                        else:
                            window._plasmashell_restart_timed_out(process)  # noqa: SLF001
                            self.assertTrue(process.killed)
                            self.assertEqual(
                                window.statusBar().currentMessage(),
                                "Could not restart Plasma Shell.",
                            )
                    self.assertIsNone(window.plasmashell_restart_process)  # noqa: SLF001
                finally:
                    window.close()

    def test_install_queue_finishes_only_successful_apps_table_driven(self) -> None:
        cases = (
            ("success", ["first"], [], True, ["first"], True, True),
            ("failure-only", [], ["second"], True, None, False, True),
            ("mixed", ["first"], ["second"], False, ["first"], True, False),
            ("success-no-widgets", ["first"], [], False, ["first"], True, False),
        )
        for (
            case,
            succeeded,
            failed,
            setup_after,
            expected_restart,
            expect_desktop,
            expect_widgets,
        ) in cases:
            with self.subTest(case=case), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                window = InstallerWindow(
                    apps_root=APPS_ROOT,
                    data_home=root / "data",
                    install_dir=root / "bin",
                    repo="actions-bot-builder/dotfiles",
                    check_remote=False,
                )
                try:
                    window.install_queue_total = len(succeeded) + len(failed)
                    window.install_queue_succeeded = list(succeeded)
                    window.install_queue_failed = list(failed)
                    window.install_queue_failure_details = {
                        app: "denied" for app in failed
                    }
                    window.setup_plasmoids_after_queue = setup_after
                    with patch.object(window, "_load_installed_state"), patch.object(
                        window, "refresh_rows"
                    ), patch.object(
                        window,
                        "_restart_installed_services",
                        return_value="Services checked.",
                    ) as restart, patch.object(
                        window,
                        "sync_desktop_entries",
                        return_value=[root / "entry.desktop"],
                    ) as desktop, patch.object(
                        window,
                        "_setup_plasmoids_summary",
                        return_value="Widgets checked.",
                    ) as widgets, patch.object(
                        window, "_start_pending_installer_update"
                    ) as pending:
                        window._finish_install_queue()  # noqa: SLF001
                    if expected_restart is None:
                        restart.assert_not_called()
                    else:
                        restart.assert_called_once_with(expected_restart)
                    self.assertEqual(desktop.called, expect_desktop)
                    if expect_widgets:
                        widgets.assert_called_once_with(force_restart=False)
                    else:
                        widgets.assert_not_called()
                    pending.assert_called_once()
                    message = window.statusBar().currentMessage()
                    if failed:
                        self.assertIn(f"Installed {len(succeeded)}/{len(succeeded) + len(failed)}", message)
                        self.assertIn("failed: " + ", ".join(failed), message)
                    else:
                        self.assertIn("Installed first", message)
                finally:
                    window.close()

    def test_command_line_can_request_an_app_selection(self) -> None:
        self.assertEqual(parse_args(["--app", "zettelkasten-app"]).app, "zettelkasten-app")

    def test_command_line_does_not_mark_fallback_manifest_explicit(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            explicit = root / "custom-manifest.json"
            common = [
                "--apps-root",
                str(APPS_ROOT),
                "--data-home",
                str(root / "data"),
                "--install-dir",
                str(root / "bin"),
                "--skip-release-check",
            ]
            with patch("commonui_installer.main.QApplication") as application_cls, patch(
                "commonui_installer.main.InstallerSingleInstance"
            ) as single_cls, patch("commonui_installer.main.InstallerWindow") as window_cls:
                application = application_cls.return_value
                single = single_cls.return_value
                single.is_primary = True
                application.exec.return_value = 0

                self.assertEqual(main(common), 0)
                self.assertIsNone(window_cls.call_args.kwargs["manifest_path"])
                self.assertIsNone(window_cls.call_args.kwargs["release_script"])
                self.assertFalse(window_cls.call_args.kwargs["install_updates"])

                self.assertEqual(main([*common, "--install-updates"]), 0)
                self.assertTrue(window_cls.call_args.kwargs["install_updates"])

                self.assertEqual(main([*common, "--manifest", str(explicit)]), 0)
                self.assertEqual(window_cls.call_args.kwargs["manifest_path"], explicit)

    def test_plasmoid_status_banner_auto_heals_and_repairs_conflicts(self) -> None:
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
                status_label = window.findChild(QLabel, "plasmoidStatus")
                repair_button = window.findChild(QPushButton, "repairPlasmoidsButton")
                self.assertIsNotNone(status_label)
                self.assertIsNotNone(repair_button)
                self.assertFalse(status_label.isHidden())
                self.assertFalse(repair_button.isHidden())
                self.assertIn("missing:", status_label.text())

                stale_status = model.PlasmoidStatus(
                    healthy=False,
                    auto_fixable=True,
                    missing=(),
                    broken=(),
                    stale_links=(),
                    content_changed=("org.commonui.media",),
                    conflicts=(),
                    foreign_package_roots=(),
                    warnings=(),
                    summary="Plasma widgets need attention — out of date: org.commonui.media.",
                )
                healthy_status = model.PlasmoidStatus(
                    healthy=True,
                    auto_fixable=False,
                    missing=(),
                    broken=(),
                    stale_links=(),
                    content_changed=(),
                    conflicts=(),
                    foreign_package_roots=(),
                    warnings=(),
                    summary="Plasma widgets are up to date.",
                )
                window.data_home_isolated = False
                with patch.object(
                    model, "inspect_plasmoids", side_effect=[stale_status, healthy_status]
                ), patch.object(
                    window,
                    "_setup_plasmoids_summary",
                    return_value="Plasma widgets: 1 updated, 0 unchanged.",
                ) as setup_summary, patch(
                    "commonui_installer.main.self_update.sdk_health_issue",
                    return_value=None,
                ):
                    window._auto_heal_plasmoids()
                setup_summary.assert_called_once_with()
                self.assertTrue(status_label.isHidden())
                self.assertTrue(repair_button.isHidden())

                foreign_root = root / "foreign"
                conflict_status = model.PlasmoidStatus(
                    healthy=False,
                    auto_fixable=False,
                    missing=(),
                    broken=(),
                    stale_links=(),
                    content_changed=(),
                    conflicts=("org.commonui.media",),
                    foreign_package_roots=(foreign_root,),
                    warnings=(),
                    summary="Plasma widgets need attention — conflicts: org.commonui.media.",
                )
                with patch.object(
                    model, "inspect_plasmoids", return_value=conflict_status
                ), patch(
                    "commonui_installer.main.self_update.sdk_health_issue",
                    return_value=None,
                ):
                    window._auto_heal_plasmoids()
                self.assertFalse(status_label.isHidden())
                self.assertFalse(repair_button.isHidden())
                self.assertIn("conflicts: org.commonui.media", status_label.text())

                with patch.object(
                    model, "inspect_plasmoids", return_value=conflict_status
                ), patch.object(
                    window,
                    "_setup_plasmoids_summary",
                    return_value="Plasma widgets: 1 updated, 0 unchanged.",
                ) as repair_call:
                    repair_button.click()
                repair_call.assert_called_once_with(
                    force_restart=True,
                    extra_replace_roots=(foreign_root,),
                )
            finally:
                window.close()

    def test_installer_update_notification_action_starts_the_update(self) -> None:
        class Signal:
            def __init__(self) -> None:
                self.callbacks: list[Callable[..., None]] = []

            def connect(self, callback: Callable[..., None]) -> None:
                self.callbacks.append(callback)

            def emit(self, *args: object) -> None:
                for callback in self.callbacks:
                    callback(*args)

        class FakeProcess:
            instances: list["FakeProcess"] = []
            ExitStatus = QProcess.ExitStatus
            ProcessError = QProcess.ProcessError

            def __init__(self, _parent: object) -> None:
                self.finished = Signal()
                self.errorOccurred = Signal()
                self.program = ""
                self.arguments: list[str] = []
                self.stdout_bytes = b""
                self.terminated = False
                FakeProcess.instances.append(self)

            def setProgram(self, program: str) -> None:
                self.program = program

            def setArguments(self, arguments: list[str]) -> None:
                self.arguments = arguments

            def start(self) -> None:
                pass

            def state(self) -> object:
                return QProcess.ProcessState.NotRunning

            def terminate(self) -> None:
                self.terminated = True

            def readAllStandardOutput(self) -> bytes:
                return self.stdout_bytes

            def deleteLater(self) -> None:
                pass

        real_which = shutil.which
        with tempfile.TemporaryDirectory() as temporary, patch(
            "commonui_installer.main.shutil.which",
            side_effect=lambda name: (
                "/usr/bin/notify-send" if name == "notify-send" else real_which(name)
            ),
        ), patch("commonui_installer.main.QProcess", FakeProcess):
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                revision = "b" * 40
                window._offer_installer_update(revision)  # noqa: SLF001
                self.assertEqual(window.installer_update_ready_revision, revision)
                self.assertEqual(len(FakeProcess.instances), 1)
                notification = FakeProcess.instances[0]
                self.assertEqual(notification.program, "/usr/bin/notify-send")
                self.assertIn("critical", notification.arguments)
                self.assertIn("--wait", notification.arguments)
                action_index = notification.arguments.index("-A")
                self.assertEqual(
                    notification.arguments[action_index + 1], "Update=Update"
                )
                self.assertIn("is ready", window.installer_update_status)

                # A repeated offer for the same revision does not notify twice.
                window._offer_installer_update(revision)  # noqa: SLF001
                self.assertEqual(len(FakeProcess.instances), 1)

                with patch.object(window, "_start_installer_update") as start_update:
                    notification.stdout_bytes = b"Update\n"
                    notification.finished.emit(0, QProcess.ExitStatus.NormalExit)
                start_update.assert_called_once_with(revision)
                self.assertIsNone(window.installer_update_ready_revision)
                self.assertTrue(window.install_installer_update_button.isHidden())
                self.assertIn("--install-updates", window.restart_args)
                self.assertIsNone(window.installer_update_notification_process)
            finally:
                window.close()

    def test_app_actions_wait_while_the_installer_update_check_is_pending(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch(
            "commonui_installer.main.shutil.which", return_value="/usr/bin/gh"
        ):
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                app_id = "audio-editor"
                selected_cpu = window.cpu_combo.currentText()
                window.release_verified = True
                window.release_assets_verified = True
                window.available_release_cpus = {app_id: {selected_cpu}}
                window.refresh_rows()
                row = next(
                    index
                    for index in range(window.table.rowCount())
                    if window.table.item(index, 0).data(Qt.ItemDataRole.UserRole) == app_id
                )
                self.assertTrue(window.table.cellWidget(row, 6).isEnabled())
                self.assertTrue(window.install_update_button.isEnabled())

                window.installer_ci_pending = True
                window.refresh_rows()
                self.assertFalse(window.table.cellWidget(row, 6).isEnabled())
                self.assertFalse(window.install_update_button.isEnabled())
                self.assertFalse(window.reinstall_everything_button.isEnabled())
                self.assertIn(
                    "Waiting for the installer update readiness check",
                    window.install_update_button.toolTip(),
                )

                window.installer_ci_pending = False
                window.pending_installer_revision = "c" * 40
                window.refresh_rows()
                self.assertFalse(window.install_update_button.isEnabled())

                window.pending_installer_revision = None
                window.refresh_rows()
                self.assertTrue(window.install_update_button.isEnabled())
                self.assertTrue(window.table.cellWidget(row, 6).isEnabled())
            finally:
                window.close()

    def test_install_updates_flag_runs_the_bulk_update_once_releases_verify(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
                install_updates=True,
            )
            try:
                with patch.object(
                    window, "install_update_apps_and_plasmoids"
                ) as bulk_update:
                    window.refresh_rows()
                    bulk_update.assert_not_called()

                    selected_cpu = window.cpu_combo.currentText()
                    window.release_verified = True
                    window.release_assets_verified = True
                    window.available_release_cpus = {
                        component["id"]: {selected_cpu}
                        for component in window.applications
                    }
                    window.release_test_statuses = {
                        component["id"]: {
                            "result": "failure",
                            "url": "https://github.com/actions-bot-builder/dotfiles/actions/runs/123",
                        }
                        for component in window.applications
                    }
                    window.refresh_rows()
                    self.assertTrue(window._release_actions_ready())
                    self.assertTrue(window.install_update_button.isEnabled())
                    bulk_update.assert_called_once_with()

                    window.refresh_rows()
                    bulk_update.assert_called_once_with()
            finally:
                window.close()

    def test_activate_existing_instance_can_request_app_updates(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                with patch.object(
                    window, "install_update_apps_and_plasmoids"
                ) as bulk_update:
                    window.activate_existing_instance("install-updates")
                    bulk_update.assert_not_called()
                    self.assertTrue(window.install_updates)

                    selected_cpu = window.cpu_combo.currentText()
                    window.release_verified = True
                    window.release_assets_verified = True
                    window.available_release_cpus = {
                        component["id"]: {selected_cpu}
                        for component in window.applications
                    }
                    window.refresh_rows()
                    bulk_update.assert_called_once_with()
            finally:
                window.close()

    def test_sudo_button_stores_a_validated_password_and_can_forget_it(self) -> None:
        with tempfile.TemporaryDirectory() as temporary, patch.object(
            model, "stored_sudo_password", return_value=None
        ), patch.object(
            model, "validate_sudo_password", return_value=(True, "")
        ) as validate, patch.object(
            model, "store_sudo_password", return_value=True
        ) as store, patch(
            "commonui_installer.main.QInputDialog.getText",
            return_value=("hunter2", True),
        ) as get_text:
            window = InstallerWindow(
                apps_root=APPS_ROOT,
                data_home=Path(temporary) / "data",
                install_dir=Path(temporary) / "bin",
                repo="actions-bot-builder/dotfiles",
                check_remote=False,
            )
            try:
                button = window.findChild(QPushButton, "sudoPasswordButton")
                self.assertIsNotNone(button)
                self.assertIn("wallet", button.toolTip())
                button.click()
                get_text.assert_called_once()
                validate.assert_called_once_with("hunter2")
                store.assert_called_once_with("hunter2")
                self.assertIn(
                    "remembered", window.statusBar().currentMessage().lower()
                )

                with patch.object(
                    model, "stored_sudo_password", return_value="hunter2"
                ), patch.object(
                    model, "clear_stored_sudo_password", return_value=True
                ) as clear, patch(
                    "commonui_installer.main.QMessageBox.question",
                    return_value=QMessageBox.StandardButton.Yes,
                ):
                    button.click()
                    clear.assert_called_once_with()
                    self.assertIn(
                        "Forgot the sudo password",
                        window.statusBar().currentMessage(),
                    )
            finally:
                window.close()


if __name__ == "__main__":
    unittest.main()
