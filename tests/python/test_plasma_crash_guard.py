"""Tests for the plasmashell crash guard and resilience systemd drop-in."""

import subprocess
import sys
from pathlib import Path

APP_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(APP_ROOT / "scripts"))

import plasma_crash_guard as guard

DROPIN = (
    APP_ROOT
    / "systemd"
    / "user"
    / "plasma-plasmashell.service.d"
    / "10-commonui-resilience.conf"
)


def record_crashes(state_dir: Path, now_ms: int, count: int) -> None:
    for offset in range(count):
        guard.record_crash(state_dir, now_ms + offset)


def test_dropin_keeps_plasmashell_restartable_and_wires_the_guard() -> None:
    text = DROPIN.read_text(encoding="utf-8")
    assert "StartLimitIntervalSec=0" in text
    assert "Restart=on-failure" in text
    assert "ExecStartPre=" in text and "plasma-crash-guard" in text
    assert "ExecStartPre=" in text and "pre-start" in text
    assert "ExecStopPost=" in text and "stopped" in text


def test_only_abnormal_service_outcomes_count_as_crashes() -> None:
    assert guard.is_crash_outcome({"SERVICE_RESULT": "core-dump"})
    assert guard.is_crash_outcome({"SERVICE_RESULT": "signal"})
    assert guard.is_crash_outcome({"SERVICE_RESULT": "exit-code", "EXIT_STATUS": "1"})
    assert guard.is_crash_outcome({"SERVICE_RESULT": "timeout"})
    assert not guard.is_crash_outcome({"SERVICE_RESULT": "success"})
    assert not guard.is_crash_outcome(
        {"SERVICE_RESULT": "success", "EXIT_CODE": "killed", "EXIT_STATUS": "TERM"}
    )
    assert not guard.is_crash_outcome({"EXIT_CODE": "exited", "EXIT_STATUS": "0"})
    assert not guard.is_crash_outcome({})


def test_crash_loop_moves_appletsrc_aside_and_resets_the_counter(tmp_path: Path) -> None:
    config_home = tmp_path / "config"
    config_home.mkdir()
    appletsrc = guard.appletsrc_path(config_home)
    appletsrc.write_text("[Containments][1]\nplugin=example.widget\n", encoding="utf-8")
    state_dir = tmp_path / "state"
    now_ms = 1_700_000_000_000

    record_crashes(state_dir, now_ms, guard.CRASH_LIMIT - 1)
    assert guard.prepare_start(config_home, state_dir, now_ms + 100) is None
    assert appletsrc.is_file()

    guard.record_crash(state_dir, now_ms + 200)
    backup = guard.prepare_start(config_home, state_dir, now_ms + 300)
    assert backup is not None
    assert backup.parent == config_home
    assert backup.name.startswith(appletsrc.name + ".crash-backup-")
    assert backup.read_text(encoding="utf-8") == (
        "[Containments][1]\nplugin=example.widget\n"
    )
    assert not appletsrc.exists()
    assert not list(state_dir.glob("crash-*"))

    # A later restart with the same crash records does not move it again, and
    # the cooldown marker prevents repeated quarantines in quick succession.
    appletsrc.write_text("[Containments][1]\nplugin=default\n", encoding="utf-8")
    record_crashes(state_dir, now_ms + 400, guard.CRASH_LIMIT)
    assert guard.prepare_start(config_home, state_dir, now_ms + 700) is None
    assert appletsrc.is_file()


def test_old_crashes_age_out_of_the_window(tmp_path: Path) -> None:
    config_home = tmp_path / "config"
    config_home.mkdir()
    appletsrc = guard.appletsrc_path(config_home)
    appletsrc.write_text("layout\n", encoding="utf-8")
    state_dir = tmp_path / "state"
    start = 1_700_000_000_000

    for offset in (0, 1, 2):
        guard.record_crash(state_dir, start + offset * 100)
    # Three crashes spread across more than the window do not form a loop.
    late = start + guard.CRASH_WINDOW_MS + 1_000
    guard.record_crash(state_dir, late)
    assert guard.prepare_start(config_home, state_dir, late + 100) is None
    assert appletsrc.is_file()


def test_symlinked_appletsrc_is_never_moved(tmp_path: Path) -> None:
    config_home = tmp_path / "config"
    config_home.mkdir()
    target = tmp_path / "linked-appletsrc"
    target.write_text("linked layout\n", encoding="utf-8")
    appletsrc = guard.appletsrc_path(config_home)
    appletsrc.symlink_to(target)
    state_dir = tmp_path / "state"
    now_ms = 1_700_000_000_000

    record_crashes(state_dir, now_ms, guard.CRASH_LIMIT)
    assert guard.prepare_start(config_home, state_dir, now_ms + 100) is None
    assert appletsrc.is_symlink()
    assert target.read_text(encoding="utf-8") == "linked layout\n"


def test_pre_start_cli_never_blocks_plasma_when_state_is_unusable(tmp_path: Path) -> None:
    state_home = tmp_path / "state"
    state_home.mkdir()
    # A file where the guard's state directory belongs must only be reported.
    (state_home / "plasma-crash-guard").write_text("not a directory\n", encoding="utf-8")
    result = subprocess.run(
        [
            sys.executable,
            str(APP_ROOT / "scripts" / "plasma_crash_guard.py"),
            "pre-start",
        ],
        env={
            "HOME": str(tmp_path),
            "XDG_CONFIG_HOME": str(tmp_path / "config"),
            "XDG_STATE_HOME": str(state_home),
        },
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0
    assert "plasma-crash-guard" in result.stderr
