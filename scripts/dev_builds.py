#!/usr/bin/env python3
"""Run and install opt-in development builds without clobbering release installs.

``dev_run <target>`` builds the selected executable component with ``DEV=1`` in
an isolated development build tree and launches it from the staged artifact.
Nothing is installed into ``~/.local``. ``dev_run dolphin`` builds the Dolphin
plugin with ``DEV=1`` and launches Dolphin with that plugin on
``QT_PLUGIN_PATH`` instead of installing it.

``install-dev <target>...`` builds and installs only the selected user-level
development targets and records them in the dev manifest for ``make
clean-dev``. ``install-dev --list`` prints the accepted targets generated from
``release-components.json`` plus the shared dev-runtime targets.
"""

from __future__ import annotations

import os
import shutil
import subprocess
import sys
from contextlib import contextmanager
from pathlib import Path
from typing import Any, Iterator, Sequence

SCRIPT_ROOT = Path(__file__).resolve().parent
APP_ROOT = SCRIPT_ROOT.parent
if str(SCRIPT_ROOT) not in sys.path:
    sys.path.insert(0, str(SCRIPT_ROOT))

import app_build  # noqa: E402
import dev_manifest  # noqa: E402


QML_RUNTIME_TARGET = "common-qt-qml"
PLASMOIDS_TARGET = "plasmoids"
ALL_TARGET = "all"
DOLPHIN_PLUGIN_ID = "dolphin-omnitray-rclone-plugin"
DOLPHIN_ALIAS = "dolphin"
RUN_ALIASES = {DOLPHIN_ALIAS: DOLPHIN_PLUGIN_ID}
QML_IMPORT_PATH_VARIABLE = "QML_IMPORT_PATH"
QML_ENV_BACKUP_NAME = "original-qml-import-path"
INSTALLABLE_MODES = frozenset({"binary", "plugin"})


def _state_dir() -> Path:
    return dev_manifest.default_manifest().parent


def qml_env_backup_path() -> Path:
    return _state_dir() / QML_ENV_BACKUP_NAME


def _binary_components(manifest: dict[str, Any]) -> list[dict[str, Any]]:
    return [
        component
        for component in manifest.get("components", [])
        if component.get("release") and component.get("install") == "binary"
    ]


def _installable_components(manifest: dict[str, Any]) -> list[dict[str, Any]]:
    return [
        component
        for component in manifest.get("components", [])
        if component.get("release") and component.get("install") in INSTALLABLE_MODES
    ]


def install_target_rows(manifest: dict[str, Any]) -> list[tuple[str, str]]:
    """Return ``(target, description)`` rows for ``install-dev --list``."""
    rows: list[tuple[str, str]] = []
    for component in _installable_components(manifest):
        if component["install"] == "plugin":
            detail = f"build and install {component['path']} for the current user with DEV=1"
        else:
            detail = f"build and install {component['path']} with DEV=1"
        rows.append((component["id"], detail))
        if component["id"] == DOLPHIN_PLUGIN_ID:
            rows.append((DOLPHIN_ALIAS, f"alias for {DOLPHIN_PLUGIN_ID}"))
    rows.append((QML_RUNTIME_TARGET, "install the development CommonUi QML runtime"))
    rows.append((PLASMOIDS_TARGET, "refresh Plasma widget links from this checkout"))
    rows.append(
        (
            ALL_TARGET,
            "all user-installable components, the CommonUi QML runtime, and Plasma widgets",
        )
    )
    return rows


def run_target_rows(manifest: dict[str, Any]) -> list[tuple[str, str]]:
    """Return ``(target, description)`` rows for ``dev_run --list``."""
    rows = [
        (
            component["id"],
            f"run {component['id']} from a DEV=1 build without installing it",
        )
        for component in _binary_components(manifest)
    ]
    plugin = next(
        (
            component
            for component in manifest.get("components", [])
            if component.get("id") == DOLPHIN_PLUGIN_ID
        ),
        None,
    )
    if plugin is not None:
        rows.append(
            (
                DOLPHIN_ALIAS,
                f"run Dolphin with the development {DOLPHIN_PLUGIN_ID} plugin",
            )
        )
    return rows


def _systemd_user_available() -> bool:
    if shutil.which("systemctl") is None:
        return False
    result = subprocess.run(
        ["systemctl", "--user", "show-environment"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    return result.returncode == 0


def _read_systemd_user_environment(variable: str) -> str:
    result = subprocess.run(
        ["systemctl", "--user", "show-environment"],
        capture_output=True,
        text=True,
        check=False,
    )
    if result.returncode != 0:
        return ""
    prefix = f"{variable}="
    for line in result.stdout.splitlines():
        if line.startswith(prefix):
            return line[len(prefix) :]
    return ""


def _qml_import_root() -> Path | None:
    prefix = Path(
        os.environ.get("QML_NATIVE_INSTALL_PREFIX") or Path.home() / ".local"
    ).expanduser()
    for candidate in (prefix / "lib/qt6/qml", prefix / "lib64/qt6/qml"):
        if (candidate / "CommonUi/ThemeBridge/qmldir").is_file():
            return candidate
    return None


def configure_qml_session_environment() -> None:
    """Point the systemd user manager at the installed dev QML runtime.

    The prior value is saved once under the dev state directory so
    ``restore_qml_environment`` (called by ``make clean-dev``) can put it back.
    """
    root = _qml_import_root()
    if root is None:
        print(
            "Warning: could not locate the installed development CommonUi QML runtime",
            file=sys.stderr,
        )
        return
    if not _systemd_user_available():
        print(
            "Note: systemd user manager unavailable; "
            "the environment.d override applies at next login.",
            file=sys.stderr,
        )
        return
    backup = qml_env_backup_path()
    backup.parent.mkdir(parents=True, exist_ok=True)
    if not backup.exists():
        prior = _read_systemd_user_environment(QML_IMPORT_PATH_VARIABLE)
        backup.write_text(f"{prior}\n", encoding="utf-8")
    prior = backup.read_text(encoding="utf-8").rstrip("\n")
    value = f"{root}:{prior}" if prior else str(root)
    result = subprocess.run(
        [
            "systemctl",
            "--user",
            "set-environment",
            f"{QML_IMPORT_PATH_VARIABLE}={value}",
        ],
        check=False,
    )
    if result.returncode != 0:
        print(
            "Warning: could not set QML_IMPORT_PATH in the systemd user manager",
            file=sys.stderr,
        )


def restore_qml_environment() -> int:
    """Restore the systemd user QML_IMPORT_PATH saved by install-dev."""
    backup = qml_env_backup_path()
    if not backup.is_file():
        return 0
    prior = backup.read_text(encoding="utf-8").rstrip("\n")
    if _systemd_user_available():
        if prior:
            command = [
                "systemctl",
                "--user",
                "set-environment",
                f"{QML_IMPORT_PATH_VARIABLE}={prior}",
            ]
        else:
            command = [
                "systemctl",
                "--user",
                "unset-environment",
                QML_IMPORT_PATH_VARIABLE,
            ]
        result = subprocess.run(command, check=False)
        if result.returncode != 0:
            print(
                "Warning: could not restore QML_IMPORT_PATH in the systemd user manager",
                file=sys.stderr,
            )
    backup.unlink(missing_ok=True)
    try:
        backup.parent.rmdir()
    except OSError:
        pass
    print("Restored the previous systemd user QML_IMPORT_PATH")
    return 0


def _restart_active_unit(unit: str) -> None:
    if not _systemd_user_available():
        return
    subprocess.run(
        ["systemctl", "--user", "daemon-reload"],
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        check=False,
    )
    if (
        subprocess.run(
            ["systemctl", "--user", "is-active", "--quiet", unit],
            check=False,
        ).returncode
        != 0
    ):
        return
    if subprocess.run(["systemctl", "--user", "restart", unit], check=False).returncode:
        print(f"Warning: could not restart {unit}", file=sys.stderr)


def _run_make(arguments: Sequence[str]) -> None:
    subprocess.run(["make", *arguments], cwd=APP_ROOT, check=True)


def _parse_install_targets(
    argv: Sequence[str],
) -> tuple[bool, list[str]]:
    list_requested = False
    targets: list[str] = []
    for argument in argv:
        if argument == "--list":
            list_requested = True
        elif argument in {"-h", "--help"}:
            print(INSTALL_USAGE)
            raise SystemExit(0)
        elif argument.startswith("-"):
            raise ValueError(f"unknown option {argument!r}")
        else:
            targets.extend(
                token
                for token in argument.replace(",", " ").split()
                if token
            )
    return list_requested, targets


def _resolve_install_target(raw: str, manifest: dict[str, Any]) -> str:
    if raw in {QML_RUNTIME_TARGET, PLASMOIDS_TARGET, ALL_TARGET}:
        return raw
    name = RUN_ALIASES.get(raw, raw)
    if any(component["id"] == name for component in _installable_components(manifest)):
        return name
    raise ValueError(
        f"unknown install target {raw!r}; run `install-dev --list` to see valid targets"
    )


def _print_rows(rows: Sequence[tuple[str, str]]) -> None:
    for target, description in rows:
        print(f"{target}\t{description}")


def command_install(argv: Sequence[str]) -> int:
    try:
        list_requested, raw_targets = _parse_install_targets(argv)
    except ValueError as error:
        print(f"install-dev: {error}", file=sys.stderr)
        return 2
    manifest = app_build.load_manifest()
    if list_requested:
        _print_rows(install_target_rows(manifest))
        return 0
    if not raw_targets:
        print(INSTALL_USAGE, file=sys.stderr)
        return 2
    try:
        selected = {
            _resolve_install_target(target, manifest) for target in raw_targets
        }
    except ValueError as error:
        print(f"install-dev: {error}", file=sys.stderr)
        return 2

    if ALL_TARGET in selected:
        selected.remove(ALL_TARGET)
        selected.update(
            component["id"] for component in _installable_components(manifest)
        )
        selected.update({QML_RUNTIME_TARGET, PLASMOIDS_TARGET})

    ordered_components = [
        component
        for component in manifest.get("components", [])
        if component["id"] in selected
        and component.get("release")
        and component.get("install") in INSTALLABLE_MODES
    ]
    needs_plasmoids = PLASMOIDS_TARGET in selected or any(
        component.get("plasmoid_bundle") for component in ordered_components
    )

    installed: list[str] = []
    for component in ordered_components:
        target_name = (
            "install-user" if component["install"] == "plugin" else "install"
        )
        print(f"=== Installing development {component['id']} ===", flush=True)
        _run_make(
            [
                "-C",
                component["path"],
                target_name,
                "DEV=1",
            ]
        )
        installed.append(component["id"])

    needs_plasmashell_restart = False
    if QML_RUNTIME_TARGET in selected:
        print("=== Installing development CommonUi QML runtime ===", flush=True)
        _run_make(["install-dev-plasmoid-libs"])
        configure_qml_session_environment()
        installed.append(QML_RUNTIME_TARGET)
        needs_plasmashell_restart = True

    if needs_plasmoids:
        print("=== Refreshing Plasma widget links ===", flush=True)
        _run_make(["install-plasmoids"])
        if PLASMOIDS_TARGET in selected:
            installed.append(PLASMOIDS_TARGET)
        needs_plasmashell_restart = True

    if needs_plasmashell_restart:
        _restart_active_unit("plasma-plasmashell.service")

    print("Installed development targets: " + ", ".join(installed))
    print("Remove development installs with: make clean-dev")
    return 0


@contextmanager
def isolated_dev_environment() -> Iterator[Path]:
    """Build and stage dev artifacts separately from normal app builds."""
    base_root = app_build._ram_build_root()
    configured_root = os.environ.get("DEV_BUILD_ROOT")
    dev_root = (
        Path(configured_root).expanduser() if configured_root else base_root / "dev"
    )
    artifacts_root = Path(
        os.environ.get("DEV_ARTIFACTS_ROOT")
        or APP_ROOT / ".build" / "dev-artifacts"
    ).expanduser()
    if not os.environ.get("CI") and not app_build._ram_build_disabled():
        base_root.mkdir(parents=True, exist_ok=True)
        marker = base_root / ".dotfiles-build-root"
        if not marker.exists():
            marker.write_text(
                f"Repository: {app_build.REPO_ROOT}\n"
                f"Build root: {base_root}\n"
                "Purpose: project-owned CMake build tree\n",
                encoding="utf-8",
            )
    previous = {
        name: os.environ.get(name)
        for name in ("APPS_BUILD_ROOT", "RAM_BUILD_ROOT", "APP_ARTIFACTS_ROOT")
    }
    os.environ["APPS_BUILD_ROOT"] = str(dev_root)
    os.environ["RAM_BUILD_ROOT"] = str(dev_root)
    os.environ["APP_ARTIFACTS_ROOT"] = str(artifacts_root)
    try:
        yield dev_root
    finally:
        for name, value in previous.items():
            if value is None:
                os.environ.pop(name, None)
            else:
                os.environ[name] = value


def _prepare_dolphin_runtime(
    component: dict[str, Any], cpu: str, built: Sequence[Path]
) -> Path:
    runtime_root = APP_ROOT / ".build" / "dev-run" / cpu / "dolphin"
    if runtime_root.is_symlink() or runtime_root.is_file():
        raise ValueError(f"dev_run runtime path is not a directory: {runtime_root}")
    if runtime_root.exists():
        shutil.rmtree(runtime_root)
    by_name = {path.name: path for path in built}
    for plugin in component.get("plugin_files", []):
        artifact = plugin["artifact"]
        staged = by_name.get(f"{component['id']}-{cpu}-{artifact}")
        if staged is None:
            staged = next(
                (
                    path
                    for path in built
                    if path.name == artifact or path.name.endswith(f"-{artifact}")
                ),
                None,
            )
        if staged is None:
            raise FileNotFoundError(
                f"dev_run did not find the staged plugin artifact {artifact!r}"
            )
        destination = runtime_root / plugin["install"]
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.symlink_to(staged.resolve())
    for asset in component.get("runtime_assets", []):
        install_path = asset.get("install", "")
        if not install_path.startswith("icons/"):
            continue
        source = APP_ROOT / component["path"] / asset["source"]
        if not source.is_file():
            continue
        destination = runtime_root / "share" / install_path
        destination.parent.mkdir(parents=True, exist_ok=True)
        destination.symlink_to(source.resolve())
    return runtime_root


def run_dolphin(manifest: dict[str, Any], cpu: str, app_args: Sequence[str]) -> int:
    component = app_build._index(manifest)[DOLPHIN_PLUGIN_ID]
    with isolated_dev_environment():
        built = app_build.build_component(
            DOLPHIN_PLUGIN_ID, cpu, manifest, dev=True
        )
    runtime_root = _prepare_dolphin_runtime(component, cpu, built)
    plugin_path = runtime_root / "lib/qt6/plugins"
    env = os.environ.copy()
    existing_plugin_path = env.get("QT_PLUGIN_PATH")
    env["QT_PLUGIN_PATH"] = (
        f"{plugin_path}:{existing_plugin_path}"
        if existing_plugin_path
        else str(plugin_path)
    )
    share_path = runtime_root / "share"
    data_dirs = env.get("XDG_DATA_DIRS") or "/usr/local/share:/usr/share"
    env["XDG_DATA_DIRS"] = f"{share_path}:{data_dirs}"
    host = os.environ.get("DOLPHIN_BIN", "dolphin")
    print(
        f"Running {host} with development {DOLPHIN_PLUGIN_ID} from {plugin_path}",
        flush=True,
    )
    try:
        return subprocess.run([host, *app_args], env=env, check=False).returncode
    except FileNotFoundError:
        print(
            f"dev_run: host executable {host!r} was not found on PATH",
            file=sys.stderr,
        )
        return 1


def _parse_run_arguments(argv: Sequence[str]) -> tuple[str | None, str, list[str]] | None:
    cpu = os.environ.get("CPU", "native")
    index = 0
    while index < len(argv):
        argument = argv[index]
        if argument in {"-h", "--help"}:
            print(RUN_USAGE)
            return None
        if argument == "--cpu":
            if index + 1 >= len(argv):
                raise ValueError("--cpu requires a value")
            cpu = argv[index + 1]
            index += 2
            continue
        if argument.startswith("--cpu="):
            cpu = argument.split("=", 1)[1]
            index += 1
            continue
        if argument == "--":
            if index + 1 >= len(argv):
                raise ValueError("missing run target after --")
            target = argv[index + 1]
            app_args = list(argv[index + 2 :])
            break
        target = argument
        app_args = list(argv[index + 1 :])
        break
    else:
        return (None, cpu, [])
    if app_args[:1] == ["--"]:
        app_args = app_args[1:]
    return (target, cpu, app_args)


def command_run(argv: Sequence[str]) -> int:
    if argv[:1] == ["--list"]:
        manifest = app_build.load_manifest()
        _print_rows(run_target_rows(manifest))
        return 0
    try:
        parsed = _parse_run_arguments(argv)
    except ValueError as error:
        print(f"dev_run: {error}", file=sys.stderr)
        return 2
    if parsed is None:
        return 0
    raw_target, cpu, app_args = parsed
    if raw_target is None:
        print(RUN_USAGE, file=sys.stderr)
        return 2
    manifest = app_build.load_manifest()
    target = RUN_ALIASES.get(raw_target, raw_target)
    if target == DOLPHIN_PLUGIN_ID:
        try:
            return run_dolphin(manifest, cpu, app_args)
        except (OSError, ValueError) as error:
            print(f"dev_run: {error}", file=sys.stderr)
            return 1
    runnable = {component["id"] for component in _binary_components(manifest)}
    if target not in runnable:
        print(
            f"dev_run: unknown target {raw_target!r}; "
            "run `dev_run --list` to see valid targets",
            file=sys.stderr,
        )
        return 2
    try:
        app_build.runtime_run_plan(target, manifest)
    except ValueError as error:
        print(f"dev_run: {error}", file=sys.stderr)
        return 1
    try:
        with isolated_dev_environment():
            return app_build.run_component(
                target, cpu, manifest, app_args, Path.cwd(), dev=True
            )
    except (OSError, ValueError) as error:
        print(f"dev_run: {error}", file=sys.stderr)
        return 1


INSTALL_USAGE = """\
usage: install-dev [--list] <target>...

Build and install selected user-level development artifacts (DEV=1).
Valid targets come from `install-dev --list`; multiple targets may be
space- or comma-separated. Remove them with `make clean-dev`.
"""

RUN_USAGE = """\
usage: dev_run [--cpu <target>] <target> [--] [app arguments...]
       dev_run --list

Build and run a component with DEV=1 from an isolated build tree without
installing it. `dev_run dolphin` builds the Dolphin plugin with DEV=1 and
launches Dolphin with that plugin on QT_PLUGIN_PATH.
"""


def main(argv: Sequence[str] | None = None) -> int:
    arguments = list(sys.argv[1:] if argv is None else argv)
    if not arguments or arguments[0] in {"-h", "--help"}:
        print(INSTALL_USAGE)
        print(RUN_USAGE)
        return 0
    command, rest = arguments[0], arguments[1:]
    try:
        if command in {"install", "install-dev"}:
            return command_install(rest)
        if command in {"run", "dev_run", "dev-run"}:
            return command_run(rest)
        if command in {"restore-qml-env", "restore-qml-environment"}:
            return restore_qml_environment()
    except subprocess.CalledProcessError as error:
        print(
            f"{command}: command failed with exit status {error.returncode}",
            file=sys.stderr,
        )
        return error.returncode or 1
    except (OSError, ValueError) as error:
        print(f"{command}: {error}", file=sys.stderr)
        return 1
    print(f"dev_builds: unknown command {command!r}", file=sys.stderr)
    return 2


if __name__ == "__main__":
    raise SystemExit(main())
