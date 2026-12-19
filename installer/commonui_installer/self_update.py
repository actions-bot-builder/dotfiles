"""Build and install an updated copy of the packaged installer."""

from __future__ import annotations

import argparse
import json
import os
import re
import shlex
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
SDK_QML_ROOT = Path("/usr/lib/qt6/qml")
SDK_QML_FILES = (
    "CommonUi/qmldir",
    "CommonUi/Theme.qml",
    "CommonUi/ThemePalette.qml",
    "CommonUi/ThemeAliases.js",
    "CommonUi/Tokens.qml",
    "CommonUi/Services.js",
    "CommonUi/HelperAccess.qml",
    "CommonUi/TextAccess.qml",
    "CommonUi/icons/memory.svg",
    "CommonUi/ThemeBridge/qmldir",
    "CommonUi/ThemeBridge/libcommonui_theme_bridge.so",
    "CommonUi/Helpers/qmldir",
    "CommonUi/Helpers/libcommonui_helpers.so",
    "Watchers/Native/qmldir",
    "Watchers/Native/libwatchersnativeplugin.so",
)


def sdk_runtime_present(qml_root: Path | None = None) -> bool:
    root = SDK_QML_ROOT if qml_root is None else qml_root
    try:
        return all((root / name).is_file() and (root / name).stat().st_size
                   for name in SDK_QML_FILES)
    except OSError:
        return False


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


def _progress(log: Any, message: str) -> None:
    line = f"STATUS: {message}\n"
    log.write(line)
    log.flush()
    sys.stdout.write(line)
    sys.stdout.flush()


def _run_logged(
    command: list[str],
    *,
    cwd: Path,
    env: dict[str, str],
    log: Any,
    runner: Callable[..., Any],
) -> Any:
    """Run a build command while keeping terminal, GUI, and file logs live."""
    if runner is not subprocess.run:
        return runner(
            command, cwd=cwd, env=env, stdout=log, stderr=log,
            text=True, check=False,
        )

    with subprocess.Popen(
        command,
        cwd=cwd,
        env=env,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        encoding="utf-8",
        errors="replace",
        bufsize=1,
    ) as process:
        if process.stdout is not None:
            for line in process.stdout:
                log.write(line)
                log.flush()
                sys.stdout.write(line)
                sys.stdout.flush()
    return subprocess.CompletedProcess(command, process.returncode)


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


def _ensure_sdk(
    sdk_recipe: bytes,
    update_dir: Path,
    *,
    sdk_revision: str | None,
    makepkg_command: list[str],
    git: str,
    pacman: str,
    pkexec: str,
    runner: Callable[..., Any],
    environment: dict[str, str],
    log: Any,
) -> bool:
    version = re.search(rb"(?m)^pkgver=(0\.0\.[0-9]+)$", sdk_recipe)
    if version is None:
        raise RuntimeError("the target SDK recipe has no supported version")
    requirement = "commonui-sdk>=" + version[1].decode("ascii")
    installed = runner([pacman, "-T", requirement], capture_output=True, check=False)
    if installed.returncode == 0 and sdk_runtime_present():
        return False
    if installed.returncode not in (0, 127):
        raise RuntimeError("pacman could not check the CommonUI SDK dependency")

    # When a newer SDK needs repair, keep that version rather than downgrading
    # a package shared by other applications.
    current = runner([pacman, "-Q", "commonui-sdk"], capture_output=True, text=True, check=False)
    if installed.returncode == 0 and current.returncode == 0:
        fields = current.stdout.split()
        current_version = fields[1].split("-", 1)[0] if len(fields) == 2 else ""
        if current_version != version[1].decode("ascii"):
            if not re.fullmatch(r"0\.0\.[0-9]+", current_version):
                raise RuntimeError(f"cannot identify a published recipe for SDK {current_version}")
            checkout = update_dir / "recipe-source"
            tag = f"refs/tags/commonui-sdk-v{current_version}"
            fetched = runner(
                [git, "-C", str(checkout), "fetch", "--depth=1", "origin", tag],
                capture_output=True, check=False,
            )
            if fetched.returncode == 0:
                recipe = runner(
                    [git, "-C", str(checkout), "show", "FETCH_HEAD:commonui-sdk/PKGBUILD"],
                    capture_output=True, check=False,
                )
                if recipe.returncode != 0 or not isinstance(recipe.stdout, bytes):
                    raise RuntimeError(f"could not read the SDK {current_version} recipe")
                sdk_recipe = recipe.stdout
                version = re.search(rb"(?m)^pkgver=(0\.0\.[0-9]+)$", sdk_recipe)
                expected_version = f"pkgver={current_version}".encode("ascii")
                if version is None or expected_version not in sdk_recipe.splitlines():
                    raise RuntimeError(f"could not read the SDK {current_version} recipe")
                # The installer target revision can differ from this installed
                # SDK's source tag; let the SDK PKGBUILD resolve its matching tag.
                sdk_revision = None
            else:
                # A development SDK package may exist before its source tag is
                # published. Repair it from main only when both the recipe and
                # VERSION file still match the installed package version.
                main_ref = "refs/heads/main"
                fetched_main = runner(
                    [git, "-C", str(checkout), "fetch", "--depth=1", "origin", main_ref],
                    capture_output=True, check=False,
                )
                if fetched_main.returncode != 0:
                    raise RuntimeError(
                        f"could not fetch SDK {current_version} source tag or main"
                    )
                main_recipe = runner(
                    [git, "-C", str(checkout), "show", "FETCH_HEAD:commonui-sdk/PKGBUILD"],
                    capture_output=True, check=False,
                )
                main_version = runner(
                    [git, "-C", str(checkout), "show", "FETCH_HEAD:commonui-sdk/VERSION"],
                    capture_output=True, check=False,
                )
                source_revision = runner(
                    [git, "-C", str(checkout), "rev-parse", "FETCH_HEAD"],
                    capture_output=True, text=True, check=False,
                )
                expected_version = f"pkgver={current_version}".encode("ascii")
                if (
                    main_recipe.returncode != 0
                    or not isinstance(main_recipe.stdout, bytes)
                    or expected_version not in main_recipe.stdout.splitlines()
                    or main_version.returncode != 0
                    or main_version.stdout.strip() != current_version.encode("ascii")
                    or source_revision.returncode != 0
                    or not isinstance(source_revision.stdout, str)
                    or not REVISION_PATTERN.fullmatch(source_revision.stdout.strip())
                ):
                    raise RuntimeError(
                        f"SDK {current_version} source tag is missing and main does not contain a matching recipe"
                    )
                sdk_recipe = main_recipe.stdout
                version = re.search(rb"(?m)^pkgver=(0\.0\.[0-9]+)$", sdk_recipe)
                sdk_revision = source_revision.stdout.strip()

    sdk_dir = update_dir / "sdk"
    sdk_dir.mkdir(mode=0o700, exist_ok=True)
    recipe_path = sdk_dir / "PKGBUILD"
    if sdk_dir.is_symlink() or recipe_path.is_symlink():
        raise ValueError("the SDK build directory and recipe must not be symlinks")
    recipe_path.write_bytes(sdk_recipe)
    sdk_version = version[1].decode("ascii")
    _progress(log, f"Building CommonUI SDK {sdk_version}; its first native build may take several minutes.")
    sdk_environment = environment.copy()
    if sdk_revision is None:
        sdk_environment.pop("COMMONUI_SDK_REVISION", None)
    else:
        sdk_environment["COMMONUI_SDK_REVISION"] = sdk_revision
    build = _run_logged(
        [*makepkg_command, "--syncdeps", "--cleanbuild", "--force", "--noconfirm"],
        cwd=sdk_dir, env=sdk_environment, log=log, runner=runner,
    )
    if build.returncode != 0:
        raise RuntimeError("makepkg could not build CommonUI SDK")
    package = _built_package(
        "commonui-sdk", makepkg_command, sdk_dir, environment, runner
    )
    _progress(log, "Installing the CommonUI SDK package; authorize the pacman request if prompted.")
    install = _run_logged(
        [pkexec, pacman, "-U", "--noconfirm", str(package)],
        cwd=sdk_dir, env=environment, log=log, runner=runner,
    )
    if install.returncode != 0:
        raise RuntimeError("pacman could not install CommonUI SDK")
    if not sdk_runtime_present():
        raise RuntimeError("CommonUI SDK installed but its QML modules are still missing")
    return True


def _built_package(
    name: str, makepkg_command: list[str], cwd: Path, environment: dict[str, str],
    runner: Callable[..., Any],
) -> Path:
    result = runner(
        [*makepkg_command, "--packagelist"], cwd=cwd, env=environment,
        capture_output=True, text=True, check=False,
    )
    pattern = re.compile(rf"{re.escape(name)}-[0-9].*\.pkg\.tar\.[a-z0-9]+")
    entries = [Path(line.strip()) for line in result.stdout.splitlines()
               if pattern.fullmatch(Path(line.strip()).name)]
    if result.returncode != 0 or len(entries) != 1:
        raise RuntimeError(f"makepkg did not report exactly one {name} package")
    try:
        package = (cwd / entries[0]).resolve(strict=True)
        package.relative_to(Path(environment["PKGDEST"]).resolve(strict=True))
    except (OSError, ValueError) as error:
        raise RuntimeError(f"makepkg returned an invalid {name} package path") from error
    if not package.is_file() or not pattern.fullmatch(package.name):
        raise RuntimeError(f"makepkg returned an invalid {name} package")
    return package


def _ensure_build_tools(
    *,
    makepkg: str | None,
    git: str | None,
    require_git: bool,
    pacman: str | None,
    pkexec: str | None,
    runner: Callable[..., Any],
    which: Callable[[str], str | None],
) -> tuple[str, str | None]:
    """Install the Arch build prerequisites when Polkit and pacman can do so."""
    packages: list[str] = []
    if not makepkg:
        packages.append("base-devel")
    if require_git and not git:
        packages.append("git")
    if not packages:
        if not makepkg:
            raise RuntimeError("makepkg is unavailable")
        return makepkg, git
    if not pacman or not pkexec:
        missing = ", ".join(packages)
        raise RuntimeError(
            f"cannot self-heal missing build prerequisites ({missing}): "
            "pacman and pkexec are both required"
        )

    print(
        "STATUS: Installing missing self-update build prerequisites: "
        + ", ".join(packages),
        flush=True,
    )
    result = runner(
        [pkexec, pacman, "-S", "--needed", "--noconfirm", *packages],
        capture_output=True,
        text=True,
        check=False,
    )
    for output in (result.stdout, result.stderr):
        if output:
            if isinstance(output, bytes):
                output = output.decode("utf-8", errors="replace")
            print(output, end="" if output.endswith("\n") else "\n", flush=True)
    if result.returncode != 0:
        raise RuntimeError(
            "pacman could not install missing self-update prerequisites; "
            "install base-devel and git, then retry"
        )
    makepkg = makepkg or which("makepkg")
    git = git or which("git")
    if not makepkg or (require_git and not git):
        raise RuntimeError(
            "self-update prerequisites were installed, but makepkg or git is "
            "still unavailable in PATH"
        )
    return makepkg, git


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
    makepkg, git = _ensure_build_tools(
        makepkg=makepkg,
        git=git,
        require_git=pkgbuild_path is None,
        pacman=pacman,
        pkexec=pkexec,
        runner=run,
        which=find_executable,
    )
    if not pacman:
        raise RuntimeError("self-update cannot install packages because pacman is unavailable")
    if not pkexec:
        raise RuntimeError(
            "self-update needs pkexec and an authorized Polkit session to install packages"
        )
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

    makepkg_command = [makepkg]
    dependency_options: list[str] = []
    sdk_recipe = None
    sdk_revision = None
    if pkgbuild_path is None:
        checkout = update_dir / "recipe-source"
        sdk = run(
            [git, "-C", str(checkout), "show", "FETCH_HEAD:commonui-sdk/PKGBUILD"],
            cwd=update_dir, capture_output=True, check=False,
        )
        if sdk.returncode != 0 or not sdk.stdout:
            raise RuntimeError("the requested revision has no CommonUI SDK recipe")
        sdk_recipe = sdk.stdout
        sdk_revision = revision
        config = update_dir / "makepkg.conf"
        if config.is_symlink():
            raise ValueError(f"makepkg config must not be a symlink: {config}")
        config.write_text(
            'source /etc/makepkg.conf\n'
            'for config_file in /etc/makepkg.conf.d/*.conf; do\n'
            '  if [[ -r "$config_file" ]]; then source "$config_file"; fi\n'
            'done\n'
            f'PACMAN_AUTH=({shlex.quote(pkexec)})\n'
            f'PKGDEST={shlex.quote(str(package_dir))}\n',
            encoding="utf-8",
        )
        makepkg_command += ["--config", str(config)]
        dependency_options = ["--syncdeps"]

    repaired_sdk = False
    with log_path.open("w", encoding="utf-8") as log:
        if sdk_recipe is not None:
            try:
                repaired_sdk = _ensure_sdk(
                    sdk_recipe, update_dir, sdk_revision=sdk_revision,
                    makepkg_command=makepkg_command,
                    git=git, pacman=pacman, pkexec=pkexec, runner=run,
                    environment=environment, log=log,
                )
            except RuntimeError as error:
                log.flush()
                detail = _last_log_lines(log_path)
                raise RuntimeError(f"{error}: {detail}" if detail else str(error)) from error
        _progress(log, "Building the CommonUI installer package.")
        build = _run_logged(
            [*makepkg_command, *dependency_options, "--cleanbuild", "--force", "--noconfirm"],
            cwd=update_dir,
            env=environment,
            log=log,
            runner=run,
        )
    if build.returncode != 0:
        detail = _last_log_lines(log_path)
        raise RuntimeError("makepkg could not build the installer update" + (f": {detail}" if detail else ""))

    package = _built_package(
        "commonui-installer", makepkg_command, update_dir, environment, run
    )

    with log_path.open("a", encoding="utf-8") as log:
        _progress(log, "Installing the CommonUI installer package; authorize the pacman request if prompted.")
        install = _run_logged(
            [pkexec, pacman, "-U", "--noconfirm", str(package)],
            cwd=update_dir,
            env=environment,
            log=log,
            runner=run,
        )
    if install.returncode != 0:
        detail = _last_log_lines(log_path)
        raise RuntimeError(
            "pacman could not install the installer update"
            + (f": {detail}" if detail else "")
        )
    if repaired_sdk and (systemctl := find_executable("systemctl")):
        restart = run(
            [systemctl, "--user", "try-restart", "plasma-plasmashell.service"],
            capture_output=True, text=True, check=False,
        )
        if restart.returncode != 0:
            print("CommonUI SDK was repaired. Reload Plasma Shell to reload its QML modules.",
                  file=sys.stderr)
    for cached_revision in update_dir.parent.iterdir():
        if cached_revision == update_dir or cached_revision.is_symlink() or not cached_revision.is_dir():
            continue
        shutil.rmtree(cached_revision)
    return package


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--revision")
    mode.add_argument("--latest", action="store_true", help="install the current public main revision")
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
        revision = args.revision
        if args.latest:
            result = subprocess.run(
                ["git", "ls-remote", "--exit-code", INSTALLER_GIT_URL, "refs/heads/main"],
                capture_output=True, text=True, check=True,
            )
            revision = result.stdout.partition("\t")[0]
        build_and_install_update(revision)
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        print(f"commonui-installer update failed: {error}", file=sys.stderr)
        return 1
    print("commonui-installer update installed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
