from __future__ import annotations

import base64
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace

from commonui_installer import model


APPS_ROOT = Path(__file__).resolve().parents[2]


def manifest_fixture() -> dict:
    return {
        "cpu_targets": {"native": {}, "intel13": {}, "intel11": {}, "amd5700u": {}},
        "components": [
            {
                "id": "watchlistd",
                "release": True,
                "install": "binary",
                "version": "v0.0.1",
                "path": "watchlistd",
                "artifact": "watchlistd",
                "env_requirements": [
                    {"name": "OMDB_API_KEY", "feature": "OMDb lookups", "required": False},
                    {
                        "name": "WATCHLISTD_JACKETT_API_KEY",
                        "feature": "Jackett search",
                        "required": False,
                    },
                    {
                        "name": "DOTFILES_SYNC_REPO",
                        "feature": "synced configuration",
                        "required": False,
                        "source": "installer",
                    },
                ],
            },
            {
                "id": "mymedia",
                "release": True,
                "install": "binary",
                "version": "v0.0.2",
                "path": "mymedia",
                "artifact": "mymedia",
                "install_requires": ["watchlistd"],
                "runtime_assets": [
                    {
                        "install": "mymedia/mpv/scripts/next.lua",
                        "env": "MYMEDIA_NEXT_EPISODE_SCRIPT",
                    }
                ],
            },
        ],
    }


class ConfigTests(unittest.TestCase):
    def test_config_persists_only_repository_paths_with_private_mode(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            config = model.config_path(root / "data")
            model.save_config(
                config,
                "/private/dotfiles",
                "/sync/dotfiles-sync",
                "/notes/zk",
            )
            self.assertEqual(
                model.load_config(config),
                {
                    "DOTFILES_PRIVATE_REPO": "/private/dotfiles",
                    "DOTFILES_SYNC_REPO": "/sync/dotfiles-sync",
                    "ZETTELKASTEN_DIR": "/notes/zk",
                },
            )
            self.assertEqual(config.stat().st_mode & 0o777, 0o600)
            self.assertNotIn("API_KEY", config.read_text(encoding="utf-8"))

    def test_config_rejects_symlinks_and_unknown_fields(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            config = root / "config.json"
            config.write_text(json.dumps({"DOTFILES_PRIVATE_REPO": "/repo", "TOKEN": "secret"}))
            with self.assertRaises(ValueError):
                model.load_config(config)
            config.unlink()
            target = root / "target.json"
            target.write_text('{"DOTFILES_PRIVATE_REPO":"/repo"}')
            config.symlink_to(target)
            with self.assertRaises(ValueError):
                model.load_config(config)

    def test_repo_roots_must_be_absolute_and_distinct(self) -> None:
        with self.assertRaisesRegex(ValueError, "dotfiles-sync"):
            model.validate_private_repo_path("/tmp/repos/dotfiles-sync")
        with self.assertRaisesRegex(ValueError, "repository directory"):
            model.validate_private_repo_path("/tmp/repos/dotfiles/.env")
        with self.assertRaisesRegex(ValueError, "different paths"):
            model.validate_paths("/tmp/repos/private", "/tmp/repos/private", "/tmp/notes")
        self.assertEqual(
            model.validate_paths(
                "/tmp/repos/dotfiles", "/tmp/repos/dotfiles-sync", "/tmp/notes"
            ),
            ("/tmp/repos/dotfiles", "/tmp/repos/dotfiles-sync", "/tmp/notes"),
        )
        with self.assertRaisesRegex(ValueError, "absolute"):
            model.validate_paths("/tmp/private", "/tmp/sync", "relative-notes")
        for invalid_path in ("/private\nrepo", "/private\rrepo", "/private\0repo"):
            with self.subTest(path=repr(invalid_path)):
                with self.assertRaisesRegex(ValueError, "line breaks or NUL"):
                    model.validate_private_repo_path(invalid_path)


class EnvironmentTests(unittest.TestCase):
    def test_dotenv_presence_supports_privateenv_syntax_without_returning_values(self) -> None:
        contents = """# comment
export OMDB_API_KEY='omdb-value'
WATCHLISTD_JACKETT_API_KEY="jackett-value"
GH_TOKEN=github-value
EMPTY=
MALFORMED="not-closed
BAD-NAME=ignored
"""
        result = model.parse_dotenv_presence(contents)
        self.assertEqual(
            result,
            {
                "OMDB_API_KEY": True,
                "WATCHLISTD_JACKETT_API_KEY": True,
                "GH_TOKEN": True,
                "EMPTY": False,
            },
        )
        self.assertNotIn("omdb-value", repr(result))
        self.assertNotIn("jackett-value", repr(result))
        self.assertNotIn("github-value", repr(result))

    def test_process_environment_overrides_dotenv_including_empty_values(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            env_file = Path(temporary) / ".env"
            env_file.write_text("OMDB_API_KEY=file-value\nGH_TOKEN=file-token\n")
            result = model.environment_presence(
                {"OMDB_API_KEY": "", "GH_TOKEN": "process-token"}, env_file
            )
            self.assertEqual(result["OMDB_API_KEY"], False)
            self.assertEqual(result["GH_TOKEN"], True)
            self.assertNotIn("file-value", repr(result))
            self.assertNotIn("process-token", repr(result))

    def test_symlinked_env_file_is_never_read(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            secret = root / "outside"
            secret.write_text("OMDB_API_KEY=secret-value\n")
            env_file = root / ".env"
            env_file.symlink_to(secret)
            self.assertEqual(model.dotenv_presence(env_file), {})

    def test_missing_requirements_include_install_dependencies(self) -> None:
        manifest = manifest_fixture()
        with tempfile.TemporaryDirectory() as temporary:
            private_repo = Path(temporary) / "dotfiles"
            sync_repo = Path(temporary) / "dotfiles-sync"
            private_repo.mkdir()
            sync_repo.mkdir()
            (private_repo / ".env").write_text("OMDB_API_KEY=present\n")
            missing = model.missing_requirements(
                "mymedia",
                manifest,
                {},
                private_repo / ".env",
                {"DOTFILES_SYNC_REPO": str(sync_repo)},
            )
        self.assertEqual(
            missing,
            [
                {
                    "name": "WATCHLISTD_JACKETT_API_KEY",
                    "feature": "Jackett search",
                    "component": "watchlistd",
                }
            ],
        )
        missing_sync = model.missing_requirements(
            "mymedia",
            manifest,
            {"DOTFILES_SYNC_REPO": "/inherited/sync"},
            private_repo / ".env",
            {},
        )
        self.assertIn("DOTFILES_SYNC_REPO", {item["name"] for item in missing_sync})
        self.assertEqual(
            model.env_requirement_names(manifest),
            ["OMDB_API_KEY", "WATCHLISTD_JACKETT_API_KEY"],
        )
        actual = model.load_manifest(Path(__file__).resolve().parents[2] / "release-components.json")
        actual_env_names = model.env_requirement_names(actual)
        self.assertNotIn("DOTFILES_PRIVATE_REPO", actual_env_names)
        self.assertNotIn("DOTFILES_SYNC_REPO", actual_env_names)
        self.assertNotIn("ZETTELKASTEN_DIR", actual_env_names)
        zettelkasten_missing = model.missing_requirements(
            "zettelkasten-app",
            actual,
            {},
            None,
            {"ZETTELKASTEN_DIR": ""},
        )
        self.assertEqual([item["name"] for item in zettelkasten_missing], ["ZETTELKASTEN_DIR"])
        private_repo_missing = model.missing_requirements(
            "watchlistd",
            actual,
            {},
            None,
            {"DOTFILES_PRIVATE_REPO": ""},
        )
        self.assertIn(
            "DOTFILES_PRIVATE_REPO",
            {item["name"] for item in private_repo_missing},
        )
        private_repo_configured = model.missing_requirements(
            "watchlistd",
            actual,
            {},
            None,
            {"DOTFILES_PRIVATE_REPO": "/private"},
        )
        self.assertNotIn(
            "DOTFILES_PRIVATE_REPO",
            {item["name"] for item in private_repo_configured},
        )

    def test_scaffolding_appends_blank_missing_names_and_is_idempotent(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            private_repo = Path(temporary)
            env_file = private_repo / ".env"
            original = b"# keep this comment\r\nGH_TOKEN=existing-secret\r\nOMDB_API_KEY=existing-value"
            env_file.write_bytes(original)
            added = model.add_missing_env_assignments(
                env_file,
                ["GH_TOKEN", "OMDB_API_KEY", "WATCHLISTD_JACKETT_API_KEY"],
            )
            expected = original + b"\nWATCHLISTD_JACKETT_API_KEY=\n"
            self.assertEqual(added, ["WATCHLISTD_JACKETT_API_KEY"])
            self.assertEqual(env_file.read_bytes(), expected)
            self.assertEqual(env_file.stat().st_mode & 0o777, 0o600)
            self.assertNotIn("existing-secret", added)
            self.assertEqual(model.add_missing_env_assignments(env_file, ["GH_TOKEN", "WATCHLISTD_JACKETT_API_KEY"]), [])
            self.assertEqual(env_file.read_bytes(), expected)

    def test_scaffolding_creates_private_file_and_refuses_symlinks(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            env_file = root / ".env"
            self.assertEqual(model.add_missing_env_assignments(env_file, ["GH_TOKEN"]), ["GH_TOKEN"])
            self.assertEqual(env_file.read_text(encoding="utf-8"), "GH_TOKEN=\n")
            self.assertEqual(env_file.stat().st_mode & 0o777, 0o600)

            target = root / "elsewhere"
            target.write_text("GH_TOKEN=preserve-me\n", encoding="utf-8")
            env_file.unlink()
            env_file.symlink_to(target)
            with self.assertRaisesRegex(ValueError, "must not be a symlink"):
                model.add_missing_env_assignments(env_file, ["OMDB_API_KEY"])
            self.assertEqual(target.read_text(encoding="utf-8"), "GH_TOKEN=preserve-me\n")

    def test_scaffolding_enforces_private_mode_even_when_no_names_are_missing(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            env_file = Path(temporary) / ".env"
            env_file.write_text("GH_TOKEN=existing-value\n", encoding="utf-8")
            env_file.chmod(0o644)
            self.assertEqual(model.add_missing_env_assignments(env_file, ["GH_TOKEN"]), [])
            self.assertEqual(env_file.stat().st_mode & 0o777, 0o600)


class ReleaseModelTests(unittest.TestCase):
    def test_release_inventory_requires_a_published_tag_and_all_selected_assets(self) -> None:
        manifest = {
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}, "intel13": {}, "intel11": {}, "amd5700u": {}},
            "components": [
                {
                    "id": "sample-app",
                    "version": "v0.0.4",
                    "release": True,
                    "install": "binary",
                    "artifact": "{app}/sample-app",
                    "runtime_assets": [
                        {"source": "scripts/app.js", "install": "sample/app.js"}
                    ],
                }
            ],
        }
        payload = json.dumps(
            [
                {
                    "tag_name": "sample-app-v0.0.4",
                    "draft": False,
                    "assets": [
                        {"name": "sample-app-intel13-sample-app", "state": "uploaded"},
                        {"name": "sample-app-intel13-runtime-sample-app.js", "state": "uploaded"},
                    ],
                },
                {
                    "tag_name": "sample-app-v0.0.4",
                    "draft": True,
                    "assets": [{"name": "sample-app-amd5700u-sample-app", "state": "uploaded"}],
                },
            ]
        ).encode()

        self.assertEqual(
            model.github_releases_url("owner/apps"),
            "https://api.github.com/repos/owner/apps/releases?per_page=100&page=1",
        )
        self.assertEqual(
            model.github_next_page_url(
                '<https://api.github.com/repos/owner/apps/releases?page=2>; rel="next", '
                '<https://api.github.com/repos/owner/apps/releases?page=4>; rel="last"'
            ),
            "https://api.github.com/repos/owner/apps/releases?page=2",
        )
        self.assertIsNone(
            model.github_next_page_url('<https://example.test/collect>; rel="next"')
        )
        self.assertIsNone(
            model.github_next_page_url('<http://api.github.com/repos/owner/apps/releases?page=2>; rel="next"')
        )
        self.assertIsNone(model.github_next_page_url('<https://example.test>; rel="last"'))
        self.assertEqual(
            model.decode_github_releases_response(payload, manifest),
            {"sample-app": {"intel13"}},
        )

    def test_release_test_status_matches_the_exact_component_version_and_run_url(self) -> None:
        manifest = {
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}, "intel13": {}},
            "components": [
                {
                    "id": "sample-app",
                    "version": "v0.0.4",
                    "release": True,
                    "install": "binary",
                }
            ],
        }
        run_url = "https://github.com/owner/apps/actions/runs/123"
        marker = "<!-- commonui-ci-tests: " + json.dumps(
            {
                "schema_version": 1,
                "component": "sample-app",
                "version": "v0.0.4",
                "result": "failure",
                "url": run_url,
            }
        ) + " -->"
        releases = [
            {
                "tag_name": "sample-app-v0.0.4",
                "draft": False,
                "body": f"Build notes\n\n{marker}",
            },
            {
                "tag_name": "sample-app-v0.0.3",
                "draft": False,
                "body": marker,
            },
        ]

        self.assertEqual(
            model.decode_github_release_test_statuses(
                json.dumps(releases).encode(), manifest, "owner/apps"
            ),
            {"sample-app": {"result": "failure", "url": run_url}},
        )

        releases[0]["body"] = marker.replace('"v0.0.4"', '"v0.0.3"')
        self.assertEqual(
            model.decode_github_release_test_statuses(
                json.dumps(releases).encode(), manifest, "owner/apps"
            ),
            {},
        )

    def test_manifest_versions_use_unpadded_semver_patch_numbers(self) -> None:
        manifest = {
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}},
            "components": [
                {"id": "example", "version": "v0.0.1", "release": True, "install": "binary"}
            ],
        }
        self.assertIs(model.validate_manifest_shape(manifest), manifest)
        manifest["components"][0]["version"] = "v0.0.00000001"
        with self.assertRaisesRegex(ValueError, "invalid version"):
            model.validate_manifest_shape(manifest)

    def test_latest_manifest_uses_public_repo_contents_api_payload(self) -> None:
        self.assertEqual(
            model.github_manifest_url("actions-bot-builder/dotfiles"),
            "https://api.github.com/repos/actions-bot-builder/dotfiles/contents/release-components.json",
        )
        with self.assertRaises(ValueError):
            model.github_manifest_url("../private")
        manifest = {
            "schema_version": 1,
            "tag_format": "{component}-v0.0.{sequence}",
            "cpu_targets": {"native": {}},
            "components": [
                {
                    "id": "mymedia",
                    "version": "v0.0.42",
                    "release": True,
                    "install": "binary",
                }
            ],
        }
        encoded = base64.b64encode(json.dumps(manifest).encode()).decode()
        response = json.dumps({"encoding": "base64", "content": encoded}).encode()
        self.assertEqual(
            model.decode_github_manifest_response(response)["components"][0]["version"],
            "v0.0.42",
        )

    def test_state_and_status_distinguish_version_and_cpu(self) -> None:
        component = manifest_fixture()["components"][1]
        installed = {"version": "v0.0.2", "cpu": "intel11", "repo": model.DEFAULT_REPO}
        self.assertEqual(model.app_status(component, installed, "intel11", model.DEFAULT_REPO), "Up to date")
        self.assertEqual(model.app_status(component, installed, "intel13", model.DEFAULT_REPO), "Installed (intel11)")
        outdated = dict(installed, version="v0.0.1")
        self.assertEqual(model.app_status(component, outdated, "intel11", model.DEFAULT_REPO), "Update available")

    def test_release_backend_uses_public_cli_contract_and_fake_runner(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            install_dir = root / "bin"
            data_home = root / "data"
            backend = model.ReleaseBackend(
                python="/usr/bin/python3",
                release_script=Path("/apps/scripts/app_release.py"),
                manifest_path=Path("/apps/release-components.json"),
                repo=model.DEFAULT_REPO,
                downloads_root=root / "downloads",
                install_dir=install_dir,
                data_home=data_home,
            )
            calls: list[tuple[list[str], bool]] = []

            def fake_runner(command: list[str], *, check: bool) -> SimpleNamespace:
                calls.append((command, check))
                install_dir.mkdir()
                (install_dir / "mymedia").write_text("synthetic binary")
                state_path = model.installed_state_path(data_home)
                state_path.parent.mkdir(parents=True)
                state_path.write_text(
                    json.dumps(
                        {
                            "watchlistd": {
                                "version": "v0.0.1",
                                "cpu": "amd5700u",
                                "repo": model.DEFAULT_REPO,
                            },
                            "mymedia": {
                                "version": "v0.0.2",
                                "cpu": "amd5700u",
                                "repo": model.DEFAULT_REPO,
                            },
                        }
                    )
                )
                return SimpleNamespace(returncode=0)

            result = backend.install("mymedia", "amd5700u", fake_runner)
            self.assertEqual(result.returncode, 0)
            self.assertTrue((install_dir / "mymedia").is_file())
            self.assertEqual(model.read_installed_state(model.installed_state_path(data_home))["mymedia"]["cpu"], "amd5700u")
            self.assertEqual(len(calls), 1)
            command, check = calls[0]
            self.assertTrue(check)
            self.assertIn("install", command)
            self.assertEqual(command[command.index("--app") + 1], "mymedia")
            self.assertEqual(command[command.index("--cpu") + 1], "amd5700u")
            self.assertEqual(command[command.index("--repo") + 1], model.DEFAULT_REPO)

    def test_runtime_env_and_desktop_generation_use_installed_paths(self) -> None:
        manifest = manifest_fixture()
        component = model.component_index(manifest)["mymedia"]
        runtime = model.runtime_environment(component, Path("/tmp/xdg-data"))
        self.assertEqual(
            runtime,
            [("MYMEDIA_NEXT_EPISODE_SCRIPT", Path("/tmp/xdg-data/mymedia/mpv/scripts/next.lua"))],
        )

        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            apps = root / "apps"
            (apps / "mymedia").mkdir(parents=True)
            (apps / "mymedia" / "mymedia.desktop").write_text(
                "[Desktop Entry]\nName=MyMedia\nExec=mymedia --tab=mpv %u\nIcon=television\n"
            )
            (apps / "mymedia" / "bookmark-viewer.desktop").write_text(
                "[Desktop Entry]\nName=Bookmarks\nExec=mymedia --tab=bookmarks %U\nIcon=bookmarks\n"
            )
            install_dir = root / "bin"
            install_dir.mkdir()
            binary = install_dir / "mymedia"
            binary.write_text("binary")
            data_home = root / "data"
            outputs = model.sync_desktop_entries(
                manifest=manifest,
                apps_root=apps,
                data_home=data_home,
                install_dir=install_dir,
                installed={"mymedia": {"version": "v0.0.2", "cpu": "intel13", "repo": model.DEFAULT_REPO}},
                launcher_source=Path(__file__).parents[1] / "commonui_installer" / "launch_app.py",
            )
            self.assertEqual(len(outputs), 2)
            for output in outputs:
                self.assertEqual(output.stat().st_mode & 0o777, 0o755)
            desktop = next(path for path in outputs if path.name.endswith("mymedia.desktop")).read_text(encoding="utf-8")
            bookmarks = next(path for path in outputs if path.name.endswith("bookmark-viewer.desktop")).read_text(encoding="utf-8")
            self.assertIn("Exec=\"", desktop)
            self.assertIn("--tab=mpv", desktop)
            exec_line = next(line for line in desktop.splitlines() if line.startswith("Exec="))
            self.assertTrue(exec_line.endswith(" %u"))
            self.assertNotIn('"%u"', exec_line)
            bookmarks_exec = next(line for line in bookmarks.splitlines() if line.startswith("Exec="))
            self.assertTrue(bookmarks_exec.endswith(" %U"))
            self.assertNotIn('"%U"', bookmarks_exec)
            self.assertIn("X-CommonUI-Apps-Launcher=mymedia", desktop)
            wrapper = data_home / "commonui-apps-launcher" / "wrappers" / "mymedia-mymedia"
            wrapper_text = wrapper.read_text(encoding="utf-8")
            self.assertIn("MYMEDIA_NEXT_EPISODE_SCRIPT=", wrapper_text)
            self.assertNotIn("/private/dotfiles/.env", wrapper_text)
            self.assertEqual(wrapper.stat().st_mode & 0o777, 0o755)

            # Repair launchers created by older installer versions, which left
            # desktop entries non-executable and could trigger KDE's auth error.
            for output in outputs:
                output.chmod(0o644)
            repaired = model.sync_desktop_entries(
                manifest=manifest,
                apps_root=apps,
                data_home=data_home,
                install_dir=install_dir,
                installed={"mymedia": {"version": "v0.0.2", "cpu": "intel13", "repo": model.DEFAULT_REPO}},
                launcher_source=Path(__file__).parents[1] / "commonui_installer" / "launch_app.py",
            )
            self.assertEqual(repaired, outputs)
            for output in repaired:
                self.assertEqual(output.stat().st_mode & 0o777, 0o755)

    def test_launch_wrapper_applies_private_path_runtime_asset_and_arguments(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            data_home = root / "data"
            private_repo = root / "dotfiles"
            sync_repo = root / "dotfiles-sync"
            notes_dir = root / "notes"
            private_repo.mkdir()
            sync_repo.mkdir()
            notes_dir.mkdir()
            model.save_config(
                model.config_path(data_home), str(private_repo), str(sync_repo), str(notes_dir)
            )
            capture = root / "captured.json"
            launch_helper = Path(__file__).parents[1] / "commonui_installer" / "launch_app.py"
            child_code = (
                "import json, os, sys; "
                "open(os.environ['CAPTURE'], 'w').write(json.dumps({"
                "'private': os.environ.get('DOTFILES_PRIVATE_REPO'), "
                "'sync': os.environ.get('DOTFILES_SYNC_REPO'), "
                "'notes': os.environ.get('ZETTELKASTEN_DIR'), "
                "'runtime': os.environ.get('MYMEDIA_NEXT_EPISODE_SCRIPT'), "
                "'renderer': os.environ.get('GSK_RENDERER'), "
                "'args': sys.argv[1:]}))"
            )
            environment = dict(os.environ)
            environment.update(
                {
                    "XDG_DATA_HOME": str(data_home),
                    "DOTFILES_PRIVATE_REPO": "/wrong/inherited/path",
                    "DOTFILES_SYNC_REPO": "/wrong/inherited/sync",
                    "ZETTELKASTEN_DIR": "/wrong/inherited/notes",
                }
            )
            completed = subprocess.run(
                [
                    sys.executable,
                    str(launch_helper),
                    "--app",
                    "mymedia",
                    "--binary",
                    sys.executable,
                    "--runtime-env",
                    f"MYMEDIA_NEXT_EPISODE_SCRIPT={root / 'assets' / 'next.lua'}",
                    "--environment",
                    f"GSK_RENDERER=cairo",
                    "--environment",
                    f"CAPTURE={capture}",
                    "--",
                    "-c",
                    child_code,
                    "preserved-arg",
                ],
                env=environment,
                check=False,
                capture_output=True,
                text=True,
            )
            self.assertEqual(completed.returncode, 0, completed.stderr)
            observed = json.loads(capture.read_text(encoding="utf-8"))
            self.assertEqual(observed["private"], str(private_repo))
            self.assertEqual(observed["sync"], str(sync_repo))
            self.assertEqual(observed["notes"], str(notes_dir))
            self.assertEqual(observed["runtime"], str(root / "assets" / "next.lua"))
            self.assertEqual(observed["renderer"], "cairo")
            self.assertEqual(observed["args"], ["preserved-arg"])

    def test_zettelkasten_desktop_uses_configured_notes_path_and_custom_data_home(self) -> None:
        apps_root = Path(__file__).resolve().parents[2]
        manifest = model.load_manifest(apps_root / "release-components.json")
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            data_home = root / "custom-data"
            private_repo = root / "dotfiles"
            sync_repo = root / "dotfiles-sync"
            notes_dir = root / "notes"
            for directory in (private_repo, sync_repo, notes_dir):
                directory.mkdir()
            model.save_config(
                model.config_path(data_home),
                str(private_repo),
                str(sync_repo),
                str(notes_dir),
            )

            capture = root / "captured.json"
            install_dir = root / "bin"
            install_dir.mkdir()
            binary = install_dir / "zettelkasten"
            binary.write_text(
                "#!/usr/bin/env python3\n"
                "import json, os\n"
                "with open(os.environ['CAPTURE'], 'w', encoding='utf-8') as stream:\n"
                "    json.dump({'notes': os.environ.get('ZETTELKASTEN_DIR'), "
                "'private': os.environ.get('DOTFILES_PRIVATE_REPO'), "
                "'sync': os.environ.get('DOTFILES_SYNC_REPO')}, stream)\n",
                encoding="utf-8",
            )
            binary.chmod(0o755)
            outputs = model.sync_desktop_entries(
                manifest=manifest,
                apps_root=apps_root,
                data_home=data_home,
                install_dir=install_dir,
                installed={
                    "zettelkasten-app": {
                        "version": "v0.0.1",
                        "cpu": "intel13",
                        "repo": model.DEFAULT_REPO,
                    }
                },
                launcher_source=apps_root / "installer/commonui_installer/launch_app.py",
            )
            self.assertEqual(len(outputs), 1)
            desktop = outputs[0].read_text(encoding="utf-8")
            self.assertIn("X-CommonUI-Apps-Launcher=zettelkasten-app", desktop)

            wrapper = data_home / "commonui-apps-launcher/wrappers/zettelkasten-app-zettelkasten"
            environment = dict(os.environ)
            environment.update(
                {
                    "XDG_DATA_HOME": str(root / "wrong-inherited-data"),
                    "DOTFILES_PRIVATE_REPO": "/wrong/private",
                    "DOTFILES_SYNC_REPO": "/wrong/sync",
                    "ZETTELKASTEN_DIR": "/wrong/notes",
                    "CAPTURE": str(capture),
                }
            )
            result = subprocess.run(
                [str(wrapper)], env=environment, capture_output=True, text=True, check=False
            )
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(
                json.loads(capture.read_text(encoding="utf-8")),
                {
                    "notes": str(notes_dir),
                    "private": str(private_repo),
                    "sync": str(sync_repo),
                },
            )

    def test_existing_release_desktop_templates_generate_launchers(self) -> None:
        apps_root = Path(__file__).resolve().parents[2]
        manifest = model.load_manifest(apps_root / "release-components.json")
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            install_dir = root / "bin"
            install_dir.mkdir()
            installed: dict[str, dict[str, str]] = {}
            for component in model.installable_components(manifest):
                component_dir = apps_root / component["path"]
                templates = list(component_dir.glob("*.desktop")) if component_dir.is_dir() else []
                if not templates:
                    continue
                artifacts = component.get("artifacts") or [component.get("artifact")]
                for artifact in artifacts:
                    if artifact:
                        name = component.get("run_artifact") or Path(artifact).name
                        (install_dir / name).write_text("synthetic binary")
                installed[component["id"]] = {
                    "version": component["version"],
                    "cpu": "intel13",
                    "repo": model.DEFAULT_REPO,
                }

            outputs = model.sync_desktop_entries(
                manifest=manifest,
                apps_root=apps_root,
                data_home=root / "data",
                install_dir=install_dir,
                installed=installed,
                launcher_source=apps_root / "installer" / "commonui_installer" / "launch_app.py",
            )
            self.assertGreater(len(outputs), 0)
            musicplayer = next(path for path in outputs if path.name.endswith("musicplayer.desktop"))
            music_exec = next(
                line for line in musicplayer.read_text(encoding="utf-8").splitlines() if line.startswith("Exec=")
            )
            self.assertTrue(music_exec.endswith(" %U"))
            self.assertNotIn('"%U"', music_exec)

            wails_wrapper = root / "data" / "commonui-apps-launcher" / "wrappers" / "style-debugger-wails-style-debugger-wails"
            self.assertIn("GSK_RENDERER=cairo", wails_wrapper.read_text(encoding="utf-8"))


class SystemdDropinTests(unittest.TestCase):
    def test_dropins_are_path_only_escaped_and_idempotent(self) -> None:
        self.assertGreater(model.SERVICE_DROPIN_NAME, "10-dotfiles-sync.conf")
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            config_home = root / ".config"
            private_repo = str(root / 'private "repo"' / "100% data")
            sync_repo = str(root / "sync repo")
            userscripts_dir = root / "data/watchers/userscripts"
            paths = model.write_user_service_dropins(
                config_home, private_repo, sync_repo, userscripts_dir
            )
            self.assertEqual(len(paths), 3)
            self.assertTrue(all(path.name == "99-commonui-apps-launcher.conf" for path in paths))
            expected_private = (
                str(Path(private_repo))
                .replace("\\", "\\\\")
                .replace('"', '\\"')
                .replace("%", "%%")
            )
            for path in paths:
                contents = path.read_text(encoding="utf-8")
                self.assertIn(f"DOTFILES_PRIVATE_REPO={expected_private}", contents)
                self.assertIn('DOTFILES_SYNC_REPO=' + str(root / "sync repo"), contents)
                self.assertNotIn("ZETTELKASTEN_DIR", contents)
                if path.parent.name == "watchers.service.d":
                    self.assertIn(f"WATCHERS_USERSCRIPTS_DIR={userscripts_dir}", contents)
                else:
                    self.assertNotIn("WATCHERS_USERSCRIPTS_DIR", contents)
                self.assertEqual(path.stat().st_mode & 0o777, 0o600)
            original = [path.read_bytes() for path in paths]
            self.assertEqual(
                model.write_user_service_dropins(
                    config_home, private_repo, sync_repo, userscripts_dir
                ),
                [],
            )
            self.assertEqual([path.read_bytes() for path in paths], original)

    def test_reconcile_reloads_and_restarts_only_active_services(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            calls: list[list[str]] = []

            def fake_runner(command: list[str], **_kwargs: object) -> SimpleNamespace:
                calls.append(command)
                active = (
                    command[-1] in {"watchlistd.service", "mytoolbox.service"}
                    if "is-active" in command
                    else False
                )
                return SimpleNamespace(returncode=0 if active or "daemon-reload" in command or "restart" in command else 3)

            result = model.reconcile_user_services(
                root / ".config",
                str(root / "private"),
                str(root / "sync"),
                runner=fake_runner,
                systemctl="/usr/bin/systemctl",
            )
            self.assertIn(
                "restarted active service(s): watchlistd.service, mytoolbox.service",
                result,
            )
            self.assertEqual(sum("daemon-reload" in call for call in calls), 1)
            self.assertEqual(sum("restart" in call for call in calls), 2)
            previous_calls = len(calls)
            second = model.reconcile_user_services(
                root / ".config",
                str(root / "private"),
                str(root / "sync"),
                runner=fake_runner,
                systemctl="/usr/bin/systemctl",
            )
            self.assertIn("already up to date", second)
            self.assertEqual(len(calls), previous_calls)

    def test_install_restarts_only_active_services_for_the_app_and_dependencies(self) -> None:
        manifest = manifest_fixture()
        calls: list[list[str]] = []

        def fake_runner(command: list[str], **_kwargs: object) -> SimpleNamespace:
            calls.append(command)
            active = "is-active" in command and command[-1] == "watchlistd.service"
            return SimpleNamespace(returncode=0 if active or "daemon-reload" in command or "restart" in command else 3)

        result = model.restart_services_for_install(
            "mymedia", manifest, runner=fake_runner, systemctl="/usr/bin/systemctl"
        )
        self.assertIn("watchlistd.service", result)
        self.assertEqual(
            [call[-1] for call in calls if "restart" in call], ["watchlistd.service"]
        )

    def test_bulk_install_restarts_shared_dependency_service_only_once(self) -> None:
        manifest = manifest_fixture()
        calls: list[list[str]] = []

        def fake_runner(command: list[str], **_kwargs: object) -> SimpleNamespace:
            calls.append(command)
            active = "is-active" in command and command[-1] == "watchlistd.service"
            return SimpleNamespace(returncode=0 if active or "daemon-reload" in command or "restart" in command else 3)

        result = model.restart_services_for_installs(
            ["mymedia", "watchlistd"],
            manifest,
            runner=fake_runner,
            systemctl="/usr/bin/systemctl",
        )
        self.assertIn("watchlistd.service", result)
        self.assertEqual(
            [call[-1] for call in calls if "restart" in call], ["watchlistd.service"]
        )


class PlasmoidSetupTests(unittest.TestCase):
    def test_setup_plasmoids_links_checkout_widgets_and_is_idempotent(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            first = model.setup_plasmoids(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                config_home=root / "config",
            )
            self.assertIn("Plasma widgets:", first)
            for name, relative in (
                (
                    "org.commonui.musicplayer-control",
                    "musicplayer/plasmoids/org.commonui.musicplayer-control",
                ),
                (
                    "org.commonui.musicplayer-taskbar",
                    "musicplayer/plasmoids/org.commonui.musicplayer-taskbar",
                ),
                ("com.user.mytoolbox-widget", "rclone-go/plasmoids/com.user.mytoolbox-widget"),
            ):
                link = root / "data" / "plasma" / "plasmoids" / name
                self.assertTrue(link.is_symlink(), name)
                self.assertEqual(link.resolve(), (APPS_ROOT / relative).resolve())

            second = model.setup_plasmoids(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                config_home=root / "config",
            )
            self.assertIn("up to date", second)

    def test_setup_plasmoids_prefers_installed_release_bundle(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            data_home = root / "data"
            source_root = (
                data_home / "commonui-apps-launcher" / "plasmoid-sources" / "musicplayer"
            )
            package = source_root / "musicplayer" / "plasmoids" / "org.commonui.musicplayer-control"
            (package / "contents" / "ui").mkdir(parents=True)
            (package / "metadata.json").write_text(
                json.dumps({"KPlugin": {"Id": "org.commonui.musicplayer-control"}}),
                encoding="utf-8",
            )
            common_ui = source_root / "libs" / "common-qt-qml" / "CommonUi"
            common_ui.mkdir(parents=True)
            (common_ui / "qmldir").write_text("module CommonUi\n", encoding="utf-8")
            state_file = model.installed_state_path(data_home)
            state_file.parent.mkdir(parents=True, exist_ok=True)
            state_file.write_text(
                json.dumps(
                    {
                        "musicplayer": {
                            "version": "v0.0.3",
                            "cpu": "intel13",
                            "repo": "actions-bot-builder/dotfiles",
                        }
                    }
                ),
                encoding="utf-8",
            )
            destination = data_home / "plasma" / "plasmoids" / "org.commonui.musicplayer-control"
            destination.parent.mkdir(parents=True)
            legacy = root / "private-checkout"
            legacy.mkdir()
            destination.symlink_to(legacy / "apps/musicplayer/plasmoids/old-widget")

            message = model.setup_plasmoids(
                apps_root=APPS_ROOT,
                data_home=data_home,
                config_home=root / "config",
                replace_foreign_roots=(legacy,),
            )

            self.assertIn("Plasma widgets:", message)
            self.assertTrue(destination.is_symlink())
            self.assertEqual(destination.resolve(), package.resolve())
            self.assertFalse(
                (data_home / "plasma" / "plasmoids" / "com.user.mytoolbox-widget").exists()
            )
            self.assertEqual(
                (source_root / "musicplayer" / "plasmoids" / "common-ui").resolve(),
                common_ui.resolve(),
            )

    def test_setup_plasmoids_dry_run_reports_pending_relinks_without_changes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            data_home = root / "data"
            destination = data_home / "plasma" / "plasmoids" / "org.commonui.musicplayer-control"
            destination.parent.mkdir(parents=True)
            legacy = root / "private-checkout"
            legacy.mkdir()
            old_target = legacy / "apps/musicplayer/plasmoids/old-widget"
            destination.symlink_to(old_target)

            message = model.setup_plasmoids(
                apps_root=APPS_ROOT,
                data_home=data_home,
                config_home=root / "config",
                dry_run=True,
                replace_foreign_roots=(legacy,),
            )

            self.assertIn("would update", message)
            self.assertEqual(destination.resolve(), old_target.resolve())

    def test_setup_plasmoids_links_configured_private_checkout_widgets(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            private = root / "private"
            package = private / "plasmoids" / "com.example.private"
            package.mkdir(parents=True)
            (package / "metadata.json").write_text(
                json.dumps({"KPlugin": {"Id": "com.example.private"}}),
                encoding="utf-8",
            )

            message = model.setup_plasmoids(
                apps_root=APPS_ROOT,
                data_home=root / "data",
                config_home=root / "config",
                replace_foreign_roots=(private,),
            )

            self.assertIn("Plasma widgets:", message)
            link = root / "data" / "plasma" / "plasmoids" / "com.example.private"
            self.assertTrue(link.is_symlink())
            self.assertEqual(link.resolve(), package.resolve())
            common_ui = private / "plasmoids" / "common-ui"
            self.assertTrue(common_ui.is_symlink())
            self.assertEqual(
                common_ui.resolve(),
                (APPS_ROOT / "libs/common-qt-qml/CommonUi").resolve(),
            )

    def test_private_checkout_roots_are_limited_to_the_configured_repository(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary) / "private"
            (root / "apps").mkdir(parents=True)

            self.assertEqual(
                model.private_checkout_roots(str(root)),
                (root.resolve(), (root / "apps").resolve()),
            )

    def test_setup_plasmoids_reports_a_missing_helper(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            with self.assertRaisesRegex(ValueError, "setup-symlinks helper"):
                model.setup_plasmoids(
                    apps_root=Path(temporary),
                    data_home=Path(temporary) / "data",
                    config_home=Path(temporary) / "config",
                )


if __name__ == "__main__":
    unittest.main()
