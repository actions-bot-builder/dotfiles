from __future__ import annotations

import json
import os
import subprocess
import tempfile
import unittest
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]


class InstallerPackagingTests(unittest.TestCase):
    def _sdk_version(self) -> str:
        version = (APP_ROOT / "commonui-sdk/VERSION").read_text(encoding="ascii").strip()
        self.assertRegex(version, r"^0\.0\.[1-9][0-9]*$")
        return version

    def test_sdk_floor_matches_the_single_version_source(self) -> None:
        version = self._sdk_version()
        pkgbuild = APP_ROOT / "installer/PKGBUILD"
        sdk_pkgbuild = (APP_ROOT / "commonui-sdk/PKGBUILD").read_text(encoding="utf-8")
        manifest = json.loads((APP_ROOT / "release-components.json").read_text(encoding="utf-8"))
        sdk = next(
            component for component in manifest["components"]
            if component["id"] == "commonui-sdk"
        )
        result = subprocess.run(
            [
                "bash", "-c",
                'source "$PKGBUILD_FILE"; printf "DEP:%s\\n" "${depends[@]}"; '
                'printf "OPT:%s\\n" "${optdepends[@]}"',
            ],
            env={**os.environ, "PKGBUILD_FILE": str(pkgbuild)},
            check=True,
            capture_output=True,
            text=True,
        )
        dependencies = result.stdout.splitlines()
        requirement = f"commonui-sdk>={version}"
        self.assertNotIn(f"DEP:{requirement}", dependencies)
        self.assertIn(
            f"OPT:{requirement}: shared QML runtime for SDK-backed Plasma widgets",
            dependencies,
        )
        self.assertIn(f"pkgver={version}", sdk_pkgbuild.splitlines())
        self.assertEqual(sdk["version"], f"v{version}")
        self.assertIn(
            'install -Dm755 "${app_root}/scripts/dotfiles_sync_gate.py" "${pkgdir}/usr/bin/dotfiles-sync-gate"',
            pkgbuild.read_text(encoding="utf-8"),
        )
        self.assertIn(
            'exec /usr/bin/python3 -m commonui_installer.model "$@"',
            pkgbuild.read_text(encoding="utf-8"),
        )

    def test_recipe_packages_every_runtime_module_table_driven(self) -> None:
        recipe = (APP_ROOT / "installer/PKGBUILD").read_text(encoding="utf-8")
        required_paths = (
            "release-components.json",
            "scripts/app_release.py",
            "scripts/app_build.py",
            "scripts/dotfiles_sync_gate.py",
            "scripts/setup_symlinks.py",
            "scripts/check_commonui_sdk.py",
            "installer/commonui_installer/__init__.py",
            "installer/commonui_installer/main.py",
            "installer/commonui_installer/installer_logging.py",
            "installer/commonui_installer/model.py",
            "installer/commonui_installer/self_update.py",
            "installer/commonui_installer/launch_app.py",
            "installer/commonui_installer/assets/commonui-installer.svg",
            "installer/commonui_installer/assets/github.svg",
            "installer/PKGBUILD",
            "commonui-sdk/VERSION",
        )
        for relative in required_paths:
            with self.subTest(path=relative):
                self.assertTrue((APP_ROOT / relative).is_file(), relative)
                self.assertIn(relative, recipe)

    def test_pkgver_changes_when_the_packaging_recipe_changes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            package_dir = root / "package"
            package_dir.mkdir()
            pkgbuild = package_dir / "PKGBUILD"
            pkgbuild.write_bytes((APP_ROOT / "installer/PKGBUILD").read_bytes())

            source_root = root / "src"
            checkout = source_root / "commonui-installer"
            checkout.mkdir(parents=True)
            subprocess.run(["git", "init", str(checkout)], check=True, capture_output=True)
            (checkout / "source.txt").write_text("source\n", encoding="utf-8")
            subprocess.run(
                ["git", "-C", str(checkout), "add", "source.txt"],
                check=True,
                capture_output=True,
            )
            subprocess.run(
                [
                    "git",
                    "-C",
                    str(checkout),
                    "-c",
                    "user.name=Installer Test",
                    "-c",
                    "user.email=installer-test@example.invalid",
                    "commit",
                    "-m",
                    "fixture",
                ],
                check=True,
                capture_output=True,
            )

            environment = {
                **os.environ,
                "PKGBUILD_FILE": str(pkgbuild),
                "srcdir": str(source_root),
            }

            def package_version() -> str:
                result = subprocess.run(
                    ["bash", "-c", 'source "$PKGBUILD_FILE"; pkgver'],
                    cwd=package_dir,
                    env=environment,
                    check=True,
                    capture_output=True,
                    text=True,
                )
                return result.stdout.strip()

            first_version = package_version()
            pkgbuild.write_bytes(pkgbuild.read_bytes() + b"\n# recipe-only change\n")
            second_version = package_version()

            self.assertRegex(first_version, r"^0\.1\.0\.r1\.g[0-9a-f]{12}\.p[0-9a-f]{8}$")
            self.assertRegex(second_version, r"^0\.1\.0\.r1\.g[0-9a-f]{12}\.p[0-9a-f]{8}$")
            self.assertNotEqual(first_version, second_version)


if __name__ == "__main__":
    unittest.main()
