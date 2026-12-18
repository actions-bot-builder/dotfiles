from __future__ import annotations

import subprocess
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest.mock import patch

from commonui_installer import self_update


REVISION = "a" * 40


class SelfUpdateTests(unittest.TestCase):
    def test_revision_response_requires_a_full_commit_hash(self) -> None:
        self.assertEqual(
            self_update.decode_revision_response((f'{{"sha":"{REVISION}"}}').encode()),
            REVISION,
        )
        for payload in (
            b"not-json",
            b"[]",
            b'{"sha":"abc"}',
            b'{"sha":"' + b"A" * 40 + b'"}',
        ):
            with self.subTest(payload=payload), self.assertRaises(ValueError):
                self_update.decode_revision_response(payload)

    def test_build_and_install_uses_checked_revision_and_polkit(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pkgbuild = root / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            commands: list[tuple[list[str], dict[str, Any]]] = []

            def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
                commands.append((command, kwargs))
                if command[1:] == ["--packagelist"]:
                    package = Path(kwargs["env"]["PKGDEST"]) / (
                        "commonui-installer-0.1.0-1-any.pkg.tar.zst"
                    )
                    package.write_bytes(b"package")
                    return subprocess.CompletedProcess(command, 0, stdout=f"{package}\n")
                return subprocess.CompletedProcess(command, 0)

            package = self_update.build_and_install_update(
                REVISION,
                cache_home=root / "cache",
                pkgbuild_path=pkgbuild,
                runner=runner,
                which=lambda name: f"/usr/bin/{name}",
                effective_uid=1000,
            )

            self.assertEqual(package.read_bytes(), b"package")
            self.assertEqual(len(commands), 3)
            build_command, build_kwargs = commands[0]
            self.assertEqual(build_command, ["/usr/bin/makepkg", "--cleanbuild", "--force", "--noconfirm"])
            self.assertEqual(build_kwargs["env"]["COMMONUI_INSTALLER_REVISION"], REVISION)
            self.assertTrue((Path(build_kwargs["cwd"]) / "PKGBUILD").is_file())
            self.assertEqual(commands[1][0], ["/usr/bin/makepkg", "--packagelist"])
            self.assertEqual(
                commands[2][0],
                ["/usr/bin/pkexec", "/usr/bin/pacman", "-U", "--noconfirm", str(package)],
            )

    def test_update_refuses_invalid_revisions_and_symlinked_pkgbuild(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "PKGBUILD"
            source.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "full Git commit hash"):
                self_update.build_and_install_update(
                    "short",
                    cache_home=root / "cache",
                    pkgbuild_path=source,
                    which=lambda _name: "/usr/bin/tool",
                    effective_uid=1000,
                )

            symlink = root / "linked-PKGBUILD"
            symlink.symlink_to(source)
            with self.assertRaisesRegex(ValueError, "must not be a symlink"):
                self_update.build_and_install_update(
                    REVISION,
                    cache_home=root / "cache",
                    pkgbuild_path=symlink,
                    which=lambda _name: "/usr/bin/tool",
                    effective_uid=1000,
                )

    def test_wait_for_process_exit_tracks_the_original_process_identity(self) -> None:
        with patch.object(
            self_update,
            "process_start_time",
            side_effect=["12345", "12345", None, None],
        ), patch("commonui_installer.self_update.time.sleep") as sleep:
            self_update.wait_for_process_exit(123, "12345")

        self.assertEqual(sleep.call_count, 2)

    def test_restart_mode_waits_then_execs_the_updated_installer(self) -> None:
        arguments = [
            "--restart-after-pid",
            "123",
            "--restart-start-time",
            "12345",
            "--restart-arg=--skip-release-check",
            "--restart-arg=--app",
            "--restart-arg=musicplayer",
        ]
        with patch.object(self_update, "wait_for_process_exit") as wait, patch.object(
            self_update.os, "execv"
        ) as execv:
            self.assertEqual(self_update.main(arguments), 0)

        wait.assert_called_once_with(123, "12345")
        execv.assert_called_once_with(
            self_update.RESTART_PROGRAM,
            [
                self_update.RESTART_PROGRAM,
                "--skip-release-check",
                "--app",
                "musicplayer",
            ],
        )

if __name__ == "__main__":
    unittest.main()
