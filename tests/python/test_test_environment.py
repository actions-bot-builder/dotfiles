"""Verify Python test runs shadow desktop notification commands with mocks."""

from __future__ import annotations

from pathlib import Path
import shutil
import subprocess


def test_notify_send_is_shadowed_by_test_mock(tmp_path: Path) -> None:
    executable = shutil.which("notify-send")
    assert executable is not None
    mock_notify = Path(executable)
    assert mock_notify.is_relative_to(tmp_path)

    result = subprocess.run(
        [str(mock_notify), "-u", "critical", "Test title", "Test body"],
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode == 0
    assert result.stdout == ""
    assert result.stderr == ""
