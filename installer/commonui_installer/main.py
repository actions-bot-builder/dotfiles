"""PySide6 installer and launcher for published app binaries."""

from __future__ import annotations

import argparse
import html
import importlib.util
import json
import os
import shlex
import shutil
import sys
import time
from functools import partial
from pathlib import Path
from typing import Any, Callable

from PySide6.QtCore import QLockFile, QProcess, QStandardPaths, QUrl, Qt
from PySide6.QtGui import QColor, QFont, QIcon, QPalette, QTextCursor
from PySide6.QtNetwork import QLocalServer, QLocalSocket
from PySide6.QtNetwork import QNetworkAccessManager, QNetworkReply, QNetworkRequest
from PySide6.QtWidgets import (
    QApplication,
    QComboBox,
    QDialog,
    QFileDialog,
    QGridLayout,
    QHeaderView,
    QGroupBox,
    QHBoxLayout,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPushButton,
    QPlainTextEdit,
    QTableWidget,
    QTableWidgetItem,
    QVBoxLayout,
    QWidget,
)

from . import installer_logging, model, self_update


def default_apps_root() -> Path:
    for candidate in Path(__file__).resolve().parents:
        if (candidate / "release-components.json").is_file():
            return candidate
    installed = Path("/usr/lib/commonui-installer")
    if (installed / "release-components.json").is_file():
        return installed
    raise RuntimeError("could not find release-components.json beside the installer")


def warning_accent(apps_root: Path) -> str:
    candidates = (
        Path(apps_root) / "libs" / "common-qt" / "bindings" / "commonui_tokens.py",
        Path(__file__).with_name("commonui_tokens.py"),
        Path("/usr/share/commonui-installer/commonui_tokens.py"),
    )
    for candidate in candidates:
        if not candidate.is_file():
            continue
        try:
            spec = importlib.util.spec_from_file_location("commonui_installer_tokens", candidate)
            if spec is None or spec.loader is None:
                continue
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            color = module.COLORS.get("accent.warning")
            if isinstance(color, str) and color.startswith("#"):
                return color
        except (AttributeError, OSError, ImportError):
            continue
    return "#f0d8a0"


def _data_home_from_args(raw: str | None) -> Path:
    if raw:
        path = Path(raw).expanduser()
        if not path.is_absolute():
            raise ValueError("--data-home must be an absolute path")
        return path
    return model.xdg_data_home()


def installer_icon() -> QIcon:
    themed = QIcon.fromTheme("commonui-installer")
    if not themed.isNull():
        return themed
    icon_path = Path(__file__).parent / "assets" / "commonui-installer.svg"
    if icon_path.is_file():
        return QIcon(str(icon_path))
    return QIcon.fromTheme("system-software-install")


class InstallerSingleInstance:
    """Keep one installer window per user and forward later launches to it."""

    def __init__(
        self,
        *,
        server_name: str | None = None,
        lock_path: Path | None = None,
    ) -> None:
        uid = os.getuid() if hasattr(os, "getuid") else os.environ.get("USER", "user")
        self.server_name = server_name or f"commonui-apps-installer-{uid}"
        if lock_path is None:
            runtime_dir = QStandardPaths.writableLocation(
                QStandardPaths.StandardLocation.RuntimeLocation
            )
            lock_dir = (
                Path(runtime_dir)
                if runtime_dir
                else model.xdg_data_home() / model.CONFIG_DIRECTORY
            )
            lock_path = lock_dir / "commonui-apps-installer.lock"
        self.lock_path = Path(lock_path)
        self.lock_path.parent.mkdir(parents=True, exist_ok=True)
        self.lock = QLockFile(str(self.lock_path))
        self.lock.setStaleLockTime(30_000)
        self.server = QLocalServer()
        self.is_primary = False
        self._connection_handler_connected = False
        self.activation_handler: Callable[[str | None], None] | None = None
        self._activation_pending = False
        self._pending_app_id: str | None = None
        self._buffers: dict[int, bytearray] = {}
        self.acquire()

    def acquire(self) -> bool:
        if self.is_primary:
            return True
        if not self.lock.tryLock(0):
            return False
        QLocalServer.removeServer(self.server_name)
        self.server.setSocketOptions(QLocalServer.SocketOption.UserAccessOption)
        if not self.server.listen(self.server_name):
            error = self.server.errorString()
            self.lock.unlock()
            raise RuntimeError(f"could not start installer instance server: {error}")
        if not self._connection_handler_connected:
            self.server.newConnection.connect(self._accept_connections)
            self._connection_handler_connected = True
        self.is_primary = True
        return True

    def release(self) -> None:
        if not self.is_primary:
            return
        self.server.close()
        QLocalServer.removeServer(self.server_name)
        self.lock.unlock()
        self.is_primary = False

    def notify_existing(self, app_id: str | None = None) -> bool:
        payload = json.dumps({"app_id": app_id}).encode("utf-8") + b"\n"
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            socket = QLocalSocket()
            socket.connectToServer(self.server_name, QLocalSocket.OpenModeFlag.WriteOnly)
            if socket.waitForConnected(200):
                queued = socket.write(payload)
                socket.flush()
                if queued != len(payload):
                    socket.disconnectFromServer()
                    return False
                socket.waitForBytesWritten(500)
                delivered = socket.bytesToWrite() == 0
                socket.disconnectFromServer()
                return delivered
            socket.abort()
            time.sleep(0.05)
        return False

    def set_activation_handler(
        self, handler: Callable[[str | None], None]
    ) -> None:
        self.activation_handler = handler
        if self._activation_pending:
            self._activation_pending = False
            handler(self._pending_app_id)
            self._pending_app_id = None

    def _accept_connections(self) -> None:
        while self.server.hasPendingConnections():
            socket = self.server.nextPendingConnection()
            if socket is None:
                continue
            key = id(socket)
            self._buffers[key] = bytearray()
            socket.readyRead.connect(
                lambda current=socket, current_key=key: self._read_request(
                    current, current_key
                )
            )
            socket.disconnected.connect(lambda current_key=key: self._buffers.pop(current_key, None))
            if socket.bytesAvailable():
                self._read_request(socket, key)

    def _read_request(self, socket: QLocalSocket, key: int) -> None:
        buffer = self._buffers.get(key)
        if buffer is None:
            return
        buffer.extend(bytes(socket.readAll()))
        if b"\n" not in buffer:
            return
        line, _, _remainder = buffer.partition(b"\n")
        self._buffers.pop(key, None)
        try:
            request = json.loads(line.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            request = {}
        app_id = request.get("app_id") if isinstance(request, dict) else None
        if not isinstance(app_id, str):
            app_id = None
        if self.activation_handler is not None:
            self.activation_handler(app_id)
        else:
            self._activation_pending = True
            self._pending_app_id = app_id
        socket.disconnectFromServer()


class InstallerWindow(QMainWindow):
    def __init__(
        self,
        *,
        apps_root: Path,
        data_home: Path,
        install_dir: Path,
        repo: str,
        manifest_path: Path | None = None,
        release_script: Path | None = None,
        check_remote: bool = True,
        initial_app_id: str | None = None,
        restart_args: list[str] | None = None,
        single_instance: InstallerSingleInstance | None = None,
    ) -> None:
        super().__init__()
        self.apps_root = Path(apps_root)
        self.data_home = Path(data_home)
        self.log = installer_logging.InstallerLog(
            self.data_home / model.CONFIG_DIRECTORY / "installer.log"
        )
        self._logs_dialog: QDialog | None = None
        self._logs_viewer: QPlainTextEdit | None = None
        self._process_log_buffers: dict[tuple[int, str], bytearray] = {}
        self.install_dir = Path(install_dir)
        self.repo = repo
        self.manifest_path = Path(manifest_path) if manifest_path else self.apps_root / "release-components.json"
        self.release_script = Path(release_script) if release_script else self.apps_root / "scripts" / "app_release.py"
        self.manifest = model.load_manifest(self.manifest_path)
        self.components = model.component_index(self.manifest)
        self.applications = model.installable_components(self.manifest)
        self.initial_app_id = initial_app_id
        self.restart_args = list(sys.argv[1:] if restart_args is None else restart_args)
        self.single_instance = single_instance
        if initial_app_id and initial_app_id not in {item["id"] for item in self.applications}:
            raise ValueError(f"unknown installable app: {initial_app_id}")
        self.cpus = [cpu for cpu in self.manifest.get("cpu_targets", {}) if cpu != "native"]
        self.warning_color = warning_accent(self.apps_root)
        self.config_file = model.config_path(self.data_home)
        self.install_process: QProcess | None = None
        self.busy_app: str | None = None
        self.install_queue: list[str] = []
        self.install_queue_label = ""
        self.install_queue_total = 0
        self.install_queue_succeeded: list[str] = []
        self.install_queue_failed: list[str] = []
        self.install_queue_failure_details: dict[str, str] = {}
        self.setup_plasmoids_after_queue = False
        self.state_error = ""
        self.installed: dict[str, dict[str, str]] = {}
        self.release_verified = False
        self.release_assets_verified = False
        self.available_release_cpus: dict[str, set[str]] = {}
        self.release_test_statuses: dict[str, dict[str, str]] = {}
        self.release_pages: list[dict[str, Any]] = []
        self.release_page_urls: set[str] = set()
        self.release_checking = False
        self.release_check_error = ""
        self.installer_update_process: QProcess | None = None
        self.installer_update_in_progress = False
        self.installer_update_status = ""
        self.plasmashell_restart_process: QProcess | None = None
        self.network = QNetworkAccessManager(self)

        self.setWindowTitle("CommonUI Apps Installer")
        self.setWindowIcon(installer_icon())
        self.resize(1060, 620)
        self._log(
            "INFO",
            f"Installer started; apps_root={self.apps_root}; install_dir={self.install_dir}; "
            f"data_home={self.data_home}; repository={self.repo}",
        )
        central = QWidget(self)
        outer = QVBoxLayout(central)

        controls = QHBoxLayout()
        controls.setContentsMargins(8, 4, 8, 4)
        controls.setSpacing(8)
        controls.addWidget(QLabel("GitHub repository:"))
        self.repo_label = QLabel(self.repo)
        controls.addWidget(self.repo_label)
        controls.addSpacing(24)
        controls.addWidget(QLabel("CPU target:"))
        self.cpu_combo = QComboBox()
        self.cpu_combo.addItems(self.cpus)
        self.cpu_combo.currentIndexChanged.connect(self.refresh_rows)
        controls.addWidget(self.cpu_combo)
        self.refresh_button = QPushButton("Refresh releases")
        self.refresh_button.clicked.connect(self.check_latest_manifest)
        controls.addWidget(self.refresh_button)
        self.logs_button = QPushButton("Logs")
        self.logs_button.setObjectName("installerLogsButton")
        self.logs_button.setToolTip("Show the installer log and captured app install output.")
        self.logs_button.clicked.connect(self.show_logs)
        controls.addWidget(self.logs_button)
        controls.addStretch(1)
        outer.addLayout(controls)

        private_group = QGroupBox("Repository and app data paths")
        private_grid = QGridLayout(private_group)
        private_grid.addWidget(
            QLabel("Configure private credentials, synced app data, and the Zettelkasten notes directory."), 0, 0, 1, 4
        )
        self.private_path = QLineEdit()
        self.private_path.setPlaceholderText("/path/to/dotfiles")
        self.sync_path = QLineEdit()
        self.sync_path.setPlaceholderText("/path/to/dotfiles-sync")
        self.zettelkasten_path = QLineEdit()
        self.zettelkasten_path.setPlaceholderText("/path/to/notes-repository")
        self.browse_button = QPushButton("Browse…")
        self.browse_sync_button = QPushButton("Browse…")
        self.browse_zettelkasten_button = QPushButton("Browse…")
        self.save_path_button = QPushButton("Save paths")
        self.add_env_button = QPushButton("Add missing variables")
        self.browse_button.clicked.connect(self.browse_private_repo)
        self.browse_sync_button.clicked.connect(self.browse_sync_repo)
        self.browse_zettelkasten_button.clicked.connect(self.browse_zettelkasten_dir)
        self.save_path_button.clicked.connect(self.save_private_repo)
        self.add_env_button.clicked.connect(self.add_missing_env_variables)
        private_grid.addWidget(QLabel("Private repo:"), 1, 0)
        private_grid.addWidget(self.private_path, 1, 1)
        private_grid.addWidget(self.browse_button, 1, 2)
        private_grid.addWidget(QLabel("Sync repo:"), 2, 0)
        private_grid.addWidget(self.sync_path, 2, 1)
        private_grid.addWidget(self.browse_sync_button, 2, 2)
        private_grid.addWidget(QLabel("Zettelkasten dir:"), 3, 0)
        private_grid.addWidget(self.zettelkasten_path, 3, 1)
        private_grid.addWidget(self.browse_zettelkasten_button, 3, 2)
        private_grid.addWidget(self.save_path_button, 4, 1)
        private_grid.addWidget(self.add_env_button, 4, 2)
        private_grid.setColumnStretch(1, 1)
        outer.addWidget(private_group)

        self.environment_status = QLabel()
        self.environment_status.setObjectName("environmentSetupStatus")
        self.environment_status.setWordWrap(True)
        self.environment_normal_color = self.environment_status.palette().color(
            QPalette.ColorRole.WindowText
        )
        outer.addWidget(self.environment_status)

        self.cpu_status = QLabel()
        self.cpu_status.setObjectName("cpuTargetCallout")
        self.cpu_status.setWordWrap(True)
        self.cpu_status.setVisible(False)
        outer.addWidget(self.cpu_status)

        self.installer_update_status_label = QLabel()
        self.installer_update_status_label.setObjectName("installerUpdateStatus")
        self.installer_update_status_label.setWordWrap(True)
        self.installer_update_status_label.setVisible(False)
        outer.addWidget(self.installer_update_status_label)

        bulk_actions = QHBoxLayout()
        self.install_update_button = QPushButton("Install/update apps and plasmoids")
        self.install_update_button.setObjectName("installUpdateAppsAndPlasmoidsButton")
        self.install_update_button.setToolTip(
            "Install missing apps, update installed apps, then set up all Plasma widgets."
        )
        self.install_update_button.clicked.connect(self.install_update_apps_and_plasmoids)
        bulk_actions.addWidget(self.install_update_button)
        bulk_actions.addStretch(1)
        outer.addLayout(bulk_actions)

        for path_edit in (self.private_path, self.sync_path, self.zettelkasten_path):
            path_edit.textChanged.connect(self.refresh_path_status)
            path_edit.textChanged.connect(self.refresh_rows)

        self.table = QTableWidget(0, 8)
        self.table.setHorizontalHeaderLabels(
            [
                "Application",
                "Latest release",
                "Installed",
                "CPU",
                "Status",
                "Environment",
                "Action",
                "CI tests",
            ]
        )
        self.table.setAlternatingRowColors(True)
        self.table.setSelectionBehavior(QTableWidget.SelectionBehavior.SelectRows)
        self.table.setEditTriggers(QTableWidget.EditTrigger.NoEditTriggers)
        self.table.verticalHeader().setVisible(False)
        self.table.horizontalHeader().setStretchLastSection(False)
        self.table.horizontalHeader().setSectionResizeMode(0, QHeaderView.ResizeMode.ResizeToContents)
        self.table.horizontalHeader().setSectionResizeMode(1, QHeaderView.ResizeMode.ResizeToContents)
        self.table.horizontalHeader().setSectionResizeMode(2, QHeaderView.ResizeMode.ResizeToContents)
        self.table.horizontalHeader().setSectionResizeMode(3, QHeaderView.ResizeMode.ResizeToContents)
        self.table.horizontalHeader().setSectionResizeMode(4, QHeaderView.ResizeMode.ResizeToContents)
        self.table.horizontalHeader().setSectionResizeMode(5, QHeaderView.ResizeMode.Stretch)
        self.table.horizontalHeader().setSectionResizeMode(6, QHeaderView.ResizeMode.ResizeToContents)
        self.table.horizontalHeader().setSectionResizeMode(7, QHeaderView.ResizeMode.ResizeToContents)
        outer.addWidget(self.table, 1)

        note = QLabel(
            "Installed binaries go in the selected bin directory. The installer stores only the selected app data paths; secret values stay in the private repo's .env file."
        )
        note.setWordWrap(True)
        outer.addWidget(note)
        self.setCentralWidget(central)

        self._load_private_path()
        self.refresh_path_status()
        self._load_installed_state()
        if self.config_file.exists():
            try:
                configured_paths = model.load_config(self.config_file)
                self.service_status = model.reconcile_user_services(
                    model.xdg_config_home(),
                    configured_paths[model.PRIVATE_REPO_VARIABLE],
                    configured_paths[model.SYNC_REPO_VARIABLE],
                    self.data_home / "watchers" / "userscripts",
                )
            except (OSError, ValueError):
                self.service_status = ""
        else:
            self.service_status = ""
        try:
            self.sync_desktop_entries()
        except (OSError, ValueError):
            # A missing or partially removed binary must not prevent launch of
            # the installer; the next successful install reconciles entries.
            pass
        self.refresh_rows()
        if check_remote:
            self.check_installer_revision()
            self.check_latest_manifest()

    def _log(self, level: str, message: object) -> None:
        rendered = self.log.write(level, message)
        if self._logs_viewer is not None:
            self._logs_viewer.appendPlainText(rendered.rstrip("\n"))

    def _connect_process_logging(self, process: QProcess, label: str) -> None:
        for channel, signal_name in (
            ("stdout", "readyReadStandardOutput"),
            ("stderr", "readyReadStandardError"),
        ):
            signal = getattr(process, signal_name, None)
            if signal is not None:
                signal.connect(
                    partial(self._capture_process_output, process, label, channel)
                )

    def _capture_process_output(
        self,
        process: QProcess,
        label: str,
        channel: str,
        *,
        final: bool = False,
    ) -> None:
        reader = getattr(
            process,
            "readAllStandardOutput" if channel == "stdout" else "readAllStandardError",
            None,
        )
        key = (id(process), channel)
        buffer = self._process_log_buffers.setdefault(key, bytearray())
        if reader is not None:
            buffer.extend(bytes(reader()))
        while b"\n" in buffer:
            line, _, remainder = buffer.partition(b"\n")
            buffer[:] = remainder
            message = line.decode("utf-8", errors="replace").rstrip()
            self._log("PROCESS", f"{label} {channel}: {message}")
        if final:
            if buffer:
                self._log(
                    "PROCESS",
                    f"{label} {channel}: {bytes(buffer).decode('utf-8', errors='replace').rstrip()}",
                )
            self._process_log_buffers.pop(key, None)

    def _flush_process_output(self, process: QProcess, label: str) -> None:
        self._capture_process_output(process, label, "stdout", final=True)
        self._capture_process_output(process, label, "stderr", final=True)

    def _clear_logs_dialog(self, dialog: QDialog) -> None:
        if self._logs_dialog is dialog:
            self._logs_dialog = None
            self._logs_viewer = None

    def show_logs(self) -> None:
        if self._logs_dialog is not None:
            self._logs_dialog.raise_()
            self._logs_dialog.activateWindow()
            return

        dialog = QDialog(self)
        dialog.setObjectName("installerLogsDialog")
        dialog.setWindowTitle("CommonUI Installer Logs")
        dialog.resize(1000, 650)
        layout = QVBoxLayout(dialog)
        path_label = QLabel(f"Log file: {self.log.path}")
        path_label.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
        layout.addWidget(path_label)

        viewer = QPlainTextEdit(dialog)
        viewer.setObjectName("installerLogsText")
        viewer.setReadOnly(True)
        viewer.setPlainText(self.log.read_all())
        viewer.moveCursor(QTextCursor.MoveOperation.End)
        layout.addWidget(viewer, 1)

        actions = QHBoxLayout()
        refresh_button = QPushButton("Refresh", dialog)
        refresh_button.clicked.connect(
            lambda: viewer.setPlainText(self.log.read_all())
        )
        copy_button = QPushButton("Copy all", dialog)
        copy_button.clicked.connect(
            lambda: QApplication.clipboard().setText(viewer.toPlainText())
        )
        close_button = QPushButton("Close", dialog)
        close_button.clicked.connect(dialog.accept)
        actions.addWidget(refresh_button)
        actions.addWidget(copy_button)
        actions.addStretch(1)
        actions.addWidget(close_button)
        layout.addLayout(actions)

        self._logs_dialog = dialog
        self._logs_viewer = viewer
        dialog.finished.connect(
            lambda _result, current=dialog: self._clear_logs_dialog(current)
        )
        dialog.exec()

    def _load_private_path(self) -> None:
        try:
            configured = model.load_config(self.config_file)
            private_repo = configured[model.PRIVATE_REPO_VARIABLE] or os.environ.get(
                model.PRIVATE_REPO_VARIABLE, ""
            )
            sync_repo = configured[model.SYNC_REPO_VARIABLE] or os.environ.get(
                model.SYNC_REPO_VARIABLE, ""
            )
            zettelkasten_dir = configured[
                model.ZETTELKASTEN_DIRECTORY_VARIABLE
            ] or os.environ.get(model.ZETTELKASTEN_DIRECTORY_VARIABLE, "")
            private_repo, sync_repo, zettelkasten_dir = model.validate_paths(
                private_repo, sync_repo, zettelkasten_dir
            )
        except ValueError:
            private_repo = ""
            sync_repo = ""
            zettelkasten_dir = ""
        self.private_path.setText(private_repo)
        self.sync_path.setText(sync_repo)
        self.zettelkasten_path.setText(zettelkasten_dir)

    def _load_installed_state(self) -> None:
        try:
            self.installed = model.read_installed_state(model.installed_state_path(self.data_home))
            self.state_error = ""
        except ValueError as error:
            self.installed = {}
            self.state_error = str(error)

    def _private_repo(self) -> str:
        try:
            private_repo, _, _ = model.validate_paths(
                self.private_path.text(),
                self.sync_path.text(),
                self.zettelkasten_path.text(),
            )
            return private_repo
        except ValueError:
            return ""

    def _sync_repo(self) -> str:
        try:
            _, sync_repo, _ = model.validate_paths(
                self.private_path.text(),
                self.sync_path.text(),
                self.zettelkasten_path.text(),
            )
            return sync_repo
        except ValueError:
            return ""

    def _zettelkasten_dir(self) -> str:
        try:
            _, _, zettelkasten_dir = model.validate_paths(
                self.private_path.text(),
                self.sync_path.text(),
                self.zettelkasten_path.text(),
            )
            return zettelkasten_dir
        except ValueError:
            return ""

    @staticmethod
    def _existing_directory(path: str) -> str:
        return path if path and Path(path).is_dir() else ""

    def refresh_path_status(self, *_args: Any) -> None:
        path_names = (
            (model.PRIVATE_REPO_VARIABLE, self._private_repo()),
            (model.SYNC_REPO_VARIABLE, self._sync_repo()),
            (model.ZETTELKASTEN_DIRECTORY_VARIABLE, self._zettelkasten_dir()),
        )
        missing = [name for name, path in path_names if not self._existing_directory(path)]
        if missing:
            self.environment_status.setText(
                "Environment not ready: configure existing directories for "
                + ", ".join(missing)
            )
            palette = self.environment_status.palette()
            palette.setColor(QPalette.ColorRole.WindowText, QColor(self.warning_color))
            self.environment_status.setPalette(palette)
            font = self.environment_status.font()
            font.setBold(True)
            self.environment_status.setFont(font)
            return

        self.environment_status.setText("Environment ready: all configured paths exist.")
        palette = self.environment_status.palette()
        palette.setColor(QPalette.ColorRole.WindowText, self.environment_normal_color)
        self.environment_status.setPalette(palette)
        font = self.environment_status.font()
        font.setBold(False)
        self.environment_status.setFont(font)

    def _dotenv_path(self) -> Path | None:
        private_repo = self._private_repo()
        return Path(private_repo) / ".env" if private_repo else None

    def _requirements_text(self, app_id: str) -> tuple[str, bool]:
        try:
            missing = model.missing_requirements(
                app_id,
                self.manifest,
                os.environ,
                self._dotenv_path(),
                {
                    model.PRIVATE_REPO_VARIABLE: self._existing_directory(
                        self._private_repo()
                    ),
                    model.SYNC_REPO_VARIABLE: self._existing_directory(
                        self._sync_repo()
                    ),
                    model.ZETTELKASTEN_DIRECTORY_VARIABLE: self._existing_directory(
                        self._zettelkasten_dir()
                    ),
                },
            )
        except ValueError as error:
            return str(error), True
        if not missing:
            return "Ready", False
        summaries = [f"{item['name']} — {item['feature']}" for item in missing]
        return "WARNING: missing " + "; ".join(summaries), True

    def refresh_rows(self, *_args: Any) -> None:
        selected_cpu = self.cpu_combo.currentText()
        selected_app_id: str | None = None
        if self.table.selectionModel():
            selected_rows = self.table.selectionModel().selectedRows()
            if selected_rows:
                selected_item = self.table.item(selected_rows[0].row(), 0)
                if selected_item:
                    selected_app_id = selected_item.data(Qt.ItemDataRole.UserRole)
        if selected_app_id is None and self.initial_app_id:
            selected_app_id = self.initial_app_id
            self.initial_app_id = None
        self._load_installed_state()
        self.table.setRowCount(len(self.applications))
        ordered_applications = sorted(
            self.applications,
            key=self._table_priority,
        )
        for row, component in enumerate(ordered_applications):
            app_id = component["id"]
            installed = self.installed.get(app_id)
            component_available = selected_cpu in self.available_release_cpus.get(app_id, set())
            if self.release_verified and self.release_assets_verified and component_available:
                available_text = str(component.get("version", "unknown"))
                status = model.app_status(component, installed, selected_cpu, self.repo)
            elif self.release_verified and self.release_assets_verified:
                available_text = "Unavailable"
                status = "Release unavailable"
            elif self.release_checking:
                available_text = "Checking…"
                status = "Checking published assets"
            else:
                available_text = "Unavailable"
                status = "Unverified"
            values = (
                component.get("name", app_id),
                available_text,
                installed.get("version", "—") if installed else "—",
                installed.get("cpu", "—") if installed else "—",
            )
            for column, value in enumerate(values):
                item = QTableWidgetItem(str(value))
                if column == 0:
                    item.setData(Qt.ItemDataRole.UserRole, app_id)
                self.table.setItem(row, column, item)

            status_item = QTableWidgetItem(status)
            if status in {"Update available", "Release unavailable", "Unverified"}:
                status_item.setForeground(QColor(self.warning_color))
            self.table.setItem(row, 4, status_item)

            requirements_text, has_warning = self._requirements_text(app_id)
            requirements = QTableWidgetItem(requirements_text)
            requirements.setToolTip(requirements_text)
            if has_warning:
                requirements.setForeground(QColor(self.warning_color))
                requirements.setFont(QFont(requirements.font().family(), requirements.font().pointSize(), QFont.Weight.DemiBold))
            self.table.setItem(row, 5, requirements)

            if installed is None:
                action_text = "Install"
            elif status == "Up to date":
                action_text = "Reinstall"
            else:
                action_text = "Update"
            action = QPushButton(action_text)
            if action_text == "Reinstall":
                action.setToolTip("Download and reinstall this app's current release.")
            action.setEnabled(
                self._release_actions_ready() and component_available
            )
            action.clicked.connect(lambda _checked=False, app=app_id: self.install_app(app))
            self.table.setCellWidget(row, 6, action)

            test_status = self.release_test_statuses.get(app_id)
            test_results = {
                "pending": "Running",
                "success": "Passed",
                "failure": "Failed",
                "skipped": "Skipped",
            }
            tests_label = QLabel()
            if test_status:
                result = test_status["result"]
                display = test_results.get(result, "Unknown")
                url = html.escape(test_status["url"], quote=True)
                tests_label.setText(f'<a href="{url}">{display}</a>')
                tests_label.setToolTip(f"CI test result: {display}. Open the workflow run.")
                tests_label.setOpenExternalLinks(True)
            else:
                tests_label.setText("Unknown")
                tests_label.setToolTip("No CI test result is published for this release.")
            self.table.setCellWidget(row, 7, tests_label)

            self.table.item(row, 2).setToolTip(status)
            if status in {"Update available", "Unverified", "Release unavailable"}:
                self.table.item(row, 1).setToolTip(
                    "No complete published release for the selected CPU target was verified"
                )

        self._refresh_cpu_callout(selected_cpu)

        self.table.resizeRowsToContents()
        if selected_app_id:
            for row in range(self.table.rowCount()):
                item = self.table.item(row, 0)
                if item and item.data(Qt.ItemDataRole.UserRole) == selected_app_id:
                    self.table.selectRow(row)
                    self.table.scrollToItem(item)
                    break
        status_bar = self.statusBar()
        status_bar.setToolTip("")
        if self.installer_update_status:
            status_bar.showMessage(self.installer_update_status)
        elif self.state_error:
            status_bar.showMessage(f"Install state: {self.state_error}")
        elif self.release_check_error:
            status_bar.setToolTip(self.release_check_error)
            status_bar.showMessage(
                "Could not verify the latest public manifest and release assets; install/update is disabled"
            )
        elif self.release_checking:
            status_bar.showMessage("Checking the latest public manifest and release assets…")
        elif not self.release_verified:
            status_bar.showMessage("Latest public release manifest has not been checked")
        elif not self.release_assets_verified:
            status_bar.showMessage("Published release assets have not been verified")
        elif not self.cpus:
            status_bar.showMessage("The release manifest has no optimized CPU targets")
        elif shutil.which("gh") is None:
            status_bar.showMessage("Install GitHub CLI (gh) before installing releases")
        else:
            status_bar.showMessage("Latest manifest and published release assets verified")

        self.refresh_button.setEnabled(
            not self.release_checking
            and self.install_process is None
            and not self.install_queue
            and not self.installer_update_in_progress
        )
        self._refresh_bulk_action_buttons()

    def _table_priority(self, component: dict[str, Any]) -> int:
        """Keep new installs and actionable updates above already-current apps."""
        app_id = component["id"]
        installed = self.installed.get(app_id)
        if installed is None:
            return 0
        selected_cpu = self.cpu_combo.currentText()
        if (
            self.release_verified
            and self.release_assets_verified
            and selected_cpu in self.available_release_cpus.get(app_id, set())
            and model.app_status(component, installed, selected_cpu, self.repo) != "Up to date"
        ):
            return 1
        return 2

    def _refresh_cpu_callout(self, selected_cpu: str) -> None:
        callout = ""
        if not self.cpus:
            callout = "No optimized CPU target is available in the release manifest."
        elif self.release_verified and self.release_assets_verified:
            available_cpus = set().union(*self.available_release_cpus.values()) if self.available_release_cpus else set()
            if selected_cpu not in available_cpus:
                callout = (
                    f"CPU target '{selected_cpu}' is not available in the published releases. "
                    "Choose another CPU target."
                )
        self.cpu_status.setText(callout)
        self.cpu_status.setVisible(bool(callout))
        if callout:
            palette = self.cpu_status.palette()
            palette.setColor(QPalette.ColorRole.WindowText, QColor(self.warning_color))
            self.cpu_status.setPalette(palette)
            font = self.cpu_status.font()
            font.setBold(True)
            self.cpu_status.setFont(font)

    def _release_actions_ready(self) -> bool:
        return (
            self.install_process is None
            and not self.install_queue
            and bool(self.cpus)
            and not self.state_error
            and self.release_verified
            and self.release_assets_verified
            and not self.release_checking
            and not self.installer_update_in_progress
            and shutil.which("gh") is not None
        )

    def _bulk_action_app_ids(self, operation: str) -> list[str]:
        if operation not in {"install", "update"}:
            raise ValueError(f"unknown bulk install operation: {operation}")
        if not self._release_actions_ready():
            return []

        selected_cpu = self.cpu_combo.currentText()
        app_ids: list[str] = []
        for component in self.applications:
            app_id = component["id"]
            if selected_cpu not in self.available_release_cpus.get(app_id, set()):
                continue
            installed = self.installed.get(app_id)
            if operation == "install" and installed is None:
                app_ids.append(app_id)
            elif operation == "update" and installed is not None:
                if model.app_status(component, installed, selected_cpu, self.repo) != "Up to date":
                    app_ids.append(app_id)
        return app_ids

    def _refresh_bulk_action_buttons(self) -> None:
        install_ids = self._bulk_action_app_ids("install")
        update_ids = self._bulk_action_app_ids("update")
        busy = (
            self.install_process is not None
            or bool(self.install_queue)
            or self.release_checking
            or self.installer_update_in_progress
        )
        self.install_update_button.setEnabled(not busy)
        if install_ids or update_ids:
            self.install_update_button.setToolTip(
                f"Install {len(install_ids)} new apps and update {len(update_ids)} installed apps "
                f"for {self.cpu_combo.currentText()}, then set up all Plasma widgets."
            )
        else:
            self.install_update_button.setToolTip(
                "Set up all Plasma widgets and install or update apps when verified releases are available."
            )

    def _set_installer_update_status(self, message: str) -> None:
        self.installer_update_status = message
        self.installer_update_status_label.setText(message)
        self.installer_update_status_label.setVisible(bool(message))
        if message:
            self.statusBar().showMessage(message)

    def check_installer_revision(self) -> None:
        if not self_update.is_installed_package(self.apps_root):
            return
        request = QNetworkRequest(QUrl(self_update.revision_api_url()))
        request.setRawHeader(b"Accept", b"application/vnd.github+json")
        request.setRawHeader(b"User-Agent", b"commonui-apps-installer")
        request.setTransferTimeout(8_000)
        reply = self.network.get(request)
        reply.finished.connect(
            lambda current_reply=reply: self._installer_revision_finished(current_reply)
        )

    def _installer_revision_finished(self, reply: QNetworkReply) -> None:
        try:
            status_code = reply.attribute(QNetworkRequest.Attribute.HttpStatusCodeAttribute)
            if reply.error() != QNetworkReply.NetworkError.NoError or (
                status_code is not None and int(status_code) >= 400
            ):
                raise ValueError("GitHub did not return the current installer revision")
            revision = self_update.decode_revision_response(bytes(reply.readAll()))
        except (OSError, ValueError, TypeError) as error:
            self._log("ERROR", f"Installer revision check failed: {error}")
            self._set_installer_update_status(f"Could not check for installer updates: {error}")
        else:
            self._log("INFO", f"Latest installer revision: {revision}")
            if revision != self_update.installed_revision(self.apps_root):
                self._start_installer_update(revision)
            else:
                self._set_installer_update_status("")
        finally:
            reply.deleteLater()
            self.refresh_rows()

    def _start_installer_update(self, revision: str) -> None:
        if self.installer_update_process is not None:
            return
        self.installer_update_in_progress = True
        self.centralWidget().setEnabled(False)
        self._set_installer_update_status(
            "A newer installer revision is available. Building the update; "
            "you may be asked to authorize installation."
        )
        self._log("INFO", f"Starting installer self-update to {revision}")
        process = QProcess(self)
        self.installer_update_process = process
        self._connect_process_logging(process, "installer self-update")
        process.finished.connect(
            lambda exit_code, exit_status, current=process: self._installer_update_finished(
                current, exit_code, exit_status
            )
        )
        process.errorOccurred.connect(
            lambda error, current=process: self._installer_update_error(current, error)
        )
        process.setProgram(sys.executable)
        arguments = ["-m", "commonui_installer.self_update", "--revision", revision]
        process.setArguments(arguments)
        self._log(
            "INFO",
            "Starting command: " + shlex.join([sys.executable, *arguments]),
        )
        process.start()

    def _installer_update_error(
        self, process: QProcess, error: QProcess.ProcessError
    ) -> None:
        if process is not self.installer_update_process:
            return
        if error == QProcess.ProcessError.FailedToStart:
            self._log(
                "ERROR",
                "Installer self-update failed to start: "
                + (process.errorString() if hasattr(process, "errorString") else str(error)),
            )
            self._finish_installer_update(
                process, "Could not start the installer update process."
            )

    def _installer_update_finished(
        self,
        process: QProcess,
        exit_code: int,
        exit_status: QProcess.ExitStatus,
    ) -> None:
        if process is not self.installer_update_process:
            return
        self._flush_process_output(process, "installer self-update")
        self._log(
            "INFO" if exit_code == 0 else "ERROR",
            f"Installer self-update finished: exit_code={exit_code}, exit_status={exit_status}",
        )
        if exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit:
            start_time = self_update.process_start_time(os.getpid())
            if start_time is None:
                self._finish_installer_update(
                    process,
                    "The installer update was installed, but this process could not be restarted safely.",
                )
                return
            restart = QProcess(self)
            restart.setProgram(sys.executable)
            arguments = [
                "-m",
                "commonui_installer.self_update",
                "--restart-after-pid",
                str(os.getpid()),
                "--restart-start-time",
                start_time,
            ]
            for argument in self.restart_args:
                arguments.append(f"--restart-arg={argument}")
            restart.setArguments(arguments)
            self._log(
                "INFO",
                "Starting the updated installer after this window exits: "
                + shlex.join([sys.executable, *arguments]),
            )
            restarted, _pid = restart.startDetached()
            if restarted:
                self.close()
                QApplication.exit(0)
                return
            if self.single_instance is not None:
                self.single_instance.acquire()
            self._finish_installer_update(
                process,
                "The installer update was installed, but the updated GUI could not be restarted.",
            )
            return
        self._finish_installer_update(
            process,
            "Installer update failed or was cancelled. The current installer remains open.",
        )

    def _finish_installer_update(self, process: QProcess, message: str) -> None:
        if process is not self.installer_update_process:
            return
        self.installer_update_process = None
        self.installer_update_in_progress = False
        self.centralWidget().setEnabled(True)
        self._set_installer_update_status(message)
        process.deleteLater()
        self.refresh_rows()

    def check_latest_manifest(self, *_args: Any) -> None:
        try:
            url = model.github_manifest_url(self.repo)
        except ValueError as error:
            self.release_verified = False
            self.release_assets_verified = False
            self.available_release_cpus = {}
            self.release_test_statuses = {}
            self.release_checking = False
            self.release_check_error = str(error)
            self._log("ERROR", f"Could not prepare release manifest check: {error}")
            self.refresh_rows()
            return
        self._log("INFO", f"Checking latest release manifest: {url}")
        request = QNetworkRequest(QUrl(url))
        request.setRawHeader(b"Accept", b"application/vnd.github+json")
        request.setRawHeader(b"User-Agent", b"commonui-apps-installer")
        request.setTransferTimeout(12_000)
        self.release_verified = False
        self.release_assets_verified = False
        self.available_release_cpus = {}
        self.release_test_statuses = {}
        self.release_checking = True
        self.release_check_error = ""
        self.refresh_rows()
        reply = self.network.get(request)
        reply.finished.connect(lambda current_reply=reply: self._latest_manifest_finished(current_reply))

    def _latest_manifest_finished(self, reply: QNetworkReply) -> None:
        try:
            status_code = reply.attribute(QNetworkRequest.Attribute.HttpStatusCodeAttribute)
            if reply.error() != QNetworkReply.NetworkError.NoError or (
                status_code is not None and int(status_code) >= 400
            ):
                raise ValueError("GitHub did not return the latest release manifest")
            manifest = model.decode_github_manifest_response(bytes(reply.readAll()))
            self.manifest = manifest
            self.components = model.component_index(manifest)
            self.applications = model.installable_components(manifest)
            self.manifest_path = model.write_manifest_cache(self.data_home, manifest)
            new_cpus = [cpu for cpu in manifest.get("cpu_targets", {}) if cpu != "native"]
            selected_cpu = self.cpu_combo.currentText()
            self.cpu_combo.blockSignals(True)
            self.cpu_combo.clear()
            self.cpu_combo.addItems(new_cpus)
            if selected_cpu in new_cpus:
                self.cpu_combo.setCurrentText(selected_cpu)
            self.cpu_combo.blockSignals(False)
            self.cpus = new_cpus
            self.release_verified = True
            self.release_check_error = ""
            self._log(
                "INFO",
                f"Verified release manifest; {len(self.applications)} apps and "
                f"CPU targets: {', '.join(self.cpus)}",
            )
            self._load_installed_state()
            try:
                self.sync_desktop_entries()
            except (OSError, ValueError):
                pass
            reply.deleteLater()
            self._check_latest_release_assets()
            self.refresh_rows()
            return
        except (OSError, ValueError, TypeError) as error:
            self.release_verified = False
            self.release_assets_verified = False
            self.available_release_cpus = {}
            self.release_test_statuses = {}
            self.release_check_error = str(error)
            self._log("ERROR", f"Release manifest check failed: {error}")
        reply.deleteLater()
        self.release_checking = False
        self.refresh_rows()

    def _check_latest_release_assets(self) -> None:
        try:
            url = model.github_releases_url(self.repo)
        except ValueError as error:
            self.release_assets_verified = False
            self.release_check_error = str(error)
            self.release_checking = False
            self._log("ERROR", f"Could not prepare release asset check: {error}")
            self.refresh_rows()
            return
        self._log("INFO", f"Checking published release assets: {url}")
        request = QNetworkRequest(QUrl(url))
        request.setRawHeader(b"Accept", b"application/vnd.github+json")
        request.setRawHeader(b"User-Agent", b"commonui-apps-installer")
        request.setTransferTimeout(12_000)
        self.release_assets_verified = False
        self.release_pages = []
        self.release_page_urls = {url}
        reply = self.network.get(request)
        reply.finished.connect(
            lambda current_reply=reply: self._latest_release_assets_finished(current_reply)
        )

    def _latest_release_assets_finished(self, reply: QNetworkReply) -> None:
        follow_up = False
        try:
            status_code = reply.attribute(QNetworkRequest.Attribute.HttpStatusCodeAttribute)
            if reply.error() != QNetworkReply.NetworkError.NoError or (
                status_code is not None and int(status_code) >= 400
            ):
                raise ValueError("GitHub did not return the published release assets")
            try:
                page = json.loads(bytes(reply.readAll()).decode("utf-8"))
            except (UnicodeError, json.JSONDecodeError) as error:
                raise ValueError("GitHub returned an invalid published release page") from error
            if not isinstance(page, list) or not all(isinstance(item, dict) for item in page):
                raise ValueError("GitHub returned an invalid published release page")
            self.release_pages.extend(page)
            next_page = model.github_next_page_url(
                bytes(reply.rawHeader("Link")).decode("utf-8", errors="replace")
            )
            if next_page:
                if next_page in self.release_page_urls:
                    raise ValueError("GitHub returned a repeated release page")
                self.release_page_urls.add(next_page)
                follow_up = True
                reply.deleteLater()
                self._request_release_page(next_page)
                return
            self.available_release_cpus = model.decode_github_releases_response(
                json.dumps(self.release_pages).encode("utf-8"), self.manifest
            )
            self.release_test_statuses = model.decode_github_release_test_statuses(
                json.dumps(self.release_pages).encode("utf-8"), self.manifest, self.repo
            )
            self.release_assets_verified = True
            self.release_check_error = ""
            available = sum(bool(cpus) for cpus in self.available_release_cpus.values())
            self._log(
                "INFO",
                f"Verified release assets for {available}/{len(self.applications)} apps "
                f"across {len(self.release_pages)} release page(s)",
            )
        except (OSError, ValueError, TypeError) as error:
            self.release_assets_verified = False
            self.available_release_cpus = {}
            self.release_test_statuses = {}
            self.release_check_error = str(error)
            self._log("ERROR", f"Release asset check failed: {error}")
        finally:
            if not follow_up:
                self.release_checking = False
                reply.deleteLater()
                self.refresh_rows()

    def _request_release_page(self, url: str) -> None:
        request = QNetworkRequest(QUrl(url))
        request.setRawHeader(b"Accept", b"application/vnd.github+json")
        request.setRawHeader(b"User-Agent", b"commonui-apps-installer")
        request.setTransferTimeout(12_000)
        reply = self.network.get(request)
        reply.finished.connect(
            lambda current_reply=reply: self._latest_release_assets_finished(current_reply)
        )

    def browse_private_repo(self) -> None:
        selected = QFileDialog.getExistingDirectory(
            self, "Select private dotfiles repository", self.private_path.text()
        )
        if selected:
            self.private_path.setText(selected)

    def browse_sync_repo(self) -> None:
        selected = QFileDialog.getExistingDirectory(self, "Select dotfiles-sync repository", self.sync_path.text())
        if selected:
            self.sync_path.setText(selected)

    def browse_zettelkasten_dir(self) -> None:
        selected = QFileDialog.getExistingDirectory(
            self, "Select Zettelkasten notes repository", self.zettelkasten_path.text()
        )
        if selected:
            self.zettelkasten_path.setText(selected)

    def save_private_repo(self) -> None:
        try:
            private_repo, sync_repo, zettelkasten_dir = model.validate_paths(
                self.private_path.text(),
                self.sync_path.text(),
                self.zettelkasten_path.text(),
            )
            model.save_config(self.config_file, private_repo, sync_repo, zettelkasten_dir)
            service_status = model.reconcile_user_services(
                model.xdg_config_home(),
                private_repo,
                sync_repo,
                self.data_home / "watchers" / "userscripts",
            )
        except (OSError, ValueError) as error:
            QMessageBox.warning(self, "Could not save private repository", str(error))
            return
        self.private_path.setText(private_repo)
        self.sync_path.setText(sync_repo)
        self.zettelkasten_path.setText(zettelkasten_dir)
        self.service_status = service_status
        self.refresh_rows()
        self.statusBar().showMessage(
            f"Saved app data paths; no secret values were stored. {service_status}", 10000
        )

    def add_missing_env_variables(self) -> None:
        try:
            private_repo, sync_repo, zettelkasten_dir = model.validate_paths(
                self.private_path.text(),
                self.sync_path.text(),
                self.zettelkasten_path.text(),
            )
        except ValueError as error:
            QMessageBox.warning(self, "Invalid repository paths", str(error))
            return
        if not private_repo:
            QMessageBox.warning(
                self,
                "Private repository required",
                "Choose the private dotfiles repository directory first.",
            )
            return
        try:
            model.save_config(self.config_file, private_repo, sync_repo, zettelkasten_dir)
            service_status = model.reconcile_user_services(
                model.xdg_config_home(),
                private_repo,
                sync_repo,
                self.data_home / "watchers" / "userscripts",
            )
            names = model.env_requirement_names(self.manifest)
            added = model.add_missing_env_assignments(Path(private_repo) / ".env", names)
        except (OSError, ValueError) as error:
            QMessageBox.warning(self, "Could not update private .env", str(error))
            return
        if added:
            message = f"Added {len(added)} blank variable assignments to .env; fill in values to enable those features. {service_status}"
        else:
            message = f"All declared variables already exist in .env. {service_status}"
        self.refresh_rows()
        self.statusBar().showMessage(message, 10000)

    def setup_plasmoids(self) -> None:
        self.statusBar().showMessage(self._setup_plasmoids_summary(), 10000)

    def _setup_plasmoids_summary(self, *, force_restart: bool = False) -> str:
        self._log("INFO", "Setting up Plasma widgets from installed releases and checkouts")
        try:
            result = model.setup_plasmoids(
                apps_root=self.apps_root,
                data_home=self.data_home,
                config_home=model.xdg_config_home(),
                replace_foreign_roots=model.private_checkout_roots(self._private_repo()),
            )
        except (OSError, ValueError) as error:
            self._log("ERROR", f"Plasma widget setup failed: {error}")
            summary = f"Could not set up Plasma widgets: {error}"
            if force_restart:
                summary += " " + self._restart_plasmashell()
            return summary
        self._log("INFO", result)
        summary = str(result)
        if getattr(result, "updated", False) or force_restart:
            restart_status = self._restart_plasmashell()
            summary += " " + restart_status
        return summary

    def _component_has_plasmoid_bundle(self, app_id: str) -> bool:
        bundle = self.components.get(app_id, {}).get("plasmoid_bundle")
        return (
            isinstance(bundle, dict)
            and isinstance(bundle.get("install"), str)
            and bool(bundle["install"])
        )

    def _restart_plasmashell(self) -> str:
        current = self.plasmashell_restart_process
        if current is not None and current.state() != QProcess.ProcessState.NotRunning:
            return "Plasma Shell restart is already in progress."

        process = QProcess(self)
        process.setProgram("systemctl")
        process.setArguments(["--user", "restart", "plasma-plasmashell.service"])
        process.setProcessChannelMode(QProcess.ProcessChannelMode.MergedChannels)
        process.finished.connect(
            lambda exit_code, exit_status, current=process: self._plasmashell_restart_finished(
                current, exit_code, exit_status
            )
        )
        process.errorOccurred.connect(
            lambda error, current=process: self._plasmashell_restart_error(current, error)
        )
        self.plasmashell_restart_process = process
        self._log("INFO", "Restarting Plasma Shell through its systemd user service")
        process.start()
        return "Restarting Plasma Shell."

    def _plasmashell_restart_finished(
        self,
        process: QProcess,
        exit_code: int,
        exit_status: QProcess.ExitStatus,
    ) -> None:
        if process is not self.plasmashell_restart_process:
            return
        output = bytes(process.readAll()).decode("utf-8", errors="replace").strip()
        succeeded = exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit
        message = (
            "Plasma Shell restarted through its systemd user service."
            if succeeded
            else "Could not restart Plasma Shell through its systemd user service."
        )
        if output:
            message += " " + output
        self._log("INFO" if succeeded else "ERROR", message)
        self.plasmashell_restart_process = None
        process.deleteLater()

    def _plasmashell_restart_error(
        self,
        process: QProcess,
        error: QProcess.ProcessError,
    ) -> None:
        if process is not self.plasmashell_restart_process:
            return
        if error != QProcess.ProcessError.FailedToStart:
            return
        message = (
            "Could not start the Plasma Shell systemd restart: "
            + process.errorString()
        )
        self._log("ERROR", message)
        self.plasmashell_restart_process = None
        process.deleteLater()

    def install_app(self, app_id: str) -> None:
        self._start_install_queue(
            [app_id],
            f"Installing {app_id}",
            setup_plasmoids_after=self._component_has_plasmoid_bundle(app_id),
        )

    def install_update_apps_and_plasmoids(self, *_args: Any) -> None:
        app_ids = self._bulk_action_app_ids("install") + self._bulk_action_app_ids("update")
        if app_ids:
            self._start_install_queue(
                app_ids,
                "Installing and updating apps",
                setup_plasmoids_after=True,
            )
            return
        if not self._release_actions_ready():
            app_status = "App releases are not verified; no app installs or updates were started. "
        else:
            app_status = "No app installs or updates are available for this CPU. "
        self.statusBar().showMessage(
            app_status + self._setup_plasmoids_summary(),
            10000,
        )

    def _start_install_queue(
        self,
        app_ids: list[str],
        label: str,
        *,
        setup_plasmoids_after: bool = False,
    ) -> None:
        if self.install_process is not None or self.install_queue:
            return
        if not self._release_actions_ready():
            self.statusBar().showMessage(
                "Verify the latest public manifest and release assets before installing apps."
            )
            return
        if not self.release_script.is_file():
            QMessageBox.warning(self, "Installer unavailable", "The public app release helper is missing.")
            return
        self.install_queue = list(app_ids)
        self.install_queue_label = label
        self.install_queue_total = len(app_ids)
        self.install_queue_succeeded = []
        self.install_queue_failed = []
        self.install_queue_failure_details = {}
        self.setup_plasmoids_after_queue = setup_plasmoids_after
        self._log(
            "INFO",
            f"Starting install queue for CPU {self.cpu_combo.currentText()}: "
            f"{', '.join(app_ids)}",
        )
        self._start_next_install()

    def _start_next_install(self) -> None:
        while self.install_queue:
            app_id = self.install_queue.pop(0)
            try:
                backend = model.ReleaseBackend(
                    python=sys.executable,
                    release_script=self.release_script,
                    manifest_path=self.manifest_path,
                    repo=self.repo,
                    downloads_root=self.data_home / model.CONFIG_DIRECTORY / "downloads",
                    install_dir=self.install_dir,
                    data_home=self.data_home,
                )
                command = backend.command(app_id, self.cpu_combo.currentText())
            except ValueError as error:
                self.install_queue_failed.append(app_id)
                self.install_queue_failure_details[app_id] = str(error)
                self._log("ERROR", f"Could not prepare {app_id} install: {error}")
                if self.install_queue_total == 1:
                    QMessageBox.warning(self, "Could not prepare install", str(error))
                continue

            process = QProcess(self)
            self.install_process = process
            self.busy_app = app_id
            self._connect_process_logging(process, f"{app_id} install")
            process.finished.connect(
                lambda exit_code, exit_status, current=process: self._install_finished(
                    current, exit_code, exit_status
                )
            )
            process.errorOccurred.connect(
                lambda error, current=process: self._install_error(current, error)
            )
            self.refresh_rows()
            step = (
                len(self.install_queue_succeeded)
                + len(self.install_queue_failed)
                + 1
            )
            self.statusBar().showMessage(
                f"{self.install_queue_label} ({step}/{self.install_queue_total}): "
                f"{app_id} for {self.cpu_combo.currentText()}…"
            )
            process.setProgram(command[0])
            process.setArguments(command[1:])
            self._log("INFO", f"Starting command: {shlex.join(command)}")
            process.start()
            return

        self._finish_install_queue()

    def _install_error(
        self, process: QProcess, error: QProcess.ProcessError
    ) -> None:
        if process is not self.install_process:
            return
        if error == QProcess.ProcessError.FailedToStart:
            self._log(
                "ERROR",
                "App install process failed to start: "
                + (process.errorString() if hasattr(process, "errorString") else str(error)),
            )
            self._install_finished(process, 127, QProcess.ExitStatus.CrashExit)
            return
        self._log(
            "ERROR",
            "App install process error: "
            + (process.errorString() if hasattr(process, "errorString") else str(error)),
        )
        self.statusBar().showMessage("Could not start the release installer")

    def _install_finished(
        self,
        process: QProcess,
        exit_code: int,
        exit_status: QProcess.ExitStatus,
    ) -> None:
        if process is not self.install_process:
            return
        app_id = self.busy_app or "app"
        self._flush_process_output(process, f"{app_id} install")
        exit_status_name = getattr(exit_status, "name", str(exit_status))
        self._log(
            "INFO" if exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit else "ERROR",
            f"{app_id} install finished: exit_code={exit_code}, exit_status={exit_status_name}",
        )
        self.install_process = None
        self.busy_app = None
        if exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit:
            self.install_queue_succeeded.append(app_id)
        else:
            self.install_queue_failed.append(app_id)
            self.install_queue_failure_details[app_id] = (
                f"exit {exit_code} ({exit_status_name})"
            )
        process.deleteLater()
        self._start_next_install()

    def _finish_install_queue(self) -> None:
        total = self.install_queue_total
        succeeded = list(self.install_queue_succeeded)
        failed = list(self.install_queue_failed)
        failure_details = dict(self.install_queue_failure_details)
        setup_plasmoids_after = self.setup_plasmoids_after_queue
        self.install_queue = []
        self.install_queue_label = ""
        self.install_queue_total = 0
        self.install_queue_succeeded = []
        self.install_queue_failed = []
        self.install_queue_failure_details = {}
        self.setup_plasmoids_after_queue = False

        self._load_installed_state()
        service_status = "No app services need restarting."
        desktop_status = ""
        if succeeded:
            service_status = model.restart_services_for_installs(succeeded, self.manifest)
            try:
                created = self.sync_desktop_entries()
            except (OSError, ValueError) as error:
                desktop_status = f"Desktop entry update failed: {error}."
            else:
                label = "entry" if len(created) == 1 else "entries"
                desktop_status = f"Added {len(created)} desktop {label}."

        self.refresh_rows()
        if failed:
            failures = ", ".join(
                f"{app_id} ({failure_details.get(app_id, 'failed')})"
                for app_id in failed
            )
            message = (
                f"Installed {len(succeeded)} of {total} apps; failed: {failures}. "
                "See Logs for command output."
            )
        elif total == 1 and succeeded:
            message = f"Installed {succeeded[0]}."
        else:
            message = f"Installed all {len(succeeded)} apps."
        has_widget_bundle_update = any(
            self._component_has_plasmoid_bundle(app_id) for app_id in succeeded
        )
        widget_status = (
            self._setup_plasmoids_summary(force_restart=has_widget_bundle_update)
            if setup_plasmoids_after
            else ""
        )
        details = " ".join(
            part for part in (desktop_status, service_status, widget_status) if part
        )
        summary = " ".join((message, details)).strip()
        self._log("INFO" if not failed else "ERROR", summary)
        self.statusBar().showMessage(summary, 15000)

    def activate_existing_instance(self, app_id: str | None = None) -> None:
        if app_id:
            for row in range(self.table.rowCount()):
                item = self.table.item(row, 0)
                if item and item.data(Qt.ItemDataRole.UserRole) == app_id:
                    self.table.selectRow(row)
                    self.table.scrollToItem(item)
                    break
        self.showNormal()
        self.raise_()
        self.activateWindow()

    def sync_desktop_entries(self) -> list[Path]:
        installed = self.installed or model.read_installed_state(
            model.installed_state_path(self.data_home)
        )
        return model.sync_desktop_entries(
            manifest=self.manifest,
            apps_root=self.apps_root,
            data_home=self.data_home,
            install_dir=self.install_dir,
            installed=installed,
            launcher_source=Path(__file__).with_name("launch_app.py"),
        )


def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    parser = argparse.ArgumentParser(description="Install and launch public CommonUI app releases")
    parser.add_argument("--repo", default=os.environ.get("COMMONUI_APPS_REPO", model.DEFAULT_REPO))
    parser.add_argument("--apps-root", type=Path, help=argparse.SUPPRESS)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--release-script", type=Path)
    parser.add_argument("--app", help="Select this app in the release manager")
    parser.add_argument("--data-home", help="Override XDG_DATA_HOME for this launcher process")
    parser.add_argument("--install-dir", type=Path, default=Path.home() / ".local" / "bin")
    parser.add_argument(
        "--skip-release-check",
        action="store_true",
        help="Open without contacting GitHub; versions remain unverified and install/update is disabled",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    try:
        application = QApplication(sys.argv[:1])
        application.setApplicationName("commonui-installer")
        application.setApplicationDisplayName("CommonUI Apps Installer")
        application.setOrganizationName("CommonUI")
        application.setDesktopFileName("commonui-installer")
        application.setWindowIcon(installer_icon())
        single_instance = InstallerSingleInstance()
        if not single_instance.is_primary:
            single_instance.notify_existing(args.app)
            return 0

        apps_root = args.apps_root.expanduser() if args.apps_root else default_apps_root()
        manifest_path = args.manifest.expanduser() if args.manifest else apps_root / "release-components.json"
        release_script = args.release_script.expanduser() if args.release_script else apps_root / "scripts" / "app_release.py"
        data_home = _data_home_from_args(args.data_home)
        install_dir = args.install_dir.expanduser()
        if not install_dir.is_absolute():
            raise ValueError("--install-dir must be an absolute path")
        window = InstallerWindow(
            apps_root=apps_root,
            data_home=data_home,
            install_dir=install_dir,
            repo=args.repo,
            manifest_path=manifest_path,
            release_script=release_script,
            check_remote=not args.skip_release_check,
            initial_app_id=args.app,
            single_instance=single_instance,
        )
        single_instance.set_activation_handler(window.activate_existing_instance)
    except (OSError, RuntimeError, ValueError) as error:
        message = f"commonui-installer: {error}"
        print(message, file=sys.stdout, flush=True)
        print(message, file=sys.stderr, flush=True)
        return 2
    window.show()
    return application.exec()


if __name__ == "__main__":
    raise SystemExit(main())
