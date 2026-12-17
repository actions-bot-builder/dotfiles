#!/usr/bin/env python3
"""Small stdlib-only launcher copied beside generated desktop wrappers."""

from __future__ import annotations

import json
import os
import re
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
    if not path.exists():
        return {name: "" for name in PATH_VARIABLES}
    if path.is_symlink() or not path.is_file():
        raise ValueError("launcher config must be a regular file")
    try:
        payload = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        raise ValueError("launcher config is invalid; update it in CommonUI Apps Installer") from error
    if not isinstance(payload, dict) or not set(payload).issubset(PATH_VARIABLES):
        raise ValueError("launcher config is invalid; update it in CommonUI Apps Installer")
    values = {name: payload.get(name, "") for name in PATH_VARIABLES}
    if any(not isinstance(value, str) for value in values.values()):
        raise ValueError("launcher config is invalid; update it in CommonUI Apps Installer")
    private_repo = Path(values[PRIVATE_REPO_VARIABLE]).expanduser() if values[PRIVATE_REPO_VARIABLE] else None
    sync_repo = Path(values[SYNC_REPO_VARIABLE]).expanduser() if values[SYNC_REPO_VARIABLE] else None
    notes_dir = Path(values[ZETTELKASTEN_DIRECTORY_VARIABLE]).expanduser() if values[ZETTELKASTEN_DIRECTORY_VARIABLE] else None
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
    return {
        PRIVATE_REPO_VARIABLE: str(private_repo) if private_repo else "",
        SYNC_REPO_VARIABLE: str(sync_repo) if sync_repo else "",
        ZETTELKASTEN_DIRECTORY_VARIABLE: str(notes_dir) if notes_dir else "",
    }


def _assignment(value: str) -> tuple[str, str]:
    name, separator, item = value.partition("=")
    if not separator or not ENV_NAME_RE.fullmatch(name):
        raise ValueError("invalid generated environment assignment")
    return name, item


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
    runtime_env: list[str] = []
    desktop_env: list[str] = []
    iterator = iter(options)
    for token in iterator:
        if token in {"--app", "--binary", "--runtime-env", "--environment"}:
            try:
                value = next(iterator)
            except StopIteration:
                print("commonui-app-launcher: incomplete generated arguments", file=sys.stderr)
                return 2
            if token == "--app":
                app_id = value
            elif token == "--binary":
                binary = value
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
        environment.update(_config_values(_data_home(environment)))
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
    try:
        os.execvpe(str(executable), [str(executable), *child_args], environment)
    except OSError as error:
        print(f"commonui-app-launcher: could not start app {app_id}: {error.strerror}", file=sys.stderr)
        return 127
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
