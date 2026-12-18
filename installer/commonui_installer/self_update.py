"""Build and install an updated copy of the packaged installer."""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import signal
import subprocess
import sys
import time
from pathlib import Path
from typing import Any, Callable


INSTALLER_REPO = "actions-bot-builder/dotfiles"
INSTALLED_ROOT = Path("/usr/lib/commonui-installer")
INSTALLED_PKGBUILD = Path("/usr/share/commonui-installer/PKGBUILD")
REVISION_PATTERN = re.compile(r"^[0-9a-f]{40}$")
RESTART_PROGRAM = "/usr/bin/commonui-installer"
INSTALLER_GIT_URL = f"https://github.com/{INSTALLER_REPO}.git"


def revision_api_url() -> str:
    return f"https://api.github.com/repos/{INSTALLER_REPO}/commits/main"


def decode_revision_response(payload: bytes) -> str:
    try:
        response: Any = json.loads(payload)
    except (UnicodeDecodeError, json.JSONDecodeError) as error:
        raise ValueError("GitHub returned an invalid installer revision") from error
    revision = response.get("sha") if isinstance(response, dict) else None
    if not isinstance(revision, str) or not REVISION_PATTERN.fullmatch(revision):
        raise ValueError("GitHub returned an invalid installer revision")
    return revision


def is_installed_package(apps_root: Path) -> bool:
    return Path(apps_root).resolve(strict=False) == INSTALLED_ROOT.resolve(strict=False)


def installed_revision(apps_root: Path) -> str:
    marker = Path(apps_root) / "BUILD_REVISION"
    if marker.is_symlink() or not marker.is_file():
        return ""
    try:
        revision = marker.read_text(encoding="ascii").strip()
    except (OSError, UnicodeDecodeError):
        return ""
    return revision if REVISION_PATTERN.fullmatch(revision) else ""


def process_start_time(pid: int) -> str | None:
    """Return Linux's process start-time tick count, or None after it exits."""
    try:
        stat = (Path("/proc") / str(pid) / "stat").read_text(encoding="ascii")
    except (OSError, UnicodeDecodeError):
        return None
    # The comm field is parenthesized and can contain spaces or parentheses.
    # Fields after its final ')' begin with field 3 (state); starttime is 22.
    fields = stat.rsplit(")", 1)[1].split()
    if len(fields) <= 19:
        return None
    return fields[19]


def wait_for_process_exit(
    pid: int,
    expected_start_time: str,
    *,
    timeout: float = 5.0,
    terminate_timeout: float = 3.0,
    kill_timeout: float = 5.0,
) -> None:
    """Wait for the GUI to exit, stopping its exact process if it gets stuck."""
    if pid <= 1 or not expected_start_time:
        raise ValueError("installer restart needs a valid parent process identity")

    def is_original_process() -> bool:
        return process_start_time(pid) == expected_start_time

    def wait_until_gone(duration: float) -> bool:
        deadline = time.monotonic() + duration
        while is_original_process() and time.monotonic() < deadline:
            time.sleep(0.1)
        return not is_original_process()

    def signal_original_process(signum: int) -> None:
        if not is_original_process():
            return
        try:
            os.kill(pid, signum)
        except ProcessLookupError:
            pass

    if wait_until_gone(timeout):
        return

    # The GUI has already been asked to close. Do not leave a hidden helper
    # waiting forever if an older GUI build ignores that request.
    signal_original_process(signal.SIGTERM)
    if wait_until_gone(terminate_timeout):
        return

    signal_original_process(signal.SIGKILL)
    if wait_until_gone(kill_timeout):
        return

    raise TimeoutError("could not stop the old installer process")


def _cache_home(environ: dict[str, str] | None = None) -> Path:
    environ = os.environ if environ is None else environ
    configured = environ.get("XDG_CACHE_HOME", "").strip()
    if configured:
        path = Path(configured).expanduser()
        if not path.is_absolute():
            raise ValueError("XDG_CACHE_HOME must be absolute for installer updates")
        return path
    return Path.home() / ".cache"


def _last_log_lines(path: Path) -> str:
    try:
        with path.open("rb") as log:
            log.seek(max(0, path.stat().st_size - 8192))
            output = log.read().decode("utf-8", errors="replace")
    except OSError:
        return ""
    return "\n".join(output.splitlines()[-8:]).strip()


def _target_pkgbuild(
    revision: str,
    update_dir: Path,
    *,
    git: str,
    runner: Callable[..., Any],
) -> bytes:
    checkout = update_dir / "recipe-source"
    if checkout.is_symlink():
        raise ValueError(f"installer recipe checkout must not be a symlink: {checkout}")
    checkout.mkdir(mode=0o700, exist_ok=True)
    commands = (
        [git, "-C", str(checkout), "init"],
        [git, "-C", str(checkout), "remote", "remove", "origin"],
    )
    for command in commands:
        runner(command, cwd=update_dir, capture_output=True, text=True, check=False)
    remote = runner(
        [git, "-C", str(checkout), "remote", "add", "origin", INSTALLER_GIT_URL],
        cwd=update_dir,
        capture_output=True,
        text=True,
        check=False,
    )
    if remote.returncode != 0:
        raise RuntimeError("could not configure the installer recipe checkout")
    fetched = runner(
        [git, "-C", str(checkout), "fetch", "--depth=1", "origin", revision],
        cwd=update_dir,
        capture_output=True,
        text=True,
        check=False,
    )
    if fetched.returncode != 0:
        detail = fetched.stderr.strip()
        raise RuntimeError(
            "could not fetch the installer recipe at the requested revision"
            + (f": {detail}" if detail else "")
        )
    recipe = runner(
        [git, "-C", str(checkout), "show", "FETCH_HEAD:installer/PKGBUILD"],
        cwd=update_dir,
        capture_output=True,
        text=False,
        check=False,
    )
    if recipe.returncode != 0 or not isinstance(recipe.stdout, bytes) or not recipe.stdout:
        raise RuntimeError("the requested revision has no installer PKGBUILD")
    return recipe.stdout


def build_and_install_update(
    revision: str,
    *,
    cache_home: Path | None = None,
    pkgbuild_path: Path | None = None,
    runner: Callable[..., Any] | None = None,
    which: Callable[[str], str | None] | None = None,
    effective_uid: int | None = None,
) -> Path:
    """Build the exact checked revision as a package and install it via Polkit."""
    if not REVISION_PATTERN.fullmatch(revision):
        raise ValueError("installer revision must be a full Git commit hash")
    run = subprocess.run if runner is None else runner
    find_executable = shutil.which if which is None else which
    makepkg = find_executable("makepkg")
    pkexec = find_executable("pkexec")
    pacman = find_executable("pacman")
    git = find_executable("git")
    if not makepkg or not pkexec or not pacman or (pkgbuild_path is None and not git):
        raise RuntimeError("self-update needs makepkg, pkexec, pacman, and git")
    if (os.geteuid() if effective_uid is None else effective_uid) == 0:
        raise RuntimeError("run the installer as your desktop user, not as root")

    root = _cache_home() if cache_home is None else Path(cache_home)
    if not root.is_absolute():
        raise ValueError("installer update cache path must be absolute")
    update_dir = root / "commonui-installer" / "self-update" / revision
    if update_dir.is_symlink():
        raise ValueError(f"installer update path must not be a symlink: {update_dir}")
    update_dir.mkdir(parents=True, exist_ok=True, mode=0o700)
    update_dir.chmod(0o700)
    package_dir = update_dir / "packages"
    if package_dir.is_symlink():
        raise ValueError(f"installer package path must not be a symlink: {package_dir}")
    package_dir.mkdir(mode=0o700, exist_ok=True)
    package_dir.chmod(0o700)

    build_file = update_dir / "PKGBUILD"
    if build_file.is_symlink():
        raise ValueError(f"installer build file must not be a symlink: {build_file}")
    if pkgbuild_path is None:
        recipe = _target_pkgbuild(revision, update_dir, git=git, runner=run)
        build_file.write_bytes(recipe)
    else:
        pkgbuild_path = Path(pkgbuild_path)
        if pkgbuild_path.is_symlink():
            raise ValueError(f"installed PKGBUILD must not be a symlink: {pkgbuild_path}")
        if not pkgbuild_path.is_file():
            raise ValueError(f"installed PKGBUILD is missing: {pkgbuild_path}")
        shutil.copyfile(pkgbuild_path, build_file)

    environment = os.environ.copy()
    environment["COMMONUI_INSTALLER_REVISION"] = revision
    environment["PKGDEST"] = str(package_dir)
    log_path = update_dir / "self-update.log"
    if log_path.is_symlink():
        raise ValueError(f"installer build log must not be a symlink: {log_path}")

    with log_path.open("w", encoding="utf-8") as log:
        build = run(
            [makepkg, "--cleanbuild", "--force", "--noconfirm"],
            cwd=update_dir,
            env=environment,
            stdout=log,
            stderr=log,
            text=True,
            check=False,
        )
    if build.returncode != 0:
        detail = _last_log_lines(log_path)
        raise RuntimeError("makepkg could not build the installer update" + (f": {detail}" if detail else ""))

    package_list = run(
        [makepkg, "--packagelist"],
        cwd=update_dir,
        env=environment,
        capture_output=True,
        text=True,
        check=False,
    )
    if package_list.returncode != 0:
        detail = _last_log_lines(log_path)
        raise RuntimeError("makepkg could not find the installer package" + (f": {detail}" if detail else ""))
    entries = [line.strip() for line in package_list.stdout.splitlines() if line.strip()]
    entries = [
        entry
        for entry in entries
        if Path(entry).name.startswith("commonui-installer-")
        and Path(entry).name.removeprefix("commonui-installer-")[:1].isdigit()
        and ".pkg.tar." in Path(entry).name
    ]
    if len(entries) != 1:
        raise RuntimeError("makepkg did not report exactly one installer package")
    package = Path(entries[0]).expanduser()
    if not package.is_absolute():
        package = update_dir / package
    try:
        package = package.resolve(strict=True)
        package.relative_to(package_dir.resolve(strict=True))
    except (OSError, ValueError) as error:
        raise RuntimeError("makepkg returned an invalid installer package path") from error
    if not package.name.startswith("commonui-installer-") or ".pkg.tar." not in package.name:
        raise RuntimeError("makepkg returned a package with an unexpected name")

    with log_path.open("a", encoding="utf-8") as log:
        install = run(
            [pkexec, pacman, "-U", "--noconfirm", str(package)],
            cwd=update_dir,
            env=environment,
            stdout=log,
            stderr=log,
            text=True,
            check=False,
        )
    if install.returncode != 0:
        detail = _last_log_lines(log_path)
        raise RuntimeError(
            "pacman could not install the installer update"
            + (f": {detail}" if detail else "")
        )
    for cached_revision in update_dir.parent.iterdir():
        if cached_revision == update_dir or cached_revision.is_symlink() or not cached_revision.is_dir():
            continue
        shutil.rmtree(cached_revision)
    return package


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--revision")
    mode.add_argument("--restart-after-pid", type=int)
    parser.add_argument("--restart-start-time")
    parser.add_argument("--restart-arg", action="append", default=[])
    args = parser.parse_args(argv)
    if args.restart_after_pid is not None:
        if not args.restart_start_time:
            parser.error("--restart-after-pid requires --restart-start-time")
        try:
            wait_for_process_exit(args.restart_after_pid, args.restart_start_time)
            os.execv(RESTART_PROGRAM, [RESTART_PROGRAM, *args.restart_arg])
        except (OSError, RuntimeError, ValueError) as error:
            print(f"commonui-installer restart failed: {error}", file=sys.stderr)
            return 1
        return 0
    if args.restart_start_time or args.restart_arg:
        parser.error("restart options require --restart-after-pid")
    try:
        build_and_install_update(args.revision)
    except (OSError, RuntimeError, ValueError) as error:
        print(f"commonui-installer update failed: {error}", file=sys.stderr)
        return 1
    print("commonui-installer update installed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
