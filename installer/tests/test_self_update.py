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

    def test_missing_base_devel_tools_are_bootstrapped_with_makepkg_present(self) -> None:
        commands: list[list[str]] = []
        installed = {"gcc": False, "g++": False, "make": False}

        def which(name: str) -> str | None:
            if name in installed:
                return f"/usr/bin/{name}" if installed[name] else None
            return f"/usr/bin/{name}"

        def runner(command: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
            commands.append(command)
            for name in installed:
                installed[name] = True
            return subprocess.CompletedProcess(command, 0, stdout="installed\n")

        makepkg, git = self_update._ensure_build_tools(
            makepkg="/usr/bin/makepkg",
            git="/usr/bin/git",
            require_git=True,
            pacman="/usr/bin/pacman",
            pkexec="/usr/bin/pkexec",
            runner=runner,
            which=which,
        )

        self.assertEqual(makepkg, "/usr/bin/makepkg")
        self.assertEqual(git, "/usr/bin/git")
        self.assertEqual(commands, [[
            "/usr/bin/pkexec", "/usr/bin/pacman", "-S", "--needed",
            "--noconfirm", "base-devel",
        ]])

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
            self_update, "fetch_latest_revision", return_value=REVISION
        ) as fetch, patch.object(
            self_update.subprocess, "run"
        ) as git, patch.object(self_update, "build_and_install_update") as install:
            self.assertEqual(self_update.main(["--latest"]), 0)
        fetch.assert_called_once_with()
        git.assert_not_called()
        install.assert_called_once_with(REVISION, force_sdk_repair=False)

    def test_latest_revision_is_fetched_over_https_without_git(self) -> None:
        class Response:
            def __init__(self, payload: bytes) -> None:
                self.payload = payload

            def __enter__(self) -> "Response":
                return self

            def __exit__(self, *_exc: object) -> None:
                return None

            def read(self) -> bytes:
                return self.payload

        with patch.object(
            self_update.urllib.request,
            "urlopen",
            return_value=Response(f'{{"sha":"{REVISION}"}}'.encode()),
        ) as urlopen, patch.object(self_update.subprocess, "run") as git:
            self.assertEqual(self_update.fetch_latest_revision(), REVISION)
        self.assertTrue(urlopen.call_args.args[0].full_url == self_update.revision_api_url())
        self.assertGreater(urlopen.call_args.kwargs["timeout"], 0)
        git.assert_not_called()

    def test_recipe_checkout_is_recreated_after_a_failed_fetch(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            fetches = 0

            def runner(command: list[str], **kwargs: Any) -> Any:
                nonlocal fetches
                target = command[-1]
                if "fetch" in command:
                    fetches += 1
                    if fetches == 1:
                        return subprocess.CompletedProcess(command, 1, stderr="killed fetch")
                    return subprocess.CompletedProcess(command, 0)
                if target == "FETCH_HEAD":
                    return subprocess.CompletedProcess(command, 0, stdout=REVISION + "\n")
                if target == "FETCH_HEAD:installer/PKGBUILD":
                    return subprocess.CompletedProcess(command, 0, stdout=b"pkgname=x\n")
                return subprocess.CompletedProcess(command, 0)

            recipe = self_update._target_pkgbuild(
                REVISION, root, git="/usr/bin/git", runner=runner
            )
            self.assertEqual(recipe, b"pkgname=x\n")
            self.assertEqual(fetches, 2)
            self.assertTrue((root / "recipe-source").is_dir())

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

    def test_fetched_revision_must_match_requested_commit(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)

            def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[Any]:
                if "rev-parse" in command:
                    return subprocess.CompletedProcess(command, 0, stdout="b" * 40 + "\n")
                if "show" in command:
                    return subprocess.CompletedProcess(command, 0, stdout=b"pkgname=x\n")
                return subprocess.CompletedProcess(command, 0)

            with self.assertRaisesRegex(RuntimeError, "does not match the requested update"):
                self_update._target_pkgbuild(
                    REVISION, root, git="/usr/bin/git", runner=runner
                )

    def test_target_sdk_version_and_recipe_must_agree(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)

            def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[Any]:
                target = command[-1]
                if target == "FETCH_HEAD:commonui-sdk/PKGBUILD":
                    return subprocess.CompletedProcess(command, 0, stdout=b"pkgver=0.0.6\n")
                if target == "FETCH_HEAD:commonui-sdk/VERSION":
                    return subprocess.CompletedProcess(command, 0, stdout=b"0.0.7\n")
                if target == "FETCH_HEAD:installer/PKGBUILD":
                    return subprocess.CompletedProcess(
                        command, 0, stdout=b"pkgname=commonui-installer\n"
                    )
                if target == "FETCH_HEAD":
                    return subprocess.CompletedProcess(command, 0, stdout=REVISION + "\n")
                return subprocess.CompletedProcess(command, 0)

            with self.assertRaisesRegex(RuntimeError, "mismatched CommonUI SDK VERSION"):
                self_update.build_and_install_update(
                    REVISION,
                    cache_home=root,
                    runner=runner,
                    which=lambda name: f"/usr/bin/{name}",
                    effective_uid=1000,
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
        target_version = "0.0.6"
        newer_version = "0.0.7"
        for scenario in (
            "missing-package", "missing-plugin", "older-installed-sdk",
            "newer-installed-sdk-repair", "newer-installed-sdk-main-fallback",
            "healthy", "forced-healthy-repair", "failed-sdk-install",
            "failed-sdk-verify", "failed-installer-after-sdk",
        ):
            with self.subTest(scenario=scenario), tempfile.TemporaryDirectory() as temporary:
                root = Path(temporary)
                qml_root = root / "qml"
                steps: list[str] = []
                requested_tag: str | None = None
                sdk_installed = False

                def install_qml_files() -> None:
                    for relative in self_update.SDK_QML_FILES:
                        module = qml_root / relative
                        module.parent.mkdir(parents=True, exist_ok=True)
                        module.write_bytes(b"fixture")

                if scenario in {"healthy", "forced-healthy-repair"}:
                    install_qml_files()

                def runner(command: list[str], **kwargs: Any) -> Any:
                    nonlocal requested_tag, sdk_installed
                    program = Path(command[0]).name
                    if program == "git":
                        recipe = command[-1]
                        if recipe == f"refs/tags/commonui-sdk-v{newer_version}":
                            requested_tag = recipe
                            if scenario == "newer-installed-sdk-main-fallback":
                                return subprocess.CompletedProcess(command, 1, stderr=b"missing tag")
                            return subprocess.CompletedProcess(command, 0)
                        if recipe == "refs/heads/main":
                            return subprocess.CompletedProcess(command, 0)
                        if recipe == "FETCH_HEAD:commonui-sdk/PKGBUILD":
                            version = newer_version if requested_tag else target_version
                            return subprocess.CompletedProcess(
                                command, 0, stdout=f"pkgver={version}\n".encode()
                            )
                        if recipe == "FETCH_HEAD:commonui-sdk/VERSION":
                            version = newer_version if requested_tag else target_version
                            return subprocess.CompletedProcess(
                                command, 0, stdout=f"{version}\n".encode()
                            )
                        if recipe == "FETCH_HEAD":
                            return subprocess.CompletedProcess(command, 0, stdout=REVISION + "\n")
                        if recipe in {
                            "FETCH_HEAD:installer/PKGBUILD", "FETCH_HEAD:commonui-sdk/PKGBUILD"
                        }:
                            return subprocess.CompletedProcess(
                                command, 0, stdout=b"pkgname=commonui-installer\n"
                            )
                        return subprocess.CompletedProcess(command, 0, stdout=REVISION + "\n")
                    if program == "pacman":
                        if "-T" in command:
                            if scenario in {"healthy", "forced-healthy-repair"}:
                                return subprocess.CompletedProcess(command, 0)
                            if scenario == "failed-sdk-verify" and sdk_installed:
                                return subprocess.CompletedProcess(command, 1)
                            if sdk_installed:
                                return subprocess.CompletedProcess(command, 0)
                            if scenario == "missing-package":
                                return subprocess.CompletedProcess(command, 127)
                            if scenario == "older-installed-sdk":
                                return subprocess.CompletedProcess(command, 127)
                            if scenario in {"newer-installed-sdk-repair", "newer-installed-sdk-main-fallback"}:
                                return subprocess.CompletedProcess(command, 0)
                            if scenario == "missing-plugin":
                                return subprocess.CompletedProcess(command, 0)
                            return subprocess.CompletedProcess(command, 127)
                        if scenario in {"newer-installed-sdk-repair", "newer-installed-sdk-main-fallback"}:
                            version = newer_version
                        elif scenario in {"missing-plugin", "healthy", "forced-healthy-repair"}:
                            version = target_version
                        else:
                            version = "0.0.5" if scenario == "older-installed-sdk" else ""
                        if not version:
                            return subprocess.CompletedProcess(command, 1)
                        return subprocess.CompletedProcess(command, 0, stdout=f"commonui-sdk {version}-1\n")
                    if program == "makepkg":
                        name = "commonui-sdk" if kwargs["cwd"].name == "sdk" else "commonui-installer"
                        if "--packagelist" in command:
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
                            if scenario in {"newer-installed-sdk-repair", "newer-installed-sdk-main-fallback"}:
                                recipe = (Path(kwargs["cwd"]) / "PKGBUILD").read_text(encoding="utf-8")
                                self.assertIn(f"pkgver={newer_version}", recipe)
                            else:
                                self.assertIn(f"pkgver={target_version}", (Path(kwargs["cwd"]) / "PKGBUILD").read_text(encoding="utf-8"))
                            if scenario == "newer-installed-sdk-repair":
                                self.assertNotIn("COMMONUI_SDK_REVISION", kwargs["env"])
                            else:
                                self.assertEqual(kwargs["env"]["COMMONUI_SDK_REVISION"], REVISION)
                    if program == "pkexec":
                        name = "commonui-sdk" if Path(command[-1]).name.startswith("commonui-sdk-") else "commonui-installer"
                        steps.append(f"install {name}")
                        if name == "commonui-sdk":
                            if scenario == "failed-sdk-install":
                                return subprocess.CompletedProcess(command, 1, stderr="authorization denied")
                            sdk_installed = True
                            install_qml_files()
                        elif scenario == "failed-installer-after-sdk":
                            return subprocess.CompletedProcess(command, 1, stderr="denied")
                    if program == "systemctl":
                        steps.append("restart Plasma")
                    return subprocess.CompletedProcess(command, 0)

                with patch.object(self_update, "SDK_QML_ROOT", qml_root):
                    if scenario in {
                        "failed-sdk-install", "failed-sdk-verify",
                        "failed-installer-after-sdk",
                    }:
                        with self.assertRaises(RuntimeError):
                            self_update.build_and_install_update(
                                REVISION, cache_home=root, runner=runner,
                                which=lambda name: f"/usr/bin/{name}", effective_uid=1000,
                            )
                        self.assertIn("build commonui-sdk", steps)
                        self.assertIn("install commonui-sdk", steps)
                        if scenario == "failed-sdk-install":
                            self.assertNotIn("build commonui-installer", steps)
                            self.assertNotIn("restart Plasma", steps)
                        elif scenario == "failed-sdk-verify":
                            self.assertNotIn("build commonui-installer", steps)
                            self.assertIn("restart Plasma", steps)
                        else:
                            self.assertIn("build commonui-installer", steps)
                            self.assertIn("restart Plasma", steps)
                        continue
                    package = self_update.build_and_install_update(
                        REVISION, cache_home=root, runner=runner,
                        which=lambda name: f"/usr/bin/{name}", effective_uid=1000,
                        force_sdk_repair=scenario == "forced-healthy-repair",
                    )

                self.assertTrue(package.is_file())
                if scenario == "healthy":
                    self.assertEqual(steps, ["build commonui-installer", "install commonui-installer"])
                else:
                    self.assertEqual(steps, [
                        "build commonui-sdk", "install commonui-sdk",
                        "build commonui-installer", "install commonui-installer", "restart Plasma",
                    ])

    def test_run_logged_emits_heartbeats_and_enforces_timeout(self) -> None:
        log = io.StringIO()
        with patch("sys.stdout", io.StringIO()):
            result = self_update._run_logged(
                [sys.executable, "-c", "import time; time.sleep(0.3); print('done')"],
                cwd=Path.cwd(), env=os.environ.copy(), log=log,
                runner=subprocess.run, heartbeat_interval=0.05, timeout=2,
                progress="fixture heartbeat",
            )
        self.assertEqual(result.returncode, 0)
        self.assertIn("STATUS: fixture heartbeat", log.getvalue())
        self.assertIn("done\n", log.getvalue())

        timed_log = io.StringIO()
        with patch("sys.stdout", io.StringIO()):
            timed = self_update._run_logged(
                [sys.executable, "-c", "import time; time.sleep(5)"],
                cwd=Path.cwd(), env=os.environ.copy(), log=timed_log,
                runner=subprocess.run, heartbeat_interval=0, timeout=0.1,
            )
        self.assertEqual(timed.returncode, 124)
        self.assertIn("timed out", timed_log.getvalue())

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
