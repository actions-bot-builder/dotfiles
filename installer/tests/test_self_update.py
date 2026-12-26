from __future__ import annotations

import fcntl
import io
import json
import os
import stat
import subprocess
import sys
import tempfile
import threading
import time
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

    def test_missing_git_only_bootstraps_git(self) -> None:
        commands: list[list[str]] = []

        def runner(command: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
            commands.append(command)
            return subprocess.CompletedProcess(command, 0)

        makepkg, git = self_update._ensure_build_tools(
            makepkg="/usr/bin/makepkg",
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
            "--noconfirm", "git",
        ]])

    def test_package_failure_hints_cover_lock_mirror_and_authorization(self) -> None:
        cases = {
            "error: unable to lock database":
                "pacman database is locked by another process",
            "error: failed retrieving file 'pkg' from mirror":
                "package mirror or network error",
            "error: authentication agent dismissed the request":
                "authorization was cancelled or denied",
        }
        for detail, expected in cases.items():
            with self.subTest(detail=detail):
                self.assertEqual(self_update._package_failure_hint(detail), expected)

        def runner(command: list[str], **_kwargs: Any) -> subprocess.CompletedProcess[str]:
            return subprocess.CompletedProcess(
                command, 1, stdout="", stderr="error: unable to lock database\n"
            )

        with self.assertRaisesRegex(RuntimeError, "pacman database is locked by another process"):
            self_update._ensure_build_tools(
                makepkg=None,
                git="/usr/bin/git",
                require_git=False,
                pacman="/usr/bin/pacman",
                pkexec="/usr/bin/pkexec",
                runner=runner,
                which=lambda name: f"/usr/bin/{name}",
            )

    def test_missing_fakeroot_is_bootstrapped_without_compilers(self) -> None:
        commands: list[list[str]] = []
        installed = {"fakeroot": False}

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
            "--noconfirm", "fakeroot",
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

    def test_self_update_reports_missing_pacman(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            pkgbuild = Path(temporary) / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            with self.assertRaisesRegex(RuntimeError, "pacman is unavailable"):
                self_update.build_and_install_update(
                    REVISION,
                    cache_home=Path(temporary) / "cache",
                    pkgbuild_path=pkgbuild,
                    runner=subprocess.run,
                    which=lambda name: None if name == "pacman" else f"/usr/bin/{name}",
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

    def test_revision_compare_ignores_docs_tests_and_ci_only_changes(self) -> None:
        payload = json.dumps({
            "status": "ahead",
            "files": [
                {"filename": "docs/build-dependencies.md"},
                {"filename": "tests/python/test_release_workflow.py"},
                {"filename": ".github/workflows/release.yml"},
            ],
        }).encode()
        self.assertFalse(self_update.revision_changes_installer(payload))

    def test_revision_compare_tracks_installer_and_component_inputs(self) -> None:
        for path in (
            "installer/commonui_installer/main.py",
            "commonui-sdk/VERSION",
            "musicplayer/src/main.cpp",
            "plasmoids/org.commonui.musicplayer/metadata.json",
        ):
            with self.subTest(path=path):
                payload = json.dumps({"status": "ahead", "files": [{"filename": path}]}).encode()
                self.assertTrue(self_update.revision_changes_installer(payload))
        self.assertTrue(self_update.revision_changes_installer(
            json.dumps({"status": "ahead", "files": [{"filename": "app.cpp"}]})
            .encode()
        ))
        self.assertFalse(self_update.revision_changes_installer(
            b'{"status":"identical","files":[]}'
        ))

    def test_sdk_release_readiness_requires_named_asset_with_sha256_digest(self) -> None:
        class Response:
            def __init__(self, payload: bytes) -> None:
                self.payload = payload

            def __enter__(self) -> "Response":
                return self

            def __exit__(self, *_exc: object) -> None:
                return None

            def read(self) -> bytes:
                return self.payload

        name = "commonui-sdk-0.0.8-1-x86_64.pkg.tar.zst"
        good = Response(json.dumps({"assets": [{
            "name": name,
            "digest": "sha256:" + "a" * 64,
        }]}).encode())
        self.assertTrue(self_update.sdk_release_is_published("0.0.8", opener=lambda *_a, **_k: good))
        bad = Response(json.dumps({"assets": [{"name": name, "digest": None}]}).encode())
        self.assertFalse(self_update.sdk_release_is_published("0.0.8", opener=lambda *_a, **_k: bad))

    def test_sdk_version_change_detection(self) -> None:
        self.assertTrue(self_update.revision_changes_sdk_version(
            b'{"files":[{"filename":"commonui-sdk/VERSION"}]}'
        ))
        self.assertFalse(self_update.revision_changes_sdk_version(
            b'{"files":[{"filename":"installer/PKGBUILD"}]}'
        ))

    def test_revision_checks_wait_for_all_ci_checks_to_finish_successfully(self) -> None:
        class Response:
            def __init__(self, checks: list[dict[str, str]], total: int | None = None) -> None:
                self.payload = json.dumps({
                    "total_count": len(checks) if total is None else total,
                    "check_runs": checks,
                }).encode()

            def __enter__(self) -> "Response":
                return self

            def __exit__(self, *_exc: object) -> None:
                return None

            def read(self) -> bytes:
                return self.payload

        check = {"status": "completed", "conclusion": "success"}
        failed = {"status": "completed", "conclusion": "failure"}
        self.assertEqual(
            self_update.revision_check_runs_state(
                REVISION, opener=lambda *_a, **_k: Response([check])
            ),
            "succeeded",
        )
        self.assertTrue(self_update.revision_checks_succeeded(
            REVISION, opener=lambda *_a, **_k: Response([check])
        ))
        self.assertFalse(self_update.revision_checks_pending(
            REVISION, opener=lambda *_a, **_k: Response([check])
        ))
        self.assertFalse(self_update.revision_checks_succeeded(
            REVISION,
            opener=lambda *_a, **_k: Response([{"status": "in_progress", "conclusion": ""}]),
        ))
        self.assertTrue(self_update.revision_checks_pending(
            REVISION,
            opener=lambda *_a, **_k: Response([{"status": "in_progress", "conclusion": ""}]),
        ))
        self.assertTrue(self_update.revision_checks_pending(
            REVISION, opener=lambda *_a, **_k: Response([])
        ))
        self.assertEqual(
            self_update.revision_check_runs_state(
                REVISION, opener=lambda *_a, **_k: Response([check, failed])
            ),
            "failed",
        )
        self.assertFalse(self_update.revision_checks_pending(
            REVISION, opener=lambda *_a, **_k: Response([check, failed])
        ))
        pages = iter((Response([check] * 100, total=101), Response([check], total=101)))
        self.assertTrue(self_update.revision_checks_succeeded(
            REVISION, opener=lambda *_a, **_k: next(pages)
        ))

    def test_build_tool_bootstrap_does_not_terminate_pacman_on_interrupt(self) -> None:
        result = subprocess.CompletedProcess([], 0, stdout="installed\n")
        with patch.object(self_update, "_run_logged", return_value=result) as run_logged:
            makepkg, _git = self_update._ensure_build_tools(
                makepkg=None,
                git="/usr/bin/git",
                require_git=False,
                pacman="/usr/bin/pacman",
                pkexec="/usr/bin/pkexec",
                runner=subprocess.run,
                which=lambda name: f"/usr/bin/{name}",
                log=io.StringIO(),
            )
        self.assertEqual(makepkg, "/usr/bin/makepkg")
        self.assertFalse(run_logged.call_args.kwargs["terminate_on_interrupt"])

    def test_fresh_install_resolves_public_main_and_uses_the_same_updater(self) -> None:
        with patch.object(
            self_update, "fetch_latest_revision", return_value=REVISION
        ) as fetch, patch.object(
            self_update.subprocess, "run"
        ) as git, patch.object(self_update, "build_and_install_update") as install:
            self.assertEqual(self_update.main(["--latest", "--use-stored-sudo"]), 0)
            install.assert_called_once_with(
                REVISION, force_sdk_repair=False, use_stored_sudo=True
            )
            install.reset_mock()
            self.assertEqual(self_update.main(["--latest"]), 0)
        self.assertEqual(fetch.call_count, 2)
        git.assert_not_called()
        install.assert_called_once_with(
            REVISION, force_sdk_repair=False, use_stored_sudo=False
        )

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

    def test_makepkg_failure_stops_before_install_and_reports_log_detail(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pkgbuild = root / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            commands: list[list[str]] = []

            def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
                commands.append(command)
                if Path(command[0]).name == "makepkg":
                    kwargs["stdout"].write("error: failed to build package\n")
                    kwargs["stdout"].flush()
                    return subprocess.CompletedProcess(command, 1)
                return subprocess.CompletedProcess(command, 0)

            with self.assertRaisesRegex(RuntimeError, "makepkg could not build the installer update"):
                self_update.build_and_install_update(
                    REVISION,
                    cache_home=root / "cache",
                    pkgbuild_path=pkgbuild,
                    runner=runner,
                    which=lambda name: f"/usr/bin/{name}",
                    effective_uid=1000,
                )
            self.assertFalse(
                any(Path(command[0]).name == "pkexec" for command in commands)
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

    def test_self_update_installs_prebuilt_sdk_before_building_installer(self) -> None:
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
                sdk_installed = False

                def install_qml_files() -> None:
                    for relative in self_update.SDK_QML_FILES:
                        module = qml_root / relative
                        module.parent.mkdir(parents=True, exist_ok=True)
                        module.write_bytes(b"fixture")

                if scenario in {"healthy", "forced-healthy-repair"}:
                    install_qml_files()

                def runner(command: list[str], **kwargs: Any) -> Any:
                    nonlocal sdk_installed
                    program = Path(command[0]).name
                    if program == "git":
                        recipe = command[-1]
                        if recipe == "FETCH_HEAD:commonui-sdk/PKGBUILD":
                            return subprocess.CompletedProcess(
                                command, 0, stdout=f"pkgver={target_version}\n".encode()
                            )
                        if recipe == "FETCH_HEAD:commonui-sdk/VERSION":
                            return subprocess.CompletedProcess(
                                command, 0, stdout=f"{target_version}\n".encode()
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
                            if scenario == "failed-sdk-verify" and sdk_installed:
                                return subprocess.CompletedProcess(command, 1)
                            if sdk_installed:
                                return subprocess.CompletedProcess(command, 0)
                            if scenario in {
                                "healthy", "forced-healthy-repair", "missing-plugin",
                                "newer-installed-sdk-repair", "newer-installed-sdk-main-fallback",
                            }:
                                return subprocess.CompletedProcess(command, 0)
                            return subprocess.CompletedProcess(command, 127)
                        if "-Q" not in command:
                            return subprocess.CompletedProcess(command, 1)
                        if scenario == "missing-package":
                            return subprocess.CompletedProcess(command, 1)
                        if scenario == "older-installed-sdk":
                            version = "0.0.5"
                        elif scenario in {"newer-installed-sdk-repair", "newer-installed-sdk-main-fallback"}:
                            version = newer_version
                        else:
                            version = target_version
                        return subprocess.CompletedProcess(command, 0, stdout=f"commonui-sdk {version}-1\n")
                    if program == "makepkg":
                        if "--packagelist" in command:
                            package = Path(kwargs["env"]["PKGDEST"]) / "commonui-installer-0.1.0.r1.g123456789abc.p12345678-1-x86_64.pkg.tar.zst"
                            package.write_bytes(b"fixture")
                            return subprocess.CompletedProcess(command, 0, stdout=f"{package}\n")
                        self.assertIn("--syncdeps", command)
                        self.assertIn("--config", command)
                        config = Path(command[command.index("--config") + 1]).read_text(encoding="utf-8")
                        self.assertIn("PACMAN_AUTH=(/usr/bin/pkexec)", config)
                        self.assertIn("PKGDEST=", config)
                        steps.append("build commonui-installer")
                    if program == "pkexec":
                        package_names = [Path(arg).name for arg in command if arg.endswith(".pkg.tar.zst")]
                        has_sdk = any(name.startswith("commonui-sdk-") for name in package_names)
                        has_installer = any(name.startswith("commonui-installer-") for name in package_names)
                        if has_sdk and has_installer:
                            steps.append("install commonui-sdk + commonui-installer")
                        elif has_sdk:
                            steps.append("install commonui-sdk")
                        elif has_installer:
                            steps.append("install commonui-installer")
                        if has_sdk:
                            if scenario == "failed-sdk-install":
                                return subprocess.CompletedProcess(command, 1, stderr="authorization denied")
                            if scenario == "failed-installer-after-sdk":
                                return subprocess.CompletedProcess(command, 1, stderr="denied")
                            sdk_installed = True
                            install_qml_files()
                        elif scenario == "failed-installer-after-sdk":
                            return subprocess.CompletedProcess(command, 1, stderr="denied")
                    if program == "systemctl":
                        steps.append("restart Plasma")
                    return subprocess.CompletedProcess(command, 0)

                def download_sdk(version: str, update_dir: Path) -> Path:
                    steps.append(f"download commonui-sdk {version}")
                    package_dir = update_dir / "sdk-package"
                    package_dir.mkdir(mode=0o700, exist_ok=True)
                    package = package_dir / f"commonui-sdk-{version}-1-x86_64.pkg.tar.zst"
                    package.write_bytes(b"fixture")
                    return package

                with patch.object(self_update, "SDK_QML_ROOT", qml_root):
                    if scenario in {
                        "failed-sdk-install", "failed-sdk-verify",
                        "failed-installer-after-sdk",
                    }:
                        with self.assertRaises(RuntimeError):
                            self_update.build_and_install_update(
                                REVISION, cache_home=root, runner=runner,
                                which=lambda name: f"/usr/bin/{name}", effective_uid=1000,
                                sdk_package_downloader=download_sdk,
                            )
                        self.assertTrue(any(step.startswith("download commonui-sdk") for step in steps))
                        self.assertEqual(sum(step.startswith("install ") for step in steps), 1)
                        self.assertIn("install commonui-sdk + commonui-installer", steps)
                        self.assertNotIn("build commonui-sdk", steps)
                        self.assertIn("build commonui-installer", steps)
                        if scenario == "failed-sdk-verify":
                            self.assertIn("restart Plasma", steps)
                        else:
                            self.assertNotIn("restart Plasma", steps)
                        continue
                    package = self_update.build_and_install_update(
                        REVISION, cache_home=root, runner=runner,
                        which=lambda name: f"/usr/bin/{name}", effective_uid=1000,
                        force_sdk_repair=scenario == "forced-healthy-repair",
                        sdk_package_downloader=download_sdk,
                    )

                self.assertTrue(package.is_file())
                if scenario == "healthy":
                    self.assertEqual(steps, ["build commonui-installer", "install commonui-installer"])
                else:
                    self.assertEqual(
                        steps,
                        [
                            f"download commonui-sdk {newer_version if scenario.startswith('newer-installed-sdk') else target_version}",
                            "build commonui-installer",
                            "install commonui-sdk + commonui-installer",
                            "restart Plasma",
                        ],
                    )

    def test_build_and_install_uses_remembered_sudo_password(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pkgbuild = root / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            commands: list[tuple[list[str], dict[str, Any]]] = []

            def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
                commands.append((command, kwargs))
                program = Path(command[0]).name
                if program == "secret-tool":
                    return subprocess.CompletedProcess(command, 0, stdout="hunter2\n")
                if program == "sudo":
                    return subprocess.CompletedProcess(command, 0)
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
                use_stored_sudo=True,
            )

            self.assertEqual(package.read_bytes(), b"package")
            self.assertEqual(
                commands[0][0],
                ["/usr/bin/secret-tool", "lookup", *self_update.model.SUDO_SECRET_SCHEMA],
            )
            probe_command, probe_kwargs = commands[1]
            self.assertEqual(probe_command, ["/usr/bin/sudo", "-A", "-k", "--", "/bin/true"])
            askpass = probe_kwargs["env"]["SUDO_ASKPASS"]
            self.assertTrue(askpass.endswith("sudo-askpass.sh"))
            helper = Path(askpass)
            self.assertIn("secret-tool lookup", helper.read_text(encoding="utf-8"))
            self.assertEqual(stat.S_IMODE(helper.stat().st_mode), 0o700)
            install_command, install_kwargs = commands[-1]
            self.assertEqual(
                install_command,
                [
                    "/usr/bin/sudo",
                    "-A",
                    "-k",
                    "--",
                    "/usr/bin/pacman",
                    "-U",
                    "--noconfirm",
                    str(package),
                ],
            )
            self.assertTrue(install_kwargs["env"]["SUDO_ASKPASS"])

    def test_remembered_sudo_password_falls_back_to_polkit_when_rejected(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pkgbuild = root / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            commands: list[list[str]] = []

            def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
                commands.append(command)
                program = Path(command[0]).name
                if program == "secret-tool":
                    return subprocess.CompletedProcess(command, 0, stdout="stale\n")
                if program == "sudo":
                    return subprocess.CompletedProcess(command, 1, stderr="sorry, try again\n")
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
                use_stored_sudo=True,
            )
            self.assertTrue(package.is_file())
            self.assertEqual(
                commands[-1],
                ["/usr/bin/pkexec", "/usr/bin/pacman", "-U", "--noconfirm", str(package)],
            )

    def test_build_tools_install_with_sudo_when_remembered(self) -> None:
        commands: list[list[str]] = []

        def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
            commands.append((command, sorted(kwargs)))
            return subprocess.CompletedProcess(command, 0, stdout="installed\n")

        makepkg, git = self_update._ensure_build_tools(
            makepkg=None,
            git=None,
            require_git=True,
            pacman="/usr/bin/pacman",
            pkexec=None,
            runner=runner,
            which=lambda name: f"/usr/bin/{name}",
            auth=self_update._PackageAuth(
                pkexec="",
                sudo_auth=("/usr/bin/sudo", Path("/tmp/sudo-askpass.sh")),
            ),
        )
        self.assertEqual(makepkg, "/usr/bin/makepkg")
        self.assertEqual(git, "/usr/bin/git")
        command, kwargs = commands[0]
        self.assertEqual(
            command,
            [
                "/usr/bin/sudo",
                "-A",
                "-k",
                "--",
                "/usr/bin/pacman",
                "-S",
                "--needed",
                "--noconfirm",
                "base-devel",
                "git",
            ],
        )
        self.assertIn("env", kwargs)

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

    def test_self_update_rejects_symlinked_cache_layouts_table_driven(self) -> None:
        cases = (
            ("relative-cache", "absolute"),
            ("base-symlink", "symlink"),
            ("updates-symlink", "symlink"),
            ("lock-symlink", "symlink"),
            ("revision-symlink", "symlink"),
            ("packages-symlink", "symlink"),
            ("pkgbuild-symlink", "symlink"),
            ("log-symlink", "symlink"),
        )
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pkgbuild = root / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            outside = root / "outside"
            outside.mkdir()
            for case, expected in cases:
                with self.subTest(case=case):
                    cache = root / case
                    if case == "relative-cache":
                        cache = Path("relative-cache")
                    elif case == "base-symlink":
                        cache.mkdir(parents=True)
                        (cache / "commonui-installer").symlink_to(
                            outside, target_is_directory=True
                        )
                    elif case == "updates-symlink":
                        (cache / "commonui-installer").mkdir(parents=True)
                        (cache / "commonui-installer/self-update").symlink_to(
                            outside, target_is_directory=True
                        )
                    elif case == "lock-symlink":
                        updates = cache / "commonui-installer/self-update"
                        updates.mkdir(parents=True)
                        (updates / ".update.lock").symlink_to(outside)
                    else:
                        updates = cache / "commonui-installer/self-update"
                        revision_dir = updates / REVISION
                        revision_dir.mkdir(parents=True)
                        if case == "revision-symlink":
                            revision_dir.rmdir()
                            revision_dir.symlink_to(outside, target_is_directory=True)
                        elif case == "packages-symlink":
                            (revision_dir / "packages").symlink_to(
                                outside, target_is_directory=True
                            )
                        elif case == "pkgbuild-symlink":
                            (revision_dir / "PKGBUILD").symlink_to(pkgbuild)
                        elif case == "log-symlink":
                            (revision_dir / "self-update.log").symlink_to(outside)

                    def unexpected_runner(*_args: Any, **_kwargs: Any) -> Any:
                        raise AssertionError("runner must not run for invalid cache paths")

                    with self.assertRaises(ValueError) as raised:
                        self_update.build_and_install_update(
                            REVISION,
                            cache_home=cache,
                            pkgbuild_path=pkgbuild,
                            runner=unexpected_runner,
                            which=lambda name: f"/usr/bin/{name}",
                            effective_uid=1000,
                        )
                    self.assertIn(expected, str(raised.exception))

    def test_self_update_lock_serializes_concurrent_updates(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            pkgbuild = root / "PKGBUILD"
            pkgbuild.write_text("pkgname=commonui-installer\n", encoding="utf-8")
            cache = root / "cache"
            updates = cache / "commonui-installer/self-update"
            updates.mkdir(parents=True)
            lock_fd = os.open(updates / ".update.lock", os.O_CREAT | os.O_RDWR, 0o600)
            fcntl.flock(lock_fd, fcntl.LOCK_EX)
            commands: list[list[str]] = []
            result: list[Path] = []
            errors: list[BaseException] = []

            def runner(command: list[str], **kwargs: Any) -> Any:
                commands.append(command)
                if command[1:] == ["--packagelist"]:
                    package = Path(kwargs["env"]["PKGDEST"]) / (
                        "commonui-installer-0.1.0-1-any.pkg.tar.zst"
                    )
                    package.write_bytes(b"package")
                    return subprocess.CompletedProcess(command, 0, stdout=f"{package}\n")
                return subprocess.CompletedProcess(command, 0)

            def build() -> None:
                try:
                    result.append(
                        self_update.build_and_install_update(
                            REVISION,
                            cache_home=cache,
                            pkgbuild_path=pkgbuild,
                            runner=runner,
                            which=lambda name: f"/usr/bin/{name}",
                            effective_uid=1000,
                        )
                    )
                except BaseException as error:
                    errors.append(error)

            worker = threading.Thread(target=build, daemon=True)
            try:
                worker.start()
                time.sleep(0.2)
                self.assertTrue(worker.is_alive())
                self.assertEqual(commands, [])
            finally:
                fcntl.flock(lock_fd, fcntl.LOCK_UN)
                os.close(lock_fd)
            worker.join(timeout=5)
            self.assertFalse(worker.is_alive())
            self.assertEqual(errors, [])
            self.assertEqual(len(result), 1)
            self.assertEqual(result[0].read_bytes(), b"package")
            self.assertTrue(commands)

    def test_atomic_write_avoids_rewrites_and_replaces_symlinks_table_driven(self) -> None:
        cases = (
            "new-file",
            "identical-noop",
            "mode-repair",
            "content-replace",
            "symlink-replace",
        )
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            for case in cases:
                with self.subTest(case=case):
                    directory = root / case
                    path = directory / "PKGBUILD"
                    target = directory / "target"
                    previous_inode = None
                    if case != "new-file":
                        directory.mkdir(parents=True)
                        if case == "symlink-replace":
                            target.write_bytes(b"old")
                            path.symlink_to(target)
                        else:
                            path.write_bytes(b"old" if case == "content-replace" else b"data")
                            path.chmod(0o600)
                        previous_inode = path.lstat().st_ino
                    contents = b"new" if case == "content-replace" else b"data"
                    mode = 0o640 if case == "mode-repair" else 0o600
                    self_update._atomic_write(path, contents, mode)
                    self.assertFalse(path.is_symlink())
                    self.assertEqual(path.read_bytes(), contents)
                    self.assertEqual(path.stat().st_mode & 0o777, mode)
                    if case == "identical-noop":
                        self.assertEqual(path.lstat().st_ino, previous_inode)
                    elif case != "new-file":
                        self.assertNotEqual(path.lstat().st_ino, previous_inode)
                    if case == "symlink-replace":
                        self.assertEqual(target.read_bytes(), b"old")

    def test_run_logged_timeout_terminates_child_process_group(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            marker = Path(temporary) / "child-finished"
            child_code = (
                "import time, pathlib, sys\n"
                "time.sleep(0.4)\n"
                f"pathlib.Path({str(marker)!r}).write_text('finished')\n"
            )
            parent_code = (
                "import subprocess, sys, time\n"
                f"subprocess.Popen([sys.executable, '-c', {child_code!r}])\n"
                "time.sleep(5)\n"
            )
            log = io.StringIO()
            with patch("sys.stdout", io.StringIO()):
                result = self_update._run_logged(
                    [sys.executable, "-c", parent_code],
                    cwd=Path.cwd(),
                    env=os.environ.copy(),
                    log=log,
                    runner=subprocess.run,
                    heartbeat_interval=0,
                    timeout=0.2,
                )
            self.assertEqual(result.returncode, 124)
            time.sleep(0.5)
            self.assertFalse(marker.exists())

    def test_sdk_package_cache_rejects_symlinked_layout(self) -> None:
        cases = (
            "sdk-package-directory-symlink",
            "sdk-package-file-symlink",
        )
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            outside = root / "outside"
            outside.mkdir()
            for case in cases:
                with self.subTest(case=case):
                    update_dir = root / case
                    update_dir.mkdir()
                    sdk_dir = update_dir / "sdk-package"
                    asset_name = "commonui-sdk-0.0.6-1-x86_64.pkg.tar.zst"
                    if case == "sdk-package-directory-symlink":
                        sdk_dir.symlink_to(outside, target_is_directory=True)
                    else:
                        sdk_dir.mkdir()
                        (sdk_dir / asset_name).symlink_to(outside / asset_name)

                    def opener(request: Any, **_kwargs: Any) -> io.BytesIO:
                        self.assertIn("/releases/tags/commonui-sdk-v0.0.6", request.full_url)
                        return io.BytesIO(json.dumps({
                            "assets": [{
                                "name": asset_name,
                                "id": 12,
                                "digest": "sha256:" + "a" * 64,
                            }],
                        }).encode())

                    with self.assertRaises(ValueError) as raised:
                        self_update._download_sdk_package("0.0.6", update_dir, opener=opener)
                    self.assertIn("symlink", str(raised.exception))
                    if case == "sdk-package-file-symlink":
                        self.assertTrue((sdk_dir / asset_name).is_symlink())

    def test_failed_sdk_dependency_mismatch_suggests_local_build(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            update_dir = Path(temporary)
            package = update_dir / "commonui-sdk-0.0.8-1-x86_64.pkg.tar.zst"
            package.write_bytes(b"fixture")
            log_path = update_dir / "self-update.log"

            def runner(command: list[str], **kwargs: Any) -> subprocess.CompletedProcess[str]:
                if command[:2] == ["/usr/bin/pacman", "-T"]:
                    return subprocess.CompletedProcess(command, 127)
                if command[:2] == ["/usr/bin/pacman", "-Q"]:
                    return subprocess.CompletedProcess(command, 1)
                if command[0] == "/usr/bin/pkexec":
                    kwargs["stderr"].write(
                        "error: failed to prepare transaction (could not satisfy dependencies)\n"
                        ":: installing commonui-sdk breaks dependency 'pyside6<6.13'\n"
                    )
                    kwargs["stderr"].flush()
                    return subprocess.CompletedProcess(command, 1)
                raise AssertionError(f"unexpected command: {command}")

            with log_path.open("w+", encoding="utf-8") as log:
                with self.assertRaisesRegex(RuntimeError, "make install-commonui-sdk"):
                    self_update._ensure_sdk(
                        "0.0.8",
                        update_dir,
                        pacman="/usr/bin/pacman",
                        pkexec="/usr/bin/pkexec",
                        runner=runner,
                        log=log,
                        downloader=lambda _version, _dir: package,
                    )


if __name__ == "__main__":
    unittest.main()
