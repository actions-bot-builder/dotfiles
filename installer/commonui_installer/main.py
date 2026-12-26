"""PySide6 installer and launcher for published app binaries."""

from __future__ import annotations

import argparse
import base64
import hashlib
import html
import importlib.util
import json
import os
import re
import shlex
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
from collections.abc import Callable, Iterable
from functools import partial
from pathlib import Path
from typing import Any

from PySide6.QtCore import QLockFile, QProcess, QStandardPaths, Qt, QTimer, QUrl
from PySide6.QtGui import (
    QCloseEvent,
    QColor,
    QDesktopServices,
    QFont,
    QIcon,
    QPainter,
    QPalette,
    QPixmap,
    QTextCursor,
)
from PySide6.QtNetwork import (
    QLocalServer,
    QLocalSocket,
    QNetworkAccessManager,
    QNetworkReply,
    QNetworkRequest,
)
from PySide6.QtWidgets import (
    QApplication,
    QCheckBox,
    QComboBox,
    QDialog,
    QFileDialog,
    QGridLayout,
    QGroupBox,
    QHBoxLayout,
    QHeaderView,
    QInputDialog,
    QLabel,
    QLineEdit,
    QMainWindow,
    QMessageBox,
    QPlainTextEdit,
    QPushButton,
    QSpinBox,
    QStyle,
    QTableWidget,
    QTableWidgetItem,
    QVBoxLayout,
    QWidget,
)

from . import installer_logging, model, self_update

SERVICE_COMMAND_TIMEOUT_MS = 30_000
PLASMASHELL_TIMEOUT_MS = 30_000
CI_POLL_INTERVAL_MS = 60_000


class _GitHubRetryPending(Exception):
    """Signal a scheduled retry after GitHub rejected a stale CLI token."""


def development_build() -> bool:
    override = os.environ.get("DOTFILES_DEV_BUILD")
    if override is not None:
        return override.strip().lower() in {"1", "true", "yes", "on"}
    return any(
        (candidate / ".git").exists()
        and (candidate / "release-components.json").is_file()
        for candidate in Path(__file__).resolve().parents
    )


def default_apps_root() -> Path:
    for candidate in Path(__file__).resolve().parents:
        if (candidate / "release-components.json").is_file():
            return candidate
    installed = Path("/usr/lib/commonui-installer")
    if (installed / "release-components.json").is_file():
        return installed
    raise RuntimeError("could not find release-components.json beside the installer")


def token_color(apps_root: Path, role: str, default: str) -> str:
    candidates = (
        Path(apps_root) / "libs" / "common-qt" / "bindings" / "commonui_tokens.py",
        Path(__file__).with_name("commonui_tokens.py"),
        Path("/usr/share/commonui-installer/commonui_tokens.py"),
    )
    for candidate in candidates:
        if not candidate.is_file():
            continue
        try:
            spec = importlib.util.spec_from_file_location(
                "commonui_installer_tokens", candidate
            )
            if spec is None or spec.loader is None:
                continue
            module = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(module)
            color = module.COLORS.get(role)
            if isinstance(color, str) and color.startswith("#"):
                return color
        except (AttributeError, OSError, ImportError):
            continue
    return default


def warning_accent(apps_root: Path) -> str:
    return token_color(apps_root, "accent.warning", "#f0d8a0")


def _data_home_from_args(raw: str | None) -> Path:
    if raw:
        path = Path(raw).expanduser()
        if not path.is_absolute():
            raise ValueError("--data-home must be an absolute path")
        return path
    return model.xdg_data_home()


def _default_data_home() -> Path:
    try:
        return model.xdg_data_home()
    except ValueError:
        return Path.home() / ".local" / "share"


def installer_icon() -> QIcon:
    themed = QIcon.fromTheme("commonui-installer")
    if not themed.isNull():
        return themed
    icon_path = Path(__file__).parent / "assets" / "commonui-installer.svg"
    if icon_path.is_file():
        return QIcon(str(icon_path))
    return QIcon.fromTheme("system-software-install")


def github_icon() -> QIcon:
    icon_path = Path(__file__).parent / "assets" / "github.svg"
    if icon_path.is_file():
        return QIcon(str(icon_path))
    return QIcon.fromTheme("internet-web-browser")


class InstallerSingleInstance:
    """Keep one installer window per user and forward later launches to it."""

    def __init__(
        self,
        *,
        server_name: str | None = None,
        lock_path: Path | None = None,
        data_home: Path | None = None,
        repo: str | None = None,
        isolated_data_home: bool = False,
    ) -> None:
        uid = os.getuid() if hasattr(os, "getuid") else os.environ.get("USER", "user")
        identity = ""
        data_identity = str(
            (Path(data_home) if data_home is not None else _default_data_home())
            .expanduser()
            .resolve(strict=False)
        )
        default_data_identity = str(_default_data_home().resolve(strict=False))
        selected_repo = repo or model.DEFAULT_REPO
        if (
            isolated_data_home
            or data_identity != default_data_identity
            or selected_repo != model.DEFAULT_REPO
        ):
            identity = hashlib.sha256(
                f"{data_identity}\0{selected_repo}".encode()
            ).hexdigest()[:20]
        self.server_name = (
            server_name
            or f"commonui-apps-installer-{uid}{'-' + identity if identity else ''}"
        )
        if lock_path is None:
            runtime_dir = QStandardPaths.writableLocation(
                QStandardPaths.StandardLocation.RuntimeLocation
            )
            lock_dir = (
                Path(runtime_dir)
                if runtime_dir and (data_home is None or not identity)
                else (
                    Path(data_home) if data_home is not None else _default_data_home()
                )
                / model.CONFIG_DIRECTORY
            )
            lock_name = (
                f"instance-{identity}.lock"
                if identity
                else "commonui-apps-installer.lock"
            )
            lock_path = lock_dir / lock_name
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

    def notify_existing(self, request: str | None = None) -> bool:
        # Keep both keys so an older primary still understands an app request
        # while a newer primary can also receive notification commands.
        payload = (
            json.dumps({"request": request, "app_id": request}).encode("utf-8")
            + b"\n"
        )
        deadline = time.monotonic() + 2.0
        while time.monotonic() < deadline:
            socket = QLocalSocket()
            socket.connectToServer(
                self.server_name, QLocalSocket.OpenModeFlag.WriteOnly
            )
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

    def set_activation_handler(self, handler: Callable[[str | None], None]) -> None:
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
            socket.disconnected.connect(
                lambda current_key=key: self._buffers.pop(current_key, None)
            )
            socket.disconnected.connect(socket.deleteLater)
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
            document = json.loads(line.decode("utf-8"))
        except (UnicodeDecodeError, json.JSONDecodeError):
            document = {}
        request_value = None
        if isinstance(document, dict):
            # "request" is the newer key; "app_id" keeps mixed-version
            # machines working when an older secondary asks for an app.
            for key in ("request", "app_id"):
                value = document.get(key)
                if isinstance(value, str) and value:
                    request_value = value
                    break
        if self.activation_handler is not None:
            self.activation_handler(request_value)
        else:
            self._activation_pending = True
            self._pending_app_id = request_value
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
        install_updates: bool = False,
        initial_app_id: str | None = None,
        restart_args: list[str] | None = None,
        single_instance: InstallerSingleInstance | None = None,
        isolated_data_home: bool | None = None,
    ) -> None:
        super().__init__()
        self.apps_root = Path(apps_root)
        self.data_home = Path(data_home)
        self.data_home_isolated = (
            isolated_data_home
            if isolated_data_home is not None
            else self.data_home.resolve(strict=False)
            != _default_data_home().resolve(strict=False)
        )
        self.log = installer_logging.InstallerLog(
            self.data_home / model.CONFIG_DIRECTORY / "installer.log"
        )
        self._logs_dialog: QDialog | None = None
        self._logs_viewer: QPlainTextEdit | None = None
        self._process_log_buffers: dict[tuple[int, str], bytearray] = {}
        self.install_dir = Path(install_dir)
        self.repo = repo
        self.manifest_path_is_explicit = manifest_path is not None
        self.manifest_path = (
            Path(manifest_path)
            if manifest_path
            else self.apps_root / "release-components.json"
        )
        self.release_script = (
            Path(release_script)
            if release_script
            else self.apps_root / "scripts" / "app_release.py"
        )
        self.manifest = model.load_manifest(self.manifest_path)
        self.components = model.component_index(self.manifest)
        self.applications = model.installable_components(self.manifest)
        self.initial_app_id = initial_app_id
        self.check_remote = check_remote
        # Set by --install-updates or a forwarded notification request: run
        # the bulk app and widget update once releases are verified.
        self.install_updates = bool(install_updates)
        self.restart_args = list(sys.argv[1:] if restart_args is None else restart_args)
        self.single_instance = single_instance
        if initial_app_id and initial_app_id not in {
            item["id"] for item in self.applications
        }:
            raise ValueError(f"unknown installable app: {initial_app_id}")
        self.cpus = [
            cpu for cpu in self.manifest.get("cpu_targets", {}) if cpu != "native"
        ]
        if "native" in self.manifest.get("cpu_targets", {}):
            self.cpus.append("native")
        self.warning_color = warning_accent(self.apps_root)
        self.success_color = token_color(self.apps_root, "accent.success", "#9cc488")
        self.error_color = token_color(self.apps_root, "accent.danger", "#e08086")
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
        self.config_error = ""
        self.installed: dict[str, dict[str, str]] = {}
        self.development_builds: dict[str, dict[str, Any]] = {}
        self.release_verified = False
        self.release_assets_verified = False
        self.available_release_cpus: dict[str, set[str]] = {}
        self.available_release_versions: dict[str, dict[str, str]] = {}
        self.release_build_versions: dict[str, str] = {}
        self.latest_release_run: dict[str, Any] | None = None
        self.active_release_run_ids: list[int] = []
        self.installer_ci_pending = False
        self.installer_ci_failed = False
        self.installer_revision_sequence = 0
        self.remote_head_sequence = 0
        self.last_remote_revision = ""
        self.sdk_health_verified_revision = ""
        self.release_build_sequence = 0
        self.release_build_jobs_remaining = 0
        self.release_test_statuses: dict[str, dict[str, str]] = {}
        self.release_test_statuses_by_version: dict[str, dict[str, dict[str, str]]] = {}
        self.release_pages: list[dict[str, Any]] = []
        self.release_page_urls: set[str] = set()
        self.manifest_request_sequence = 0
        self.release_request_sequence = 0
        self.release_checking = False
        self.release_check_error = ""
        self.github_token = ""
        self.github_auth_checked = False
        self.github_auth_process: QProcess | None = None
        self.pending_installer_revision_check = False
        self.pending_manifest_check = False
        self.pending_remote_head_check = False
        self.installer_update_process: QProcess | None = None
        self.installer_update_in_progress = False
        self.installer_update_status = ""
        self.installer_update_build_stage = "installer package"
        self.pending_installer_revision: str | None = None
        self.installer_update_ready_revision: str | None = None
        self.installer_update_notification_process: QProcess | None = None
        self.installer_update_notified_revision: str = ""
        self._allow_close_for_restart = False
        self.service_process: QProcess | None = None
        self.service_command_timer: QTimer | None = None
        self.service_queue: list[tuple[str, str]] = []
        self.service_mode = ""
        self.service_restarted: list[str] = []
        self.service_failed: list[str] = []
        self.service_active: list[str] = []
        self.service_reload_failed = False
        self.pending_service_sequence: tuple[str, list[str]] | None = None
        self.plasmashell_restart_process: QProcess | None = None
        self.plasmashell_restart_timer: QTimer | None = None
        self.installer_sdk_repair_revision: str | None = None
        self.network = QNetworkAccessManager(self)

        title = "CommonUI Apps Installer"
        if development_build():
            title += " (DEVELOPMENT)"
        self.setWindowTitle(title)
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
        self.repo_button = QPushButton(self.repo)
        self.repo_button.setObjectName("githubRepoButton")
        self.repo_button.setIcon(self._tinted_icon(github_icon()))
        try:
            repo_url = model.github_repo_url(self.repo)
        except ValueError:
            self.repo_button.setEnabled(False)
        else:
            self.repo_button.setToolTip(f"Open {repo_url} in browser")
            self.repo_button.clicked.connect(self.open_github_repo)
        controls.addWidget(self.repo_button)
        controls.addSpacing(24)
        controls.addWidget(QLabel("CPU target:"))
        self.cpu_combo = QComboBox()
        self.cpu_combo.addItems(self.cpus)
        detected_cpu = model.detect_cpu_target(self.manifest.get("cpu_targets", {}))
        if detected_cpu in self.cpus:
            self.cpu_combo.setCurrentText(detected_cpu)
        elif not detected_cpu:
            self.cpu_combo.setCurrentIndex(-1)
        self._set_native_cpu_tooltip()
        self.cpu_combo.currentIndexChanged.connect(self.refresh_rows)
        controls.addWidget(self.cpu_combo)
        self.refresh_button = QPushButton("Refresh releases and autoheal")
        self.refresh_button.setToolTip(
            "Refresh published app releases and check installer/CommonUI SDK status."
        )
        self.refresh_button.clicked.connect(self.refresh_release_state)
        controls.addWidget(self.refresh_button)
        self.logs_button = QPushButton("Logs")
        self.logs_button.setObjectName("installerLogsButton")
        self.logs_button.setToolTip(
            "Show the installer log and captured app install output."
        )
        self.logs_button.clicked.connect(self.show_logs)
        controls.addWidget(self.logs_button)
        self.login_update_check = QCheckBox("Check for updates after login")
        self.login_update_check.setObjectName("loginUpdateCheckBox")
        self.login_update_check.setToolTip(
            "Check once after each Plasma login and notify about app updates or newly released apps."
        )
        self.login_update_check.toggled.connect(self.set_login_update_check)
        controls.addWidget(self.login_update_check)
        self.sudo_button = QPushButton("Remember sudo password…")
        self.sudo_button.setObjectName("sudoPasswordButton")
        self.sudo_button.setToolTip(
            "Store the sudo password in the desktop wallet so installer updates install "
            "without a password prompt. Click again to replace or forget it."
        )
        self.sudo_button.clicked.connect(self.edit_stored_sudo_password)
        controls.addWidget(self.sudo_button)
        controls.addStretch(1)
        outer.addLayout(controls)

        private_group = QGroupBox("Repository and app data paths")
        private_grid = QGridLayout(private_group)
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
        private_grid.addWidget(QLabel("Private repo:"), 0, 0)
        private_grid.addWidget(self.private_path, 0, 1)
        private_grid.addWidget(self.browse_button, 0, 2)
        private_grid.addWidget(QLabel("Sync repo:"), 1, 0)
        private_grid.addWidget(self.sync_path, 1, 1)
        private_grid.addWidget(self.browse_sync_button, 1, 2)
        private_grid.addWidget(QLabel("Zettelkasten dir:"), 2, 0)
        private_grid.addWidget(self.zettelkasten_path, 2, 1)
        private_grid.addWidget(self.browse_zettelkasten_button, 2, 2)
        private_grid.addWidget(self.save_path_button, 3, 1)
        private_grid.addWidget(self.add_env_button, 3, 2)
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

        self.release_workflow_status = QLabel()
        self.release_workflow_status.setObjectName("releaseWorkflowStatus")
        self.release_workflow_status.setWordWrap(True)
        self.release_workflow_status.setTextFormat(Qt.TextFormat.RichText)
        self.release_workflow_status.setTextInteractionFlags(
            Qt.TextInteractionFlag.TextBrowserInteraction
        )
        self.release_workflow_status.setOpenExternalLinks(True)
        self.release_workflow_status.setVisible(False)
        outer.addWidget(self.release_workflow_status)

        self.installer_update_status_label = QLabel()
        self.installer_update_status_label.setObjectName("installerUpdateStatus")
        self.installer_update_status_label.setWordWrap(True)
        self.installer_update_status_label.setVisible(False)
        self.installer_update_normal_color = (
            self.installer_update_status_label.palette().color(
                QPalette.ColorRole.WindowText
            )
        )
        outer.addWidget(self.installer_update_status_label)

        plasmoid_row = QHBoxLayout()
        self.plasmoid_status = QLabel()
        self.plasmoid_status.setObjectName("plasmoidStatus")
        self.plasmoid_status.setWordWrap(True)
        self.plasmoid_status.setVisible(False)
        self.repair_plasmoids_button = QPushButton("Repair Plasma widgets")
        self.repair_plasmoids_button.setObjectName("repairPlasmoidsButton")
        self.repair_plasmoids_button.setToolTip(
            "Update or relink Plasma widgets and restart Plasma Shell."
        )
        self.repair_plasmoids_button.setVisible(False)
        self.repair_plasmoids_button.clicked.connect(self.repair_plasmoids)
        plasmoid_row.addWidget(self.plasmoid_status, 1)
        plasmoid_row.addWidget(self.repair_plasmoids_button)
        outer.addLayout(plasmoid_row)

        self.cancel_installer_update_button = QPushButton("Cancel update", self)
        self.cancel_installer_update_button.setObjectName("cancelInstallerUpdateButton")
        self.cancel_installer_update_button.setToolTip(
            "Stop the installer update after the current build or package step."
        )
        self.cancel_installer_update_button.setVisible(False)
        self.cancel_installer_update_button.clicked.connect(
            self.cancel_installer_update
        )
        self.statusBar().addPermanentWidget(self.cancel_installer_update_button)

        # Installer updates never start on their own: when one is verified and
        # ready, the window offers it here and through a critical desktop
        # notification whose Update action goes down the same path.
        self.install_installer_update_button = QPushButton("Update installer", self)
        self.install_installer_update_button.setObjectName("installInstallerUpdateButton")
        self.install_installer_update_button.setToolTip(
            "Install the ready installer update, then update apps and Plasma widgets after the restart."
        )
        self.install_installer_update_button.setVisible(False)
        self.install_installer_update_button.clicked.connect(
            self.request_installer_update_now
        )
        self.statusBar().addPermanentWidget(self.install_installer_update_button)

        bulk_actions = QHBoxLayout()
        self.install_update_button = QPushButton("Install/update apps and plasmoids")
        self.install_update_button.setObjectName("installUpdateAppsAndPlasmoidsButton")
        self.install_update_button.setToolTip(
            "Install missing apps, update installed apps, then set up all Plasma widgets."
        )
        self.install_update_button.clicked.connect(
            self.install_update_apps_and_plasmoids
        )
        bulk_actions.addWidget(self.install_update_button)
        self.reinstall_everything_button = QPushButton("Reinstall everything")
        self.reinstall_everything_button.setObjectName("reinstallEverythingButton")
        self.reinstall_everything_button.setToolTip(
            "Reinstall every app with a verified release for this CPU, then set up all Plasma widgets."
        )
        self.reinstall_everything_button.clicked.connect(self.reinstall_everything)
        bulk_actions.addWidget(self.reinstall_everything_button)
        bulk_actions.addStretch(1)
        outer.addLayout(bulk_actions)

        self.path_refresh_timer = QTimer(self)
        self.path_refresh_timer.setSingleShot(True)
        self.path_refresh_timer.setInterval(250)
        self.path_refresh_timer.timeout.connect(
            lambda: self.refresh_rows(preserve_status=True)
        )
        for path_edit in (self.private_path, self.sync_path, self.zettelkasten_path):
            path_edit.textChanged.connect(self.refresh_path_status)
            path_edit.textChanged.connect(self._schedule_rows_refresh)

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
        self.table.horizontalHeader().setSectionResizeMode(
            0, QHeaderView.ResizeMode.ResizeToContents
        )
        self.table.horizontalHeader().setSectionResizeMode(
            1, QHeaderView.ResizeMode.ResizeToContents
        )
        self.table.horizontalHeader().setSectionResizeMode(
            2, QHeaderView.ResizeMode.ResizeToContents
        )
        self.table.horizontalHeader().setSectionResizeMode(
            3, QHeaderView.ResizeMode.ResizeToContents
        )
        self.table.horizontalHeader().setSectionResizeMode(
            4, QHeaderView.ResizeMode.ResizeToContents
        )
        self.table.horizontalHeader().setSectionResizeMode(
            5, QHeaderView.ResizeMode.Stretch
        )
        self.table.horizontalHeader().setSectionResizeMode(
            6, QHeaderView.ResizeMode.ResizeToContents
        )
        self.table.horizontalHeader().setSectionResizeMode(
            7, QHeaderView.ResizeMode.ResizeToContents
        )
        outer.addWidget(self.table, 1)
        self.setCentralWidget(central)

        self._load_private_path()
        self._load_login_update_check()
        self.refresh_path_status()
        self._load_installed_state()
        if self.config_file.exists():
            try:
                configured_paths = model.load_config(self.config_file)
                if self.data_home_isolated:
                    self.service_status = "Saved isolated app paths; user service configuration was left unchanged."
                else:
                    changed = model.write_user_service_dropins(
                        model.xdg_config_home(),
                        configured_paths[model.PRIVATE_REPO_VARIABLE],
                        configured_paths[model.SYNC_REPO_VARIABLE],
                        self.data_home / "watchers" / "userscripts",
                    )
                    self.service_status = self._reconcile_user_services(changed)
            except (OSError, ValueError) as error:
                self.service_status = ""
                self._log("WARNING", f"Could not reconcile user services: {error}")
        else:
            self.service_status = ""
        if self.service_status:
            self._log("INFO", self.service_status)
        try:
            self.sync_desktop_entries()
        except (OSError, ValueError) as error:
            # A missing or partially removed binary must not prevent launch of
            # the installer; the next successful install reconciles entries.
            self._log("WARNING", f"Could not refresh desktop entries: {error}")
        self.refresh_rows()
        self.ci_poll_timer = QTimer(self)
        self.ci_poll_timer.setInterval(CI_POLL_INTERVAL_MS)
        self.ci_poll_timer.timeout.connect(self._poll_active_ci)
        self._auto_heal_plasmoids()
        if check_remote:
            self.check_installer_revision()
            self.check_latest_manifest()
            self._sync_ci_poll_timer()

    def closeEvent(self, event: QCloseEvent) -> None:
        if self._allow_close_for_restart:
            self._stop_installer_update_notification()
            self.ci_poll_timer.stop()
            event.accept()
            return
        if (
            self.install_process is not None
            or self.install_queue
            or self.installer_update_in_progress
            or self.service_process is not None
            or (
                self.plasmashell_restart_process is not None
                and self.plasmashell_restart_process.state()
                != QProcess.ProcessState.NotRunning
            )
        ):
            self.statusBar().showMessage("Finish the current operation before closing.")
            event.ignore()
            return
        self._stop_installer_update_notification()
        self.ci_poll_timer.stop()
        event.accept()

    def _schedule_rows_refresh(self, *_args: Any) -> None:
        self.path_refresh_timer.start()

    def _log(self, level: str, message: object) -> None:
        rendered = self.log.write(level, message)
        if self._logs_viewer is not None:
            self._logs_viewer.appendPlainText(rendered.rstrip("\n"))

    def _github_cache_path(self, url: str) -> Path:
        name = hashlib.sha256(url.encode("utf-8")).hexdigest() + ".json"
        return self.data_home / model.CONFIG_DIRECTORY / "github-http-cache" / name

    def _github_cached_response(self, url: str) -> tuple[str, bytes, str] | None:
        path = self._github_cache_path(url)
        if path.is_symlink() or not path.is_file():
            return None
        try:
            payload = json.loads(path.read_text(encoding="utf-8"))
            etag = payload.get("etag")
            body = payload.get("body")
            link = payload.get("link", "")
            if (
                not isinstance(etag, str)
                or not etag
                or any(character in etag for character in ("\r", "\n", "\0"))
                or not isinstance(body, str)
                or not isinstance(link, str)
                or any(character in link for character in ("\r", "\0"))
            ):
                return None
            return etag, base64.b64decode(body, validate=True), link
        except (OSError, UnicodeError, json.JSONDecodeError, ValueError):
            return None

    def _github_request(self, url: str, timeout_ms: int) -> QNetworkRequest:
        request = QNetworkRequest(QUrl(url))
        request.setRawHeader(b"Accept", b"application/vnd.github+json")
        request.setRawHeader(b"User-Agent", b"commonui-apps-installer")
        request.setTransferTimeout(timeout_ms)
        if self.github_token:
            request.setRawHeader(
                b"Authorization", f"Bearer {self.github_token}".encode("ascii")
            )
        cached = self._github_cached_response(url)
        if cached is not None:
            request.setRawHeader(
                b"If-None-Match", cached[0].encode("ascii", errors="ignore")
            )
        return request

    def _github_get(self, url: str, timeout_ms: int) -> QNetworkReply:
        reply = self.network.get(self._github_request(url, timeout_ms))
        reply.setProperty("commonui-request-url", url)
        reply.setProperty("commonui-request-timeout-ms", timeout_ms)
        return reply

    def _github_fetch_uncached(self, url: str, timeout_ms: int) -> bytes:
        headers = {
            "Accept": "application/vnd.github+json",
            "User-Agent": "commonui-apps-installer",
        }
        if self.github_token:
            headers["Authorization"] = f"Bearer {self.github_token}"
        request = urllib.request.Request(url, headers=headers)
        try:
            with urllib.request.urlopen(
                request, timeout=max(1.0, timeout_ms / 1000)
            ) as response:
                return response.read()
        except (urllib.error.URLError, TimeoutError, OSError) as error:
            raise ValueError(f"GitHub request failed: {error}") from error

    def _ensure_github_auth(self) -> bool:
        if self.github_auth_checked:
            return True
        if self.github_auth_process is not None:
            return False
        gh = shutil.which("gh")
        if not gh:
            self.github_auth_checked = True
            return True
        process = QProcess(self)
        self.github_auth_process = process
        process.finished.connect(
            lambda exit_code, exit_status, current=process: self._github_auth_finished(
                current, exit_code, exit_status
            )
        )
        process.errorOccurred.connect(
            lambda error, current=process: self._github_auth_error(current, error)
        )
        process.setProgram(gh)
        process.setArguments(["auth", "token", "--hostname", "github.com"])
        process.start()
        return False

    def _github_auth_finished(
        self,
        process: QProcess,
        exit_code: int,
        exit_status: QProcess.ExitStatus,
    ) -> None:
        if process is not self.github_auth_process:
            return
        if exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit:
            token = (
                bytes(process.readAllStandardOutput())
                .decode("ascii", errors="ignore")
                .strip()
            )
            if re.fullmatch(r"[A-Za-z0-9_]+", token):
                self.github_token = token
        self.github_auth_process = None
        self.github_auth_checked = True
        process.deleteLater()
        self._start_pending_github_checks()

    def _github_auth_error(
        self, process: QProcess, error: QProcess.ProcessError
    ) -> None:
        if (
            process is not self.github_auth_process
            or error != QProcess.ProcessError.FailedToStart
        ):
            return
        self.github_auth_process = None
        self.github_auth_checked = True
        process.deleteLater()
        self._start_pending_github_checks()

    def _start_pending_github_checks(self) -> None:
        if self.pending_installer_revision_check:
            self.pending_installer_revision_check = False
            self.check_installer_revision()
        if self.pending_manifest_check:
            self.pending_manifest_check = False
            self.check_latest_manifest()
        if self.pending_remote_head_check:
            self.pending_remote_head_check = False
            self._check_remote_head()

    def _github_reply_payload(self, reply: QNetworkReply) -> bytes:
        status_value = reply.attribute(
            QNetworkRequest.Attribute.HttpStatusCodeAttribute
        )
        status_code = int(status_value) if status_value is not None else None
        url = reply.property("commonui-request-url") or reply.url().toString()
        if status_code == 304:
            cached = self._github_cached_response(url)
            if cached is not None:
                return cached[1]
            timeout_value = None
            try:
                timeout_value = reply.property("commonui-request-timeout-ms")
            except AttributeError:
                pass
            timeout_ms = (
                int(timeout_value)
                if isinstance(timeout_value, (int, float)) and timeout_value > 0
                else 8_000
            )
            return self._github_fetch_uncached(url, timeout_ms)
        if reply.error() != QNetworkReply.NetworkError.NoError or (
            status_code is not None and status_code >= 400
        ):
            if status_code == 401 and self.github_token:
                self.github_token = ""
                self._log(
                    "WARNING", "GitHub rejected the saved CLI token; retrying publicly"
                )
                self.pending_installer_revision_check = True
                self.pending_manifest_check = True
                self.pending_remote_head_check = True
                QTimer.singleShot(0, self._start_pending_github_checks)
                raise _GitHubRetryPending()
            detail = (
                f"GitHub returned HTTP {status_code}"
                if status_code is not None
                else "GitHub request failed"
            )
            raise ValueError(detail)
        body = bytes(reply.readAll())
        etag = bytes(reply.rawHeader("ETag")).decode("ascii", errors="ignore").strip()
        link = bytes(reply.rawHeader("Link")).decode("utf-8", errors="replace")
        if etag and body:
            cache_path = self._github_cache_path(url)
            cache_payload = json.dumps(
                {
                    "etag": etag,
                    "body": base64.b64encode(body).decode("ascii"),
                    "link": link,
                },
                separators=(",", ":"),
            ).encode("utf-8")
            try:
                cache_path.parent.mkdir(parents=True, exist_ok=True, mode=0o700)
                cache_path.parent.chmod(0o700)
                model._atomic_write(cache_path, cache_payload, 0o600)
            except OSError as error:
                self._log("WARNING", f"Could not cache GitHub response: {error}")
        else:
            cache_path = self._github_cache_path(url)
            if cache_path.is_file() or cache_path.is_symlink():
                cache_path.unlink(missing_ok=True)
        return body

    def _github_reply_link(self, reply: QNetworkReply) -> str:
        status_value = reply.attribute(
            QNetworkRequest.Attribute.HttpStatusCodeAttribute
        )
        status_code = int(status_value) if status_value is not None else None
        if status_code == 304:
            url = reply.property("commonui-request-url") or reply.url().toString()
            cached = self._github_cached_response(url)
            return cached[2] if cached is not None else ""
        return bytes(reply.rawHeader("Link")).decode("utf-8", errors="replace")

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
            if label == "installer self-update":
                self._update_installer_build_progress(message)
        if final:
            if buffer:
                self._log(
                    "PROCESS",
                    f"{label} {channel}: {bytes(buffer).decode('utf-8', errors='replace').rstrip()}",
                )
            self._process_log_buffers.pop(key, None)

    def _update_installer_build_progress(self, message: str) -> None:
        if message.startswith("STATUS: "):
            status = message[len("STATUS: ") :]
            normalized = status.lower()
            if "commonui sdk" in normalized or "commonqt" in normalized:
                self.installer_update_build_stage = "CommonUI SDK"
            elif "prerequisite" in normalized:
                self.installer_update_build_stage = "self-update build prerequisites"
            elif "building" in normalized and "installer" in normalized:
                self.installer_update_build_stage = "installer package"
            self._set_installer_update_status(status)
            return
        match = re.match(r"^\[(\d+)/(\d+)\] ", message)
        if match is None:
            return
        self._set_installer_update_status(
            f"Building {self.installer_update_build_stage}: "
            f"{match.group(1)}/{match.group(2)} steps"
        )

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
        header = QHBoxLayout()
        path_label = QLabel(f"Log file: {self.log.path}")
        path_label.setTextInteractionFlags(Qt.TextInteractionFlag.TextSelectableByMouse)
        header.addWidget(path_label, 1)

        header.addWidget(QLabel("Show last:", dialog))
        hours_spin = QSpinBox(dialog)
        hours_spin.setObjectName("installerLogsHoursSpin")
        hours_spin.setRange(1, 24 * 365)
        hours_spin.setValue(installer_logging.DEFAULT_LOG_HOURS)
        hours_spin.setSuffix(" h")
        hours_spin.setToolTip(
            "Filter out log entries older than this many hours."
        )
        header.addWidget(hours_spin)
        layout.addLayout(header)

        viewer = QPlainTextEdit(dialog)
        viewer.setObjectName("installerLogsText")
        viewer.setReadOnly(True)
        viewer.setPlaceholderText("No log entries within the selected time range.")

        def reload_logs() -> None:
            viewer.setPlainText(self.log.read_recent(hours_spin.value()))
            viewer.moveCursor(QTextCursor.MoveOperation.End)

        reload_logs()
        hours_spin.valueChanged.connect(lambda _value: reload_logs())
        layout.addWidget(viewer, 1)

        actions = QHBoxLayout()
        refresh_button = QPushButton("Refresh", dialog)
        refresh_button.clicked.connect(reload_logs)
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
            configured = model.load_config_fields(self.config_file)
            self.config_error = ""
        except ValueError as error:
            configured = {}
            self.config_error = str(error)
            self._log("WARNING", f"Could not load installer path config: {error}")
        validators = (
            (model.PRIVATE_REPO_VARIABLE, model.validate_private_repo_path),
            (model.SYNC_REPO_VARIABLE, model.validate_sync_repo_path),
            (
                model.ZETTELKASTEN_DIRECTORY_VARIABLE,
                model.validate_zettelkasten_dir,
            ),
        )
        values: dict[str, str] = {}
        for name, validator in validators:
            raw = configured.get(name, "") or os.environ.get(name, "")
            try:
                values[name] = validator(raw)
            except ValueError:
                values[name] = ""
        private_repo = values[model.PRIVATE_REPO_VARIABLE]
        sync_repo = values[model.SYNC_REPO_VARIABLE]
        zettelkasten_dir = values[model.ZETTELKASTEN_DIRECTORY_VARIABLE]
        self.private_path.setText(private_repo)
        self.sync_path.setText(sync_repo)
        self.zettelkasten_path.setText(zettelkasten_dir)

    def _config_home(self) -> Path:
        if self.data_home_isolated:
            return self.data_home / "isolated-config-home"
        return model.xdg_config_home()

    def _login_update_check_command(self) -> list[str]:
        return [
            *model.default_login_update_check_command(),
            "--data-home",
            str(self.data_home),
        ]

    def _load_login_update_check(self) -> None:
        loaded = True
        try:
            enabled = model.load_config_login_update_check(self.config_file)
        except ValueError as error:
            enabled = False
            loaded = False
            self._log("WARNING", f"Could not load login update check setting: {error}")
        self.login_update_check.blockSignals(True)
        self.login_update_check.setChecked(enabled)
        self.login_update_check.blockSignals(False)
        if loaded:
            self._reconcile_login_update_autostart(enabled)

    def _reconcile_login_update_autostart(self, enabled: bool) -> None:
        path = model.login_update_autostart_path(self._config_home())
        try:
            if enabled:
                model.write_login_update_autostart(
                    path, self._login_update_check_command()
                )
            else:
                model.remove_login_update_autostart(path)
        except (OSError, ValueError) as error:
            self._log("WARNING", f"Could not update login autostart entry: {error}")

    def set_login_update_check(self, checked: bool) -> None:
        path = model.login_update_autostart_path(self._config_home())
        try:
            model.save_login_update_check(self.config_file, checked)
            if checked:
                model.write_login_update_autostart(
                    path, self._login_update_check_command()
                )
            else:
                model.remove_login_update_autostart(path)
        except (OSError, ValueError) as error:
            try:
                model.save_login_update_check(self.config_file, not checked)
            except (OSError, ValueError):
                pass
            self.login_update_check.blockSignals(True)
            self.login_update_check.setChecked(not checked)
            self.login_update_check.blockSignals(False)
            QMessageBox.warning(self, "Could not change login update check", str(error))
            return
        self.config_error = ""
        message = (
            "Updates will be checked once after each Plasma login."
            if checked
            else "Login update checks disabled."
        )
        self._log("INFO", message)
        self.statusBar().showMessage(message, 10000)

    def edit_stored_sudo_password(self, *_args: Any) -> None:
        """Store, replace, or forget the wallet sudo password on request."""
        try:
            remembered = model.stored_sudo_password()
        except (OSError, ValueError) as error:
            QMessageBox.warning(self, "Could not read the desktop wallet", str(error))
            return
        if remembered is not None:
            forget = QMessageBox.question(
                self,
                "Remembered sudo password",
                "A sudo password is already remembered in the desktop wallet. Forget it now?",
            )
            if forget != QMessageBox.StandardButton.Yes:
                return
            try:
                model.clear_stored_sudo_password()
            except (OSError, ValueError) as error:
                QMessageBox.warning(
                    self, "Could not forget the sudo password", str(error)
                )
                return
            self._log("INFO", "Forgot the remembered sudo password")
            self.statusBar().showMessage(
                "Forgot the sudo password; installer updates will ask again.", 10000
            )
            return
        password, confirmed = QInputDialog.getText(
            self,
            "Remember sudo password",
            "Sudo password (stored encrypted in your desktop wallet; used only for "
            "installer package installs):",
            QLineEdit.EchoMode.Password,
        )
        if not confirmed or not password:
            return
        accepted, detail = model.validate_sudo_password(password)
        if not accepted:
            QMessageBox.warning(
                self,
                "Sudo password rejected",
                detail or "sudo did not accept the password; it was not stored.",
            )
            return
        try:
            stored = model.store_sudo_password(password)
        except (OSError, ValueError) as error:
            QMessageBox.warning(
                self, "Could not remember the sudo password", str(error)
            )
            return
        if not stored:
            QMessageBox.warning(
                self,
                "Could not remember the sudo password",
                "The desktop wallet is unavailable. Install libsecret (secret-tool) "
                "and unlock the wallet, then try again.",
            )
            return
        self._log("INFO", "Remembered the sudo password in the desktop wallet")
        self.statusBar().showMessage(
            "Sudo password remembered; installer updates will not prompt.", 10000
        )

    def _load_installed_state(self) -> None:
        try:
            self.installed = model.read_installed_state(
                model.installed_state_path(self.data_home)
            )
            self.state_error = ""
        except ValueError as error:
            self.installed = {}
            self.state_error = str(error)
        self.development_builds = model.read_development_builds(self.install_dir)

    def _private_repo(self) -> str:
        try:
            return model.validate_private_repo_path(self.private_path.text())
        except ValueError:
            return ""

    def _sync_repo(self) -> str:
        try:
            return model.validate_sync_repo_path(self.sync_path.text())
        except ValueError:
            return ""

    def _zettelkasten_dir(self) -> str:
        try:
            return model.validate_zettelkasten_dir(self.zettelkasten_path.text())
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
        missing = [
            name for name, path in path_names if not self._existing_directory(path)
        ]
        if missing:
            self.environment_status.setText(
                "Missing directories: " + ", ".join(missing)
            )
            palette = self.environment_status.palette()
            palette.setColor(QPalette.ColorRole.WindowText, QColor(self.warning_color))
            self.environment_status.setPalette(palette)
            font = self.environment_status.font()
            font.setBold(True)
            self.environment_status.setFont(font)
            return

        self.environment_status.setText("")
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
                getattr(self, "current_environment_presence", None),
            )
        except ValueError as error:
            return str(error), True
        if not missing:
            return "Ready", False
        summaries = [f"{item['name']} — {item['feature']}" for item in missing]
        return "WARNING: missing " + "; ".join(summaries), True

    def refresh_rows(self, *_args: Any, preserve_status: bool = False) -> None:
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
        self.current_environment_presence = model.environment_presence(
            os.environ, self._dotenv_path()
        )
        self.table.setRowCount(len(self.applications))
        ordered_applications = sorted(
            self.applications,
            key=self._table_priority,
        )
        for row, component in enumerate(ordered_applications):
            app_id = component["id"]
            installed = self.installed.get(app_id)
            release_component = self._release_component_for_cpu(component, selected_cpu)
            component_available = selected_cpu in self.available_release_cpus.get(
                app_id, set()
            )
            if (
                self.release_verified
                and self.release_assets_verified
                and component_available
            ):
                available_text = str(release_component.get("version", "unknown"))
                status = model.app_status(
                    release_component,
                    installed,
                    selected_cpu,
                    self.repo,
                    development_build=self.development_builds.get(app_id),
                )
            elif self.release_verified and self.release_assets_verified:
                available_text = "Unavailable"
                status = "Release unavailable"
            elif self.release_checking:
                available_text = "Checking…"
                status = "Checking published assets"
            else:
                available_text = "Unavailable"
                status = "Unverified"
            development_build = self.development_builds.get(app_id)
            if development_build is not None and not self.release_checking:
                status = "Development build"
            values = (
                component.get("name", app_id),
                available_text,
                "Development"
                if app_id in self.development_builds
                else (installed.get("version", "—") if installed else "—"),
                "local"
                if development_build is not None
                else (installed.get("cpu", "—") if installed else "—"),
            )
            for column, value in enumerate(values):
                item = QTableWidgetItem(str(value))
                if column == 0:
                    item.setData(Qt.ItemDataRole.UserRole, app_id)
                self.table.setItem(row, column, item)

            status_item = QTableWidgetItem(status)
            if status in {"Update available", "Release unavailable", "Unverified"}:
                status_item.setForeground(QColor(self.warning_color))
            status_tooltips: list[str] = []
            if development_build is not None:
                status_tooltips.append(
                    model.development_build_tooltip(development_build)
                )
            pending_release = None
            if self.release_verified and self.release_assets_verified and selected_cpu:
                pending_release = model.pending_release_message(
                    component,
                    self.available_release_versions.get(app_id, {}).get(selected_cpu),
                    selected_cpu,
                    build_in_progress=(
                        self.release_build_versions.get(app_id)
                        == component.get("version")
                    ),
                )
            if pending_release:
                status_item.setIcon(
                    self.style().standardIcon(
                        QStyle.StandardPixmap.SP_MessageBoxInformation
                    )
                )
                status_tooltips.append(pending_release)
                self.table.item(row, 1).setToolTip(pending_release)
            if status_tooltips:
                tooltip = "\n".join(status_tooltips)
                status_item.setToolTip(tooltip)
                status_item.setData(Qt.ItemDataRole.AccessibleDescriptionRole, tooltip)
            self.table.setItem(row, 4, status_item)

            requirements_text, has_warning = self._requirements_text(app_id)
            requirements = QTableWidgetItem(requirements_text)
            requirements.setToolTip(requirements_text)
            if has_warning:
                requirements.setForeground(QColor(self.warning_color))
                requirements.setFont(
                    QFont(
                        requirements.font().family(),
                        requirements.font().pointSize(),
                        QFont.Weight.DemiBold,
                    )
                )
            self.table.setItem(row, 5, requirements)

            if installed is None and development_build is None:
                action_text = "Install"
            elif status == "Up to date":
                action_text = "Reinstall"
            elif status == "Checking published assets":
                action_text = "Checking…"
            elif (
                status in {"Unverified", "Release unavailable"}
                or not component_available
            ):
                action_text = "Unavailable"
            else:
                action_text = "Update"
            action = QPushButton(action_text)
            if status == "Development build":
                action.setToolTip(
                    model.development_build_tooltip(development_build)
                    + " Installing a published release replaces this executable."
                )
            if action_text == "Reinstall":
                action.setToolTip("Download and reinstall this app's current release.")
            action.setEnabled(self._release_actions_ready() and component_available)
            action.clicked.connect(
                lambda _checked=False, app=app_id: self.install_app(app)
            )
            self.table.setCellWidget(row, 6, action)

            test_status = self._release_test_status_for(component, release_component)
            test_results = {
                "pending": "Running",
                "success": "Passed",
                "failure": "Tests failed",
                "skipped": "Skipped",
            }
            tests_label = QLabel()
            if test_status:
                result = test_status["result"]
                display = test_results.get(result, "Unknown")
                url = html.escape(test_status["url"], quote=True)
                if result == "failure":
                    color = QColor(self.error_color)
                    tests_label.setText(
                        f'<a href="{url}" style="color: {color.name()};">{display}</a>'
                    )
                    palette = tests_label.palette()
                    palette.setColor(QPalette.ColorRole.WindowText, color)
                    palette.setColor(QPalette.ColorRole.Link, color)
                    tests_label.setPalette(palette)
                else:
                    tests_label.setText(f'<a href="{url}">{display}</a>')
                tests_label.setToolTip(
                    f"CI test result: {display}. Open the workflow run."
                )
                tests_label.setOpenExternalLinks(True)
            else:
                tests_label.setText("Unknown")
                tests_label.setToolTip(
                    "No CI test result is published for this release."
                )
            self.table.setCellWidget(row, 7, tests_label)

            self.table.item(row, 2).setToolTip(
                model.development_build_tooltip(development_build)
                if development_build is not None
                else status
            )
            if pending_release is None and status in {
                "Unverified",
                "Release unavailable",
            }:
                self.table.item(row, 1).setToolTip(
                    "No complete published release for the selected CPU target was verified"
                )

        self._refresh_cpu_callout(selected_cpu)
        self._refresh_release_run_status()

        self.table.resizeRowsToContents()
        if selected_app_id:
            for row in range(self.table.rowCount()):
                item = self.table.item(row, 0)
                if item and item.data(Qt.ItemDataRole.UserRole) == selected_app_id:
                    self.table.selectRow(row)
                    self.table.scrollToItem(item)
                    break
        if not preserve_status:
            status_bar = self.statusBar()
            status_bar.setToolTip("")
            if self.installer_update_status:
                # The revision check refreshes the app table after starting an
                # update. Keep its progress message in the status bar instead
                # of replacing it with the generic release-check state.
                status_bar.showMessage(self.installer_update_status)
            elif self.state_error:
                status_bar.showMessage(f"Install state: {self.state_error}")
            elif self.config_error:
                status_bar.showMessage(f"Path config: {self.config_error}")
            elif self.release_check_error:
                status_bar.setToolTip(self.release_check_error)
                status_bar.showMessage("Could not verify releases; install disabled")
            elif self.release_checking:
                status_bar.showMessage("Checking releases…")
            elif not self.release_verified:
                status_bar.showMessage("Releases not checked")
            elif not self.release_assets_verified:
                status_bar.showMessage("Release assets not verified")
            elif not self.cpus:
                status_bar.showMessage("No CPU targets in manifest")
            else:
                status_bar.showMessage("Releases verified")

        self.refresh_button.setEnabled(
            not self.release_checking
            and self.install_process is None
            and not self.install_queue
            and not self.installer_update_in_progress
        )
        self._refresh_bulk_action_buttons()
        self._maybe_auto_install_updates()

    def _table_priority(self, component: dict[str, Any]) -> int:
        """Keep failing tests, new installs, and updates above current apps."""
        app_id = component["id"]
        selected_cpu = self.cpu_combo.currentText()
        release_component = self._release_component_for_cpu(component, selected_cpu)
        test_status = self._release_test_status_for(component, release_component)
        if test_status and test_status.get("result") == "failure":
            return 0
        installed = self.installed.get(app_id)
        development_build = self.development_builds.get(app_id)
        if installed is None and development_build is None:
            return 1
        if (
            self.release_verified
            and self.release_assets_verified
            and selected_cpu in self.available_release_cpus.get(app_id, set())
            and model.app_status(
                release_component,
                installed,
                selected_cpu,
                self.repo,
                development_build=development_build,
            )
            != "Up to date"
        ):
            return 2
        return 3

    def _release_component_for_cpu(
        self, component: dict[str, Any], cpu: str
    ) -> dict[str, Any]:
        version = self.available_release_versions.get(component["id"], {}).get(cpu)
        if version is None or version == component.get("version"):
            return component
        return dict(component, version=version)

    def _release_test_status_for(
        self, component: dict[str, Any], release_component: dict[str, Any]
    ) -> dict[str, str] | None:
        app_id = component["id"]
        release_version = str(release_component.get("version", ""))
        status = self.release_test_statuses_by_version.get(app_id, {}).get(
            release_version
        )
        if status is None and release_version == component.get("version"):
            status = self.release_test_statuses.get(app_id)
        return status

    def _refresh_release_run_status(self) -> None:
        message = model.release_run_failure_message(self.latest_release_run)
        if not message:
            self.release_workflow_status.setText("")
            self.release_workflow_status.setToolTip("")
            self.release_workflow_status.setVisible(False)
            return
        run = self.latest_release_run or {}
        url = run.get("url")
        head_sha = run.get("head_sha")
        if (
            self.last_remote_revision
            and head_sha
            and head_sha != self.last_remote_revision
        ):
            self.release_workflow_status.setText("")
            self.release_workflow_status.setToolTip("")
            self.release_workflow_status.setVisible(False)
            return
        link = ""
        if isinstance(url, str) and url:
            link = f' <a href="{html.escape(url, quote=True)}">Open workflow run</a>'
        self.release_workflow_status.setText(
            f"<b>{html.escape(message)}</b> — the latest release push did not "
            f"publish successfully.{link}"
        )
        tooltip = message
        if isinstance(head_sha, str) and head_sha:
            tooltip += f"\nCommit: {head_sha}"
        if isinstance(url, str) and url:
            tooltip += f"\n{url}"
        self.release_workflow_status.setToolTip(tooltip)
        palette = self.release_workflow_status.palette()
        palette.setColor(QPalette.ColorRole.WindowText, QColor(self.warning_color))
        self.release_workflow_status.setPalette(palette)
        font = self.release_workflow_status.font()
        font.setBold(True)
        self.release_workflow_status.setFont(font)
        self.release_workflow_status.setVisible(True)

    def _refresh_cpu_callout(self, selected_cpu: str) -> None:
        callout = ""
        if not self.cpus:
            callout = "No CPU target is available in the release manifest."
        elif not selected_cpu:
            callout = "No compatible x86-64 CPU target was detected on this device."
        elif self.release_verified and self.release_assets_verified:
            available_cpus = (
                set().union(*self.available_release_cpus.values())
                if self.available_release_cpus
                else set()
            )
            if selected_cpu not in available_cpus:
                if selected_cpu != "native" and "native" in available_cpus:
                    callout = (
                        f"CPU target '{selected_cpu}' is not available in the published releases. "
                        "Choose native for the generic x86-64 release."
                    )
                else:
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

    def _set_native_cpu_tooltip(self) -> None:
        native_index = self.cpu_combo.findText("native")
        if native_index >= 0:
            self.cpu_combo.setItemData(
                native_index,
                "Generic x86-64-v1 build for CPUs without a matching optimized target.",
                Qt.ItemDataRole.ToolTipRole,
            )

    def _release_actions_ready(self) -> bool:
        return (
            self.install_process is None
            and not self.install_queue
            and self.service_process is None
            and bool(self.cpus)
            and not self.state_error
            and self.release_verified
            and self.release_assets_verified
            and not self.release_checking
            and not self.installer_update_in_progress
            and self.pending_installer_revision is None
            and not self.installer_ci_pending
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
            development_build = self.development_builds.get(app_id)
            if (
                operation == "install"
                and installed is None
                and development_build is None
            ):
                app_ids.append(app_id)
            elif operation == "update" and (
                installed is not None or development_build is not None
            ):
                if (
                    model.app_status(
                        self._release_component_for_cpu(component, selected_cpu),
                        installed,
                        selected_cpu,
                        self.repo,
                        development_build=development_build,
                    )
                    != "Up to date"
                ):
                    app_ids.append(app_id)
        return app_ids

    def _refresh_bulk_action_buttons(self) -> None:
        install_ids = self._bulk_action_app_ids("install")
        update_ids = self._bulk_action_app_ids("update")
        # While the installer update readiness check is in flight, keep app
        # actions paused so the window visibly shows that something is going
        # on instead of leaving every button enabled.
        waiting = (
            self.installer_ci_pending
            or self.pending_installer_revision is not None
        )
        busy = (
            self.install_process is not None
            or bool(self.install_queue)
            or self.service_process is not None
            or self.release_checking
            or self.installer_update_in_progress
            or waiting
        )
        self.install_update_button.setEnabled(not busy)
        self.reinstall_everything_button.setEnabled(
            not busy and self._release_actions_ready()
        )
        if waiting:
            self.install_update_button.setToolTip(
                "Waiting for the installer update readiness check before app changes."
            )
        elif install_ids or update_ids:
            self.install_update_button.setToolTip(
                f"Install {len(install_ids)} new apps and update {len(update_ids)} installed apps "
                f"for {self.cpu_combo.currentText()}, then set up all Plasma widgets."
            )
        else:
            self.install_update_button.setToolTip(
                "Set up all Plasma widgets and install or update apps when verified releases are available."
            )

    def _tinted_icon(self, icon: QIcon) -> QIcon:
        if icon.isNull():
            return icon
        pixmap = icon.pixmap(32, 32)
        if pixmap.isNull():
            return icon
        tinted = QPixmap(pixmap.size())
        tinted.setDevicePixelRatio(pixmap.devicePixelRatio())
        tinted.fill(Qt.GlobalColor.transparent)
        painter = QPainter(tinted)
        painter.drawPixmap(0, 0, pixmap)
        painter.setCompositionMode(QPainter.CompositionMode.CompositionMode_SourceIn)
        painter.fillRect(
            tinted.rect(), self.palette().color(QPalette.ColorRole.ButtonText)
        )
        painter.end()
        return QIcon(tinted)

    def open_github_repo(self) -> None:
        try:
            url = model.github_repo_url(self.repo)
        except ValueError as error:
            self._log("WARNING", f"Could not open GitHub repository URL: {error}")
            return
        if not QDesktopServices.openUrl(QUrl(url)):
            self._log("WARNING", f"Could not open browser for {url}")
            self.statusBar().showMessage(f"Could not open {url} in browser.", 10000)

    def _set_installer_update_status(self, message: str) -> None:
        self.installer_update_status = message
        self.installer_update_status_label.setText(message)
        self.installer_update_status_label.setVisible(bool(message))
        palette = self.installer_update_status_label.palette()
        if not message:
            palette.setColor(
                QPalette.ColorRole.WindowText, self.installer_update_normal_color
            )
        elif message.startswith("CommonUI SDK is installed and healthy"):
            palette.setColor(QPalette.ColorRole.WindowText, QColor(self.success_color))
        elif "is ready" in message:
            palette.setColor(QPalette.ColorRole.WindowText, QColor(self.warning_color))
        else:
            palette.setColor(QPalette.ColorRole.WindowText, QColor(self.error_color))
        self.installer_update_status_label.setPalette(palette)
        if message:
            self.statusBar().showMessage(message)

    def _can_self_update(self) -> bool:
        return (
            self.repo == model.DEFAULT_REPO
            and not self.data_home_isolated
            and self_update.is_installed_package(self.apps_root)
        )

    def _has_active_ci(self) -> bool:
        if not self.check_remote:
            return False
        if self.installer_ci_pending or self.active_release_run_ids:
            return True
        return any(
            status.get("result") == "pending"
            for status in self.release_test_statuses.values()
        )

    def _has_pending_release(self) -> bool:
        if (
            not self.check_remote
            or not self.release_verified
            or not self.release_assets_verified
        ):
            return False
        selected_cpu = self.cpu_combo.currentText()
        if not selected_cpu:
            return False
        return any(
            model.pending_release_message(
                component,
                self.available_release_versions.get(component["id"], {}).get(
                    selected_cpu
                ),
                selected_cpu,
            )
            is not None
            for component in self.applications
        )

    def _has_failed_ci(self) -> bool:
        if not self.check_remote:
            return False
        if self.installer_ci_failed:
            return True
        run = self.latest_release_run or {}
        head_sha = run.get("head_sha")
        if (
            self.last_remote_revision
            and head_sha
            and head_sha != self.last_remote_revision
        ):
            return False
        return bool(model.release_run_failure_message(self.latest_release_run))

    def _sync_ci_poll_timer(self) -> None:
        if not self.check_remote:
            if self.ci_poll_timer.isActive():
                self._log("INFO", "Remote checks disabled; stopped 60s update polling")
                self.ci_poll_timer.stop()
            return
        if not self.ci_poll_timer.isActive():
            if self._has_active_ci():
                reason = "Active CI detected"
            elif self._has_failed_ci():
                reason = "Failed CI detected"
            else:
                reason = "Watching main for new commits"
            self._log(
                "INFO",
                f"{reason}; polling every 60s for installer and release updates",
            )
            self.ci_poll_timer.start(CI_POLL_INTERVAL_MS)

    def _poll_active_ci(self) -> None:
        if not self.check_remote:
            self._sync_ci_poll_timer()
            return
        if (
            self.install_process is not None
            or self.install_queue
            or self.installer_update_in_progress
            or self.installer_update_process is not None
            or self.service_process is not None
        ):
            return
        installed_revision = self_update.installed_revision(self.apps_root)
        check_sdk_health = (
            not installed_revision
            or self.sdk_health_verified_revision != installed_revision
        )
        if (
            self._has_active_ci()
            or self._has_failed_ci()
            or self._has_pending_release()
            or bool(self.release_check_error)
        ):
            self._log("INFO", "Polling GitHub for CI and release status updates")
            if not self.release_checking:
                self.check_latest_manifest()
            if self._can_self_update():
                self.check_installer_revision(check_sdk_health=check_sdk_health)
            else:
                self._check_remote_head()
            return
        if self._can_self_update():
            self.check_installer_revision(check_sdk_health=check_sdk_health)
        else:
            self._check_remote_head()

    def _record_remote_revision(self, revision: str) -> None:
        previous = self.last_remote_revision
        self.last_remote_revision = revision
        if previous and revision != previous:
            self._discard_stale_installer_update_offer(revision)
            if (
                self.installer_ci_failed
                and not self.installer_update_in_progress
                and self.pending_installer_revision is None
            ):
                self.installer_ci_failed = False
                self._set_installer_update_status("")
            self._log(
                "INFO",
                f"Remote HEAD changed ({previous[:12]} -> {revision[:12]}); refreshing releases",
            )
            self.check_latest_manifest()

    def _check_remote_head(self) -> None:
        try:
            url = model.github_head_commit_url(self.repo)
        except ValueError as error:
            self._log("WARNING", f"Could not prepare remote HEAD check: {error}")
            return
        if not self._ensure_github_auth():
            self.pending_remote_head_check = True
            return
        self.remote_head_sequence += 1
        sequence = self.remote_head_sequence
        reply = self._github_get(url, 8_000)
        reply.finished.connect(
            lambda current_reply=reply, current_sequence=sequence: (
                self._remote_head_finished(current_reply, current_sequence)
            )
        )

    def _remote_head_finished(
        self, reply: QNetworkReply, sequence: int | None = None
    ) -> None:
        if sequence is not None and sequence != self.remote_head_sequence:
            reply.deleteLater()
            return
        try:
            revision = self_update.decode_revision_response(
                self._github_reply_payload(reply)
            )
        except _GitHubRetryPending:
            return
        except (OSError, ValueError, TypeError) as error:
            self._log("WARNING", f"Remote HEAD check failed: {error}")
            return
        finally:
            reply.deleteLater()
        self._record_remote_revision(revision)

    def check_installer_revision(self, *, check_sdk_health: bool = True) -> None:
        if not self._can_self_update():
            return
        if not self._ensure_github_auth():
            self.pending_installer_revision_check = True
            return
        self.installer_revision_sequence += 1
        sequence = self.installer_revision_sequence
        reply = self._github_get(self_update.revision_api_url(), 8_000)
        reply.finished.connect(
            lambda current_reply=reply, current_sequence=sequence, check_health=check_sdk_health: (
                self._installer_revision_finished(
                    current_reply, current_sequence, check_sdk_health=check_health
                )
            )
        )

    def _installer_revision_finished(
        self,
        reply: QNetworkReply,
        sequence: int | None = None,
        *,
        check_sdk_health: bool = True,
    ) -> None:
        if sequence is not None and sequence != self.installer_revision_sequence:
            reply.deleteLater()
            return
        try:
            revision = self_update.decode_revision_response(
                self._github_reply_payload(reply)
            )
        except _GitHubRetryPending:
            pass
        except (OSError, ValueError, TypeError) as error:
            self._log("ERROR", f"Installer revision check failed: {error}")
            self._set_installer_update_status(
                f"Could not check for installer updates: {error}"
            )
        else:
            self._log("INFO", f"Latest installer revision: {revision}")
            self._record_remote_revision(revision)
            installed_revision = self_update.installed_revision(self.apps_root)
            if revision != installed_revision:
                self.sdk_health_verified_revision = ""
                if not self_update.REVISION_PATTERN.fullmatch(installed_revision):
                    self.installer_ci_pending = False
                    self.installer_ci_failed = False
                    self.installer_sdk_repair_revision = None
                    self._offer_installer_update(revision)
                else:
                    compare_reply = self._github_get(
                        self_update.revision_compare_api_url(
                            installed_revision, revision
                        ),
                        8_000,
                    )
                    compare_reply.finished.connect(
                        lambda current_reply=compare_reply, target=revision, current_sequence=sequence: (
                            self._installer_revision_compare_finished(
                                target, current_reply, current_sequence
                            )
                        )
                    )
            else:
                self.installer_ci_pending = False
                self.installer_ci_failed = False
                self._discard_stale_installer_update_offer()
                if (
                    not check_sdk_health
                    and self.sdk_health_verified_revision == revision
                ):
                    return
                issue = self_update.sdk_health_issue(self.apps_root)
                if issue is None:
                    self.sdk_health_verified_revision = revision
                    self.installer_sdk_repair_revision = None
                    sdk_version = self_update.required_sdk_version(self.apps_root)
                    self._set_installer_update_status(
                        "CommonUI SDK is installed and healthy"
                        + (f" (required >= {sdk_version})." if sdk_version else ".")
                    )
                elif self_update.sdk_health_issue_is_repairable(issue):
                    self.sdk_health_verified_revision = ""
                    self._log(
                        "WARNING",
                        f"CommonUI SDK health check failed: {issue}; an installer "
                        "update can repair it",
                    )
                    self._offer_installer_update(revision, repair=True)
                else:
                    self.sdk_health_verified_revision = ""
                    message = (
                        "CommonUI SDK needs manual attention: "
                        + issue
                        + ". Remove conflicting QML files and restart."
                    )
                    self._log("WARNING", message)
                    self._set_installer_update_status(message)
        finally:
            reply.deleteLater()
            self._sync_ci_poll_timer()
            self.refresh_rows()

    def _installer_revision_compare_finished(
        self, revision: str, reply: QNetworkReply, sequence: int | None = None
    ) -> None:
        if sequence is not None and sequence != self.installer_revision_sequence:
            reply.deleteLater()
            return
        try:
            payload = self._github_reply_payload(reply)
            if not self_update.revision_changes_installer(payload):
                self.installer_ci_pending = False
                self.installer_ci_failed = False
                self._log(
                    "INFO",
                    f"Installer revision {revision} changes no installed package inputs; skipping self-update",
                )
                self.installer_sdk_repair_revision = None
                self._set_installer_update_status("")
                return
            if self_update.revision_changes_sdk_version(payload):
                sdk_version = self_update.sdk_version_at_revision(revision, timeout=8)
                if not self_update.sdk_release_is_published(
                    sdk_version, timeout=8, token=self.github_token
                ):
                    self.installer_ci_pending = True
                    self.installer_ci_failed = False
                    message = (
                        f"Installer update is waiting for the CommonUI SDK {sdk_version} "
                        "release asset; retry after the release build publishes it."
                    )
                    self._log("INFO", message)
                    self._set_installer_update_status(message)
                    return
        except _GitHubRetryPending:
            pass
        except (OSError, RuntimeError, ValueError, TypeError) as error:
            message = f"Could not verify installer update readiness: {error}"
            self._log("WARNING", message)
            self._set_installer_update_status(message)
        else:
            self.installer_ci_pending = False
            self.installer_ci_failed = False
            self.installer_sdk_repair_revision = None
            self._offer_installer_update(revision)
        finally:
            reply.deleteLater()
            self._sync_ci_poll_timer()
            self.refresh_rows()

    def _offer_installer_update(self, revision: str, *, repair: bool = False) -> None:
        """Stage a verified installer update and wait for explicit consent."""
        if (
            self.installer_update_process is not None
            or self.installer_update_in_progress
        ):
            return
        if repair:
            self.installer_sdk_repair_revision = revision
        if self.installer_update_ready_revision == revision:
            return
        self.installer_update_ready_revision = revision
        self.install_installer_update_button.setVisible(True)
        message = (
            "Installer update with a CommonUI SDK repair is ready — start it from "
            "the Update installer button or the desktop notification."
            if repair
            else "Installer update is ready — start it from the Update installer "
            "button or the desktop notification."
        )
        self._set_installer_update_status(message)
        self._send_installer_update_notification(revision, message)
        self.refresh_rows()

    def _discard_stale_installer_update_offer(self, keep: str | None = None) -> None:
        revision = self.installer_update_ready_revision
        if revision is None or revision == keep:
            return
        self.installer_update_ready_revision = None
        self.install_installer_update_button.setVisible(False)
        self._stop_installer_update_notification()

    def request_installer_update_now(self, *_args: Any) -> None:
        """User consent: install the staged update, then update apps after restart."""
        revision = self.installer_update_ready_revision
        if revision is None:
            return
        self.installer_update_ready_revision = None
        self.install_installer_update_button.setVisible(False)
        self._stop_installer_update_notification()
        if "--install-updates" not in self.restart_args:
            self.restart_args = [*self.restart_args, "--install-updates"]
        self._log(
            "INFO", f"Installer update to {revision[:12]} approved; starting it now"
        )
        self._start_installer_update(revision)

    def _send_installer_update_notification(self, revision: str, message: str) -> None:
        if self.installer_update_notified_revision == revision:
            return
        notify_send = shutil.which("notify-send")
        if not notify_send:
            return
        self._stop_installer_update_notification()
        arguments = [
            "-u",
            "critical",
            "-a",
            "commonui-installer",
            "-i",
            "commonui-installer",
            "CommonUI installer update ready",
            message + " Update now to also refresh apps and Plasma widgets.",
            "-A",
            "Update=Update",
            "--wait",
        ]
        process = QProcess(self)
        self.installer_update_notification_process = process
        self.installer_update_notified_revision = revision
        process.finished.connect(
            lambda exit_code, exit_status, current=process: (
                self._installer_update_notification_finished(
                    current, exit_code, exit_status
                )
            )
        )
        process.errorOccurred.connect(
            lambda error, current=process: (
                self._installer_update_notification_error(current, error)
            )
        )
        process.setProgram(notify_send)
        process.setArguments(arguments)
        self._log(
            "INFO",
            "Notifying that an installer update is ready: "
            + shlex.join([notify_send, *arguments]),
        )
        process.start()

    def _stop_installer_update_notification(self) -> None:
        process = self.installer_update_notification_process
        self.installer_update_notification_process = None
        if process is None:
            return
        if process.state() != QProcess.ProcessState.NotRunning:
            process.terminate()
        process.deleteLater()

    def _installer_update_notification_error(
        self, process: QProcess, error: QProcess.ProcessError
    ) -> None:
        if process is not self.installer_update_notification_process:
            return
        if error == QProcess.ProcessError.FailedToStart:
            self._log("WARNING", "Could not show the installer update notification")
            self._stop_installer_update_notification()

    def _installer_update_notification_finished(
        self,
        process: QProcess,
        exit_code: int,
        _exit_status: QProcess.ExitStatus,
    ) -> None:
        if process is not self.installer_update_notification_process:
            return
        self.installer_update_notification_process = None
        action = bytes(process.readAllStandardOutput()).decode(
            "utf-8", errors="replace"
        ).strip()
        process.deleteLater()
        if exit_code != 0 or action != "Update":
            return
        self._log("INFO", "Installer update approved from the desktop notification")
        self.request_installer_update_now()

    def _maybe_auto_install_updates(self) -> None:
        """Run the requested one-shot bulk update once releases are verified."""
        if not self.install_updates or not self._release_actions_ready():
            return
        self.install_updates = False
        self._log("INFO", "Running the requested app and Plasma widget updates")
        self.install_update_apps_and_plasmoids()

    def _start_installer_update(self, revision: str) -> None:
        if self.installer_update_process is not None:
            return
        if (
            self.install_process is not None
            or self.install_queue
            or self.service_process is not None
            or (
                self.plasmashell_restart_process is not None
                and self.plasmashell_restart_process.state()
                != QProcess.ProcessState.NotRunning
            )
        ):
            self.pending_installer_revision = revision
            self._set_installer_update_status("Installer update queued.")
            return
        self.pending_installer_revision = None
        self.installer_update_in_progress = True
        self.installer_update_build_stage = "installer package"
        self.centralWidget().setEnabled(False)
        self.cancel_installer_update_button.setText("Cancel update")
        self.cancel_installer_update_button.setEnabled(True)
        self.cancel_installer_update_button.setVisible(True)
        self._set_installer_update_status("Updating installer…")
        self._log("INFO", f"Starting installer self-update to {revision}")
        process = QProcess(self)
        self.installer_update_process = process
        self._connect_process_logging(process, "installer self-update")
        process.finished.connect(
            lambda exit_code, exit_status, current=process: (
                self._installer_update_finished(current, exit_code, exit_status)
            )
        )
        process.errorOccurred.connect(
            lambda error, current=process: self._installer_update_error(current, error)
        )
        process.setProgram(sys.executable)
        arguments = [
            "-m",
            "commonui_installer.self_update",
            "--revision",
            revision,
            "--use-stored-sudo",
        ]
        if revision == self_update.installed_revision(self.apps_root):
            repair = self.installer_sdk_repair_revision == revision
            if not repair:
                issue = self_update.sdk_health_issue(self.apps_root)
                repair = bool(
                    issue and self_update.sdk_health_issue_is_repairable(issue)
                )
            if repair:
                arguments.append("--repair-sdk")
        self.installer_sdk_repair_revision = None
        process.setArguments(arguments)
        self._log(
            "INFO",
            "Starting command: " + shlex.join([sys.executable, *arguments]),
        )
        process.start()

    def cancel_installer_update(self) -> None:
        process = self.installer_update_process
        if process is None or not self.installer_update_in_progress:
            return
        self.cancel_installer_update_button.setEnabled(False)
        self.cancel_installer_update_button.setText("Cancelling…")
        self._log("INFO", "Cancelling installer self-update")
        self._set_installer_update_status("Cancelling update…")
        process.terminate()

    def _start_pending_installer_update(self) -> None:
        revision = self.pending_installer_revision
        if revision is None:
            return
        if (
            self.install_process is not None
            or self.install_queue
            or self.service_process is not None
            or (
                self.plasmashell_restart_process is not None
                and self.plasmashell_restart_process.state()
                != QProcess.ProcessState.NotRunning
            )
        ):
            return
        self.pending_installer_revision = None
        self._start_installer_update(revision)

    def _installer_update_error(
        self, process: QProcess, error: QProcess.ProcessError
    ) -> None:
        if process is not self.installer_update_process:
            return
        if error == QProcess.ProcessError.FailedToStart:
            self._log(
                "ERROR",
                "Installer self-update failed to start: "
                + (
                    process.errorString()
                    if hasattr(process, "errorString")
                    else str(error)
                ),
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
                    "Update installed; this process could not be restarted safely.",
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
                self._allow_close_for_restart = True
                self.close()
                QApplication.exit(0)
                return
            if self.single_instance is not None:
                self.single_instance.acquire()
            self._finish_installer_update(
                process,
                "Update installed; could not be restarted.",
            )
            return
        self._finish_installer_update(
            process,
            "Installer update failed; current version kept.",
        )

    def _finish_installer_update(self, process: QProcess, message: str) -> None:
        if process is not self.installer_update_process:
            return
        self.installer_update_process = None
        self.installer_update_in_progress = False
        self.cancel_installer_update_button.setVisible(False)
        self.cancel_installer_update_button.setEnabled(True)
        self.cancel_installer_update_button.setText("Cancel update")
        self.centralWidget().setEnabled(True)
        self._set_installer_update_status(message)
        process.deleteLater()
        self.refresh_rows()

    def check_latest_manifest(self, *_args: Any) -> None:
        self.release_build_sequence += 1
        self.release_build_versions = {}
        self.latest_release_run = None
        try:
            url = model.github_manifest_url(self.repo)
        except ValueError as error:
            self.release_verified = False
            self.release_assets_verified = False
            self.available_release_cpus = {}
            self.available_release_versions = {}
            self.release_test_statuses = {}
            self.release_test_statuses_by_version = {}
            self.latest_release_run = None
            self.active_release_run_ids = []
            self.release_checking = False
            self.release_check_error = str(error)
            self._log("ERROR", f"Could not prepare release manifest check: {error}")
            self._sync_ci_poll_timer()
            self.refresh_rows()
            return
        self._log("INFO", f"Checking latest release manifest: {url}")
        self.manifest_request_sequence += 1
        sequence = self.manifest_request_sequence
        self.release_verified = False
        self.release_assets_verified = False
        self.available_release_cpus = {}
        self.available_release_versions = {}
        self.release_test_statuses = {}
        self.release_test_statuses_by_version = {}
        self.latest_release_run = None
        self.release_checking = True
        self.release_check_error = ""
        if (
            not self.installer_update_in_progress
            and self.pending_installer_revision is None
            and self.installer_update_ready_revision is None
            and not self.installer_ci_pending
            and not self.installer_ci_failed
        ):
            self._set_installer_update_status("")
        self.refresh_rows()
        if not self._ensure_github_auth():
            self.pending_manifest_check = True
            return
        reply = self._github_get(url, 12_000)
        reply.finished.connect(
            lambda current_reply=reply, current_sequence=sequence: (
                self._latest_manifest_finished(current_reply, current_sequence)
            )
        )

    def refresh_release_state(self, *_args: Any) -> None:
        """Refresh app releases and recheck the installed SDK/installer."""
        self.sdk_health_verified_revision = ""
        self.check_latest_manifest()
        if self._can_self_update():
            self.check_installer_revision(check_sdk_health=True)
        else:
            self._check_remote_head()
        self._auto_heal_plasmoids()

    def _latest_manifest_finished(
        self, reply: QNetworkReply, sequence: int | None = None
    ) -> None:
        if sequence is not None and sequence != self.manifest_request_sequence:
            reply.deleteLater()
            return
        try:
            manifest = model.decode_github_manifest_response(
                self._github_reply_payload(reply)
            )
            self.manifest = manifest
            self.components = model.component_index(manifest)
            self.applications = model.installable_components(manifest)
            cached_manifest = model.write_manifest_cache(self.data_home, manifest)
            if not self.manifest_path_is_explicit:
                self.manifest_path = cached_manifest
            new_cpus = [
                cpu for cpu in manifest.get("cpu_targets", {}) if cpu != "native"
            ]
            if "native" in manifest.get("cpu_targets", {}):
                new_cpus.append("native")
            detected_cpu = model.detect_cpu_target(manifest.get("cpu_targets", {}))
            selected_cpu = self.cpu_combo.currentText()
            self.cpu_combo.blockSignals(True)
            self.cpu_combo.clear()
            self.cpu_combo.addItems(new_cpus)
            if selected_cpu in new_cpus:
                self.cpu_combo.setCurrentText(selected_cpu)
            elif detected_cpu in new_cpus:
                self.cpu_combo.setCurrentText(detected_cpu)
            else:
                self.cpu_combo.setCurrentIndex(-1)
            self._set_native_cpu_tooltip()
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
            except (OSError, ValueError) as error:
                self._log("WARNING", f"Could not refresh desktop entries: {error}")
            reply.deleteLater()
            self._check_latest_release_assets()
            self.refresh_rows()
            return
        except _GitHubRetryPending:
            reply.deleteLater()
            self.release_checking = True
            return
        except (OSError, ValueError, TypeError) as error:
            self.release_verified = False
            self.release_assets_verified = False
            self.available_release_cpus = {}
            self.available_release_versions = {}
            self.release_test_statuses = {}
            self.release_test_statuses_by_version = {}
            self.latest_release_run = None
            self.release_check_error = f"latest release manifest: {error}"
            self._log("ERROR", f"Release manifest check failed: {error}")
        reply.deleteLater()
        self.release_checking = False
        self.refresh_rows()

    def _check_latest_release_assets(self) -> None:
        self.release_assets_verified = False
        self.available_release_cpus = {}
        self.available_release_versions = {}
        self.release_test_statuses = {}
        self.release_test_statuses_by_version = {}
        self.latest_release_run = None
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
        self.release_request_sequence += 1
        sequence = self.release_request_sequence
        self.release_assets_verified = False
        self.release_pages = []
        self.release_page_urls = {url}
        reply = self._github_get(url, 12_000)
        reply.finished.connect(
            lambda current_reply=reply, current_sequence=sequence: (
                self._latest_release_assets_finished(current_reply, current_sequence)
            )
        )

    def _latest_release_assets_finished(
        self, reply: QNetworkReply, sequence: int | None = None
    ) -> None:
        if sequence is not None and sequence != self.release_request_sequence:
            reply.deleteLater()
            return
        follow_up = False
        try:
            try:
                page = json.loads(self._github_reply_payload(reply).decode("utf-8"))
            except (UnicodeError, json.JSONDecodeError) as error:
                raise ValueError(
                    "GitHub returned an invalid published release page"
                ) from error
            if not isinstance(page, list) or not all(
                isinstance(item, dict) for item in page
            ):
                raise ValueError("GitHub returned an invalid published release page")
            self.release_pages.extend(page)
            next_page = model.github_next_page_url(
                self._github_reply_link(reply),
                self.repo,
            )
            if next_page:
                if next_page in self.release_page_urls:
                    raise ValueError("GitHub returned a repeated release page")
                if len(self.release_page_urls) >= 100:
                    raise ValueError("GitHub returned too many release pages")
                self.release_page_urls.add(next_page)
                reply.deleteLater()
                self._request_release_page(next_page, sequence)
                follow_up = True
                return
            pages_payload = json.dumps(self.release_pages).encode("utf-8")
            self.available_release_versions = model.decode_github_release_versions(
                pages_payload, self.manifest
            )
            self.available_release_cpus = {
                app_id: set(cpu_versions)
                for app_id, cpu_versions in self.available_release_versions.items()
            }
            self.release_test_statuses = model.decode_github_release_test_statuses(
                pages_payload, self.manifest, self.repo
            )
            self.release_test_statuses_by_version = (
                model.decode_github_release_test_statuses_by_version(
                    pages_payload, self.manifest, self.repo
                )
            )
            self.release_assets_verified = True
            self.release_check_error = ""
            available = sum(bool(cpus) for cpus in self.available_release_cpus.values())
            self._log(
                "INFO",
                f"Verified release assets for {available}/{len(self.applications)} apps "
                f"across {len(self.release_pages)} release page(s)",
            )
        except _GitHubRetryPending:
            follow_up = True
        except (OSError, ValueError, TypeError) as error:
            self.release_assets_verified = False
            self.available_release_cpus = {}
            self.available_release_versions = {}
            self.release_test_statuses = {}
            self.release_test_statuses_by_version = {}
            self.latest_release_run = None
            self.release_check_error = str(error)
            self._log("ERROR", f"Release asset check failed: {error}")
        finally:
            if not follow_up:
                self.release_checking = False
                reply.deleteLater()
                self._check_release_build_statuses()
                self._sync_ci_poll_timer()
                self.refresh_rows()

    def _check_release_build_statuses(self) -> None:
        self.release_build_sequence += 1
        sequence = self.release_build_sequence
        self.release_build_versions = {}
        self.latest_release_run = None
        self.release_build_jobs_remaining = 0
        if not self.release_assets_verified:
            return
        pending_versions: dict[str, str] = {}
        for component in self.applications:
            identifier = component["id"]
            for cpu in self.cpus:
                if model.pending_release_message(
                    component,
                    self.available_release_versions.get(identifier, {}).get(cpu),
                    cpu,
                ):
                    pending_versions[identifier] = str(component.get("version", ""))
                    break
        try:
            url = model.github_release_workflow_runs_url(self.repo)
        except ValueError as error:
            self._log(
                "WARNING", f"Could not prepare release build status check: {error}"
            )
            return
        reply = self._github_get(url, 8_000)
        reply.finished.connect(
            lambda current_reply=reply, current_sequence=sequence, versions=pending_versions: (
                self._release_workflow_runs_finished(
                    current_reply, current_sequence, versions
                )
            )
        )

    def _release_workflow_runs_finished(
        self,
        reply: QNetworkReply,
        sequence: int,
        pending_versions: dict[str, str],
    ) -> None:
        if sequence != self.release_build_sequence:
            reply.deleteLater()
            return
        try:
            payload = self._github_reply_payload(reply)
            latest_run = model.decode_latest_release_run(payload, self.repo)
            run_ids = model.decode_active_release_run_ids(payload)
        except _GitHubRetryPending:
            reply.deleteLater()
            return
        except (OSError, ValueError, TypeError) as error:
            self._log("WARNING", f"Could not check active release builds: {error}")
            reply.deleteLater()
            return
        reply.deleteLater()
        self.latest_release_run = latest_run
        self.active_release_run_ids = run_ids
        self._sync_ci_poll_timer()
        if not pending_versions or not run_ids:
            self.refresh_rows()
            return
        self.release_build_jobs_remaining = len(run_ids)
        for run_id in run_ids:
            try:
                url = model.github_release_run_jobs_url(self.repo, run_id)
            except ValueError as error:
                self._log("WARNING", f"Could not prepare release job check: {error}")
                self.release_build_jobs_remaining -= 1
                continue
            jobs_reply = self._github_get(url, 8_000)
            jobs_reply.finished.connect(
                lambda current_reply=jobs_reply, current_sequence=sequence, versions=pending_versions: (
                    self._release_workflow_jobs_finished(
                        current_reply, current_sequence, versions
                    )
                )
            )
        if self.release_build_jobs_remaining == 0:
            self.refresh_rows()

    def _release_workflow_jobs_finished(
        self,
        reply: QNetworkReply,
        sequence: int,
        pending_versions: dict[str, str],
    ) -> None:
        if sequence != self.release_build_sequence:
            reply.deleteLater()
            return
        try:
            active = model.decode_active_release_job_versions(
                self._github_reply_payload(reply), pending_versions
            )
            self.release_build_versions.update(active)
        except _GitHubRetryPending:
            pass
        except (OSError, ValueError, TypeError) as error:
            self._log("WARNING", f"Could not check active release jobs: {error}")
        finally:
            reply.deleteLater()
            self.release_build_jobs_remaining = max(
                0, self.release_build_jobs_remaining - 1
            )
            if self.release_build_jobs_remaining == 0:
                self.refresh_rows()

    def _request_release_page(self, url: str, sequence: int | None = None) -> None:
        reply = self._github_get(url, 12_000)
        reply.finished.connect(
            lambda current_reply=reply, current_sequence=sequence: (
                self._latest_release_assets_finished(current_reply, current_sequence)
            )
        )

    def browse_private_repo(self) -> None:
        selected = QFileDialog.getExistingDirectory(
            self, "Select private dotfiles repository", self.private_path.text()
        )
        if selected:
            self.private_path.setText(selected)

    def browse_sync_repo(self) -> None:
        selected = QFileDialog.getExistingDirectory(
            self, "Select dotfiles-sync repository", self.sync_path.text()
        )
        if selected:
            self.sync_path.setText(selected)

    def browse_zettelkasten_dir(self) -> None:
        selected = QFileDialog.getExistingDirectory(
            self, "Select Zettelkasten notes repository", self.zettelkasten_path.text()
        )
        if selected:
            self.zettelkasten_path.setText(selected)

    def _reconcile_user_services(self, changed: list[Path]) -> str:
        if self.data_home_isolated:
            return "Paths saved (isolated; services unchanged)."
        if not changed:
            return "Service paths up to date."
        return self._start_service_sequence("paths", model.USER_SERVICE_UNITS)

    def _restart_installed_services(self, identifiers: list[str]) -> str:
        if self.data_home_isolated:
            return "Installed; services unchanged (isolated data home)."
        units = model.service_units_for_installs(identifiers, self.manifest)
        if not units:
            return "No services to restart."
        return self._start_service_sequence("installed", units)

    def _start_service_sequence(
        self, mode: str, units: tuple[str, ...] | list[str]
    ) -> str:
        if self.service_process is not None:
            if self.pending_service_sequence is None:
                self.pending_service_sequence = (mode, list(units))
            else:
                pending_mode, pending_units = self.pending_service_sequence
                merged = list(pending_units)
                for unit in units:
                    if unit not in merged:
                        merged.append(unit)
                if mode == "paths":
                    pending_mode = "paths"
                self.pending_service_sequence = (pending_mode, merged)
            return "Service changes queued."
        systemctl = shutil.which("systemctl")
        if not systemctl:
            return (
                "Service drop-ins saved; systemctl unavailable."
                if mode == "paths"
                else "Installed; systemctl unavailable, services not restarted."
            )
        self.service_mode = mode
        self.service_restarted = []
        self.service_failed = []
        self.service_active = []
        self.service_reload_failed = False
        self.service_queue = [("reload", ""), *[("check", unit) for unit in units]]
        self._start_next_service_command(systemctl)
        return "Reloading systemd…" if mode == "paths" else "Checking services…"

    def _start_next_service_command(self, systemctl: str | None = None) -> None:
        if self.service_process is not None or not self.service_queue:
            if self.service_process is None and not self.service_queue:
                self._finish_service_sequence()
            return
        systemctl = shutil.which("systemctl") if systemctl is None else systemctl
        if not systemctl:
            self.service_failed.extend(
                unit for action, unit in self.service_queue if action == "check"
            )
            self.service_queue.clear()
            self._finish_service_sequence()
            return
        action, unit = self.service_queue.pop(0)
        process = QProcess(self)
        self.service_process = process
        self._service_current_action = action
        self._service_current_unit = unit
        self._service_systemctl = systemctl
        self._connect_process_logging(process, "user systemd " + action)
        process.finished.connect(
            lambda exit_code, exit_status, current=process: (
                self._service_command_finished(current, exit_code, exit_status)
            )
        )
        process.errorOccurred.connect(
            lambda error, current=process: self._service_command_error(current, error)
        )
        process.setProgram(systemctl)
        if action == "reload":
            process.setArguments(["--user", "daemon-reload"])
        elif action == "check":
            process.setArguments(["--user", "is-active", unit])
        elif action == "recover":
            process.setArguments(["--user", "reset-failed", unit])
        else:
            process.setArguments(["--user", "restart", unit])
        process.setProcessChannelMode(QProcess.ProcessChannelMode.MergedChannels)
        self._log(
            "INFO", "Starting command: " + shlex.join([systemctl, *process.arguments()])
        )
        timer = QTimer(self)
        timer.setSingleShot(True)
        timer.timeout.connect(
            lambda current=process: self._service_command_timed_out(current)
        )
        timer.start(SERVICE_COMMAND_TIMEOUT_MS)
        self.service_command_timer = timer
        process.start()

    def _service_command_timed_out(self, process: QProcess) -> None:
        if process is not self.service_process:
            return
        self._log(
            "WARNING",
            f"User systemd {self._service_current_action} "
            f"{self._service_current_unit} timed out after "
            f"{SERVICE_COMMAND_TIMEOUT_MS // 1000}s",
        )
        process.kill()
        self._service_command_finished(process, 124, QProcess.ExitStatus.CrashExit)

    def _service_command_error(
        self, process: QProcess, error: QProcess.ProcessError
    ) -> None:
        if (
            process is not self.service_process
            or error != QProcess.ProcessError.FailedToStart
        ):
            return
        self._service_command_finished(process, 127, QProcess.ExitStatus.CrashExit)

    def _service_command_finished(
        self,
        process: QProcess,
        exit_code: int,
        exit_status: QProcess.ExitStatus,
    ) -> None:
        if process is not self.service_process:
            return
        timer = self.service_command_timer
        if timer is not None:
            timer.stop()
            timer.deleteLater()
            self.service_command_timer = None
        output = bytes(process.readAll()).decode("utf-8", errors="replace").strip()
        action = self._service_current_action
        unit = self._service_current_unit
        succeeded = exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit
        state = ""
        if output:
            lines = [line.strip() for line in output.splitlines() if line.strip()]
            if lines:
                state = lines[-1].lower()
        if action == "reload" and not succeeded:
            self.service_reload_failed = True
            self.service_queue.clear()
        elif action == "check":
            if succeeded or state == "active":
                self.service_active.append(unit)
                self.service_queue.insert(0, ("restart", unit))
            elif state == "failed":
                self.service_queue.insert(0, ("recover", unit))
            elif exit_code not in {3, 4}:
                self.service_failed.append(unit)
        elif action == "recover":
            self.service_queue.insert(0, ("restart", unit))
        elif action == "restart":
            if succeeded:
                self.service_restarted.append(unit)
            else:
                self.service_failed.append(unit)
        self._log(
            "INFO" if succeeded or action == "check" else "WARNING",
            f"User systemd {action} {unit or ''} finished with exit code {exit_code}"
            + (f": {output}" if output else ""),
        )
        self.service_process = None
        process.deleteLater()
        self._start_next_service_command(self._service_systemctl)

    def _finish_service_sequence(self) -> None:
        if self.service_reload_failed:
            message = (
                "Service drop-ins saved; systemd reload failed."
                if self.service_mode == "paths"
                else "Installed; systemd reload failed."
            )
        elif self.service_failed:
            details = "Could not restart: " + ", ".join(self.service_failed) + "."
            if self.service_restarted:
                message = (
                    "Restarted: " + ", ".join(self.service_restarted) + ". " + details
                )
            elif self.service_mode == "paths":
                message = "Service paths reloaded. " + details
            else:
                message = "Installed. " + details
        elif self.service_restarted:
            prefix = "Systemd reloaded; " if self.service_mode == "paths" else ""
            message = prefix + "restarted: " + ", ".join(self.service_restarted) + "."
        elif self.service_mode == "paths":
            message = "Systemd reloaded; no managed service active."
        else:
            message = "Installed; no affected service active."
        self._log(
            "INFO"
            if not self.service_failed and not self.service_reload_failed
            else "WARNING",
            message,
        )
        self.refresh_rows(preserve_status=True)
        self.statusBar().showMessage(message, 10000)
        pending = self.pending_service_sequence
        self.pending_service_sequence = None
        if pending is not None:
            self._start_service_sequence(*pending)
        else:
            self._start_pending_installer_update()

    def save_private_repo(self) -> None:
        try:
            private_repo, sync_repo, zettelkasten_dir = model.validate_paths(
                self.private_path.text(),
                self.sync_path.text(),
                self.zettelkasten_path.text(),
            )
            model.save_config(
                self.config_file, private_repo, sync_repo, zettelkasten_dir
            )
            self.config_error = ""
            if self.data_home_isolated:
                service_status = self._reconcile_user_services([])
            else:
                changed = model.write_user_service_dropins(
                    model.xdg_config_home(),
                    private_repo,
                    sync_repo,
                    self.data_home / "watchers" / "userscripts",
                )
                service_status = self._reconcile_user_services(changed)
        except (OSError, ValueError) as error:
            QMessageBox.warning(self, "Could not save private repository", str(error))
            return
        self.private_path.setText(private_repo)
        self.sync_path.setText(sync_repo)
        self.zettelkasten_path.setText(zettelkasten_dir)
        self.service_status = service_status
        self.refresh_rows()
        self.statusBar().showMessage(
            f"Paths saved. {service_status}",
            10000,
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
            model.save_config(
                self.config_file, private_repo, sync_repo, zettelkasten_dir
            )
            self.config_error = ""
            if self.data_home_isolated:
                service_status = self._reconcile_user_services([])
            else:
                changed = model.write_user_service_dropins(
                    model.xdg_config_home(),
                    private_repo,
                    sync_repo,
                    self.data_home / "watchers" / "userscripts",
                )
                service_status = self._reconcile_user_services(changed)
            names = model.env_requirement_names(self.manifest)
            added = model.add_missing_env_assignments(
                Path(private_repo) / ".env", names
            )
        except (OSError, ValueError) as error:
            QMessageBox.warning(self, "Could not update private .env", str(error))
            return
        if added:
            message = f"Added {len(added)} blank .env entries; fill them in to enable features. {service_status}"
        else:
            message = f".env already lists all variables. {service_status}"
        self.refresh_rows()
        self.statusBar().showMessage(message, 10000)

    def _plasmoid_replace_roots(
        self, extra_roots: Iterable[Path] = ()
    ) -> tuple[Path, ...]:
        roots = list(model.private_checkout_roots(self._private_repo()))
        if not self_update.is_installed_package(self.apps_root):
            if self_update.INSTALLED_ROOT.is_dir():
                roots.append(self_update.INSTALLED_ROOT)
        roots.extend(Path(root) for root in extra_roots)
        return tuple(dict.fromkeys(roots))

    def _inspect_plasmoid_status(self) -> model.PlasmoidStatus | None:
        try:
            return model.inspect_plasmoids(
                apps_root=self.apps_root,
                data_home=self.data_home,
                config_home=self._config_home(),
                replace_foreign_roots=self._plasmoid_replace_roots(),
                manifest=self.manifest,
            )
        except (OSError, ValueError) as error:
            self._log("WARNING", f"Could not inspect Plasma widgets: {error}")
            return None

    def _refresh_plasmoid_status(self) -> model.PlasmoidStatus | None:
        status = self._inspect_plasmoid_status()
        sdk_issue = None
        if not self.data_home_isolated:
            sdk_issue = self_update.sdk_health_issue(self.apps_root)
        if status is None and not sdk_issue:
            self.plasmoid_status.setText("")
            self.plasmoid_status.setVisible(False)
            self.repair_plasmoids_button.setVisible(False)
            return None
        messages: list[str] = []
        needs_repair = False
        if status is not None and not status.healthy:
            messages.append(status.summary)
            needs_repair = True
        if sdk_issue:
            messages.append(f"CommonUI SDK: {sdk_issue}")
            needs_repair = True
        if not needs_repair:
            self.plasmoid_status.setText("")
            self.plasmoid_status.setVisible(False)
            self.repair_plasmoids_button.setVisible(False)
            return status
        self.plasmoid_status.setText(" ".join(messages))
        palette = self.plasmoid_status.palette()
        palette.setColor(QPalette.ColorRole.WindowText, QColor(self.warning_color))
        self.plasmoid_status.setPalette(palette)
        font = self.plasmoid_status.font()
        font.setBold(True)
        self.plasmoid_status.setFont(font)
        self.plasmoid_status.setVisible(True)
        self.repair_plasmoids_button.setVisible(
            status is not None and not status.healthy
        )
        return status

    def _auto_heal_plasmoids(self) -> None:
        if self.data_home_isolated:
            self._refresh_plasmoid_status()
            return
        status = self._inspect_plasmoid_status()
        if status is not None and status.auto_fixable:
            self._log("INFO", f"Self-healing Plasma widgets: {status.summary}")
            summary = self._setup_plasmoids_summary()
            self.statusBar().showMessage(summary, 10000)
            self._refresh_plasmoid_status()
            return
        self._refresh_plasmoid_status()

    def repair_plasmoids(self, *_args: Any) -> None:
        status = self._inspect_plasmoid_status()
        extra_roots = status.foreign_package_roots if status is not None else ()
        summary = self._setup_plasmoids_summary(
            force_restart=True,
            extra_replace_roots=extra_roots,
        )
        self.statusBar().showMessage(summary, 10000)

    def setup_plasmoids(self) -> None:
        self.statusBar().showMessage(self._setup_plasmoids_summary(), 10000)

    def _setup_plasmoids_summary(
        self,
        *,
        force_restart: bool = False,
        extra_replace_roots: Iterable[Path] = (),
    ) -> str:
        self._log(
            "INFO", "Setting up Plasma widgets from installed releases and checkouts"
        )
        try:
            result = model.setup_plasmoids(
                apps_root=self.apps_root,
                data_home=self.data_home,
                config_home=(
                    self.data_home / "isolated-config-home"
                    if self.data_home_isolated
                    else model.xdg_config_home()
                ),
                manifest=self.manifest,
                replace_foreign_roots=self._plasmoid_replace_roots(extra_replace_roots),
            )
            if (
                getattr(result, "migration_needs_plasmashell_stop", False)
                and not self.data_home_isolated
                and self._stop_plasmashell_for_migration()
            ):
                force_restart = True
                result = model.setup_plasmoids(
                    apps_root=self.apps_root,
                    data_home=self.data_home,
                    config_home=model.xdg_config_home(),
                    manifest=self.manifest,
                    replace_foreign_roots=self._plasmoid_replace_roots(
                        extra_replace_roots
                    ),
                )
        except (OSError, ValueError) as error:
            self._log("ERROR", f"Plasma widget setup failed: {error}")
            summary = f"Plasma widgets failed: {error}"
            issue = self_update.sdk_health_issue(self.apps_root)
            if issue:
                self._log("WARNING", f"CommonUI SDK health check failed: {issue}")
                if (
                    not self.data_home_isolated
                    and self_update.is_installed_package(self.apps_root)
                    and self_update.sdk_health_issue_is_repairable(issue)
                ):
                    revision = self_update.installed_revision(self.apps_root)
                    if revision:
                        self._log(
                            "INFO",
                            "Offering the CommonUI SDK repair installer update",
                        )
                        self._offer_installer_update(revision, repair=True)
                        summary += " SDK repair is ready to install."
                    else:
                        summary += " SDK needs repair; reopen the installer."
                else:
                    summary += (
                        " SDK needs manual attention: "
                        + issue
                        + ". Remove conflicting QML files and restart."
                    )
            if force_restart:
                if self.data_home_isolated:
                    summary += " Plasma Shell not restarted (isolated data home)."
                else:
                    summary += " " + self._restart_plasmashell()
            self._refresh_plasmoid_status()
            return summary
        self._log("INFO", result)
        summary = str(result)
        if getattr(result, "updated", False) or force_restart:
            if self.data_home_isolated:
                summary += " Plasma Shell not restarted (isolated data home)."
            else:
                restart_status = self._restart_plasmashell()
                summary += " " + restart_status
        self._refresh_plasmoid_status()
        return summary

    def _component_has_plasmoid_bundle(self, app_id: str) -> bool:
        bundle = self.components.get(app_id, {}).get("plasmoid_bundle")
        return (
            isinstance(bundle, dict)
            and isinstance(bundle.get("install"), str)
            and bool(bundle["install"])
        )

    @staticmethod
    def _plasmashell_running_for_user() -> bool:
        uid = os.getuid() if hasattr(os, "getuid") else None
        if uid is None:
            return False
        try:
            entries = list(Path("/proc").iterdir())
        except OSError:
            return False
        for entry in entries:
            if not entry.name.isdecimal():
                continue
            try:
                if entry.stat().st_uid != uid:
                    continue
                if (entry / "comm").read_text(
                    encoding="utf-8"
                ).strip() == "plasmashell":
                    return True
            except OSError:
                continue
        return False

    def _stop_plasmashell_for_migration(self) -> bool:
        systemctl = shutil.which("systemctl")
        if not systemctl:
            return False
        self._log("INFO", "Stopping Plasma Shell temporarily to migrate applet IDs")
        try:
            stopped = subprocess.run(
                [systemctl, "--user", "stop", "plasma-plasmashell.service"],
                capture_output=True,
                text=True,
                check=False,
                timeout=15,
            )
        except (OSError, subprocess.SubprocessError) as error:
            self._log("WARNING", f"Could not stop Plasma Shell for migration: {error}")
            return False
        if stopped.returncode != 0:
            detail = (stopped.stderr or stopped.stdout or "").strip()
            self._log(
                "WARNING",
                "Could not stop Plasma Shell for migration"
                + (f": {detail}" if detail else ""),
            )
            return False
        deadline = time.monotonic() + 3.0
        while self._plasmashell_running_for_user() and time.monotonic() < deadline:
            time.sleep(0.1)
        return not self._plasmashell_running_for_user()

    def _clear_plasmashell_restart_timer(self) -> None:
        timer = self.plasmashell_restart_timer
        if timer is not None:
            timer.stop()
            timer.deleteLater()
            self.plasmashell_restart_timer = None

    def _restart_plasmashell(self) -> str:
        current = self.plasmashell_restart_process
        if current is not None and current.state() != QProcess.ProcessState.NotRunning:
            return "Plasma Shell restart already running."
        systemctl = shutil.which("systemctl")
        if not systemctl:
            self._log(
                "WARNING", "Could not restart Plasma Shell: systemctl unavailable"
            )
            return "Plasma Shell not restarted (systemctl unavailable)."

        process = QProcess(self)
        process.setProgram(systemctl)
        process.setArguments(["--user", "restart", "plasma-plasmashell.service"])
        process.setProcessChannelMode(QProcess.ProcessChannelMode.MergedChannels)
        process.finished.connect(
            lambda exit_code, exit_status, current=process: (
                self._plasmashell_restart_finished(current, exit_code, exit_status)
            )
        )
        process.errorOccurred.connect(
            lambda error, current=process: self._plasmashell_restart_error(
                current, error
            )
        )
        self.plasmashell_restart_process = process
        timer = QTimer(self)
        timer.setSingleShot(True)
        timer.timeout.connect(
            lambda current=process: self._plasmashell_restart_timed_out(current)
        )
        timer.start(PLASMASHELL_TIMEOUT_MS)
        self.plasmashell_restart_timer = timer
        self._log("INFO", "Restarting Plasma Shell through systemd")
        process.start()
        return "Restarting Plasma Shell…"

    def _plasmashell_restart_timed_out(self, process: QProcess) -> None:
        if process is not self.plasmashell_restart_process:
            return
        self._log(
            "ERROR",
            f"Plasma Shell restart timed out after {PLASMASHELL_TIMEOUT_MS // 1000}s",
        )
        process.kill()
        self._plasmashell_restart_finished(process, 124, QProcess.ExitStatus.CrashExit)

    def _plasmashell_restart_finished(
        self,
        process: QProcess,
        exit_code: int,
        exit_status: QProcess.ExitStatus,
    ) -> None:
        if process is not self.plasmashell_restart_process:
            return
        self._clear_plasmashell_restart_timer()
        output = bytes(process.readAll()).decode("utf-8", errors="replace").strip()
        succeeded = exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit
        if succeeded:
            self._log("INFO", "Plasma Shell restarted")
            self.statusBar().showMessage("Plasma Shell restarted.", 5000)
        else:
            detail = "Plasma Shell restart failed" + (f": {output}" if output else "")
            self._log("ERROR", detail)
            self.statusBar().showMessage("Could not restart Plasma Shell.", 10000)
        self.plasmashell_restart_process = None
        process.deleteLater()
        self._start_pending_installer_update()

    def _plasmashell_restart_error(
        self,
        process: QProcess,
        error: QProcess.ProcessError,
    ) -> None:
        if process is not self.plasmashell_restart_process:
            return
        if error != QProcess.ProcessError.FailedToStart:
            return
        self._clear_plasmashell_restart_timer()
        self._log(
            "ERROR",
            "Could not start Plasma Shell restart: " + process.errorString(),
        )
        self.statusBar().showMessage("Could not restart Plasma Shell.", 10000)
        self.plasmashell_restart_process = None
        process.deleteLater()
        self._start_pending_installer_update()

    def install_app(self, app_id: str) -> None:
        self._start_install_queue(
            [app_id],
            f"Installing {app_id}",
            setup_plasmoids_after=self._component_has_plasmoid_bundle(app_id),
        )

    def install_update_apps_and_plasmoids(self, *_args: Any) -> None:
        app_ids = self._bulk_action_app_ids("install") + self._bulk_action_app_ids(
            "update"
        )
        if app_ids:
            self._start_install_queue(
                app_ids,
                "Installing and updating apps",
                setup_plasmoids_after=True,
            )
            return
        if not self._release_actions_ready():
            app_status = "Releases not verified; no app changes started. "
        else:
            app_status = "No app installs or updates for this CPU. "
        status = self._inspect_plasmoid_status()
        extra_roots = status.foreign_package_roots if status is not None else ()
        self.statusBar().showMessage(
            app_status + self._setup_plasmoids_summary(extra_replace_roots=extra_roots),
            10000,
        )

    def reinstall_everything(self, *_args: Any) -> None:
        if not self._release_actions_ready():
            self.statusBar().showMessage(
                "Verify releases before reinstalling everything."
            )
            return
        selected_cpu = self.cpu_combo.currentText()
        app_ids = [component["id"] for component in self.applications]
        unavailable = [
            app_id
            for app_id in app_ids
            if selected_cpu not in self.available_release_cpus.get(app_id, set())
        ]
        if unavailable:
            self.statusBar().showMessage(
                "Cannot reinstall everything; no verified release for "
                f"{selected_cpu}: {', '.join(unavailable)}",
                10000,
            )
            return
        self._start_install_queue(
            app_ids,
            "Reinstalling everything",
            setup_plasmoids_after=True,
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
            self.statusBar().showMessage("Verify releases before installing apps.")
            return
        if not self.release_script.is_file():
            QMessageBox.warning(
                self,
                "Installer unavailable",
                "The public app release helper is missing.",
            )
            return
        selected = list(dict.fromkeys(app_ids))
        covered_dependencies: set[str] = set()
        try:
            for app_id in selected:
                covered_dependencies.update(
                    model.install_order(app_id, self.manifest)[:-1]
                )
        except ValueError as error:
            self.statusBar().showMessage(str(error))
            return
        self.install_queue = [
            app_id for app_id in selected if app_id not in covered_dependencies
        ]
        if not self.install_queue:
            self.statusBar().showMessage(
                "Selected apps already covered by dependencies."
            )
            return
        self.install_queue_label = label
        self.install_queue_total = len(self.install_queue)
        self.install_queue_succeeded = []
        self.install_queue_failed = []
        self.install_queue_failure_details = {}
        self.setup_plasmoids_after_queue = setup_plasmoids_after
        self._log(
            "INFO",
            f"Starting install queue for CPU {self.cpu_combo.currentText()}: "
            f"{', '.join(self.install_queue)}",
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
                    downloads_root=self.data_home
                    / model.CONFIG_DIRECTORY
                    / "downloads",
                    install_dir=self.install_dir,
                    data_home=self.data_home,
                )
                selected_cpu = self.cpu_combo.currentText()
                command = backend.command(
                    app_id,
                    selected_cpu,
                    self.available_release_versions.get(app_id, {}).get(selected_cpu),
                )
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
                len(self.install_queue_succeeded) + len(self.install_queue_failed) + 1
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

    def _install_error(self, process: QProcess, error: QProcess.ProcessError) -> None:
        if process is not self.install_process:
            return
        if error == QProcess.ProcessError.FailedToStart:
            self._log(
                "ERROR",
                "App install process failed to start: "
                + (
                    process.errorString()
                    if hasattr(process, "errorString")
                    else str(error)
                ),
            )
            self._install_finished(process, 127, QProcess.ExitStatus.CrashExit)
            return
        self._log(
            "ERROR",
            "App install process error: "
            + (
                process.errorString() if hasattr(process, "errorString") else str(error)
            ),
        )
        self.statusBar().showMessage("The release installer process failed")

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
            "INFO"
            if exit_code == 0 and exit_status == QProcess.ExitStatus.NormalExit
            else "ERROR",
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
        service_status = ""
        desktop_status = ""
        if succeeded:
            service_status = self._restart_installed_services(succeeded)
            try:
                created = self.sync_desktop_entries()
            except (OSError, ValueError) as error:
                desktop_status = f"Desktop entries failed: {error}."
            else:
                if created:
                    label = "entry" if len(created) == 1 else "entries"
                    desktop_status = f"Updated {len(created)} desktop {label}."

        self.refresh_rows()
        if failed:
            failures = ", ".join(
                f"{app_id} ({failure_details.get(app_id, 'failed')})"
                for app_id in failed
            )
            message = (
                f"Installed {len(succeeded)}/{total}; failed: {failures}. See Logs."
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
        self._start_pending_installer_update()

    def activate_existing_instance(self, app_id: str | None = None) -> None:
        if app_id == "install-updates":
            self.install_updates = True
            self._log(
                "INFO",
                "App and Plasma widget updates requested from a desktop notification",
            )
            self.refresh_rows()
        elif app_id:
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
    parser = argparse.ArgumentParser(
        description="Install and launch public CommonUI app releases"
    )
    parser.add_argument(
        "--repo", default=os.environ.get("COMMONUI_APPS_REPO", model.DEFAULT_REPO)
    )
    parser.add_argument("--apps-root", type=Path, help=argparse.SUPPRESS)
    parser.add_argument("--manifest", type=Path)
    parser.add_argument("--release-script", type=Path)
    parser.add_argument("--app", help="Select this app in the release manager")
    parser.add_argument(
        "--data-home", help="Override XDG_DATA_HOME for this launcher process"
    )
    parser.add_argument(
        "--install-dir", type=Path, default=Path.home() / ".local" / "bin"
    )
    parser.add_argument(
        "--skip-release-check",
        action="store_true",
        help="Open without contacting GitHub; versions remain unverified and install/update is disabled",
    )
    parser.add_argument(
        "--check-updates-after-login",
        action="store_true",
        help="Check published releases once, notify about updates, and exit",
    )
    parser.add_argument(
        "--install-updates",
        action="store_true",
        help="Install app updates and set up Plasma widgets once releases are verified",
    )
    return parser.parse_args(argv)


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)
    if args.check_updates_after_login:
        return model.execute_login_update_check(
            repo=args.repo, data_home=args.data_home
        )
    try:
        application = QApplication(sys.argv[:1])
        application.setApplicationName("commonui-installer")
        application.setApplicationDisplayName("CommonUI Apps Installer")
        application.setOrganizationName("CommonUI")
        application.setDesktopFileName("commonui-installer")
        application.setWindowIcon(installer_icon())
        data_home = _data_home_from_args(args.data_home)
        install_dir = args.install_dir.expanduser()
        if not install_dir.is_absolute():
            raise ValueError("--install-dir must be an absolute path")
        single_instance = InstallerSingleInstance(
            data_home=data_home,
            repo=args.repo,
            isolated_data_home=bool(args.data_home),
        )
        application.aboutToQuit.connect(single_instance.release)
        if not single_instance.is_primary:
            request = "install-updates" if args.install_updates else args.app
            return 0 if single_instance.notify_existing(request) else 1

        apps_root = (
            args.apps_root.expanduser() if args.apps_root else default_apps_root()
        )
        # Keep this None unless the CLI explicitly chooses a manifest: passing
        # the packaged fallback here would mark it explicit and prevent the
        # installer from switching to the latest downloaded manifest cache.
        manifest_path = args.manifest.expanduser() if args.manifest else None
        release_script = (
            args.release_script.expanduser() if args.release_script else None
        )
        window = InstallerWindow(
            apps_root=apps_root,
            data_home=data_home,
            install_dir=install_dir,
            repo=args.repo,
            manifest_path=manifest_path,
            release_script=release_script,
            check_remote=not args.skip_release_check,
            install_updates=args.install_updates,
            initial_app_id=args.app,
            single_instance=single_instance,
            isolated_data_home=bool(args.data_home),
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
