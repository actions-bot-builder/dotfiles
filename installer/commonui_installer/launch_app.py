#!/usr/bin/env python3
"""Small stdlib-only launcher copied beside generated desktop wrappers."""

from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path


ENV_NAME_RE = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")
CONFIG_DIRECTORY = "commonui-apps-launcher"
PRIVATE_REPO_VARIABLE = "DOTFILES_PRIVATE_REPO"
SYNC_REPO_VARIABLE = "DOTFILES_SYNC_REPO"
ZETTELKASTEN_DIRECTORY_VARIABLE = "ZETTELKASTEN_DIR"
PATH_VARIABLES = (
    PRIVATE_REPO_VARIABLE,
    SYNC_REPO_VARIABLE,
    ZETTELKASTEN_DIRECTORY_VARIABLE,
)


def _data_home(environ: dict[str, str]) -> Path:
    raw = environ.get("XDG_DATA_HOME", "").strip()
    if raw:
        path = Path(raw).expanduser()
        if not path.is_absolute():
            raise ValueError("XDG_DATA_HOME must be absolute")
        return path
    return Path.home() / ".local" / "share"


def _config_values(data_home: Path) -> dict[str, str]:
    path = data_home / CONFIG_DIRECTORY / "config.json"
    if path.is_symlink():
        raise ValueError("launcher config must be a regular file")
    if not path.exists():
        return {}
    if not path.is_file():
        raise ValueError("launcher config must be a regular file")
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, UnicodeError, json.JSONDecodeError) as error:
        raise ValueError("launcher config is invalid; update it in CommonUI Apps Installer") from error
    if not isinstance(payload, dict):
        raise ValueError("launcher config is invalid; update it in CommonUI Apps Installer")
    values = {name: payload.get(name, "") for name in PATH_VARIABLES}
    if any(not isinstance(value, str) for value in values.values()):
        raise ValueError("launcher config is invalid; update it in CommonUI Apps Installer")
    normalized: dict[str, str] = {}
    for name, value in values.items():
        value = value.strip()
        if any(character in value for character in ("\n", "\r", "\0")):
            raise ValueError("launcher repository path is invalid; update it in CommonUI Apps Installer")
        if not value:
            continue
        repository = Path(value).expanduser()
        if not repository.is_absolute():
            raise ValueError("launcher repository path is invalid; update it in CommonUI Apps Installer")
        normalized[name] = str(repository.resolve(strict=False))
    private_repo = Path(normalized[PRIVATE_REPO_VARIABLE]) if PRIVATE_REPO_VARIABLE in normalized else None
    sync_repo = Path(normalized[SYNC_REPO_VARIABLE]) if SYNC_REPO_VARIABLE in normalized else None
    notes_dir = Path(normalized[ZETTELKASTEN_DIRECTORY_VARIABLE]) if ZETTELKASTEN_DIRECTORY_VARIABLE in normalized else None
    for name, repo in (
        (PRIVATE_REPO_VARIABLE, private_repo),
        (SYNC_REPO_VARIABLE, sync_repo),
        (ZETTELKASTEN_DIRECTORY_VARIABLE, notes_dir),
    ):
        if repo is not None and not repo.is_absolute():
            raise ValueError("launcher repository path is invalid; update it in CommonUI Apps Installer")
    if private_repo is not None and private_repo.name == "dotfiles-sync":
        raise ValueError("launcher private repo path is invalid; update it in CommonUI Apps Installer")
    if private_repo is not None and sync_repo is not None and private_repo.resolve(strict=False) == sync_repo.resolve(strict=False):
        raise ValueError("launcher repositories must be different paths; update them in CommonUI Apps Installer")
    return normalized


def _assignment(value: str) -> tuple[str, str]:
    name, separator, item = value.partition("=")
    if not separator or not ENV_NAME_RE.fullmatch(name):
        raise ValueError("invalid generated environment assignment")
    return name, item


def _report_error(message: str) -> None:
    print(message, file=sys.stderr)
    if (
        not sys.stderr.isatty()
        and (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY"))
        and shutil.which("notify-send")
    ):
        try:
            subprocess.run(
                ["notify-send", "CommonUI Apps", message],
                check=False,
                timeout=5,
            )
        except (OSError, subprocess.SubprocessError):
            pass


def _sync_gate_path(data_home: Path) -> Path | None:
    launcher = Path(__file__).resolve()
    candidates: list[Path] = [
        data_home / CONFIG_DIRECTORY / "dotfiles_sync_gate.py",
        launcher.parent / "dotfiles_sync_gate.py",
    ]
    parents = list(launcher.parents)
    if len(parents) > 1:
        candidates.append(parents[1] / "scripts" / "dotfiles_sync_gate.py")
    if len(parents) > 2:
        candidates.append(parents[2] / "scripts" / "dotfiles_sync_gate.py")
    candidates.extend(
        (
            Path("/usr/bin/dotfiles-sync-gate"),
            Path.home() / ".local" / "bin" / "dotfiles-sync-gate",
        )
    )
    for candidate in candidates:
        try:
            if not candidate.is_symlink() and candidate.is_file():
                return candidate
        except OSError:
            continue
    return None


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    try:
        separator = args.index("--")
    except ValueError:
        print("commonui-app-launcher: missing argument separator", file=sys.stderr)
        return 2
    options, child_args = args[:separator], args[separator + 1 :]
    app_id: str | None = None
    binary: str | None = None
    data_home_override: Path | None = None
    runtime_env: list[str] = []
    desktop_env: list[str] = []
    require_sync = False
    iterator = iter(options)
    for token in iterator:
        if token == "--require-sync":
            require_sync = True
        elif token in {"--app", "--binary", "--runtime-env", "--environment", "--data-home"}:
            try:
                value = next(iterator)
            except StopIteration:
                print("commonui-app-launcher: incomplete generated arguments", file=sys.stderr)
                return 2
            if token == "--app":
                app_id = value
            elif token == "--binary":
                binary = value
            elif token == "--data-home":
                data_home_override = Path(value).expanduser()
            elif token == "--runtime-env":
                runtime_env.append(value)
            else:
                desktop_env.append(value)
        else:
            print("commonui-app-launcher: unknown generated argument", file=sys.stderr)
            return 2
    if not app_id or not binary:
        print("commonui-app-launcher: app and binary are required", file=sys.stderr)
        return 2

    environment = os.environ.copy()
    try:
        data_home = data_home_override or _data_home(environment)
        if not data_home.is_absolute():
            raise ValueError("XDG_DATA_HOME must be absolute")
        environment.update(_config_values(data_home))
        for assignment in runtime_env:
            name, value = _assignment(assignment)
            environment[name] = value
        for assignment in desktop_env:
            name, value = _assignment(assignment)
            environment[name] = value
    except ValueError as error:
        print(f"commonui-app-launcher: {error}", file=sys.stderr)
        return 2

    executable = Path(binary)
    if not executable.is_absolute():
        print("commonui-app-launcher: generated binary path must be absolute", file=sys.stderr)
        return 2
    if require_sync:
        gate = _sync_gate_path(data_home)
        if gate is None:
            _report_error(
                "commonui-app-launcher: dotfiles-sync gate helper is missing; "
                "reinstall or update CommonUI Apps Installer before starting "
                f"{app_id}"
            )
            return 1
        gate_command = [str(gate), "--app", app_id]
        if gate.suffix == ".py":
            gate_command = [sys.executable, *gate_command]
        try:
            completed = subprocess.run(
                gate_command,
                env=environment,
                check=False,
            )
        except OSError as error:
            _report_error(
                f"commonui-app-launcher: could not run dotfiles-sync gate: {error}"
            )
            return 1
        if completed.returncode != 0:
            _report_error(
                f"commonui-app-launcher: dotfiles-sync gate failed for {app_id} "
                f"(exit {completed.returncode}); not starting the app"
            )
            return completed.returncode if completed.returncode > 0 else 1
    try:
        os.execvpe(str(executable), [str(executable), *child_args], environment)
    except OSError as error:
        _report_error(
            f"commonui-app-launcher: could not start app {app_id}: {error.strerror}"
        )
        return 127
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
