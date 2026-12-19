from __future__ import annotations

import os
import subprocess
import tempfile
import unittest
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]


class InstallerPackagingTests(unittest.TestCase):
    def test_sdk_is_optional_so_older_installers_can_self_update(self) -> None:
        pkgbuild = APP_ROOT / "installer/PKGBUILD"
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
        self.assertNotIn("DEP:commonui-sdk>=0.0.5", dependencies)
        self.assertIn(
            "OPT:commonui-sdk>=0.0.5: shared QML runtime for SDK-backed Plasma widgets",
            dependencies,
        )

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
