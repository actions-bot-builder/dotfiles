import importlib.util
import json
import os
from pathlib import Path
import shutil
import stat
import subprocess
import sys
import zipfile

import pytest


APPS_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APPS_ROOT / "scripts" / "app_release.py"
SPEC = importlib.util.spec_from_file_location("apps_app_release", SCRIPT)
app_release = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(app_release)


def install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target="mymedia"):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    python = bin_dir / "python3"
    python.symlink_to(sys.executable)
    git = bin_dir / "git"
    git.symlink_to(shutil.which("git", path=os.defpath))
    gh = bin_dir / "gh"
    gh.write_text(
        f"#!{sys.executable}\n"
        "import os, shutil, sys\n"
        "from pathlib import Path\n"
        "args = sys.argv[1:]\n"
        "tag = args[2]\n"
        "options = {args[i]: args[i + 1] for i in range(3, len(args) - 1) if args[i].startswith('--')}\n"
        "Path(os.environ['GH_RELEASE_LOG']).open('a').write(tag + '\\t' + options['--repo'] + '\\n')\n"
        "source = Path(os.environ['GH_RELEASE_ASSETS']) / tag\n"
        "destination = Path(options['--dir'])\n"
        "destination.mkdir(parents=True, exist_ok=True)\n"
        "for asset in source.glob(options['--pattern']):\n"
        "    shutil.copyfile(asset, destination / asset.name)\n"
        "    (destination / asset.name).chmod(0o644)\n",
        encoding="utf-8",
    )
    gh.chmod(0o755)

    assets_root = tmp_path / "assets"
    components = app_release.APP_BUILD._index(manifest)
    for identifier in app_release.APP_BUILD.binary_install_order(target, manifest):
        component = components[identifier]
        tag = app_release.release_tag(component, manifest)
        release_dir = assets_root / tag
        release_dir.mkdir(parents=True)
        for name in app_release.binary_asset_names(component, cpu):
            (release_dir / name).write_bytes(f"binary:{identifier}".encode())
        for asset in component.get("runtime_assets", []):
            name = app_release.APP_BUILD.runtime_asset_name(identifier, cpu, asset)
            (release_dir / name).write_bytes(f"runtime:{identifier}:{name}".encode())
        bundle = component.get("plasmoid_bundle")
        if isinstance(bundle, dict):
            bundle_name = app_release.APP_BUILD.plasmoid_bundle_asset_name(identifier, cpu)
            with zipfile.ZipFile(release_dir / bundle_name, "w") as archive:
                for root in bundle["roots"]:
                    archive.writestr(
                        f"{root}/com.example.widget/metadata.json",
                        json.dumps({"KPlugin": {"Id": "com.example.widget"}}),
                    )
                    archive.writestr(
                        f"{root}/com.example.widget/contents/ui/main.qml", "Item {}\n"
                    )
                archive.writestr("libs/common-qt-qml/CommonUi/qmldir", "module CommonUi\n")

    gh_log = tmp_path / "gh-release.log"
    monkeypatch.setenv("PATH", str(bin_dir))
    monkeypatch.setenv("GH_RELEASE_LOG", str(gh_log))
    monkeypatch.setenv("GH_RELEASE_ASSETS", str(assets_root))
    return gh_log, python


def test_make_install_release_installs_dependency_and_runtime_assets_without_toolchains(
    tmp_path, monkeypatch
):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    gh_log, python = install_fake_gh(tmp_path, monkeypatch, manifest, cpu)
    home = tmp_path / "home"
    xdg_data = tmp_path / "xdg-data"
    downloads = tmp_path / "downloads"
    monkeypatch.setenv("HOME", str(home))
    monkeypatch.setenv("XDG_DATA_HOME", str(xdg_data))
    for name in ("INSTALL_DIR", "DATA_DIR", "RELEASE_REPO", "RELEASE_MANIFEST"):
        monkeypatch.delenv(name, raising=False)

    make = shutil.which("make", path=os.defpath)
    assert make is not None
    command = [
        make,
        "--no-print-directory",
        "install-release",
        "APP=mymedia",
        f"CPU={cpu}",
        f"PYTHON={python}",
        "RELEASE_MANIFEST=release-components.json",
        f"RELEASE_DOWNLOADS_DIR={downloads}",
    ]
    result = subprocess.run(
        command,
        cwd=APPS_ROOT,
        env=os.environ.copy(),
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0, result.stderr

    installed_bin = home / ".local/bin"
    assert (installed_bin / "watchlistd").read_bytes() == b"binary:watchlistd"
    assert (installed_bin / "mymedia").read_bytes() == b"binary:mymedia"
    assert stat.S_IMODE((installed_bin / "watchlistd").stat().st_mode) == 0o755
    assert stat.S_IMODE((installed_bin / "mymedia").stat().st_mode) == 0o755
    runtime_paths = [
        xdg_data / "mymedia/mpv/scripts/mymedia_next_episode.lua",
        xdg_data / "mymedia/mpv/scripts/mymedia_media_logic.lua",
    ]
    for path in runtime_paths:
        assert path.is_file()
        assert stat.S_IMODE(path.stat().st_mode) == 0o644

    expected_order = [
        f"{app_release.release_tag(component, manifest)}\tactions-bot-builder/dotfiles"
        for component in (
            app_release.APP_BUILD._index(manifest)[identifier]
            for identifier in app_release.APP_BUILD.binary_install_order("mymedia", manifest)
        )
    ]
    assert gh_log.read_text(encoding="utf-8").splitlines() == expected_order

    state_file = xdg_data / "commonui-apps-launcher/installed.json"
    state = json.loads(state_file.read_text(encoding="utf-8"))
    components = app_release.APP_BUILD._index(manifest)
    for identifier in app_release.APP_BUILD.binary_install_order("mymedia", manifest):
        assert state[identifier] == {
            "version": components[identifier]["version"],
            "cpu": cpu,
            "repo": "actions-bot-builder/dotfiles",
        }
        assert set(state[identifier]) == {"version", "cpu", "repo"}

    first_state = state_file.read_bytes()
    first_state_mtime = state_file.stat().st_mtime_ns
    unchanged = subprocess.run(
        command,
        cwd=APPS_ROOT,
        env=os.environ.copy(),
        capture_output=True,
        text=True,
        check=False,
    )
    assert unchanged.returncode == 0, unchanged.stderr
    assert state_file.read_bytes() == first_state
    assert state_file.stat().st_mtime_ns == first_state_mtime

    mtimes = [path.stat().st_mtime_ns for path in [installed_bin / "mymedia", *runtime_paths]]
    overridden = subprocess.run(
        command + ["RELEASE_REPO=example/apps"],
        cwd=APPS_ROOT,
        env=os.environ.copy(),
        capture_output=True,
        text=True,
        check=False,
    )
    assert overridden.returncode == 0, overridden.stderr
    assert [path.stat().st_mtime_ns for path in [installed_bin / "mymedia", *runtime_paths]] == mtimes
    assert gh_log.read_text(encoding="utf-8").splitlines()[-2:] == [
        line.replace("actions-bot-builder/dotfiles", "example/apps")
        for line in expected_order
    ]
    overridden_state = json.loads(state_file.read_text(encoding="utf-8"))
    for identifier in app_release.APP_BUILD.binary_install_order("mymedia", manifest):
        assert overridden_state[identifier]["repo"] == "example/apps"


def test_install_release_installs_versioned_plasmoid_bundle(tmp_path, monkeypatch):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target="musicplayer")
    downloads = tmp_path / "downloads"
    install_dir = tmp_path / "install"
    data_dir = tmp_path / "data"

    app_release.install_app(
        "musicplayer",
        cpu,
        manifest,
        "actions-bot-builder/dotfiles",
        downloads,
        install_dir,
        data_dir,
    )

    source_root = data_dir / "commonui-apps-launcher" / "plasmoid-sources" / "musicplayer"
    metadata = source_root / "musicplayer/plasmoids/com.example.widget/metadata.json"
    common_ui = source_root / "libs/common-qt-qml/CommonUi/qmldir"
    assert metadata.is_file()
    assert common_ui.is_file()
    assert stat.S_IMODE(metadata.stat().st_mode) == 0o644
    first_mtimes = [
        path.stat().st_mtime_ns
        for path in (
            install_dir / "musicplayer",
            metadata,
            common_ui,
        )
    ]

    app_release.install_app(
        "musicplayer",
        cpu,
        manifest,
        "actions-bot-builder/dotfiles",
        downloads,
        install_dir,
        data_dir,
    )
    assert [
        path.stat().st_mtime_ns
        for path in (
            install_dir / "musicplayer",
            metadata,
            common_ui,
        )
    ] == first_mtimes

    obsolete_widget = (
        source_root
        / "musicplayer/plasmoids/com.obsolete.widget/metadata.json"
    )
    obsolete_widget.parent.mkdir(parents=True)
    obsolete_widget.write_text(
        json.dumps({"KPlugin": {"Id": "com.obsolete.widget"}}), encoding="utf-8"
    )
    app_release.install_app(
        "musicplayer",
        cpu,
        manifest,
        "actions-bot-builder/dotfiles",
        downloads,
        install_dir,
        data_dir,
    )
    assert not obsolete_widget.exists()


def test_invalid_plasmoid_bundle_is_rejected_before_install_mutates_files(
    tmp_path, monkeypatch
):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target="musicplayer")
    component = app_release.APP_BUILD._index(manifest)["musicplayer"]
    bundle_asset = (
        Path(os.environ["GH_RELEASE_ASSETS"])
        / app_release.release_tag(component, manifest)
        / app_release.APP_BUILD.plasmoid_bundle_asset_name("musicplayer", cpu)
    )
    bundle_asset.write_bytes(b"not a zip archive")
    downloads = tmp_path / "downloads"
    install_dir = tmp_path / "install"
    data_dir = tmp_path / "data"

    with pytest.raises(ValueError, match="runtime archive is not a valid zip"):
        app_release.install_app(
            "musicplayer",
            cpu,
            manifest,
            "actions-bot-builder/dotfiles",
            downloads,
            install_dir,
            data_dir,
        )

    assert not (install_dir / "musicplayer").exists()
    assert not app_release.install_state_path(data_dir).exists()


def test_install_release_tolerates_missing_plasmoid_bundle_asset(tmp_path, monkeypatch):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target="musicplayer")
    component = app_release.APP_BUILD._index(manifest)["musicplayer"]
    bundle_asset = (
        Path(os.environ["GH_RELEASE_ASSETS"])
        / app_release.release_tag(component, manifest)
        / app_release.APP_BUILD.plasmoid_bundle_asset_name("musicplayer", cpu)
    )
    bundle_asset.unlink()
    downloads = tmp_path / "downloads"
    install_dir = tmp_path / "install"
    data_dir = tmp_path / "data"

    app_release.install_app(
        "musicplayer",
        cpu,
        manifest,
        "actions-bot-builder/dotfiles",
        downloads,
        install_dir,
        data_dir,
    )

    assert (install_dir / "musicplayer").read_bytes() == b"binary:musicplayer"
    assert not (
        data_dir / "commonui-apps-launcher" / "plasmoid-sources" / "musicplayer"
    ).exists()


def test_install_release_keeps_state_unchanged_when_asset_validation_fails(
    tmp_path, monkeypatch
):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    gh_log, python = install_fake_gh(tmp_path, monkeypatch, manifest, cpu)
    home = tmp_path / "home"
    xdg_data = tmp_path / "xdg-data"
    downloads = tmp_path / "empty-downloads"
    monkeypatch.setenv("HOME", str(home))
    monkeypatch.setenv("XDG_DATA_HOME", str(xdg_data))
    for name in ("INSTALL_DIR", "DATA_DIR", "RELEASE_REPO", "RELEASE_MANIFEST"):
        monkeypatch.delenv(name, raising=False)

    components = app_release.APP_BUILD._index(manifest)
    mymedia = components["mymedia"]
    missing_asset = mymedia["runtime_assets"][0]
    asset_name = app_release.APP_BUILD.runtime_asset_name("mymedia", cpu, missing_asset)
    asset_path = (
        Path(os.environ["GH_RELEASE_ASSETS"])
        / app_release.release_tag(mymedia, manifest)
        / asset_name
    )
    asset_path.unlink()

    state_file = xdg_data / "commonui-apps-launcher/installed.json"
    state_file.parent.mkdir(parents=True)
    original_state = b'{"previous-app":{"version":"v0.0.1","cpu":"intel11","repo":"example/old"}}\n'
    state_file.write_bytes(original_state)

    make = shutil.which("make", path=os.defpath)
    assert make is not None
    result = subprocess.run(
        [
            make,
            "--no-print-directory",
            "install-release",
            "APP=mymedia",
            f"CPU={cpu}",
            f"PYTHON={python}",
            "RELEASE_MANIFEST=release-components.json",
            f"RELEASE_DOWNLOADS_DIR={downloads}",
        ],
        cwd=APPS_ROOT,
        env=os.environ.copy(),
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode != 0
    assert "release asset is missing" in result.stderr
    assert state_file.read_bytes() == original_state
    assert not (home / ".local/bin/mymedia").exists()
    assert not (home / ".local/bin/watchlistd").exists()


def test_incomplete_release_download_cannot_reuse_stale_cached_assets(
    tmp_path, monkeypatch
):
    cpu = "intel13"
    component = {
        "id": "sample-app",
        "version": "v0.0.9",
        "release": True,
        "path": "sample-app",
        "target": "build",
        "artifact": "{app}/sample-app",
        "runtime_assets": [
            {
                "source": "scripts/helper.lua",
                "install": "sample-app/helper.lua",
                "env": "SAMPLE_HELPER",
            }
        ],
    }
    manifest = {
        "tag_format": "{component}-v0.0.{sequence}",
        "cpu_targets": {"native": {}, cpu: {}},
        "components": [component],
    }
    downloads_root = tmp_path / "downloads"
    destination = downloads_root / cpu / "sample-app"
    destination.mkdir(parents=True)
    stale = destination / "sample-app-intel13-runtime-sample-app-helper.lua"
    stale.write_text("old release asset", encoding="utf-8")
    gh = tmp_path / "gh"
    gh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    gh.chmod(0o755)
    monkeypatch.setattr(app_release.shutil, "which", lambda _name: str(gh))

    def incomplete_download(command, *, check):
        assert check is True
        stage = Path(command[command.index("--dir") + 1])
        (stage / "sample-app-intel13-sample-app").write_text("new binary", encoding="utf-8")

    monkeypatch.setattr(app_release.subprocess, "run", incomplete_download)
    with pytest.raises(ValueError, match="release asset is missing"):
        app_release.download_release(
            component, cpu, manifest, "example/apps", downloads_root
        )

    assert stale.read_text(encoding="utf-8") == "old release asset"


def test_release_helper_import_does_not_require_git_at_runtime(tmp_path):
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    python = bin_dir / "python3"
    python.symlink_to(sys.executable)
    code = (
        "import importlib.util; "
        f"spec=importlib.util.spec_from_file_location('release_helper', {str(SCRIPT)!r}); "
        "module=importlib.util.module_from_spec(spec); spec.loader.exec_module(module); "
        "print(module.APPS_ROOT / 'release-components.json')"
    )
    result = subprocess.run(
        [str(python), "-c", code],
        env={**os.environ, "PATH": str(bin_dir)},
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0, result.stderr
    assert Path(result.stdout.strip()) == APPS_ROOT / "release-components.json"
