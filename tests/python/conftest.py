"""Isolation defaults for the apps-only Python test suite."""

import os

import pytest


@pytest.fixture(autouse=True)
def isolated_user_paths(tmp_path, monkeypatch):
    """Keep user-scoped reads and writes inside each test's temporary HOME."""
    home = tmp_path / "home"
    home.mkdir()
    for name, relative in (
        ("XDG_CONFIG_HOME", ".config"),
        ("XDG_DATA_HOME", ".local/share"),
        ("XDG_STATE_HOME", ".local/state"),
        ("XDG_CACHE_HOME", ".cache"),
    ):
        directory = home / relative
        directory.mkdir(parents=True)
        monkeypatch.setenv(name, str(directory))

    monkeypatch.setenv("HOME", str(home))
    monkeypatch.setenv("GIT_CONFIG_GLOBAL", str(home / ".gitconfig"))
    monkeypatch.setenv("GIT_CONFIG_SYSTEM", os.devnull)
    monkeypatch.setenv("GIT_CONFIG_NOSYSTEM", "1")
    return home
