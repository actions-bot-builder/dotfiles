from __future__ import annotations

import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

from commonui_installer import model


APPS_ROOT = Path(__file__).resolve().parents[2]


class SyncGateInstallerTests(unittest.TestCase):
    def test_component_dependency_detection_uses_manifest_and_watchlist_fallback(self) -> None:
        self.assertTrue(
            model.component_requires_sync_repo(
                {
                    "id": "watchlistd",
                    "env_requirements": [],
                }
            )
        )
        self.assertTrue(
            model.component_requires_sync_repo(
                {
                    "id": "synthetic-sync-app",
                    "env_requirements": [
                        {"name": "DOTFILES_SYNC_REPO", "source": "installer"}
                    ],
                }
            )
        )
        self.assertFalse(
            model.component_requires_sync_repo(
                {"id": "musicplayer", "env_requirements": [{"name": "OTHER"}]}
            )
        )

    def test_desktop_sync_gates_only_sync_consumers_and_unwraps_template_prefix(self) -> None:
        manifest = model.load_manifest(APPS_ROOT / "release-components.json")
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            install_dir = root / "bin"
            install_dir.mkdir()
            for name in ("mymedia", "musicplayer"):
                (install_dir / name).write_text("synthetic binary", encoding="utf-8")
            data_home = root / "data"
            outputs = model.sync_desktop_entries(
                manifest=manifest,
                apps_root=APPS_ROOT,
                data_home=data_home,
                install_dir=install_dir,
                installed={
                    "mymedia": {
                        "version": model.component_index(manifest)["mymedia"]["version"],
                        "cpu": "intel13",
                        "repo": model.DEFAULT_REPO,
                    },
                    "musicplayer": {
                        "version": model.component_index(manifest)["musicplayer"]["version"],
                        "cpu": "intel13",
                        "repo": model.DEFAULT_REPO,
                    },
                },
                launcher_source=APPS_ROOT / "installer/commonui_installer/launch_app.py",
            )
            mymedia_wrapper = (
                data_home / "commonui-apps-launcher/wrappers/mymedia-mymedia"
            ).read_text(encoding="utf-8")
            self.assertIn("--require-sync", mymedia_wrapper)
            self.assertIn("--app mymedia", mymedia_wrapper)
            music_wrapper = (
                data_home / "commonui-apps-launcher/wrappers/musicplayer-musicplayer"
            ).read_text(encoding="utf-8")
            self.assertNotIn("--require-sync", music_wrapper)
            gate = data_home / "commonui-apps-launcher/dotfiles_sync_gate.py"
            self.assertTrue(gate.is_file())
            self.assertEqual(gate.stat().st_mode & 0o777, 0o755)
            self.assertEqual(
                gate.read_bytes(), (APPS_ROOT / "scripts/dotfiles_sync_gate.py").read_bytes()
            )

            desktop = next(
                path for path in outputs if path.name.endswith("mymedia.desktop")
            ).read_text(encoding="utf-8")
            exec_line = next(
                line for line in desktop.splitlines() if line.startswith("Exec=")
            )
            self.assertIn("mymedia-mymedia", exec_line)
            self.assertTrue(exec_line.endswith(" %u"))
            self.assertNotIn("dotfiles-sync-gate", exec_line)

            mpv_desktop = next(
                path for path in outputs if path.name.endswith("mpv-browser.desktop")
            ).read_text(encoding="utf-8")
            self.assertIn("wrappers/mymedia-mpv-browser", mpv_desktop)
            self.assertIn('"--tab=mpv"', mpv_desktop)

    def test_launch_helper_requires_sync_before_exec_and_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            data_home = root / "data"
            config_dir = data_home / "commonui-apps-launcher"
            config_dir.mkdir(parents=True)
            gate_log = root / "gate-log.json"
            gate = config_dir / "dotfiles_sync_gate.py"
            gate.write_text(
                "import json, os, pathlib, sys\n"
                f"pathlib.Path({str(gate_log)!r}).write_text(json.dumps({{'args': sys.argv[1:], 'sync': os.environ.get('DOTFILES_SYNC_REPO')}}))\n"
                "if os.environ.get('GATE_TEST_FAIL') == '1':\n"
                "    print('dotfiles-sync-gate: synthetic failure', file=sys.stderr)\n"
                "    raise SystemExit(3)\n",
                encoding="utf-8",
            )
            child_output = root / "child.json"
            child_code = (
                "import json, os, pathlib, sys; "
                f"pathlib.Path({str(child_output)!r}).write_text(json.dumps({{'sync': os.environ.get('DOTFILES_SYNC_REPO'), 'args': sys.argv[1:]}}))"
            )
            launcher = APPS_ROOT / "installer/commonui_installer/launch_app.py"
            base_command = [
                sys.executable,
                str(launcher),
                "--require-sync",
                "--app",
                "mymedia",
                "--binary",
                sys.executable,
                "--data-home",
                str(data_home),
                "--environment",
                "DOTFILES_SYNC_REPO=/tmp/synthetic-sync",
                "--",
                "-c",
                child_code,
                "kept-arg",
            ]
            environment = os.environ.copy()
            environment["GATE_TEST_FAIL"] = "1"
            blocked = subprocess.run(
                base_command,
                env=environment,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(blocked.returncode, 3)
            self.assertIn("synthetic failure", blocked.stderr)
            self.assertFalse(child_output.exists())
            self.assertEqual(
                json.loads(gate_log.read_text(encoding="utf-8")),
                {"args": ["--app", "mymedia"], "sync": "/tmp/synthetic-sync"},
            )

            environment["GATE_TEST_FAIL"] = "0"
            succeeded = subprocess.run(
                base_command,
                env=environment,
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertEqual(succeeded.returncode, 0, succeeded.stderr)
            self.assertEqual(
                json.loads(child_output.read_text(encoding="utf-8")),
                {"sync": "/tmp/synthetic-sync", "args": ["kept-arg"]},
            )

            missing_root = root / "missing-layout/installer/commonui_installer"
            missing_root.mkdir(parents=True)
            missing_launcher = missing_root / "launch_app.py"
            shutil.copyfile(launcher, missing_launcher)
            missing_data = root / "missing-data"
            missing_child = root / "missing-child"
            missing = subprocess.run(
                [
                    sys.executable,
                    str(missing_launcher),
                    "--require-sync",
                    "--app",
                    "mymedia",
                    "--binary",
                    sys.executable,
                    "--data-home",
                    str(missing_data),
                    "--environment",
                    "DOTFILES_SYNC_REPO=/tmp/synthetic-sync",
                    "--",
                    "-c",
                    "import pathlib; pathlib.Path(%r).write_text('ran')" % str(missing_child),
                ],
                capture_output=True,
                text=True,
                check=False,
            )
            self.assertNotEqual(missing.returncode, 0)
            self.assertIn("gate helper is missing", missing.stderr)
            self.assertFalse(missing_child.exists())


if __name__ == "__main__":
    unittest.main()
