import hashlib
import importlib.util
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "watchers/scripts"))

import bundle_userscripts

APP_BUILD_SPEC = importlib.util.spec_from_file_location(
    "app_build", ROOT / "scripts/app_build.py"
)
app_build = importlib.util.module_from_spec(APP_BUILD_SPEC)
assert APP_BUILD_SPEC.loader is not None
APP_BUILD_SPEC.loader.exec_module(app_build)


class BundleUserscriptsTests(unittest.TestCase):
    def test_manifest_tracks_each_bundled_script_and_rejects_bad_commit(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary)
            files = []
            for name in ("future-tool.user.js", "another-tool.user.js"):
                path = source / name
                path.write_text(f"// {name}\n", encoding="utf-8")
                files.append(path)

            manifest = bundle_userscripts.create_manifest(files, "a" * 40)

            self.assertEqual(manifest["schema_version"], 1)
            self.assertEqual(manifest["source_commit"], "a" * 40)
            self.assertEqual(
                manifest["assets"],
                {
                    path.name: hashlib.sha256(path.read_bytes()).hexdigest()
                    for path in files
                },
            )
            with self.assertRaises(ValueError):
                bundle_userscripts.create_manifest(files, "not-a-commit")

    def test_cli_writes_manifest_for_the_same_files_as_the_zip(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "source"
            source.mkdir()
            for name in ("first.user.js", "new-script.user.js"):
                (source / name).write_text(
                    f"// ==UserScript==\n// @name {name}\n// ==/UserScript==\n",
                    encoding="utf-8",
                )
            archive = root / "userscripts.zip"
            manifest_path = root / "userscripts-manifest.json"
            original_argv = sys.argv
            try:
                sys.argv = [
                    "bundle_userscripts.py",
                    "--source",
                    str(source),
                    "--output",
                    str(archive),
                    "--manifest-output",
                    str(manifest_path),
                    "--source-commit",
                    "b" * 40,
                ]
                bundle_userscripts.main()
            finally:
                sys.argv = original_argv

            manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
            with zipfile.ZipFile(archive) as bundled:
                self.assertEqual(set(bundled.namelist()), {"first.user.js", "new-script.user.js"})
                self.assertEqual(set(manifest["assets"]), set(bundled.namelist()))
                for name in bundled.namelist():
                    self.assertEqual(
                        manifest["assets"][name],
                        hashlib.sha256(bundled.read(name)).hexdigest(),
                    )

    def test_archive_extraction_and_outputs_refuse_symlink_targets(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "source"
            source.mkdir()
            (source / "alpha.user.js").write_text("// alpha\n", encoding="utf-8")
            archive = root / "userscripts.zip"
            app_build.package_userscripts_artifact(source, archive)

            destination = root / "extracted"
            destination.mkdir()
            outside = root / "outside.user.js"
            outside.write_text("do not overwrite", encoding="utf-8")
            (destination / "alpha.user.js").symlink_to(outside)
            with self.assertRaisesRegex(ValueError, "non-regular extraction target"):
                bundle_userscripts.extract_archive(archive, destination)
            self.assertEqual(outside.read_text(encoding="utf-8"), "do not overwrite")

            linked_output = root / "linked.zip"
            linked_output.symlink_to(outside)
            original_argv = sys.argv
            try:
                sys.argv = [
                    "bundle_userscripts.py",
                    "--source",
                    str(source),
                    "--output",
                    str(linked_output),
                ]
                with self.assertRaisesRegex(ValueError, "output must not be a symlink"):
                    bundle_userscripts.main()
            finally:
                sys.argv = original_argv
            self.assertEqual(outside.read_text(encoding="utf-8"), "do not overwrite")

    def test_empty_or_invalid_dynamic_script_sets_fail(self):
        with tempfile.TemporaryDirectory() as temporary:
            source = Path(temporary)
            with self.assertRaisesRegex(ValueError, "no .user.js"):
                bundle_userscripts.validate_files([])

            invalid = source / "not-a-userscript.js"
            invalid.write_text("// empty\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "invalid userscript"):
                bundle_userscripts.validate_files([invalid])

    def test_release_archive_and_component_adapter_keep_the_script_set_dynamic(self):
        release_manifest = json.loads(
            (ROOT / "release-components.json").read_text(encoding="utf-8")
        )
        app_build.validate_manifest(release_manifest)
        component = next(
            item for item in release_manifest["components"] if item["id"] == "userscripts"
        )
        self.assertEqual(component["artifact"], "{app}/dist/userscripts.zip")
        self.assertEqual(component["artifact_packaging"], "userscripts-zip")
        self.assertNotIn("artifacts", component)

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source = root / "source"
            source.mkdir()
            for name in ("future-one.user.js", "future-two.user.js"):
                (source / name).write_text(f"// {name}\n", encoding="utf-8")
            archive = root / "userscripts.zip"
            extracted = root / "extracted"

            app_build.package_userscripts_artifact(source, archive)
            files = bundle_userscripts.extract_archive(archive, extracted)

            self.assertEqual(
                {path.name for path in files},
                {"future-one.user.js", "future-two.user.js"},
            )
            with zipfile.ZipFile(archive) as bundled:
                self.assertEqual(set(bundled.namelist()), {path.name for path in files})


if __name__ == "__main__":
    unittest.main()
