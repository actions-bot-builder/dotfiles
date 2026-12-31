import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import stat
import subprocess
import sys
import threading
import time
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
    script_root = tmp_path / "scripts"
    script_root.mkdir()
    (script_root / "check_commonui_sdk.py").write_text(
        "import sys\nsys.exit(0)\n", encoding="utf-8"
    )
    monkeypatch.setattr(app_release, "SCRIPT_ROOT", script_root)
    python = bin_dir / "python3"
    python.symlink_to(sys.executable)
    git = bin_dir / "git"
    git.symlink_to(shutil.which("git", path=os.defpath))
    gh = bin_dir / "gh"
    gh.write_text(
        f"#!{sys.executable}\n"
        "import hashlib, json, os, shutil, sys\n"
        "from pathlib import Path\n"
        "args = sys.argv[1:]\n"
        "if args[:1] == ['api']:\n"
        "    tag = args[-1].rsplit('/', 1)[-1]\n"
        "    source = Path(os.environ['GH_RELEASE_ASSETS']) / tag\n"
        "    assets = [{'name': path.name, 'digest': 'sha256:' + hashlib.sha256(path.read_bytes()).hexdigest()} for path in sorted(source.iterdir()) if path.is_file()]\n"
        "    print(json.dumps({'assets': assets}))\n"
        "    raise SystemExit(0)\n"
        "tag = args[2]\n"
        "options = {args[i]: args[i + 1] for i in range(3, len(args) - 1) if args[i].startswith('--')}\n"
        "Path(os.environ['GH_RELEASE_LOG']).open('a').write(tag + '\\t' + options['--repo'] + '\\n')\n"
        "source = Path(os.environ['GH_RELEASE_ASSETS']) / tag\n"
        "destination = Path(options['--dir'])\n"
        "destination.mkdir(parents=True, exist_ok=True)\n"
        "for asset in source.glob(options['--pattern']):\n"
        "    content = asset.read_bytes()\n"
        "    if os.environ.get('GH_RELEASE_CORRUPT') == '1': content += b'tampered'\n"
        "    (destination / asset.name).write_bytes(content)\n"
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
                    package_name = PurePosixPath(root).name
                    if package_name == "common":
                        archive.writestr(f"{root}/fixture.txt", "shared widget data\n")
                        continue
                    archive.writestr(
                        f"{root}/metadata.json",
                        json.dumps({"KPlugin": {"Id": package_name}}),
                    )
                    archive.writestr(f"{root}/contents/ui/main.qml", "Item {}\n")
                archive.writestr(
                    "commonui-sdk.required",
                    (APPS_ROOT / "commonui-sdk" / "VERSION").read_text(encoding="ascii"),
                )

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
    installed_bin = home / ".local/bin"
    installed_bin.mkdir(parents=True, exist_ok=True)
    dev_marker = installed_bin / "watchlistd.commonui-build-info.json"
    dev_marker.write_text('{"channel":"development"}\n', encoding="utf-8")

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

    assert (installed_bin / "watchlistd").read_bytes() == b"binary:watchlistd"
    assert (installed_bin / "mymedia").read_bytes() == b"binary:mymedia"
    gate_helper = installed_bin / "dotfiles-sync-gate"
    assert gate_helper.read_bytes() == (APPS_ROOT / "scripts/dotfiles_sync_gate.py").read_bytes()
    assert stat.S_IMODE(gate_helper.stat().st_mode) == 0o755
    assert not dev_marker.exists()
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
    assert state[app_release.DATA_REVISION_KEY] == app_release.INSTALLED_DATA_REVISION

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


def test_install_release_installs_plugin_files_and_emblems(tmp_path, monkeypatch):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    identifier = "dolphin-omnitray-rclone-plugin"
    install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target=identifier)
    downloads = tmp_path / "downloads"
    install_dir = tmp_path / "prefix" / "bin"
    data_dir = tmp_path / "prefix" / "share"

    app_release.install_app(
        identifier,
        cpu,
        manifest,
        "actions-bot-builder/dotfiles",
        downloads,
        install_dir,
        data_dir,
    )

    overlay = (
        install_dir.parent
        / "lib/qt6/plugins/kf6/overlayicon/overlayiconomnitrayrcloneplugin.so"
    )
    action = (
        install_dir.parent
        / "lib/qt6/plugins/kf6/kfileitemaction/rclonelinkactionplugin.so"
    )
    assert overlay.read_bytes() == f"binary:{identifier}".encode()
    assert action.read_bytes() == f"binary:{identifier}".encode()
    assert stat.S_IMODE(overlay.stat().st_mode) == 0o755
    assert stat.S_IMODE(action.stat().st_mode) == 0o755

    component = app_release.APP_BUILD._index(manifest)[identifier]
    assert component["runtime_assets"]
    for asset in component["runtime_assets"]:
        target = data_dir / asset["install"]
        assert target.is_file()
        assert stat.S_IMODE(target.stat().st_mode) == 0o644

    state = json.loads(
        app_release.install_state_path(data_dir).read_text(encoding="utf-8")
    )
    assert state[identifier]["version"] == component["version"]
    assert state[identifier]["cpu"] == cpu


def test_install_thumbnailaside_release_builds_from_source_bundle(tmp_path, monkeypatch):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    identifier = "kwin-thumbnailaside"
    component = app_release.APP_BUILD._index(manifest)[identifier]
    assert component.get("source_build")
    gh_log, _python = install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target=identifier)

    # Replace the release dir with a deterministic source bundle zip (no prebuilt .so files).
    tag = app_release.release_tag(component, manifest)
    release_dir = tmp_path / "assets" / tag
    for existing in list(release_dir.iterdir()):
        existing.unlink()
    bundle_name = app_release.APP_BUILD.source_bundle_asset_name(identifier)
    with zipfile.ZipFile(release_dir / bundle_name, "w") as archive:
        archive.writestr("kwin-plugins/thumbnailaside/CMakeLists.txt", "# fake cmake\n")
        archive.writestr(
            "kwin-plugins/thumbnailaside/qml/PickerOverlay.qml",
            "import QtQuick\nItem {}\n",
        )
        archive.writestr(
            "libs/common-qt/include/common-qt/design_tokens.h",
            "#pragma once\n",
        )

    # Provide a fake cmake that simulates configuring and compiling the two KWin .so outputs.
    fake_bin = tmp_path / "bin"
    fake_cmake = fake_bin / "cmake"
    fake_cmake.write_text(
        "#!/usr/bin/env python3\n"
        "import sys\n"
        "from pathlib import Path\n"
        "args = sys.argv[1:]\n"
        "if '-B' in args:\n"
        "    build_dir = Path(args[args.index('-B') + 1])\n"
        "    (build_dir / 'bin/kwin/effects/plugins').mkdir(parents=True, exist_ok=True)\n"
        "    (build_dir / 'bin/kwin/effects/configs').mkdir(parents=True, exist_ok=True)\n"
        "elif args[:1] == ['--build']:\n"
        "    build_dir = Path(args[1])\n"
        "    (build_dir / 'bin/kwin/effects/plugins/thumbnailasidefork.so').write_bytes(b'built:effect')\n"
        "    (build_dir / 'bin/kwin/effects/configs/kwin_thumbnailasidefork_config.so').write_bytes(b'built:config')\n"
        "else:\n"
        "    raise SystemExit(f'unexpected cmake args: {args}')\n",
        encoding="utf-8",
    )
    fake_cmake.chmod(0o755)

    downloads = tmp_path / "downloads"
    install_dir = tmp_path / "prefix" / "bin"
    data_dir = tmp_path / "prefix" / "share"

    app_release.install_app(
        identifier,
        cpu,
        manifest,
        "actions-bot-builder/dotfiles",
        downloads,
        install_dir,
        data_dir,
    )

    effect = (
        install_dir.parent
        / "lib/qt6/plugins/kwin/effects/plugins/thumbnailasidefork.so"
    )
    config = (
        install_dir.parent
        / "lib/qt6/plugins/kwin/effects/configs/kwin_thumbnailasidefork_config.so"
    )
    picker = (
        data_dir
        / "kwin/effects/thumbnailasidefork/qml/PickerOverlay.qml"
    )
    assert effect.read_bytes() == b"built:effect"
    assert config.read_bytes() == b"built:config"
    assert picker.read_bytes() == b"import QtQuick\nItem {}\n"
    assert stat.S_IMODE(effect.stat().st_mode) == 0o755
    assert stat.S_IMODE(config.stat().st_mode) == 0o755
    assert stat.S_IMODE(picker.stat().st_mode) == 0o644
    assert tag in gh_log.read_text(encoding="utf-8")

    state = json.loads(
        app_release.install_state_path(data_dir).read_text(encoding="utf-8")
    )
    assert state[identifier]["version"] == component["version"]
    assert state[identifier]["cpu"] == cpu


def test_source_bundle_staging_is_deterministic_and_cpu_independent(tmp_path):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    component = app_release.APP_BUILD._index(manifest)["kwin-thumbnailaside"]
    assert app_release.APP_BUILD.expected_public_assets(
        component, ("native", "intel13", "amd5700u")
    ) == {"kwin-thumbnailaside-source.zip"}

    staged_a = tmp_path / "a"
    staged_b = tmp_path / "b"
    staged_a.mkdir()
    staged_b.mkdir()
    out_a = app_release.APP_BUILD.stage_source_bundle("kwin-thumbnailaside", component, staged_a)
    out_b = app_release.APP_BUILD.stage_source_bundle("kwin-thumbnailaside", component, staged_b)
    assert len(out_a) == 1
    assert out_a[0].name == "kwin-thumbnailaside-source.zip"
    assert out_a[0].read_bytes() == out_b[0].read_bytes()

    with zipfile.ZipFile(out_a[0]) as archive:
        names = set(archive.namelist())
    assert "kwin-plugins/thumbnailaside/CMakeLists.txt" in names
    assert "kwin-plugins/thumbnailaside/PKGBUILD" in names
    assert "kwin-plugins/thumbnailaside/qml/PickerOverlay.qml" in names
    assert "libs/common-qt/include/common-qt/design_tokens.h" in names
    assert not any("/tests/" in name or "/build/" in name for name in names)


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
    bundle = next(
        component["plasmoid_bundle"]
        for component in manifest["components"]
        if component["id"] == "musicplayer"
    )
    metadata = source_root / bundle["roots"][0] / "metadata.json"
    common_ui = source_root / "libs/common-qt-qml/CommonUi/qmldir"
    sdk_marker = source_root / "commonui-sdk.required"
    assert metadata.is_file()
    assert not common_ui.exists()
    assert sdk_marker.read_text(encoding="ascii").strip() == (
        APPS_ROOT / "commonui-sdk" / "VERSION"
    ).read_text(encoding="ascii").strip()
    assert stat.S_IMODE(metadata.stat().st_mode) == 0o644
    first_mtimes = [
        path.stat().st_mtime_ns
        for path in (
            install_dir / "musicplayer",
            metadata,
            sdk_marker,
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
            sdk_marker,
        )
    ] == first_mtimes

    obsolete_widget = (
        source_root
        / "plasmoids/com.obsolete.widget/metadata.json"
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


def test_install_release_rejects_missing_plasmoid_bundle_asset(tmp_path, monkeypatch):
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

    with pytest.raises(ValueError, match="release asset is missing"):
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
    assert not (
        data_dir / "commonui-apps-launcher" / "plasmoid-sources" / "musicplayer"
    ).exists()
    assert not app_release.install_state_path(data_dir).exists()


def test_install_release_fills_commonui_for_legacy_plasmoid_bundle(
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
    legacy_asset = bundle_asset.with_suffix(".legacy.zip")
    with zipfile.ZipFile(bundle_asset) as source, zipfile.ZipFile(
        legacy_asset, "w", compression=zipfile.ZIP_DEFLATED
    ) as legacy:
        for info in source.infolist():
            if (
                info.filename != "commonui-sdk.required"
                and not info.filename.startswith("libs/common-qt-qml/CommonUi/")
            ):
                legacy.writestr(info, source.read(info.filename))
    os.replace(legacy_asset, bundle_asset)

    install_dir = tmp_path / "install"
    data_dir = tmp_path / "data"
    app_release.install_app(
        "musicplayer",
        cpu,
        manifest,
        "actions-bot-builder/dotfiles",
        tmp_path / "downloads",
        install_dir,
        data_dir,
    )

    module = (
        data_dir
        / "commonui-apps-launcher/plasmoid-sources/musicplayer"
        / "libs/common-qt-qml/CommonUi"
    )
    assert (module / "qmldir").is_file()
    assert (module / "Theme.qml").is_file()
    assert (
        data_dir
        / "commonui-apps-launcher/plasmoid-sources/musicplayer"
        / "plasmoids/common-ui"
    ).is_symlink()


def test_sdk_based_plasmoid_bundle_is_checked_without_embedding_commonui(
    monkeypatch,
):
    calls = []

    def successful_probe(command, **kwargs):
        calls.append((command, kwargs))
        return subprocess.CompletedProcess(command, 0, stdout="", stderr="")

    monkeypatch.setattr(app_release.subprocess, "run", successful_probe)
    entries = [
        (Path("plasmoids/widget/metadata.json"), b'{"KPlugin":{"Id":"widget"}}'),
        (Path("commonui-sdk.required"), b"0.0.5\n"),
    ]

    result = app_release._include_installer_common_ui(entries)

    assert result == entries
    assert len(calls) == 1
    assert calls[0][0][-1] == "0.0.5"
    assert calls[0][1]["timeout"] == 30


def test_sdk_based_plasmoid_bundle_rejects_a_private_theme_copy():
    with pytest.raises(ValueError, match="cannot contain a private CommonUi module"):
        app_release._include_installer_common_ui([
            (Path("commonui-sdk.required"), b"0.0.5\n"),
            (Path("libs/common-qt-qml/CommonUi/qmldir"), b"module CommonUi\n"),
        ])


def test_sdk_probe_failure_leaves_existing_app_and_widget_bundle_untouched(
    tmp_path, monkeypatch
):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target="musicplayer")

    install_dir = tmp_path / "install"
    install_dir.mkdir()
    binary = install_dir / "musicplayer"
    binary.write_bytes(b"old working MusicPlayer")
    data_dir = tmp_path / "data"
    bundle = data_dir / "commonui-apps-launcher/plasmoid-sources/musicplayer"
    widget = bundle / "plasmoids/org.commonui.musicplayer-control/metadata.json"
    widget.parent.mkdir(parents=True)
    widget.write_bytes(b'{"KPlugin":{"Id":"old-widget"}}')

    script_root = tmp_path / "scripts"
    script_root.mkdir(exist_ok=True)
    checker = script_root / "check_commonui_sdk.py"
    checker.write_text(
        "import sys\nprint('required CommonUI SDK is unavailable', file=sys.stderr)\nsys.exit(1)\n",
        encoding="utf-8",
    )
    monkeypatch.setattr(app_release, "SCRIPT_ROOT", script_root)

    with pytest.raises(ValueError, match="required CommonUI SDK is unavailable"):
        app_release.install_app(
            "musicplayer",
            cpu,
            manifest,
            "actions-bot-builder/dotfiles",
            tmp_path / "downloads",
            install_dir,
            data_dir,
        )

    assert binary.read_bytes() == b"old working MusicPlayer"
    assert widget.read_bytes() == b'{"KPlugin":{"Id":"old-widget"}}'
    assert not app_release.install_state_path(data_dir).exists()


def test_install_release_rejects_asset_digest_mismatch_and_keeps_old_files(
    tmp_path, monkeypatch
):
    manifest = app_release.load_manifest(APPS_ROOT / "release-components.json")
    cpu = "intel13"
    install_fake_gh(tmp_path, monkeypatch, manifest, cpu, target="musicplayer")
    install_dir = tmp_path / "install"
    install_dir.mkdir()
    old_binary = install_dir / "musicplayer"
    old_binary.write_bytes(b"old working binary")
    data_dir = tmp_path / "data"
    monkeypatch.setenv("GH_RELEASE_CORRUPT", "1")

    with pytest.raises(ValueError, match="SHA-256 digest mismatch"):
        app_release.install_app(
            "musicplayer",
            cpu,
            manifest,
            "actions-bot-builder/dotfiles",
            tmp_path / "downloads",
            install_dir,
            data_dir,
        )

    assert old_binary.read_bytes() == b"old working binary"
    assert not app_release.install_state_path(data_dir).exists()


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

    def incomplete_download(command, **kwargs):
        assert kwargs["check"] is True
        assert kwargs["timeout"] == app_release.GH_DOWNLOAD_TIMEOUT_SECONDS
        stage = Path(command[command.index("--dir") + 1])
        (stage / "sample-app-intel13-sample-app").write_text("new binary", encoding="utf-8")

    monkeypatch.setattr(app_release.subprocess, "run", incomplete_download)
    with pytest.raises(ValueError, match="release asset is missing"):
        app_release.download_release(
            component, cpu, manifest, "example/apps", downloads_root
        )

    assert stale.read_text(encoding="utf-8") == "old release asset"


def test_concurrent_downloads_serialize_and_leave_no_backup_directories(
    tmp_path, monkeypatch
):
    cpu = "intel13"
    component = release_component("sample-app")
    manifest = release_manifest(component)
    downloads = tmp_path / "downloads"
    asset_name = app_release.binary_asset_names(component, cpu)[0]
    digest = hashlib.sha256(b"new").hexdigest()
    active = 0
    max_active = 0
    calls: list[list[str]] = []
    guard = threading.Lock()

    def runner(command, **kwargs):
        nonlocal active, max_active
        calls.append(command)
        if command[:2] == ["gh", "api"]:
            return subprocess.CompletedProcess(
                command,
                0,
                stdout=json.dumps(
                    {"assets": [{"name": asset_name, "digest": f"sha256:{digest}"}]}
                ),
            )
        with guard:
            active += 1
            max_active = max(max_active, active)
        try:
            time.sleep(0.15)
            stage = Path(command[command.index("--dir") + 1])
            (stage / asset_name).write_bytes(b"new")
            return subprocess.CompletedProcess(command, 0)
        finally:
            with guard:
                active -= 1

    monkeypatch.setattr(app_release.shutil, "which", lambda _name: "/usr/bin/gh")
    monkeypatch.setattr(app_release.subprocess, "run", runner)
    errors: list[BaseException] = []
    results: list[Path] = []

    def download() -> None:
        try:
            results.append(
                app_release.download_release(
                    component, cpu, manifest, "example/apps", downloads
                )
            )
        except BaseException as error:  # pragma: no cover - asserted below
            errors.append(error)

    workers = [threading.Thread(target=download, daemon=True) for _ in range(2)]
    for worker in workers:
        worker.start()
    for worker in workers:
        worker.join(timeout=5)
    assert all(not worker.is_alive() for worker in workers)
    assert errors == []
    assert len(results) == 2
    assert max_active == 1
    assert all(result == downloads / cpu / "sample-app" for result in results)
    assert (downloads / cpu / "sample-app" / asset_name).read_bytes() == b"new"
    leftovers = [
        path.name
        for path in (downloads / cpu).iterdir()
        if path.name.startswith(".sample-app-") and path.is_dir()
    ]
    assert leftovers == []


def test_download_release_rejects_symlinked_download_lock(tmp_path, monkeypatch):
    cpu = "intel13"
    component = release_component("sample-app")
    manifest = release_manifest(component)
    downloads = tmp_path / "downloads"
    lock_dir = downloads / cpu
    lock_dir.mkdir(parents=True)
    outside = tmp_path / "outside"
    outside.write_text("outside\n", encoding="utf-8")
    (lock_dir / ".sample-app.download.lock").symlink_to(outside)
    monkeypatch.setattr(app_release.shutil, "which", lambda _name: "/usr/bin/gh")

    with pytest.raises(ValueError, match="download cache lock must not be a symlink"):
        app_release.download_release(
            component, cpu, manifest, "example/apps", downloads
        )
    assert outside.read_text(encoding="utf-8") == "outside\n"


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


def release_manifest(*components, tag_format="{component}-v0.0.{sequence}"):
    return {
        "schema_version": 1,
        "tag_format": tag_format,
        "cpu_targets": {
            "native": {"cxx": "native", "rust": "native", "goamd64": "v1"},
            "intel13": {"cxx": "raptorlake", "rust": "raptorlake", "goamd64": "v3"},
        },
        "components": list(components),
    }


def release_component(identifier="sample-app", **overrides):
    component = {
        "id": identifier,
        "version": "v0.0.1",
        "release": True,
        "install": "binary",
        "language": "cpp",
        "depends_on": [],
        "path": identifier,
        "target": "all",
        "artifact": f"{{app}}/{identifier}",
    }
    component.update(overrides)
    if component.get("artifact") is None:
        component.pop("artifact", None)
    return component


@pytest.mark.parametrize(
    ("manifest_value", "identifier", "cpu", "expected_id", "error"),
    [
        pytest.param(
            release_manifest(release_component("sample-app")),
            "sample-app",
            "intel13",
            "sample-app",
            None,
            id="valid-release-component",
        ),
        pytest.param(
            release_manifest(release_component("sample-app")),
            "missing",
            "intel13",
            None,
            "unknown app 'missing'",
            id="unknown-app",
        ),
        pytest.param(
            release_manifest(
                release_component("library", release=False, install=None, artifact=None)
            ),
            "library",
            "intel13",
            None,
            "library has no published release",
            id="non-release-component",
        ),
        pytest.param(
            release_manifest(release_component("sample-app")),
            "sample-app",
            "native",
            "sample-app",
            None,
            id="portable-native-release",
        ),
        pytest.param(
            release_manifest(release_component("sample-app")),
            "sample-app",
            "mystery",
            None,
            "unknown release CPU 'mystery'",
            id="unknown-cpu",
        ),
    ],
)
def test_require_release_target_table_driven(
    manifest_value, identifier, cpu, expected_id, error
):
    if error is not None:
        with pytest.raises(ValueError) as raised:
            app_release.require_release_target(identifier, cpu, manifest_value)
        assert error in str(raised.value)
        return

    assert app_release.require_release_target(identifier, cpu, manifest_value)["id"] == expected_id


@pytest.mark.parametrize(
    ("component", "cpu", "expected", "error"),
    [
        pytest.param(
            {"id": "app", "artifact": "{app}/bin/app"},
            "intel13",
            ["app-intel13-app"],
            None,
            id="single-artifact",
        ),
        pytest.param(
            {"id": "app", "artifacts": ["{app}/a/one", "{app}/b/two"]},
            "amd5700u",
            ["app-amd5700u-one", "app-amd5700u-two"],
            None,
            id="multiple-artifacts-order",
        ),
        pytest.param(
            {"id": "app", "artifact": "{app}/bin/"},
            "intel13",
            None,
            "has invalid binary artifact paths",
            id="trailing-slash",
        ),
        pytest.param(
            {"id": "app"},
            "intel13",
            None,
            "has invalid binary artifact paths",
            id="missing-artifact",
        ),
        pytest.param(
            {"id": "app", "artifacts": []},
            "intel13",
            None,
            "has invalid binary artifact paths",
            id="empty-artifacts",
        ),
    ],
)
def test_binary_asset_names_table_driven(component, cpu, expected, error):
    if error is not None:
        with pytest.raises(ValueError) as raised:
            app_release.binary_asset_names(component, cpu)
        assert error in str(raised.value)
        return

    assert app_release.binary_asset_names(component, cpu) == expected


@pytest.mark.parametrize(
    ("component", "manifest_value", "expected"),
    [
        pytest.param(
            {"id": "app", "version": "v0.0.1"},
            {"tag_format": "{component}-v0.0.{sequence}"},
            "app-v0.0.1",
            id="default-format",
        ),
        pytest.param(
            {"id": "app", "version": "v0.0.10"},
            {"tag_format": "{component}-v0.0.{sequence}"},
            "app-v0.0.10",
            id="multi-digit-sequence",
        ),
        pytest.param(
            {"id": "app", "version": "v0.0.9"},
            {"tag_format": "{component}/{version}"},
            "app/v0.0.9",
            id="custom-version-format",
        ),
    ],
)
def test_release_tag_table_driven(component, manifest_value, expected):
    assert app_release.release_tag(component, manifest_value) == expected


@pytest.mark.parametrize(
    ("existing_content", "existing_mode", "use_symlink", "expected_changed", "expected_mode"),
    [
        pytest.param(None, None, False, True, 0o755, id="new-destination"),
        pytest.param(b"same", 0o755, False, False, 0o755, id="identical-destination"),
        pytest.param(b"same", 0o600, False, True, 0o755, id="repair-mode"),
        pytest.param(b"old", 0o755, False, True, 0o755, id="replace-content"),
        pytest.param(b"old", 0o755, True, True, 0o755, id="replace-destination-symlink"),
    ],
)
def test_install_file_table_driven(
    tmp_path,
    existing_content,
    existing_mode,
    use_symlink,
    expected_changed,
    expected_mode,
):
    source = tmp_path / "source"
    source.write_bytes(b"same")
    source.chmod(0o755)
    destination = tmp_path / "bin" / "app"
    if existing_content is not None:
        destination.parent.mkdir(parents=True)
        if use_symlink:
            target = tmp_path / "old-target"
            target.write_bytes(existing_content)
            target.chmod(existing_mode)
            destination.symlink_to(target)
        else:
            destination.write_bytes(existing_content)
            destination.chmod(existing_mode)

    changed = app_release.install_file(source, destination)

    assert changed is expected_changed
    assert not destination.is_symlink()
    assert destination.read_bytes() == b"same"
    assert stat.S_IMODE(destination.stat().st_mode) == expected_mode


@pytest.mark.parametrize(
    ("kind", "message"),
    [
        pytest.param("missing", "missing or not a regular file", id="missing"),
        pytest.param("directory", "missing or not a regular file", id="directory"),
        pytest.param("symlink", "missing or not a regular file", id="symlink"),
    ],
)
def test_install_file_rejects_non_regular_sources(tmp_path, kind, message):
    destination = tmp_path / "bin" / "app"
    source = tmp_path / "source"
    if kind == "directory":
        source.mkdir()
    elif kind == "symlink":
        target = tmp_path / "real-source"
        target.write_bytes(b"content")
        source.symlink_to(target)

    with pytest.raises(ValueError, match=message):
        app_release.install_file(source, destination)


def test_install_paths_allow_configured_xdg_root_links_but_reject_nested_links(tmp_path):
    actual_data_home = tmp_path / "actual-data"
    actual_data_home.mkdir()
    data_home = tmp_path / "xdg-data"
    data_home.symlink_to(actual_data_home, target_is_directory=True)
    source = tmp_path / "source"
    source.write_bytes(b"asset")

    configured_target = data_home / "sample-app" / "asset"
    app_release.install_file(source, configured_target, base_dir=data_home)
    assert configured_target.read_bytes() == b"asset"

    outside = tmp_path / "outside"
    outside.mkdir()
    nested_link = data_home / "linked-app"
    nested_link.symlink_to(outside, target_is_directory=True)
    with pytest.raises(ValueError, match="symlinked directory"):
        app_release.install_file(
            source, nested_link / "asset", base_dir=data_home
        )


@pytest.mark.parametrize(
    ("existing_content", "existing_mode", "use_symlink", "expected_changed"),
    [
        pytest.param(None, None, False, True, id="new-destination"),
        pytest.param(b"same", 0o644, False, False, id="identical-destination"),
        pytest.param(b"same", 0o600, False, True, id="repair-mode"),
        pytest.param(b"old", 0o644, False, True, id="replace-content"),
        pytest.param(b"old", 0o644, True, True, id="replace-destination-symlink"),
    ],
)
def test_install_bytes_table_driven(
    tmp_path, existing_content, existing_mode, use_symlink, expected_changed
):
    destination = tmp_path / "data" / "asset.txt"
    if existing_content is not None:
        destination.parent.mkdir(parents=True)
        if use_symlink:
            target = tmp_path / "old-target"
            target.write_bytes(existing_content)
            target.chmod(existing_mode)
            destination.symlink_to(target)
        else:
            destination.write_bytes(existing_content)
            destination.chmod(existing_mode)

    changed = app_release.install_bytes(b"same", destination)

    assert changed is expected_changed
    assert not destination.is_symlink()
    assert destination.read_bytes() == b"same"
    assert stat.S_IMODE(destination.stat().st_mode) == 0o644


@pytest.mark.parametrize(
    ("entries", "message"),
    [
        pytest.param([(Path("/absolute"), b"x")], "unsafe destination path", id="absolute"),
        pytest.param([(Path("../escape"), b"x")], "unsafe destination path", id="parent"),
        pytest.param(
            [(Path("a/../escape"), b"x")], "unsafe destination path", id="embedded-parent"
        ),
        pytest.param([(Path("."), b"x")], "unsafe destination path", id="dot"),
        pytest.param([(Path(""), b"x")], "unsafe destination path", id="empty"),
        pytest.param(
            [(Path("a"), b"one"), (Path("a"), b"two")],
            "duplicate destination path",
            id="duplicate",
        ),
    ],
)
def test_install_runtime_tree_table_driven_path_validation(tmp_path, entries, message):
    destination = tmp_path / "bundle"

    with pytest.raises(ValueError, match=message):
        app_release.install_runtime_tree(entries, destination)

    assert not destination.exists()


def test_install_runtime_tree_rejects_bad_destination_types(tmp_path):
    target = tmp_path / "target"
    target.mkdir()
    symlink_destination = tmp_path / "symlink-bundle"
    symlink_destination.symlink_to(target, target_is_directory=True)
    with pytest.raises(ValueError, match="must not be a symlink"):
        app_release.install_runtime_tree([(Path("file.txt"), b"x")], symlink_destination)

    file_destination = tmp_path / "bundle-file"
    file_destination.write_bytes(b"not a directory")
    with pytest.raises(ValueError, match="is not a directory"):
        app_release.install_runtime_tree([(Path("file.txt"), b"x")], file_destination)


def test_install_runtime_tree_is_idempotent_and_removes_obsolete_files(tmp_path):
    destination = tmp_path / "bundle"
    entries = [(Path("top.txt"), b"top"), (Path("nested/child.txt"), b"child")]

    assert app_release.install_runtime_tree(entries, destination) is True
    assert (destination / "top.txt").read_bytes() == b"top"
    assert stat.S_IMODE((destination / "nested/child.txt").stat().st_mode) == 0o644
    mtimes = [
        (destination / relative).stat().st_mtime_ns for relative, _contents in entries
    ]

    assert app_release.install_runtime_tree(entries, destination) is False
    assert [
        (destination / relative).stat().st_mtime_ns for relative, _contents in entries
    ] == mtimes

    obsolete = destination / "obsolete.txt"
    obsolete.write_bytes(b"old")
    assert app_release.install_runtime_tree(entries, destination) is True
    assert not obsolete.exists()

    (destination / "top.txt").chmod(0o600)
    assert app_release.install_runtime_tree(entries, destination) is True
    assert stat.S_IMODE((destination / "top.txt").stat().st_mode) == 0o644

    empty_directory = destination / "empty"
    empty_directory.mkdir()
    assert app_release.install_runtime_tree(entries, destination) is True
    assert not empty_directory.exists()


def test_install_runtime_tree_accepts_only_the_managed_plasmoid_module_link(tmp_path):
    destination = tmp_path / "bundle"
    entries = [
        (Path("musicplayer/plasmoids/widget/metadata.json"), b'{"KPlugin":{"Id":"widget"}}'),
        (Path("libs/common-qt-qml/CommonUi/qmldir"), b"module CommonUi\n"),
    ]
    assert app_release.install_runtime_tree(entries, destination) is True

    managed_link = destination / "musicplayer" / "plasmoids" / "common-ui"
    managed_link.symlink_to("../../libs/common-qt-qml/CommonUi", target_is_directory=True)
    assert app_release.install_runtime_tree(
        entries, destination, allow_managed_common_ui_link=True
    ) is False

    updated_entries = [
        (Path("plasmoids/widget/metadata.json"), b'{"KPlugin":{"Id":"widget"},"Version":"2"}'),
        (Path("libs/common-qt-qml/CommonUi/qmldir"), b"module CommonUi\n"),
    ]
    assert app_release.install_runtime_tree(
        updated_entries, destination, allow_managed_common_ui_link=True
    ) is True
    assert not managed_link.exists()
    assert (destination / "plasmoids/widget/metadata.json").read_bytes() == updated_entries[0][1]

    unexpected_link = destination / "plasmoids" / "widget" / "outside"
    unexpected_link.symlink_to(tmp_path, target_is_directory=True)
    with pytest.raises(ValueError, match="destination contains a symlink"):
        app_release.install_runtime_tree(
            updated_entries, destination, allow_managed_common_ui_link=True
        )


def test_install_runtime_tree_restores_existing_tree_when_replace_fails(tmp_path, monkeypatch):
    destination = tmp_path / "bundle"
    destination.mkdir()
    (destination / "old.txt").write_bytes(b"old")
    real_replace = app_release.os.replace
    failed = False

    def fail_second_replace(source, target):
        nonlocal failed
        if Path(target) == destination and Path(source) != destination and not failed:
            failed = True
            raise OSError("simulated replace failure")
        return real_replace(source, target)

    monkeypatch.setattr(app_release.os, "replace", fail_second_replace)
    with pytest.raises(OSError, match="simulated replace failure"):
        app_release.install_runtime_tree([(Path("new.txt"), b"new")], destination)

    assert (destination / "old.txt").read_bytes() == b"old"
    assert not (destination / "new.txt").exists()
    assert not [
        path.name for path in destination.parent.iterdir() if path.name.startswith(".bundle-")
    ]


def test_install_runtime_tree_restores_previous_tree_when_directory_fsync_fails(
    tmp_path, monkeypatch
):
    destination = tmp_path / "bundle"
    destination.mkdir()
    (destination / "old.txt").write_bytes(b"old")
    real_fsync = app_release._fsync_dir
    failed = False

    def fail_first_fsync(path):
        nonlocal failed
        if not failed:
            failed = True
            raise OSError("simulated directory fsync failure")
        real_fsync(path)

    monkeypatch.setattr(app_release, "_fsync_dir", fail_first_fsync)
    with pytest.raises(OSError, match="simulated directory fsync failure"):
        app_release.install_runtime_tree([(Path("new.txt"), b"new")], destination)

    assert (destination / "old.txt").read_bytes() == b"old"
    assert not (destination / "new.txt").exists()
    assert not [
        path.name for path in destination.parent.iterdir() if path.name.startswith(".bundle-")
    ]


def test_install_runtime_tree_serializes_concurrent_replacements(tmp_path, monkeypatch):
    from concurrent.futures import ThreadPoolExecutor
    import threading
    import time

    destination = tmp_path / "runtime"
    real_install = app_release._install_runtime_tree_entries
    guard = threading.Lock()
    active = 0
    peak_active = 0

    def observed_install(entries, target, **kwargs):
        nonlocal active, peak_active
        with guard:
            active += 1
            peak_active = max(peak_active, active)
        try:
            time.sleep(0.05)
            return real_install(entries, target, **kwargs)
        finally:
            with guard:
                active -= 1

    monkeypatch.setattr(app_release, "_install_runtime_tree_entries", observed_install)
    with ThreadPoolExecutor(max_workers=2) as executor:
        futures = [
            executor.submit(
                app_release.install_runtime_tree,
                [(Path(f"{name}.txt"), name.encode())],
                destination,
            )
            for name in ("first", "second")
        ]
        results = [future.result() for future in futures]

    assert results == [True, True]
    assert peak_active == 1
    assert len(list(destination.iterdir())) == 1
    assert next(destination.iterdir()).read_text() in {"first", "second"}


@pytest.mark.parametrize(
    ("state_case", "message"),
    [
        pytest.param("invalid-json", "invalid install state JSON", id="invalid-json"),
        pytest.param("non-object", "must contain an object", id="non-object"),
        pytest.param("symlink", "must not be a symlink", id="symlink"),
        pytest.param("unknown-app", "unknown component 'missing'", id="unknown-app"),
    ],
)
def test_record_installed_components_table_driven_state_errors(
    tmp_path, state_case, message
):
    manifest_value = release_manifest(release_component("app-a"))
    data_home = tmp_path / "data"
    state_path = app_release.install_state_path(data_home)
    state_path.parent.mkdir(parents=True)
    identifier = "app-a"
    if state_case == "invalid-json":
        state_path.write_text("{broken", encoding="utf-8")
    elif state_case == "non-object":
        state_path.write_text("[]", encoding="utf-8")
    elif state_case == "symlink":
        target = tmp_path / "state-target.json"
        target.write_text("{}", encoding="utf-8")
        state_path.symlink_to(target)
    elif state_case == "unknown-app":
        identifier = "missing"

    with pytest.raises(ValueError, match=message):
        app_release.record_installed_components(
            [identifier], manifest_value, "intel13", "example/apps", data_home
        )


def test_record_installed_components_preserves_existing_entries_and_is_idempotent(tmp_path):
    manifest_value = release_manifest(release_component("app-a"))
    data_home = tmp_path / "data"
    state_path = app_release.install_state_path(data_home)
    state_path.parent.mkdir(parents=True)
    state_path.write_text(
        json.dumps({"other-app": {"version": "v0.0.9", "cpu": "intel11", "repo": "old/repo"}}),
        encoding="utf-8",
    )

    app_release.record_installed_components(
        ["app-a"], manifest_value, "intel13", "example/apps", data_home
    )

    state = json.loads(state_path.read_text(encoding="utf-8"))
    assert state == {
        "data_revision": app_release.INSTALLED_DATA_REVISION,
        "other-app": {"version": "v0.0.9", "cpu": "intel11", "repo": "old/repo"},
        "app-a": {"version": "v0.0.1", "cpu": "intel13", "repo": "example/apps"},
    }
    first_mtime = state_path.stat().st_mtime_ns
    first_bytes = state_path.read_bytes()

    app_release.record_installed_components(
        ["app-a"], manifest_value, "intel13", "example/apps", data_home
    )
    assert state_path.read_bytes() == first_bytes
    assert state_path.stat().st_mtime_ns == first_mtime


def test_install_app_removes_obsolete_runtime_archive_files(tmp_path, monkeypatch):
    manifest_value = release_manifest(
        release_component(
            "app-a",
            runtime_assets=[
                {
                    "source": "runtime.zip",
                    "install": "app-a/runtime",
                    "env": "APP_A_RUNTIME_DIR",
                    "archive": True,
                }
            ],
        )
    )
    downloads = tmp_path / "downloads"
    source_dir = downloads / "intel13" / "app-a"
    source_dir.mkdir(parents=True)
    (source_dir / "app-a-intel13-app-a").write_bytes(b"binary:app-a")
    archive_path = source_dir / "app-a-intel13-runtime-runtime.zip"
    with zipfile.ZipFile(archive_path, "w") as archive:
        archive.writestr("keep.txt", "keep\n")
        archive.writestr("nested/new.txt", "new\n")
    data_dir = tmp_path / "data"
    obsolete = data_dir / "app-a" / "runtime" / "obsolete.txt"
    obsolete.parent.mkdir(parents=True)
    obsolete.write_text("stale\n", encoding="utf-8")
    install_dir = tmp_path / "bin"
    monkeypatch.setattr(
        app_release,
        "download_release",
        lambda component, cpu, manifest, repo, downloads_root: source_dir,
    )

    app_release.install_app(
        "app-a",
        "intel13",
        manifest_value,
        "example/apps",
        downloads,
        install_dir,
        data_dir,
    )

    assert not obsolete.exists()
    assert (data_dir / "app-a" / "runtime" / "keep.txt").read_bytes() == b"keep\n"
    assert (
        data_dir / "app-a" / "runtime" / "nested" / "new.txt"
    ).read_bytes() == b"new\n"
    assert (install_dir / "app-a").read_bytes() == b"binary:app-a"
    state = json.loads(app_release.install_state_path(data_dir).read_text(encoding="utf-8"))
    assert state["app-a"] == {
        "version": "v0.0.1",
        "cpu": "intel13",
        "repo": "example/apps",
    }


def test_install_app_rolls_back_all_files_for_a_component_on_failure(tmp_path, monkeypatch):
    manifest_value = release_manifest(
        release_component(
            "app-a",
            runtime_assets=[
                {"source": "helper.lua", "install": "app-a/helper.lua"}
            ],
        )
    )
    source_dir = tmp_path / "downloads" / "intel13" / "app-a"
    source_dir.mkdir(parents=True)
    (source_dir / "app-a-intel13-app-a").write_bytes(b"new binary")
    (source_dir / "app-a-intel13-runtime-app-a-helper.lua").write_bytes(b"new helper")
    install_dir = tmp_path / "bin"
    install_dir.mkdir()
    binary = install_dir / "app-a"
    binary.write_bytes(b"old binary")
    data_dir = tmp_path / "data"
    helper = data_dir / "app-a" / "helper.lua"
    helper.parent.mkdir(parents=True)
    helper.write_bytes(b"old helper")
    monkeypatch.setattr(
        app_release,
        "download_release",
        lambda component, cpu, manifest, repo, downloads_root: source_dir,
    )
    real_install_file = app_release.install_file

    def fail_runtime(source, destination, **kwargs):
        if destination == helper:
            raise OSError("simulated runtime write failure")
        return real_install_file(source, destination, **kwargs)

    monkeypatch.setattr(app_release, "install_file", fail_runtime)

    with pytest.raises(OSError, match="simulated runtime write failure"):
        app_release.install_app(
            "app-a",
            "intel13",
            manifest_value,
            "example/apps",
            tmp_path / "downloads",
            install_dir,
            data_dir,
        )

    assert binary.read_bytes() == b"old binary"
    assert helper.read_bytes() == b"old helper"
    assert not app_release.install_state_path(data_dir).exists()


def test_install_app_rolls_back_dependency_when_dependent_component_fails(
    tmp_path, monkeypatch
):
    manifest_value = release_manifest(
        release_component("dependency-a"),
        release_component("app-b", install_requires=["dependency-a"]),
    )
    source_root = tmp_path / "downloads" / "intel13"
    for identifier in ("dependency-a", "app-b"):
        source_dir = source_root / identifier
        source_dir.mkdir(parents=True)
        (source_dir / f"{identifier}-intel13-{identifier}").write_bytes(
            f"new {identifier}".encode()
        )
    install_dir = tmp_path / "bin"
    install_dir.mkdir()
    old_dependency = b"old dependency"
    old_app = b"old app"
    (install_dir / "dependency-a").write_bytes(old_dependency)
    (install_dir / "app-b").write_bytes(old_app)
    data_dir = tmp_path / "data"
    state_path = app_release.install_state_path(data_dir)
    state_path.parent.mkdir(parents=True)
    old_state = b'{"keep": {"version": "v0.0.1"}}\n'
    state_path.write_bytes(old_state)
    monkeypatch.setattr(
        app_release,
        "download_release",
        lambda component, cpu, manifest, repo, downloads_root: (
            source_root / component["id"]
        ),
    )
    real_install_file = app_release.install_file

    def fail_dependent_install(source, destination, **kwargs):
        if destination == install_dir / "app-b":
            raise OSError("simulated dependent install failure")
        return real_install_file(source, destination, **kwargs)

    monkeypatch.setattr(app_release, "install_file", fail_dependent_install)

    with pytest.raises(OSError, match="simulated dependent install failure"):
        app_release.install_app(
            "app-b",
            "intel13",
            manifest_value,
            "example/apps",
            tmp_path / "downloads",
            install_dir,
            data_dir,
        )

    assert (install_dir / "dependency-a").read_bytes() == old_dependency
    assert (install_dir / "app-b").read_bytes() == old_app
    assert state_path.read_bytes() == old_state
    assert not list(install_dir.glob(".*.rollback-*"))
    assert not list(state_path.parent.glob(".*.rollback-*"))


def test_install_app_retains_snapshot_when_restore_fails(tmp_path, monkeypatch):
    manifest_value = release_manifest(release_component("app-a"))
    source_dir = tmp_path / "downloads" / "intel13" / "app-a"
    source_dir.mkdir(parents=True)
    (source_dir / "app-a-intel13-app-a").write_bytes(b"new binary")
    install_dir = tmp_path / "bin"
    install_dir.mkdir()
    binary = install_dir / "app-a"
    binary.write_bytes(b"old binary")
    data_dir = tmp_path / "data"
    monkeypatch.setattr(
        app_release,
        "download_release",
        lambda component, cpu, manifest, repo, downloads_root: source_dir,
    )
    real_restore = app_release._restore_install_path

    def fail_one_restore(path, snapshot):
        if path == binary:
            raise OSError("simulated restore failure")
        return real_restore(path, snapshot)

    monkeypatch.setattr(app_release, "_restore_install_path", fail_one_restore)
    monkeypatch.setattr(
        app_release,
        "record_installed_components",
        lambda *args, **kwargs: (_ for _ in ()).throw(OSError("simulated state failure")),
    )

    with pytest.raises(ValueError, match="rollback also failed") as raised:
        app_release.install_app(
            "app-a",
            "intel13",
            manifest_value,
            "example/apps",
            tmp_path / "downloads",
            install_dir,
            data_dir,
        )

    message = str(raised.value)
    backups = list(install_dir.glob(".app-a.rollback-*"))
    assert backups, message
    assert str(backups[0]) in message
    assert backups[0].read_bytes() == b"old binary"


def test_release_install_clears_dev_marker_and_restores_it_on_rollback(tmp_path, monkeypatch):
    manifest_value = release_manifest(release_component("mytoolbox"))
    component = manifest_value["components"][0]
    asset_name = app_release.binary_asset_names(component, "intel13")[0]
    source_dir = tmp_path / "downloads" / "intel13" / "mytoolbox"
    source_dir.mkdir(parents=True)
    (source_dir / asset_name).write_bytes(b"published binary")
    install_dir = tmp_path / "bin"
    install_dir.mkdir()
    marker = install_dir / "mytoolbox.commonui-build-info.json"
    marker.write_text('{"channel":"development"}\n', encoding="utf-8")
    data_dir = tmp_path / "data"
    monkeypatch.setattr(
        app_release,
        "download_release",
        lambda component, cpu, manifest, repo, downloads_root: source_dir,
    )

    app_release.install_app(
        "mytoolbox",
        "intel13",
        manifest_value,
        "example/apps",
        tmp_path / "downloads",
        install_dir,
        data_dir,
    )
    assert not marker.exists()
    assert (install_dir / "mytoolbox").read_bytes() == b"published binary"

    old_binary = b"previous installed binary"
    (install_dir / "mytoolbox").write_bytes(old_binary)
    marker.write_text(
        '{"channel":"development","commit":"old"}\n', encoding="utf-8"
    )
    old_marker = marker.read_bytes()

    def fail_state_write(*args, **kwargs):
        raise OSError("simulated installed-state write failure")

    monkeypatch.setattr(app_release, "record_installed_components", fail_state_write)
    with pytest.raises(OSError, match="simulated installed-state write failure"):
        app_release.install_app(
            "mytoolbox",
            "intel13",
            manifest_value,
            "example/apps",
            tmp_path / "downloads",
            install_dir,
            data_dir,
        )

    assert (install_dir / "mytoolbox").read_bytes() == old_binary
    assert marker.read_bytes() == old_marker


def test_install_app_falls_back_to_published_version_and_omits_newer_runtime_assets(
    tmp_path, monkeypatch
):
    manifest_value = release_manifest(
        release_component(
            "audio-editor",
            version="v0.0.4",
            artifact="{app}/audioeditor",
            runtime_assets=[
                {
                    "source": "audioeditor-mue.xml",
                    "install": "mime/packages/audioeditor-mue.xml",
                    "introduced_in": "v0.0.4",
                }
            ],
        )
    )
    source_dir = tmp_path / "downloads" / "intel13" / "audio-editor"
    source_dir.mkdir(parents=True)
    (source_dir / "audio-editor-intel13-audioeditor").write_bytes(b"v0.0.3 binary")
    calls = []

    def download(component, cpu, selected_manifest, repo, downloads_root):
        calls.append((component, cpu, selected_manifest, repo, downloads_root))
        return source_dir

    monkeypatch.setattr(app_release, "download_release", download)
    install_dir = tmp_path / "bin"
    data_dir = tmp_path / "data"
    app_release.install_app(
        "audio-editor",
        "intel13",
        manifest_value,
        "example/apps",
        tmp_path / "downloads",
        install_dir,
        data_dir,
        release_version="v0.0.3",
    )

    assert len(calls) == 1
    installed_component, cpu, selected_manifest, _, _ = calls[0]
    assert installed_component["version"] == "v0.0.3"
    assert installed_component["runtime_assets"] == []
    assert app_release.release_tag(installed_component, selected_manifest) == "audio-editor-v0.0.3"
    assert (install_dir / "audioeditor").read_bytes() == b"v0.0.3 binary"
    assert not (data_dir / "mime/packages/audioeditor-mue.xml").exists()
    state = json.loads(app_release.install_state_path(data_dir).read_text(encoding="utf-8"))
    assert state["audio-editor"] == {
        "version": "v0.0.3",
        "cpu": "intel13",
        "repo": "example/apps",
    }


@pytest.mark.parametrize(
    ("case_name", "message"),
    [
        pytest.param(
            "symlink-cache",
            "download cache is not a regular directory",
            id="symlink-cache",
        ),
        pytest.param(
            "file-cache",
            "download cache is not a regular directory",
            id="file-cache",
        ),
    ],
)
def test_download_release_destination_and_cli_validation_table_driven(
    tmp_path, monkeypatch, case_name, message
):
    component = release_component("sample-app")
    manifest_value = release_manifest(component)
    downloads = tmp_path / "downloads"
    destination = downloads / "intel13" / "sample-app"
    monkeypatch.setattr(
        app_release.shutil,
        "which",
        lambda _name: "/usr/bin/gh",
    )
    if case_name == "symlink-cache":
        destination.parent.mkdir(parents=True)
        target = tmp_path / "cache-target"
        target.mkdir()
        destination.symlink_to(target, target_is_directory=True)
    elif case_name == "file-cache":
        destination.parent.mkdir(parents=True)
        destination.write_bytes(b"not a directory")

    with pytest.raises(ValueError) as raised:
        app_release.download_release(
            component, "intel13", manifest_value, "example/apps", downloads
        )
    assert message in str(raised.value)


def test_download_release_uses_public_api_when_gh_is_unavailable(tmp_path, monkeypatch):
    component = release_component("sample-app")
    manifest_value = release_manifest(component)
    asset_name = app_release.binary_asset_names(component, "intel13")[0]
    asset_bytes = b"public release binary"
    digest = hashlib.sha256(asset_bytes).hexdigest()
    metadata = {
        "assets": [{
            "name": asset_name,
            "digest": f"sha256:{digest}",
            "browser_download_url": (
                f"https://github.com/example/apps/releases/download/"
                f"{app_release.release_tag(component, manifest_value)}/{asset_name}"
            ),
        }]
    }

    class Response:
        def __init__(self, data: bytes) -> None:
            self.data = data
            self.offset = 0

        def __enter__(self):
            return self

        def __exit__(self, *_args):
            return None

        def read(self, size: int = -1) -> bytes:
            if size < 0:
                result, self.offset = self.data[self.offset:], len(self.data)
                return result
            result = self.data[self.offset:self.offset + size]
            self.offset += len(result)
            return result

    def open_url(request, **_kwargs):
        url = request.full_url
        if "/releases/tags/" in url:
            return Response(json.dumps(metadata).encode())
        assert url == metadata["assets"][0]["browser_download_url"]
        return Response(asset_bytes)

    monkeypatch.setattr(app_release.shutil, "which", lambda _name: None)
    monkeypatch.setattr(app_release.urllib.request, "urlopen", open_url)
    destination = app_release.download_release(
        component,
        "intel13",
        manifest_value,
        "example/apps",
        tmp_path / "downloads",
    )

    assert (destination / asset_name).read_bytes() == asset_bytes


def test_download_release_clears_partial_gh_files_before_public_fallback(tmp_path, monkeypatch):
    component = release_component("sample-app")
    manifest_value = release_manifest(component)
    asset_name = app_release.binary_asset_names(component, "intel13")[0]
    asset_bytes = b"public fallback binary"
    digest = hashlib.sha256(asset_bytes).hexdigest()
    metadata = {
        "assets": [{
            "name": asset_name,
            "digest": f"sha256:{digest}",
            "browser_download_url": (
                f"https://github.com/example/apps/releases/download/"
                f"{app_release.release_tag(component, manifest_value)}/{asset_name}"
            ),
        }]
    }

    class Response:
        def __init__(self, data: bytes) -> None:
            self.data = data
            self.offset = 0

        def __enter__(self):
            return self

        def __exit__(self, *_args):
            return None

        def read(self, size: int = -1) -> bytes:
            if size < 0:
                result, self.offset = self.data[self.offset:], len(self.data)
                return result
            result = self.data[self.offset:self.offset + size]
            self.offset += len(result)
            return result

    def open_url(request, **_kwargs):
        url = request.full_url
        if "/releases/tags/" in url:
            return Response(json.dumps(metadata).encode())
        assert url == metadata["assets"][0]["browser_download_url"]
        return Response(asset_bytes)

    gh = tmp_path / "gh"
    gh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    gh.chmod(0o755)
    monkeypatch.setattr(app_release.shutil, "which", lambda _name: str(gh))
    downloads = tmp_path / "downloads"
    destination = downloads / "intel13" / "sample-app"

    def failing_gh(command, **kwargs):
        if "api" in command:
            raise subprocess.CalledProcessError(1, command)
        assert kwargs["check"] is True
        stage = Path(command[command.index("--dir") + 1])
        (stage / asset_name).write_bytes(b"partial gh download")
        (stage / "leftover.tmp").write_bytes(b"partial")
        raise subprocess.CalledProcessError(1, command)

    monkeypatch.setattr(app_release.subprocess, "run", failing_gh)
    monkeypatch.setattr(app_release.urllib.request, "urlopen", open_url)
    result = app_release.download_release(
        component, "intel13", manifest_value, "example/apps", downloads
    )

    assert result == destination
    assert (destination / asset_name).read_bytes() == asset_bytes
    assert not (destination / "leftover.tmp").exists()
    assert sorted(
        path.name
        for path in destination.parent.iterdir()
        if path.name != ".sample-app.download.lock"
    ) == ["sample-app"]


def test_download_release_rejects_symlinked_asset_and_cleans_staging(tmp_path, monkeypatch):
    component = release_component("sample-app")
    manifest_value = release_manifest(component)
    downloads = tmp_path / "downloads"
    destination = downloads / "intel13" / "sample-app"
    outside = tmp_path / "outside"
    outside.write_bytes(b"escape")
    gh = tmp_path / "gh"
    gh.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
    gh.chmod(0o755)
    monkeypatch.setattr(app_release.shutil, "which", lambda _name: str(gh))

    def create_symlinked_asset(command, **kwargs):
        assert kwargs["check"] is True
        assert kwargs["timeout"] == app_release.GH_DOWNLOAD_TIMEOUT_SECONDS
        stage = Path(command[command.index("--dir") + 1])
        (stage / "sample-app-intel13-sample-app").symlink_to(outside)

    monkeypatch.setattr(app_release.subprocess, "run", create_symlinked_asset)

    with pytest.raises(ValueError, match="missing or not a regular file"):
        app_release.download_release(
            component, "intel13", manifest_value, "example/apps", downloads
        )

    assert not destination.exists()
    assert sorted(
        path.name
        for path in destination.parent.iterdir()
        if path.name != ".sample-app.download.lock"
    ) == []
