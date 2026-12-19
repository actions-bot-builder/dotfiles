from __future__ import annotations

import io
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from typing import Any
from unittest.mock import patch

from commonui_installer import self_update


REVISION = "a" * 40


class SelfUpdateTests(unittest.TestCase):
    def test_missing_build_tools_are_bootstrapped_through_polkit(self) -> None:
        commands: list[list[str]] = []

        def runner(command: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
            commands.append(command)
            return subprocess.CompletedProcess(command, 0, stdout="installed\n")

        makepkg, git = self_update._ensure_build_tools(
            makepkg=None,
            git=None,
            require_git=True,
            pacman="/usr/bin/pacman",
            pkexec="/usr/bin/pkexec",
            runner=runner,
            which=lambda name: f"/usr/bin/{name}",
        )

        self.assertEqual(makepkg, "/usr/bin/makepkg")
        self.assertEqual(git, "/usr/bin/git")
        self.assertEqual(commands, [[
            "/usr/bin/pkexec", "/usr/bin/pacman", "-S", "--needed",
            "--noconfirm", "base-devel", "git",
        ]])

    def test_missing_build_tools_explain_unrecoverable_bootstrap(self) -> None:
        with self.assertRaisesRegex(RuntimeError, "pacman and pkexec are both required"):
            self_update._ensure_build_tools(
                makepkg=None,
                git=None,
                require_git=True,
                pacman="/usr/bin/pacman",
                pkexec=None,
                runner=subprocess.run,
                which=lambda _name: None,
            )

    def test_self_update_reports_missing_polkit_installer(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            pkgbuild = Path(temporary) / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            with self.assertRaisesRegex(RuntimeError, "pkexec and an authorized Polkit"):
                self_update.build_and_install_update(
                    REVISION,
                    cache_home=Path(temporary) / "cache",
                    pkgbuild_path=pkgbuild,
                    runner=subprocess.run,
                    which=lambda name: None if name == "pkexec" else f"/usr/bin/{name}",
                    effective_uid=1000,
                )

    def test_build_output_is_streamed_to_terminal_and_log(self) -> None:
        output = io.StringIO()
        log = io.StringIO()
        with patch("sys.stdout", output):
            result = self_update._run_logged(
                [sys.executable, "-c", "print('[1/1] compile fixture')"],
                cwd=Path.cwd(),
                env=os.environ.copy(),
                log=log,
                runner=subprocess.run,
            )

        self.assertEqual(result.returncode, 0)
        self.assertIn("[1/1] compile fixture", output.getvalue())
        self.assertEqual(log.getvalue(), output.getvalue())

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

    def test_fresh_install_resolves_public_main_and_uses_the_same_updater(self) -> None:
        with patch.object(
            self_update.subprocess, "run",
            return_value=subprocess.CompletedProcess([], 0, stdout=f"{REVISION}\trefs/heads/main\n"),
        ) as git, patch.object(self_update, "build_and_install_update") as install:
            self.assertEqual(self_update.main(["--latest"]), 0)
        git.assert_called_once_with(
            ["git", "ls-remote", "--exit-code", self_update.INSTALLER_GIT_URL, "refs/heads/main"],
            capture_output=True, text=True, check=True,
        )
        install.assert_called_once_with(REVISION)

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

    def test_self_update_bootstraps_sdk_before_building_installer(self) -> None:
        for scenario in (
            "missing-package", "missing-plugin", "newer-installed-sdk-repair",
            "newer-installed-sdk-main-fallback", "healthy",
        ):
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                qml_root = root / "qml"
                steps: list[str] = []
                newer_sdk_recipe_requested = False

                def install_qml_files() -> None:
                    for relative in self_update.SDK_QML_FILES:
                        module = qml_root / relative
                        module.parent.mkdir(parents=True, exist_ok=True)
                        module.write_bytes(b"fixture")

                if scenario == "healthy":
                    install_qml_files()

                def runner(command: list[str], **kwargs: Any) -> Any:
                    nonlocal newer_sdk_recipe_requested
                    program = Path(command[0]).name
                    if program == "git":
                        recipe = command[-1]
                        if recipe == "refs/tags/commonui-sdk-v0.0.6":
                            newer_sdk_recipe_requested = True
                            if scenario == "newer-installed-sdk-main-fallback":
                                return subprocess.CompletedProcess(command, 1, stderr=b"missing tag")
                        if recipe == "refs/heads/main":
                            return subprocess.CompletedProcess(command, 0)
                        if recipe == "FETCH_HEAD:commonui-sdk/PKGBUILD":
                            version = (
                                b"0.0.6\n"
                                if newer_sdk_recipe_requested
                                else b"0.0.5\n"
                            )
                            return subprocess.CompletedProcess(command, 0, stdout=b"pkgver=" + version)
                        if recipe == "FETCH_HEAD:commonui-sdk/VERSION":
                            return subprocess.CompletedProcess(command, 0, stdout=b"0.0.6\n")
                        if recipe == "FETCH_HEAD":
                            return subprocess.CompletedProcess(command, 0, stdout=REVISION + "\n")
                        return subprocess.CompletedProcess(command, 0, stdout=b"pkgname=commonui-installer\n")
                    if program == "pacman":
                        if "-T" in command:
                            status = 127 if scenario == "missing-package" else 0
                            return subprocess.CompletedProcess(command, status)
                        version = "0.0.6" if scenario.startswith("newer-installed-sdk") else "0.0.5"
                        return subprocess.CompletedProcess(command, 0, stdout=f"commonui-sdk {version}-1\n")
                    if program == "makepkg":
                        name = "commonui-sdk" if kwargs["cwd"].name == "sdk" else "commonui-installer"
                        if "--packagelist" in command:
                            version = "0.0.5"
                            if name == "commonui-sdk":
                                recipe = (Path(kwargs["cwd"]) / "PKGBUILD").read_text(encoding="utf-8")
                                version = next(
                                    line.split("=", 1)[1] for line in recipe.splitlines()
                                    if line.startswith("pkgver=")
                                )
                            else:
                                version = "0.1.0.r1.g123456789abc.p12345678"
                            package = Path(kwargs["env"]["PKGDEST"]) / f"{name}-{version}-1-x86_64.pkg.tar.zst"
                            package.write_bytes(b"fixture")
                            return subprocess.CompletedProcess(command, 0, stdout=f"{package}\n")
                        self.assertIn("--syncdeps", command)
                        steps.append(f"build {name}")
                        if name == "commonui-sdk":
                            if scenario == "newer-installed-sdk-repair":
                                self.assertNotIn("COMMONUI_SDK_REVISION", kwargs["env"])
                            elif scenario == "newer-installed-sdk-main-fallback":
                                self.assertEqual(kwargs["env"]["COMMONUI_SDK_REVISION"], REVISION)
                            else:
                                self.assertEqual(kwargs["env"]["COMMONUI_SDK_REVISION"], REVISION)
                    if program == "pkexec":
                        name = "commonui-sdk" if Path(command[-1]).name.startswith("commonui-sdk-") else "commonui-installer"
                        steps.append(f"install {name}")
                        if name == "commonui-sdk":
                            install_qml_files()
                    if program == "systemctl":
                        steps.append("restart Plasma")
                    return subprocess.CompletedProcess(command, 0)

                with patch.object(self_update, "SDK_QML_ROOT", qml_root):
                    package = self_update.build_and_install_update(
                        REVISION, cache_home=root, runner=runner,
                        which=lambda name: f"/usr/bin/{name}", effective_uid=1000,
                    )

                self.assertTrue(package.is_file())
                if scenario == "healthy":
                    self.assertEqual(steps, ["build commonui-installer", "install commonui-installer"])
                elif scenario.startswith("newer-installed-sdk"):
                    self.assertEqual(steps, [
                        "build commonui-sdk", "install commonui-sdk",
                        "build commonui-installer", "install commonui-installer", "restart Plasma",
                    ])
                else:
                    self.assertEqual(steps, [
                        "build commonui-sdk", "install commonui-sdk",
                        "build commonui-installer", "install commonui-installer", "restart Plasma",
                    ])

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
