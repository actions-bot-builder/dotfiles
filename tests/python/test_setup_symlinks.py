import hashlib
import json
import os
import shutil
import stat
import subprocess
import sys
import threading
import time
from pathlib import Path

import pytest

APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts" / "setup_symlinks.py"
sys.path.insert(0, str(APP_ROOT / "scripts"))

import setup_symlinks as setup

def create_checkout(tmp_path: Path) -> Path:
    apps = tmp_path / "apps"
    apps.mkdir(parents=True)
    (apps / "release-components.json").write_text("{}", encoding="utf-8")

    module = apps / "libs" / "common-qt-qml" / "CommonUi"
    module.mkdir(parents=True)
    (module / "Theme.qml").write_text("// theme\n", encoding="utf-8")

    demo = apps / "demo"
    plasmoid = demo / "plasmoids" / "com.example.widget"
    (plasmoid / "contents" / "ui").mkdir(parents=True)
    (plasmoid / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.widget", "Name": "Example"}}),
        encoding="utf-8",
    )
    (plasmoid / "contents" / "ui" / "main.qml").write_text(
        "import QtQuick\n", encoding="utf-8"
    )
    (demo / "demo.desktop").write_text(
        "[Desktop Entry]\nType=Application\nName=Demo\nExec=demo\nIcon=demo\n",
        encoding="utf-8",
    )
    (demo / "demo.svg").write_text("<svg/>\n", encoding="utf-8")
    (demo / "demo.service").write_text(
        "[Service]\nExecStart=/bin/true\n", encoding="utf-8"
    )

    tool = apps / "rclone-go" / "tool"
    tool.mkdir(parents=True)
    (tool / "tool.service").write_text(
        "[Service]\nExecStart=/bin/true\n", encoding="utf-8"
    )
    other = apps / "rclone-go" / "plasmoids" / "com.example.other"
    (other / "contents" / "ui").mkdir(parents=True)
    (other / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.other", "Name": "Other"}}),
        encoding="utf-8",
    )
    (other / "contents" / "ui" / "main.qml").write_text(
        "import QtQuick\n", encoding="utf-8"
    )
    return apps

def create_bundle_root(tmp_path: Path, component: str, package_id: str) -> Path:
    root = tmp_path / component
    package = root / component / "plasmoids" / package_id
    package.mkdir(parents=True)
    (package / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": package_id}}), encoding="utf-8"
    )
    common_ui = root / "libs" / "common-qt-qml" / "CommonUi"
    common_ui.mkdir(parents=True)
    (common_ui / "qmldir").write_text("module CommonUi\n", encoding="utf-8")
    return root

def create_theme_outputs(apps: Path) -> dict[str, Path]:
    generated = apps / "libs" / "design-tokens" / "generated"
    color_scheme = generated / "kde" / "color-schemes" / "CommonUiKanagawaWave.colors"
    color_scheme.parent.mkdir(parents=True)
    color_scheme.write_text("[Colors:Window]\nBackgroundNormal=1,2,3\n", encoding="utf-8")
    desktop_theme = generated / "kde" / "plasma" / "desktoptheme" / "CommonUiKanagawaWave"
    desktop_theme.mkdir(parents=True)
    (desktop_theme / "metadata.json").write_text("{}\n", encoding="utf-8")
    konsole = generated / "kde" / "konsole" / "CommonUiKanagawaWave.colorscheme"
    konsole.parent.mkdir(parents=True)
    konsole.write_text("[General]\nDescription=CommonUI\n", encoding="utf-8")
    zed = generated / "zed" / "commonui-kanagawa-wave.json"
    zed.parent.mkdir(parents=True)
    zed.write_text('{"name":"CommonUI Kanagawa Wave"}\n', encoding="utf-8")
    winc = generated / "winc" / "commonui-kanagawa-wave.json"
    winc.parent.mkdir(parents=True)
    winc.write_text('{"name":"CommonUI Kanagawa Wave"}\n', encoding="utf-8")
    return {
        "color": color_scheme,
        "desktop": desktop_theme,
        "konsole": konsole,
        "zed": zed,
        "winc": winc,
    }

def test_setup_links_all_kinds_and_is_idempotent(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"

    report = setup.setup_symlinks(apps, data_home=data, config_home=config)
    assert report.warnings == []
    assert all(outcome.status == "linked" for outcome in report.outcomes)

    plasmoid = data / "plasma" / "plasmoids" / "com.example.widget"
    assert plasmoid.is_symlink()
    assert os.readlink(plasmoid) == str(apps / "demo" / "plasmoids" / "com.example.widget")
    other = data / "plasma" / "plasmoids" / "com.example.other"
    assert other.is_symlink()

    common_ui = apps / "demo" / "plasmoids" / "common-ui"
    assert common_ui.is_symlink()
    assert os.readlink(common_ui) == "../../libs/common-qt-qml/CommonUi"
    assert common_ui.resolve() == (apps / "libs" / "common-qt-qml" / "CommonUi").resolve()

    desktop = data / "applications" / "demo.desktop"
    assert desktop.is_symlink()
    assert os.readlink(desktop) == str(apps / "demo" / "demo.desktop")
    icon = data / "icons" / "hicolor" / "scalable" / "apps" / "demo.svg"
    assert icon.is_symlink()
    assert os.readlink(icon) == str(apps / "demo" / "demo.svg")
    service = config / "systemd" / "user" / "demo.service"
    nested_service = config / "systemd" / "user" / "tool.service"
    assert service.is_symlink()
    assert nested_service.is_symlink()
    assert os.readlink(nested_service) == str(apps / "rclone-go" / "tool" / "tool.service")

    managed = [plasmoid, other, common_ui, desktop, icon, service, nested_service]
    before = [
        (path.lstat().st_ino, path.lstat().st_mtime_ns, os.readlink(path))
        for path in managed
    ]
    second = setup.setup_symlinks(apps, data_home=data, config_home=config)
    assert all(outcome.status == "unchanged" for outcome in second.outcomes)
    after = [
        (path.lstat().st_ino, path.lstat().st_mtime_ns, os.readlink(path))
        for path in managed
    ]
    assert before == after

def test_service_setup_links_dotfiles_sync_gate_helper(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    scripts = apps / "scripts"
    scripts.mkdir()
    gate = scripts / "dotfiles_sync_gate.py"
    gate.write_text("#!/usr/bin/env python3\n", encoding="utf-8")
    bin_home = tmp_path / "bin"

    report = setup.setup_symlinks(
        apps,
        data_home=tmp_path / "data",
        config_home=tmp_path / "config",
        bin_home=bin_home,
        kinds=("services",),
    )

    destination = bin_home / "dotfiles-sync-gate"
    assert destination.is_symlink()
    assert destination.resolve() == gate.resolve()
    assert any(
        outcome.destination == destination and outcome.kind == "script"
        for outcome in report.outcomes
    )

def test_service_setup_links_development_helpers(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    for name in ("install-dev", "dev_run"):
        (apps / name).write_text("#!/usr/bin/env python3\n", encoding="utf-8")
    bin_home = tmp_path / "bin"

    report = setup.setup_symlinks(
        apps,
        data_home=tmp_path / "data",
        config_home=tmp_path / "config",
        bin_home=bin_home,
        kinds=("services",),
    )

    for name in ("install-dev", "dev_run"):
        destination = bin_home / name
        assert destination.is_symlink()
        assert destination.resolve() == (apps / name).resolve()
        assert any(
            outcome.destination == destination and outcome.kind == "script"
            for outcome in report.outcomes
        )

def test_system_unit_tree_is_not_discovered_as_user_service(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    system_unit = apps / "systemd" / "system" / "private.service"
    system_unit.parent.mkdir(parents=True)
    system_unit.write_text("[Service]\nExecStart=/bin/true\n", encoding="utf-8")

    units = setup.discover_systemd_units(apps)

    assert system_unit not in units
    assert apps / "demo" / "demo.service" in units

def test_sdk_probe_timeout_stops_before_creating_plasma_links(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    apps = create_checkout(tmp_path)
    (apps / "commonui-sdk.required").write_text("0.0.5\n", encoding="ascii")
    data = tmp_path / "data"
    config = tmp_path / "config"

    def timeout(*_args, **_kwargs):
        raise subprocess.TimeoutExpired("check_commonui_sdk.py", 30)

    monkeypatch.setattr(setup.subprocess, "run", timeout)
    with pytest.raises(setup.SetupSymlinkError, match="SDK probe timed out"):
        setup.setup_symlinks(apps, data_home=data, config_home=config, kinds=("plasmoids",))

    assert not (data / "plasma/plasmoids/com.example.widget").exists()

def test_dangling_sdk_marker_stops_before_creating_plasma_links(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    (apps / "commonui-sdk.required").symlink_to(tmp_path / "missing-sdk-marker")
    data = tmp_path / "data"

    with pytest.raises(setup.SetupSymlinkError, match="invalid SDK marker"):
        setup.setup_symlinks(
            apps,
            data_home=data,
            config_home=tmp_path / "config",
            kinds=("plasmoids",),
        )

    assert not (data / "plasma/plasmoids/com.example.widget").exists()

def test_symlinked_plasma_config_is_not_followed_during_migration(tmp_path: Path) -> None:
    config_home = tmp_path / "config"
    config_home.mkdir()
    synced_config = tmp_path / "dotfiles-sync" / "plasma-org.kde.plasma.desktop-appletsrc"
    synced_config.parent.mkdir()
    synced_config.write_text("plugin=legacy.musicplayer-control\n", encoding="utf-8")
    config = config_home / synced_config.name
    config.symlink_to(synced_config)

    result = setup.migrate_musicplayer_plasmoid_ids(config_home)

    assert result is not None
    assert result.status == "skipped-symlink"
    assert "legacy.musicplayer-control" in synced_config.read_text(encoding="utf-8")

def test_plasma_config_migration_waits_until_plasmashell_is_closed(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    config_home = tmp_path / "config"
    config_home.mkdir()
    config = config_home / "plasma-org.kde.plasma.desktop-appletsrc"
    original = b"plugin=org.legacy.musicplayer-control\n"
    config.write_bytes(original)
    monkeypatch.setattr(setup, "_plasmashell_is_running", lambda: True)

    result = setup.migrate_musicplayer_plasmoid_ids(config_home)

    assert result is not None
    assert result.status == "skipped-plasmashell-running"
    assert config.read_bytes() == original
    assert not list(config_home.glob(config.name + ".bak-*"))

def test_plasma_config_migration_returns_none_when_clean_even_if_plasmashell_runs(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    config_home = tmp_path / "config"
    config_home.mkdir()
    config = config_home / "plasma-org.kde.plasma.desktop-appletsrc"
    config.write_bytes(b"plugin=org.commonui.musicplayer-control\n")
    monkeypatch.setattr(setup, "_plasmashell_is_running", lambda: True)

    assert setup.migrate_musicplayer_plasmoid_ids(config_home) is None

def test_plasma_config_migration_is_locked_backed_up_and_idempotent(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    config_home = tmp_path / "config"
    config_home.mkdir()
    config = config_home / "plasma-org.kde.plasma.desktop-appletsrc"
    original = b"plugin=org.legacy.musicplayer-control\n"
    config.write_bytes(original)
    monkeypatch.setattr(setup, "_plasmashell_is_running", lambda: False)

    result = setup.migrate_musicplayer_plasmoid_ids(config_home)

    assert result is not None
    assert result.status == "migrated"
    assert config.read_bytes() == b"plugin=org.commonui.musicplayer-control\n"
    backups = list(config_home.glob(config.name + ".bak-*"))
    assert len(backups) == 1
    assert backups[0].read_bytes() == original
    assert setup.migrate_musicplayer_plasmoid_ids(config_home) is None

def test_link_batch_rolls_back_prior_links_when_a_later_link_fails(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    apps = create_checkout(tmp_path)
    first_source = apps / "first.source"
    second_source = apps / "second.source"
    first_source.write_text("first", encoding="utf-8")
    second_source.write_text("second", encoding="utf-8")
    first_destination = tmp_path / "runtime" / "first"
    second_destination = tmp_path / "runtime" / "second"
    specs = [
        setup.LinkSpec("service", first_source, first_destination),
        setup.LinkSpec("service", second_source, second_destination),
    ]
    real_atomic_symlink = setup._atomic_symlink

    def fail_second(target: str, destination: Path, **kwargs: object) -> None:
        if destination == second_destination:
            raise OSError("simulated later link failure")
        real_atomic_symlink(target, destination, **kwargs)

    monkeypatch.setattr(setup, "_atomic_symlink", fail_second)

    with pytest.raises(OSError, match="simulated later link failure"):
        setup.apply_link_specs(specs, apps)

    assert not first_destination.exists()
    assert not second_destination.exists()

def test_ignores_plasmoid_roots_that_only_contain_shared_files(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    stale_root = apps / "musicplayer" / "plasmoids"
    (stale_root / "common").mkdir(parents=True)
    (stale_root / "common" / "PlayerBridge.qml").write_text("// shared\n", encoding="utf-8")

    assert stale_root not in setup.plasmoid_roots(apps)

    setup.setup_symlinks(
        apps,
        data_home=tmp_path / "data",
        config_home=tmp_path / "config",
        kinds=("plasmoids",),
    )
    assert not (stale_root / "common-ui").exists()

def test_read_only_plasmoid_roots_are_not_mutated(tmp_path: Path, monkeypatch) -> None:
    apps = create_checkout(tmp_path)
    readonly_root = apps / "demo" / "plasmoids"
    original_access = os.access

    def access(path, mode, *args, **kwargs):
        if Path(path) == readonly_root and mode & os.W_OK:
            return False
        return original_access(path, mode, *args, **kwargs)

    monkeypatch.setattr(setup.os, "access", access)
    data = tmp_path / "data"
    report = setup.setup_symlinks(
        apps,
        data_home=data,
        config_home=tmp_path / "config",
        kinds=("plasmoids",),
    )

    package_link = data / "plasma" / "plasmoids" / "com.example.widget"
    assert package_link.is_symlink()
    assert package_link.resolve() == (
        apps / "demo" / "plasmoids" / "com.example.widget"
    ).resolve()
    assert not (readonly_root / "common-ui").exists()
    assert not any(outcome.kind == "common-ui" and outcome.destination.parent == readonly_root
                   for outcome in report.outcomes)

def test_setup_links_ram_build_units_dropins_and_reaper_script(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    units = apps / "systemd" / "user"
    dropin = units / "dotfiles-build.slice.d" / "20-oom-priority.conf"
    dropin.parent.mkdir(parents=True)
    (units / "dotfiles-build.slice").write_text("[Slice]\n", encoding="utf-8")
    dropin.write_text("[Slice]\n", encoding="utf-8")
    service_dropin = (
        units / "plasma-plasmashell.service.d" / "10-commonui-resilience.conf"
    )
    service_dropin.parent.mkdir(parents=True)
    service_dropin.write_text("[Unit]\nStartLimitIntervalSec=0\n", encoding="utf-8")
    (units / "ram-build-reaper.service").write_text(
        "[Service]\nExecStart=/bin/true\n", encoding="utf-8"
    )
    scripts = apps / "scripts"
    scripts.mkdir()
    reaper = scripts / "ram-build-reaper.sh"
    reaper.write_text("#!/bin/sh\n", encoding="utf-8")
    crash_guard = scripts / "plasma_crash_guard.py"
    crash_guard.write_text("#!/usr/bin/env python3\n", encoding="utf-8")
    data = tmp_path / "data"
    config = tmp_path / "config"
    bin_home = tmp_path / "bin"

    setup.setup_symlinks(
        apps,
        data_home=data,
        config_home=config,
        bin_home=bin_home,
        kinds=("services",),
    )

    for source, destination in (
        (units / "dotfiles-build.slice", config / "systemd/user/dotfiles-build.slice"),
        (dropin, config / "systemd/user/dotfiles-build.slice.d/20-oom-priority.conf"),
        (
            service_dropin,
            config / "systemd/user/plasma-plasmashell.service.d/"
            "10-commonui-resilience.conf",
        ),
        (
            units / "ram-build-reaper.service",
            config / "systemd/user/ram-build-reaper.service",
        ),
        (reaper, bin_home / "ram-build-reaper.sh"),
        (crash_guard, bin_home / "plasma-crash-guard"),
    ):
        assert destination.is_symlink()
        assert destination.resolve() == source.resolve()

def test_setup_preserves_installer_owned_desktop_entries(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    destination = data / "applications" / "demo.desktop"
    destination.parent.mkdir(parents=True)
    destination.write_text(
        "[Desktop Entry]\nName=Demo\nExec=/release/wrapper\n"
        "X-CommonUI-Apps-Launcher=demo\n",
        encoding="utf-8",
    )
    destination.chmod(0o755)
    before = destination.read_bytes()
    inode = destination.stat().st_ino

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("launchers",)
    )

    assert destination.is_file()
    assert not destination.is_symlink()
    assert destination.read_bytes() == before
    assert destination.stat().st_ino == inode
    assert not any(
        outcome.kind == "desktop" and outcome.destination == destination
        for outcome in report.outcomes
    )

    destination.write_text(
        "[Desktop Entry]\nName=Custom Demo\nExec=custom-demo\n", encoding="utf-8"
    )
    with pytest.raises(setup.SetupSymlinkError, match="existing regular file"):
        setup.setup_symlinks(
            apps, data_home=data, config_home=config, kinds=("launchers",)
        )

def test_preflight_conflict_leaves_every_destination_untouched(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    destination = data / "applications" / "demo.desktop"
    destination.parent.mkdir(parents=True)
    destination.write_text("user launcher\n", encoding="utf-8")

    with pytest.raises(setup.SetupSymlinkError, match="existing regular file"):
        setup.setup_symlinks(apps, data_home=data, config_home=config)

    assert destination.read_text(encoding="utf-8") == "user launcher\n"
    assert not (data / "plasma" / "plasmoids" / "com.example.widget").exists()
    assert not (data / "plasma" / "plasmoids" / "com.example.widget").is_symlink()
    assert not (config / "systemd" / "user" / "demo.service").exists()

def test_foreign_symlink_is_guarded_until_explicitly_replaced(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    outside = tmp_path / "outside.desktop"
    outside.write_text("outside\n", encoding="utf-8")
    destination = data / "applications" / "demo.desktop"
    destination.parent.mkdir(parents=True)
    destination.symlink_to(outside)

    with pytest.raises(setup.SetupSymlinkError, match="foreign symlink"):
        setup.setup_symlinks(apps, data_home=data, config_home=config)
    assert destination.is_symlink()
    assert destination.resolve() == outside.resolve()

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, replace_foreign=True
    )
    assert any(
        outcome.destination == destination and outcome.status == "relinked"
        for outcome in report.outcomes
    )
    assert os.readlink(destination) == str(apps / "demo" / "demo.desktop")
    assert outside.read_text(encoding="utf-8") == "outside\n"

def test_dry_run_report_conflicts_collects_conflicts_without_raising(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    outside = tmp_path / "outside.desktop"
    outside.write_text("outside\n", encoding="utf-8")
    destination = data / "applications" / "demo.desktop"
    destination.parent.mkdir(parents=True)
    destination.symlink_to(outside)

    with pytest.raises(setup.SetupSymlinkError, match="foreign symlink"):
        setup.setup_symlinks_for_roots(
            (apps,),
            data_home=data,
            config_home=config,
            kinds=("launchers",),
            dry_run=True,
        )

    report = setup.setup_symlinks_for_roots(
        (apps,),
        data_home=data,
        config_home=config,
        kinds=("launchers",),
        dry_run=True,
        report_conflicts=True,
    )
    assert any(
        outcome.destination == destination and outcome.status == "conflict"
        for outcome in report.outcomes
    )
    assert destination.resolve() == outside.resolve()

def test_plasmoid_links_owned_by_commonui_installer_or_app_bundle_are_relinked(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"

    installer_root = tmp_path / "commonui-installer"
    installer_package = installer_root / "plasmoids" / "com.example.widget"
    installer_package.mkdir(parents=True)
    (installer_package / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.widget"}}),
        encoding="utf-8",
    )
    monkeypatch.setattr(setup, "COMMONUI_INSTALLER_ROOT", installer_root)

    bundle_package = (
        data
        / "commonui-apps-launcher"
        / "plasmoid-sources"
        / "demo"
        / "plasmoids"
        / "com.example.other"
    )
    bundle_package.mkdir(parents=True)
    (bundle_package / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.other"}}),
        encoding="utf-8",
    )

    destinations = data / "plasma" / "plasmoids"
    destinations.mkdir(parents=True)
    first = destinations / "com.example.widget"
    first.symlink_to(installer_package, target_is_directory=True)
    second = destinations / "com.example.other"
    second.symlink_to(bundle_package, target_is_directory=True)

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("plasmoids",)
    )

    assert first.is_symlink()
    assert first.resolve() == (apps / "demo/plasmoids/com.example.widget").resolve()
    assert second.is_symlink()
    assert second.resolve() == (
        apps / "rclone-go/plasmoids/com.example.other"
    ).resolve()
    relinked = {
        outcome.destination for outcome in report.outcomes if outcome.status == "relinked"
    }
    assert {first, second} <= relinked

def test_plasmoid_link_to_other_managed_package_is_still_foreign(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"

    installer_root = tmp_path / "commonui-installer"
    installer_package = installer_root / "plasmoids" / "com.example.other"
    installer_package.mkdir(parents=True)
    (installer_package / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.other"}}), encoding="utf-8"
    )
    monkeypatch.setattr(setup, "COMMONUI_INSTALLER_ROOT", installer_root)

    destination = data / "plasma" / "plasmoids" / "com.example.widget"
    destination.parent.mkdir(parents=True)
    destination.symlink_to(installer_package, target_is_directory=True)

    with pytest.raises(setup.SetupSymlinkError, match="foreign symlink"):
        setup.setup_symlinks(
            apps, data_home=data, config_home=config, kinds=("plasmoids",)
        )
    assert destination.resolve() == installer_package.resolve()

def test_multiple_roots_preflight_together_and_only_replace_approved_legacy_links(
    tmp_path: Path,
) -> None:
    first_root = create_bundle_root(tmp_path, "musicplayer", "org.example.music")
    second_root = create_bundle_root(tmp_path, "mytoolbox", "com.example.toolbox")
    data = tmp_path / "data"
    config = tmp_path / "config"
    legacy = tmp_path / "legacy-checkout"
    legacy.mkdir()
    destinations = data / "plasma" / "plasmoids"
    destinations.mkdir(parents=True)
    first = destinations / "org.example.music"
    first.symlink_to(legacy / "apps/musicplayer/plasmoids/org.example.music")
    second = destinations / "com.example.toolbox"
    outside = tmp_path / "custom-widget"
    outside.mkdir()
    second.symlink_to(outside)

    with pytest.raises(setup.SetupSymlinkError, match="foreign symlink"):
        setup.setup_symlinks_for_roots(
            (first_root, second_root),
            data_home=data,
            config_home=config,
            kinds=("plasmoids",),
            replace_foreign_roots=(legacy,),
        )

    assert first.resolve() == (legacy / "apps/musicplayer/plasmoids/org.example.music").resolve()
    assert not (first_root / "musicplayer/plasmoids/common-ui").exists()
    assert second.resolve() == outside.resolve()

    second.unlink()
    setup.setup_symlinks_for_roots(
        (first_root, second_root),
        data_home=data,
        config_home=config,
        kinds=("plasmoids",),
        replace_foreign_roots=(legacy,),
    )

    assert first.resolve() == (
        first_root / "musicplayer/plasmoids/org.example.music"
    ).resolve()
    assert second.resolve() == (
        second_root / "mytoolbox/plasmoids/com.example.toolbox"
    ).resolve()
    assert (first_root / "musicplayer/plasmoids/common-ui").resolve() == (
        first_root / "libs/common-qt-qml/CommonUi"
    ).resolve()

@pytest.mark.parametrize("checkout, metadata_id, accepted", [
    (True, "org.example.music", True),
    (True, "org.example.foreign", False),
    (False, "org.example.music", False),
])
def test_installed_bundle_relinks_only_matching_dev_checkout_widget(
    tmp_path: Path, checkout: bool, metadata_id: str, accepted: bool,
) -> None:
    bundle = create_bundle_root(tmp_path, "musicplayer", "org.example.music")
    development = tmp_path / "development"
    dev_widget = development / "plasmoids/org.example.music"
    dev_widget.mkdir(parents=True)
    (dev_widget / "metadata.json").write_text(json.dumps({"KPlugin": {"Id": metadata_id}}))
    if checkout:
        (development / ".git").mkdir()
        (development / "release-components.json").write_text("{}")
        module = development / "libs/common-qt-qml/CommonUi"
        module.mkdir(parents=True)
        (module / "qmldir").write_text("module CommonUi\n")
    data = tmp_path / "data"
    destination = data / "plasma/plasmoids/org.example.music"
    destination.parent.mkdir(parents=True)
    destination.symlink_to(dev_widget)

    def install_bundle():
        return setup.setup_symlinks_for_roots(
            (bundle,), data_home=data, config_home=tmp_path / "config",
            kinds=("plasmoids",),
        )

    if accepted:
        install_bundle()
        assert destination.resolve() == bundle / "musicplayer/plasmoids/org.example.music"
    else:
        with pytest.raises(setup.SetupSymlinkError, match="foreign symlink"):
            install_bundle()
        assert destination.resolve() == dev_widget

def test_repairs_stale_link_that_still_targets_a_managed_app_root(tmp_path: Path) -> None:
    bundle = create_bundle_root(tmp_path, "musicplayer", "org.example.music")
    data = tmp_path / "data"
    config = tmp_path / "config"
    destination = data / "plasma" / "plasmoids" / "org.example.music"
    destination.parent.mkdir(parents=True)
    destination.symlink_to(
        bundle / "musicplayer/musicplayer/plasmoids/org.example.music"
    )

    setup.setup_symlinks_for_roots(
        (bundle,),
        data_home=data,
        config_home=config,
        kinds=("plasmoids",),
    )

    assert destination.resolve() == (
        bundle / "musicplayer/plasmoids/org.example.music"
    ).resolve()
    assert os.readlink(destination) == str(
        bundle / "musicplayer/plasmoids/org.example.music"
    )

def test_private_checkout_plasmoids_link_against_shared_common_ui(tmp_path: Path) -> None:
    public = create_checkout(tmp_path)
    private = tmp_path / "private"
    package = private / "plasmoids" / "com.example.private"
    package.mkdir(parents=True)
    (package / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.private"}}), encoding="utf-8"
    )
    data = tmp_path / "data"
    config = tmp_path / "config"

    setup.setup_symlinks_for_roots(
        (public, private), data_home=data, config_home=config, kinds=("plasmoids",)
    )

    link = data / "plasma" / "plasmoids" / "com.example.private"
    assert link.is_symlink()
    assert link.resolve() == package.resolve()
    common_ui = private / "plasmoids" / "common-ui"
    assert common_ui.is_symlink()
    assert common_ui.resolve() == (
        public / "libs" / "common-qt-qml" / "CommonUi"
    ).resolve()
    assert os.readlink(common_ui) == os.path.relpath(
        public / "libs" / "common-qt-qml" / "CommonUi", common_ui.parent
    )

def test_private_common_ui_link_can_move_to_an_installed_release_module(
    tmp_path: Path,
) -> None:
    release_parent = tmp_path / "release"
    release_parent.mkdir()
    release = create_checkout(release_parent)
    private = tmp_path / "private"
    plasmoids = private / "plasmoids"
    plasmoids.mkdir(parents=True)
    previous_module = tmp_path / "previous" / "CommonUi"
    previous_module.mkdir(parents=True)
    common_ui = plasmoids / "common-ui"
    common_ui.symlink_to(previous_module, target_is_directory=True)

    setup.setup_symlinks_for_roots(
        (release, private),
        data_home=tmp_path / "data",
        config_home=tmp_path / "config",
        kinds=("plasmoids",),
        replace_foreign_roots=(private,),
    )

    assert common_ui.resolve() == (
        release / "libs" / "common-qt-qml" / "CommonUi"
    ).resolve()

def test_stale_checkout_links_are_removed_but_user_links_survive(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    applications = data / "applications"
    applications.mkdir(parents=True)
    stale = applications / "stale.desktop"
    stale.symlink_to(apps / "removed" / "stale.desktop")
    nested = applications / "old" / "old.desktop"
    nested.parent.mkdir()
    nested.symlink_to(apps / "removed" / "old.desktop")
    user_owned = applications / "user-owned.desktop"
    user_owned.symlink_to(tmp_path / "elsewhere" / "missing.desktop")
    regular = applications / "regular.desktop"
    regular.write_text("regular\n", encoding="utf-8")

    report = setup.setup_symlinks(apps, data_home=data, config_home=config)

    assert not os.path.lexists(stale)
    assert not os.path.lexists(nested)
    assert not nested.parent.exists()
    assert user_owned.is_symlink()
    assert regular.read_text(encoding="utf-8") == "regular\n"
    removed = {outcome.destination for outcome in report.outcomes if outcome.status == "removed"}
    assert {stale, nested} <= removed

def test_musicplayer_plasmoid_ids_are_migrated_with_a_backup(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(setup, "_plasmashell_is_running", lambda: False)
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    config.mkdir()
    applets = config / "plasma-org.kde.plasma.desktop-appletsrc"
    original = (
        b"[Containments][1][Applets][2][Configuration]\n"
        b"plugin=com.example.musicplayer-control\n"
        b"plugin=com.example.musicplayer-taskbar\n"
    )
    applets.write_bytes(original)
    applets.chmod(0o640)

    report = setup.setup_symlinks(apps, data_home=data, config_home=config, kinds=("plasmoids",))
    assert any(outcome.status == "migrated" for outcome in report.outcomes)
    updated = applets.read_bytes()
    assert b"org.commonui.musicplayer-control" in updated
    assert b"org.commonui.musicplayer-taskbar" in updated
    assert b"com.example" not in updated
    assert stat.S_IMODE(applets.stat().st_mode) == 0o640
    backups = list(config.glob("plasma-org.kde.plasma.desktop-appletsrc.bak-*"))
    assert len(backups) == 1
    assert backups[0].read_bytes() == original

    second = setup.setup_symlinks(apps, data_home=data, config_home=config, kinds=("plasmoids",))
    assert all(outcome.status == "unchanged" for outcome in second.outcomes)
    assert len(list(config.glob("plasma-org.kde.plasma.desktop-appletsrc.bak-*"))) == 1

def test_matching_installed_plasmoid_directory_is_backed_up_and_replaced(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    source = apps / "demo" / "plasmoids" / "com.example.widget"
    destination = data / "plasma" / "plasmoids" / "com.example.widget"
    destination.parent.mkdir(parents=True)
    shutil.copytree(source, destination)
    (destination / "contents" / "ui" / "user-note.txt").write_text(
        "preserve previous package files\n", encoding="utf-8"
    )

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("plasmoids",)
    )

    assert destination.is_symlink()
    assert destination.resolve() == source.resolve()
    migrated = next(
        outcome
        for outcome in report.outcomes
        if outcome.destination == destination and outcome.status == "migrated"
    )
    backup_root = data / "commonui-apps-launcher" / "backups" / "plasmoids"
    backups = list(backup_root.glob("com.example.widget-*"))
    assert len(backups) == 1
    assert not backups[0].is_relative_to(destination.parent)
    assert (backups[0] / "contents" / "ui" / "user-note.txt").read_text(
        encoding="utf-8"
    ) == "preserve previous package files\n"
    assert str(backups[0]) in migrated.detail

    second = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("plasmoids",)
    )
    assert all(outcome.status == "unchanged" for outcome in second.outcomes)
    assert len(list(backup_root.glob("com.example.widget-*"))) == 1

def test_mismatched_installed_plasmoid_directory_is_preserved_as_a_conflict(
    tmp_path: Path,
) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    destination = data / "plasma" / "plasmoids" / "com.example.widget"
    destination.mkdir(parents=True)
    (destination / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.personal"}}), encoding="utf-8"
    )

    with pytest.raises(setup.SetupSymlinkError, match="existing directory"):
        setup.setup_symlinks(
            apps,
            data_home=data,
            config_home=tmp_path / "config",
            kinds=("plasmoids",),
        )

    assert destination.is_dir()
    assert not destination.is_symlink()
    assert json.loads((destination / "metadata.json").read_text()) == {
        "KPlugin": {"Id": "com.example.personal"}
    }

def test_plasmoid_install_script_is_skipped_unless_requested(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    package = apps / "demo" / "plasmoids" / "com.example.packaged"
    package.mkdir()
    (package / "metadata.json").write_text(
        json.dumps({"KPlugin": {"Id": "com.example.packaged"}}), encoding="utf-8"
    )
    (package / "install.sh").write_text("exit 1\n", encoding="utf-8")
    data = tmp_path / "data"
    config = tmp_path / "config"

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("plasmoids",)
    )
    assert any("package installer skipped" in warning for warning in report.warnings)
    assert not (data / "plasma" / "plasmoids" / "com.example.packaged").exists()

def test_cli_check_reports_missing_links_without_mutating(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    command = [
        sys.executable,
        str(SCRIPT),
        "--apps-root",
        str(apps),
        "--data-home",
        str(data),
        "--config-home",
        str(config),
        "--plasmoids",
    ]

    check = subprocess.run(
        command + ["--check"], capture_output=True, text=True, check=False
    )
    assert check.returncode == 1
    assert "would link" in check.stdout
    assert not data.exists()

    applied = subprocess.run(command, capture_output=True, text=True, check=False)
    assert applied.returncode == 0, applied.stderr
    assert (data / "plasma" / "plasmoids" / "com.example.widget").is_symlink()
    assert (apps / "demo" / "plasmoids" / "common-ui").is_symlink()

    clean = subprocess.run(
        command + ["--check"], capture_output=True, text=True, check=False
    )
    assert clean.returncode == 0, clean.stderr


def test_make_install_plasmoids_target_uses_guarded_setup(tmp_path: Path) -> None:
    make = os.environ.get("MAKE") or "make"
    data = tmp_path / "data"
    config = tmp_path / "config"
    home = tmp_path / "home"
    home.mkdir(exist_ok=True)
    environment = os.environ.copy()
    environment.update(
        {
            "HOME": str(home),
            "XDG_DATA_HOME": str(data),
            "XDG_CONFIG_HOME": str(config),
        }
    )

    expected_packages = [
        package
        for package in setup.discover_plasmoid_packages(APP_ROOT)
        if not package.has_installer
    ]
    assert expected_packages

    common_ui = APP_ROOT / "plasmoids" / "common-ui"
    previous_target = os.readlink(common_ui) if common_ui.is_symlink() else None
    try:
        result = subprocess.run(
            [
                make,
                "--no-print-directory",
                "-C",
                str(APP_ROOT),
                "install-plasmoids",
                f"PYTHON={sys.executable}",
            ],
            env=environment,
            capture_output=True,
            text=True,
            check=False,
        )
        assert result.returncode == 0, result.stderr
        for package in expected_packages:
            link = data / "plasma" / "plasmoids" / package.name
            assert link.is_symlink(), result.stdout
            assert os.readlink(link) == str(package.source)
    finally:
        if previous_target is None:
            if common_ui.is_symlink():
                common_ui.unlink()
        elif common_ui.is_symlink() and os.readlink(common_ui) != previous_target:
            common_ui.unlink()
            common_ui.symlink_to(previous_target, target_is_directory=True)


def test_setup_lock_is_exclusive_and_rejects_symlinks_table_driven(
    tmp_path: Path,
) -> None:
    apps = create_checkout(tmp_path)
    data = tmp_path / "data"
    config = tmp_path / "config"
    outside = tmp_path / "outside"
    outside.mkdir()

    lock_dir = data / "commonui-apps-launcher"
    lock_dir.mkdir(parents=True)
    (lock_dir / "setup-symlinks.lock").symlink_to(outside)
    with pytest.raises(setup.SetupSymlinkError, match="setup lock must not be a symlink"):
        setup.setup_symlinks(
            apps,
            data_home=data,
            config_home=config,
            kinds=("plasmoids",),
        )
    assert not (data / "plasma/plasmoids/com.example.widget").exists()
    (lock_dir / "setup-symlinks.lock").unlink()

    lock = setup._setup_lock(data)
    result: list[setup.SetupReport] = []
    errors: list[BaseException] = []

    def run_setup() -> None:
        try:
            result.append(
                setup.setup_symlinks(
                    apps,
                    data_home=data,
                    config_home=config,
                    kinds=("plasmoids",),
                )
            )
        except BaseException as error:  # pragma: no cover - asserted below
            errors.append(error)

    worker = threading.Thread(target=run_setup, daemon=True)
    try:
        worker.start()
        time.sleep(0.2)
        assert worker.is_alive()
        assert not (data / "plasma/plasmoids/com.example.widget").exists()
    finally:
        setup._release_setup_lock(lock)
    worker.join(timeout=5)
    assert not worker.is_alive()
    assert errors == []
    assert result and (data / "plasma/plasmoids/com.example.widget").is_symlink()

def test_generated_kde_zed_and_winc_themes_link_into_xdg_locations(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    outputs = create_theme_outputs(apps)
    data = tmp_path / "data"
    config = tmp_path / "config"
    existing_zed_copy = config / "zed" / "themes" / outputs["zed"].name
    existing_zed_copy.parent.mkdir(parents=True)
    existing_zed_copy.write_bytes(outputs["zed"].read_bytes())
    existing_winc_copy = config / "winc" / "themes" / outputs["winc"].name
    existing_winc_copy.parent.mkdir(parents=True)
    existing_winc_copy.write_bytes(outputs["winc"].read_bytes())

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("themes",)
    )

    linked = (
        (outputs["color"], data / "color-schemes" / outputs["color"].name),
        (
            outputs["desktop"],
            data / "plasma" / "desktoptheme" / "CommonUiKanagawaWave",
        ),
        (outputs["konsole"], data / "konsole" / outputs["konsole"].name),
        (outputs["zed"], existing_zed_copy),
    )
    for source, destination in linked:
        assert destination.is_symlink()
        assert destination.resolve() == source.resolve()
    assert not existing_winc_copy.is_symlink()
    assert existing_winc_copy.read_bytes() == outputs["winc"].read_bytes()
    assert sum(
        outcome.status == "relinked-identical-copy" for outcome in report.outcomes
    ) == 1
    assert any(
        outcome.kind == "winc-theme" and outcome.status == "adopted-generated-copy"
        for outcome in report.outcomes
    )

    second = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("themes",)
    )
    assert all(outcome.status == "unchanged" for outcome in second.outcomes)


def test_winc_theme_replaces_managed_symlink_with_regular_copy(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    outputs = create_theme_outputs(apps)
    data = tmp_path / "data"
    config = tmp_path / "config"
    destination = config / "winc" / "themes" / outputs["winc"].name
    destination.parent.mkdir(parents=True)
    destination.symlink_to(outputs["winc"])

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("themes",)
    )

    assert not destination.is_symlink()
    assert destination.is_file()
    assert destination.read_bytes() == outputs["winc"].read_bytes()
    assert any(
        outcome.kind == "winc-theme" and outcome.status == "copied"
        for outcome in report.outcomes
    )
    marker = destination.with_name(f".{destination.name}.commonui-sha256")
    assert marker.read_text(encoding="ascii").strip() == hashlib.sha256(
        outputs["winc"].read_bytes()
    ).hexdigest()


def test_winc_generated_copy_updates_only_when_unmodified(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    outputs = create_theme_outputs(apps)
    data = tmp_path / "data"
    config = tmp_path / "config"
    destination = config / "winc" / "themes" / outputs["winc"].name

    setup.setup_symlinks(apps, data_home=data, config_home=config, kinds=("themes",))
    outputs["winc"].write_text('{"name":"CommonUI Updated"}\n', encoding="utf-8")
    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, kinds=("themes",)
    )

    assert destination.read_bytes() == outputs["winc"].read_bytes()
    assert any(
        outcome.kind == "winc-theme"
        and outcome.status == "updated-generated-copy"
        for outcome in report.outcomes
    )

    destination.write_text('{"name":"Customized copy"}\n', encoding="utf-8")
    with pytest.raises(setup.SetupSymlinkError, match="existing regular file"):
        setup.setup_symlinks(apps, data_home=data, config_home=config, kinds=("themes",))
    assert destination.read_text(encoding="utf-8") == '{"name":"Customized copy"}\n'

def test_different_zed_theme_prevents_all_generated_theme_links(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    create_theme_outputs(apps)
    data = tmp_path / "data"
    config = tmp_path / "config"
    custom = config / "zed" / "themes" / "commonui-kanagawa-wave.json"
    custom.parent.mkdir(parents=True)
    custom.write_text('{"name":"my custom theme"}\n', encoding="utf-8")

    with pytest.raises(setup.SetupSymlinkError, match="refusing to change runtime links"):
        setup.setup_symlinks(apps, data_home=data, config_home=config, kinds=("themes",))
    assert custom.read_text(encoding="utf-8") == '{"name":"my custom theme"}\n'
    assert not (data / "color-schemes" / "CommonUiKanagawaWave.colors").exists()


def test_different_winc_theme_prevents_all_generated_theme_links(tmp_path: Path) -> None:
    apps = create_checkout(tmp_path)
    create_theme_outputs(apps)
    data = tmp_path / "data"
    config = tmp_path / "config"
    custom = config / "winc" / "themes" / "commonui-kanagawa-wave.json"
    custom.parent.mkdir(parents=True)
    custom.write_text('{"name":"my custom theme"}\n', encoding="utf-8")

    with pytest.raises(setup.SetupSymlinkError, match="refusing to change runtime links"):
        setup.setup_symlinks(apps, data_home=data, config_home=config, kinds=("themes",))
    assert custom.read_text(encoding="utf-8") == '{"name":"my custom theme"}\n'
    assert not (data / "color-schemes" / "CommonUiKanagawaWave.colors").exists()


def _create_vscode_theme(apps: Path, version: str = "1.0.0") -> Path:
    vscode = apps / "libs" / "design-tokens" / "generated" / "vscode"
    (vscode / "themes").mkdir(parents=True, exist_ok=True)
    (vscode / "package.json").write_text(
        json.dumps(
            {
                "name": "commonui-kanagawa-wave-theme",
                "publisher": "commonui",
                "version": version,
                "contributes": {
                    "themes": [
                        {
                            "label": "CommonUI Kanagawa Wave",
                            "uiTheme": "vs-dark",
                            "path": "./themes/commonui-kanagawa-wave-color-theme.json",
                        }
                    ]
                },
            }
        )
        + "\n",
        encoding="utf-8",
    )
    (vscode / "themes" / "commonui-kanagawa-wave-color-theme.json").write_text(
        '{"name":"CommonUI Kanagawa Wave","type":"dark"}\n',
        encoding="utf-8",
    )
    return vscode


def test_vscode_theme_links_only_for_existing_editors_and_registers_idempotently(
    tmp_path: Path,
) -> None:
    apps = create_checkout(tmp_path)
    create_theme_outputs(apps)
    vscode_src = _create_vscode_theme(apps)
    data = tmp_path / "data"
    config = tmp_path / "config"
    home = tmp_path / "user-home"
    (home / ".vscode" / "extensions").mkdir(parents=True)
    registry = home / ".vscode" / "extensions" / "extensions.json"
    other_entry = {
        "identifier": {"id": "example.other"},
        "version": "2.0.0",
        "location": {"$mid": 1, "path": "/other", "scheme": "file"},
        "relativeLocation": "example.other-2.0.0",
    }
    registry.write_text(json.dumps([other_entry]), encoding="utf-8")

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, home_dir=home, kinds=("themes",)
    )

    vscode_link = home / ".vscode" / "extensions" / "commonui-kanagawa-wave-theme"
    insiders_link = (
        home / ".vscode-insiders" / "extensions" / "commonui-kanagawa-wave-theme"
    )
    assert vscode_link.is_symlink()
    assert vscode_link.resolve() == vscode_src.resolve()
    assert not insiders_link.exists()
    assert not (home / ".vscode-insiders").exists()

    entries = json.loads(registry.read_text(encoding="utf-8"))
    assert len(entries) == 2
    assert entries[0] == other_entry
    assert entries[1]["identifier"]["id"] == "commonui.commonui-kanagawa-wave-theme"
    assert entries[1]["version"] == "1.0.0"
    assert entries[1]["location"]["path"] == str(vscode_link)
    assert any(o.kind == "vscode-theme" and o.status == "linked" for o in report.outcomes)

    # Second run is strictly idempotent.
    inode_before = registry.stat().st_ino
    second = setup.setup_symlinks(
        apps, data_home=data, config_home=config, home_dir=home, kinds=("themes",)
    )
    assert all(o.status == "unchanged" for o in second.outcomes)
    assert registry.stat().st_ino == inode_before

    # When Insiders is installed later, both receive symlinks.
    (home / ".vscode-insiders").mkdir()
    third = setup.setup_symlinks(
        apps, data_home=data, config_home=config, home_dir=home, kinds=("themes",)
    )
    assert insiders_link.is_symlink()
    assert insiders_link.resolve() == vscode_src.resolve()
    assert any(
        o.destination == insiders_link and o.status == "linked" for o in third.outcomes
    )


def test_vscode_theme_relinks_from_checkout_to_release_bundle(tmp_path: Path) -> None:
    checkout = create_checkout(tmp_path / "checkout")
    (checkout / ".git").mkdir()
    checkout_vscode = _create_vscode_theme(checkout)

    data = tmp_path / "data"
    config = tmp_path / "config"
    home = tmp_path / "user-home"
    ext_dir = home / ".vscode" / "extensions"
    ext_dir.mkdir(parents=True)
    link = ext_dir / "commonui-kanagawa-wave-theme"
    link.symlink_to(checkout_vscode)

    bundle = data / "commonui-themes"
    bundle_vscode = _create_vscode_theme(bundle, version="1.1.0")
    setup.setup_symlinks(
        bundle, data_home=data, config_home=config, home_dir=home, kinds=("themes",)
    )

    assert link.is_symlink()
    assert link.resolve() == bundle_vscode.resolve()
    entries = json.loads((ext_dir / "extensions.json").read_text(encoding="utf-8"))
    assert entries[0]["version"] == "1.1.0"


def test_vscode_registry_refuses_corrupt_or_symlinked_extensions_json(
    tmp_path: Path,
) -> None:
    apps = create_checkout(tmp_path)
    _create_vscode_theme(apps)
    data = tmp_path / "data"
    config = tmp_path / "config"
    home = tmp_path / "user-home"
    ext_dir = home / ".vscode" / "extensions"
    ext_dir.mkdir(parents=True)
    registry = ext_dir / "extensions.json"
    registry.write_text("{corrupt", encoding="utf-8")

    report = setup.setup_symlinks(
        apps, data_home=data, config_home=config, home_dir=home, kinds=("themes",)
    )
    assert registry.read_text(encoding="utf-8") == "{corrupt"
    assert any("could not parse VS Code extensions registry" in w for w in report.warnings)

    outside = tmp_path / "outside.json"
    outside.write_text("[]", encoding="utf-8")
    registry.unlink()
    registry.symlink_to(outside)
    report2 = setup.setup_symlinks(
        apps, data_home=data, config_home=config, home_dir=home, kinds=("themes",)
    )
    assert registry.is_symlink()
    assert outside.read_text(encoding="utf-8") == "[]"
    assert any("symlinked VS Code extensions registry" in w for w in report2.warnings)
