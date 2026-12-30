import importlib.util
import json
import os
import stat
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock


def load_module():
    script = Path(__file__).resolve().parents[1] / "contents/scripts/check-installer-health.py"
    spec = importlib.util.spec_from_file_location("check_installer_health", script)
    module = importlib.util.module_from_spec(spec)
    assert spec.loader is not None
    spec.loader.exec_module(module)
    return module


class CheckInstallerHealthTests(unittest.TestCase):
    def test_healthy_statuses_produce_no_alerts(self) -> None:
        mod = load_module()
        for status_text in (
            "starting",
            "up to date",
            "Self-heal complete: no issues found.",
            "All apps up to date. Self-heal complete: no issues found.",
            "No outdated installed apps.",
            "Installed mymedia.",
            "Self-healed damaged apps: mymedia. Installed mymedia.",
        ):
            payload = json.dumps(
                {
                    "ok": True,
                    "last_status": status_text,
                    "last_error": "",
                    "failed_backoff": [],
                }
            )
            self.assertEqual(mod.evaluate_status(0, payload, ""), [], status_text)

    def test_detects_daemon_not_running_and_service_failure(self) -> None:
        mod = load_module()
        self.assertEqual(
            mod.evaluate_status(1, "", "commonui-installer: daemon is not running.\n"),
            ["commonui-installer: daemon is not running."],
        )
        self.assertEqual(
            mod.evaluate_status(1, "", "daemon is not running", service_state="failed"),
            ["commonui-installer.service failed (daemon is not running)"],
        )
        self.assertEqual(
            mod.evaluate_status(1, "", ""),
            ["commonui-installer status exited with code 1"],
        )

    def test_detects_last_error_backoff_and_failure_statuses(self) -> None:
        mod = load_module()
        self.assertEqual(
            mod.evaluate_status(0, "not json", ""),
            ["commonui-installer status returned invalid JSON"],
        )
        self.assertEqual(
            mod.evaluate_status(
                0,
                json.dumps({"ok": False, "error": "request rejected"}),
                "",
            ),
            ["request rejected"],
        )
        self.assertEqual(
            mod.evaluate_status(
                0,
                json.dumps(
                    {
                        "ok": True,
                        "last_status": "Release verification failed: GitHub returned HTTP 502",
                        "last_error": "GitHub returned HTTP 502",
                        "failed_backoff": [],
                    }
                ),
                "",
            ),
            ["GitHub returned HTTP 502"],
        )
        self.assertEqual(
            mod.evaluate_status(
                0,
                json.dumps(
                    {
                        "ok": True,
                        "last_status": "Installed 0/1; failed: mymedia (exit 1). See Logs.",
                        "last_error": "",
                        "failed_backoff": ["mymedia@v0.0.2"],
                    }
                ),
                "",
            ),
            [
                "Failed apps (backing off): mymedia@v0.0.2",
                "Installed 0/1; failed: mymedia (exit 1). See Logs.",
            ],
        )
        for failure_status in (
            "Self-heal attempted mymedia; still damaged: mymedia.",
            "Plasma widgets blocked: setup error",
            "CommonUI SDK installation failed: authorization was denied",
            "Installer update 0.1.5 is available, but /usr/bin/commonui-installer is not user-writable",
            "Installed. Could not restart: watchers.service.",
        ):
            msgs = mod.evaluate_status(
                0,
                json.dumps(
                    {
                        "ok": True,
                        "last_status": failure_status,
                        "last_error": "",
                        "failed_backoff": [],
                    }
                ),
                "",
            )
            self.assertEqual(msgs, [failure_status])

    def test_check_installer_invokes_executable_and_handles_timeout_or_missing(self) -> None:
        mod = load_module()
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "commonui-installer"
            exe.write_text(
                "#!/bin/sh\n"
                "printf '%s' '{\"ok\":true,\"last_status\":\"Self-heal complete: no issues found.\",\"last_error\":\"\",\"failed_backoff\":[]}'\n",
                encoding="utf-8",
            )
            exe.chmod(0o755)
            with mock.patch.object(
                mod, "find_installer_executable", return_value=str(exe)
            ):
                self.assertEqual(mod.check_installer(), [])

            exe.write_text(
                "#!/bin/sh\necho 'daemon is not running' >&2\nexit 1\n",
                encoding="utf-8",
            )
            with mock.patch.object(
                mod, "find_installer_executable", return_value=str(exe)
            ), mock.patch.object(mod, "systemd_service_state", return_value=""):
                self.assertEqual(mod.check_installer(), ["daemon is not running"])
            with mock.patch.object(
                mod, "find_installer_executable", return_value=str(exe)
            ), mock.patch.object(
                mod, "systemd_service_state", return_value="failed"
            ):
                self.assertEqual(
                    mod.check_installer(),
                    ["commonui-installer.service failed (daemon is not running)"],
                )
            with mock.patch.object(
                mod, "find_installer_executable", return_value=str(exe)
            ), mock.patch.object(
                mod.subprocess,
                "run",
                side_effect=subprocess.TimeoutExpired("commonui-installer", 20),
            ):
                self.assertEqual(mod.check_installer(), ["commonui-installer status timed out"])
            with mock.patch.object(
                mod, "find_installer_executable", return_value=str(exe)
            ), mock.patch.object(mod.subprocess, "run", side_effect=OSError("nope")):
                self.assertEqual(
                    mod.check_installer(), ["Could not run commonui-installer status: nope"]
                )
        with mock.patch.object(mod, "find_installer_executable", return_value=None):
            self.assertEqual(
                mod.check_installer(), ["commonui-installer executable was not found"]
            )

    def test_writes_private_watcher_export_and_refuses_symlinks(self) -> None:
        mod = load_module()
        with tempfile.TemporaryDirectory() as tmp:
            runtime_dir = Path(tmp) / "watchers-test"
            first = mod.write_watcher_export(runtime_dir, ["boom"], 1000, now_ms=1010)
            self.assertEqual(first["generation"], 1)
            self.assertEqual(first["status"], "ok")
            self.assertEqual(first["data"]["alert"], True)
            self.assertEqual(first["data"]["messages"], ["boom"])
            self.assertEqual(stat.S_IMODE(os.lstat(runtime_dir).st_mode), 0o700)
            export_file = runtime_dir / mod.EXPORT_NAME
            self.assertEqual(stat.S_IMODE(os.lstat(export_file).st_mode), 0o600)

            second = mod.write_watcher_export(runtime_dir, [], 2000, now_ms=2020)
            self.assertEqual(second["generation"], 2)
            self.assertEqual(second["data"]["alert"], False)
            self.assertEqual(second["data"]["messages"], [])

            outside = Path(tmp) / "outside.json"
            outside.write_text("keep", encoding="utf-8")
            export_file.unlink()
            export_file.symlink_to(outside)
            with self.assertRaises(RuntimeError):
                mod.write_watcher_export(runtime_dir, ["x"], 3000, now_ms=3030)
            self.assertEqual(outside.read_text(encoding="utf-8"), "keep")


if __name__ == "__main__":
    unittest.main()
