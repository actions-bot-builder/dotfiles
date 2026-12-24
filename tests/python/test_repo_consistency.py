"""Repository consistency checks for obsolete commands, Make targets, and versions."""

import re
import subprocess
from pathlib import Path

import pytest

APP_ROOT = Path(__file__).resolve().parents[2]
SELF_PATH = "tests/python/test_repo_consistency.py"

# The Go test deliberately asserts that the old command is absent from the
# messages it checks.
OBSOLETE_SCAN_EXCEPTIONS = {
    SELF_PATH,
    "watchlistd/internal/version/contract_test.go",
}

# These root-level targets no longer exist. `make test-python-bindings` is
# intentionally absent here: it is valid when run from `libs/common-qt`.
OBSOLETE_COMMANDS = (
    "make install-watchlistd",
    "make install-watchers",
    "make install-everything-search",
    "make install-commonui-style",
    "make install-commonui-widgets",
    "make install-style-debugger-py",
    "make install-style-debugger-rust",
    "make install-native",
    "make test-common-qt",
    "make setup-sudoers",
    "make test-cpp-tsan",
    "make test-cpp-asan",
    "make test-shell",
)

OBSOLETE_LITERALS = (
    "setup-symlinks.sh",
    "/usr/local/bin/dotfiles-spotify-permissions",
    "ensure_spotify_permissions",
)

INCLUDE_RE = re.compile(r"^\s*-?include\s+(.+?)\s*$")
TARGET_RE = re.compile(r"^([A-Za-z0-9_.%+/-]+(?:\s+[A-Za-z0-9_.%+/-]+)*)\s*:(?!=)")


def tracked_texts():
    result = subprocess.run(
        ["git", "ls-files", "-z"],
        cwd=APP_ROOT,
        check=True,
        capture_output=True,
        text=True,
    )
    for name in result.stdout.split("\0"):
        if not name:
            continue
        path = APP_ROOT / name
        if not path.is_file():
            continue
        data = path.read_bytes()
        if b"\0" in data:
            continue
        yield name, data.decode("utf-8", errors="replace")


def command_pattern(command):
    parts = command.split()
    return re.compile(
        r"(?<![A-Za-z0-9_-])"
        + r"[ \t]+".join(re.escape(part) for part in parts)
        + r"(?![A-Za-z0-9_-])"
    )


def makefile_targets(makefile):
    targets = set()
    seen = set()
    pending = [(makefile.resolve(), makefile.resolve().parent)]
    while pending:
        path, root = pending.pop()
        if path in seen or not path.is_file():
            continue
        seen.add(path)
        for raw_line in path.read_text(encoding="utf-8").splitlines():
            if raw_line.startswith("\t"):
                continue
            include_match = INCLUDE_RE.match(raw_line)
            if include_match:
                for item in include_match.group(1).split():
                    if "$" in item:
                        continue
                    for base in (root, path.parent):
                        candidate = (base / item).resolve()
                        if candidate.is_file():
                            pending.append((candidate, root))
                            break
                continue
            target_match = TARGET_RE.match(raw_line)
            if target_match:
                targets.update(target_match.group(1).split())
    return targets


def test_obsolete_commands_and_removed_helpers_are_not_referenced():
    patterns = [(command, command_pattern(command)) for command in OBSOLETE_COMMANDS]
    problems = []
    for relative, text in tracked_texts():
        if relative in OBSOLETE_SCAN_EXCEPTIONS:
            continue
        for line_number, line in enumerate(text.splitlines(), 1):
            for command, pattern in patterns:
                if pattern.search(line):
                    problems.append(f"{relative}:{line_number}: obsolete command {command!r}")
            for literal in OBSOLETE_LITERALS:
                if literal in line:
                    problems.append(f"{relative}:{line_number}: removed helper {literal!r}")
    assert not problems, "\n".join(problems)


@pytest.mark.parametrize(
    ("relative", "required_targets"),
    [
        ("Makefile", ("lint-qml", "print-commonui-style-dir")),
        ("watchers/Makefile", ("install-spotify", "link-spotify", "install")),
        ("everything-search/Makefile", ("setup-arch", "setup-debian", "setup-rust")),
        ("everything-search-gui/Makefile", ("install",)),
        ("rclone-go/mytoolbox/Makefile", ("run", "dev", "setup-arch", "setup-debian")),
        ("libs/common-qt-qml/Makefile", ("snapshot-items",)),
        ("style-debugger-py/Makefile", ("install", "test-app-integration", "test-snapshots")),
        ("style-debugger-rust/Makefile", ("install",)),
        ("libs/common-qt/Makefile", ("plugin", "install-python-bindings", "wheel-smoke")),
    ],
)
def test_replacement_commands_name_real_make_targets(relative, required_targets):
    targets = makefile_targets(APP_ROOT / relative)
    missing = [target for target in required_targets if target not in targets]
    assert not missing, f"{relative} does not define {missing}"


def test_readme_toolchain_minimums_match_declared_versions():
    go_work = (APP_ROOT / "rclone-go/go.work").read_text(encoding="utf-8")
    go_version = re.search(r"^go\s+(\S+)", go_work, re.MULTILINE).group(1)
    rclone_readme = (APP_ROOT / "rclone-go/README.md").read_text(encoding="utf-8")
    assert f"Go {go_version}+" in rclone_readme
    assert f"Go {go_version} workspace" in rclone_readme
