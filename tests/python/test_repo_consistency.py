"""Repository consistency checks for documented commands and build comments."""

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
    patterns = ((command, command_pattern(command)) for command in OBSOLETE_COMMANDS)
    patterns = list(patterns)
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
        ("everything-search/Makefile", ("setup-arch", "setup-debian")),
        ("everything-search-gui/Makefile", ("install",)),
        ("style-debugger-py/Makefile", ("install", "test-app-integration", "test-snapshots")),
        ("style-debugger-rust/Makefile", ("install",)),
        ("libs/common-qt/Makefile", ("plugin", "install-python-bindings", "wheel-smoke")),
    ],
)
def test_replacement_commands_name_real_make_targets(relative, required_targets):
    targets = makefile_targets(APP_ROOT / relative)
    missing = [target for target in required_targets if target not in targets]
    assert not missing, f"{relative} does not define {missing}"


def test_documented_replacement_commands_are_present():
    expectations = {
        "everything-search/Makefile": (
            "make -C everything-search-gui install",
        ),
        "everything-search/README.md": (
            "make -C everything-search setup-arch",
            "make -C everything-search setup-debian",
            "make -C everything-search-gui install",
        ),
        "style-debugger-py/README.md": (
            "make -C style-debugger-py install",
            "make -C style-debugger-py test",
            "make -C libs/common-qt wheel-smoke",
        ),
        "style-debugger-py/main.py": ("make -C style-debugger-py install",),
        "style-debugger-py/Makefile": (
            "$(MAKE) -C $(APP_ROOT)/libs/common-qt install-python-bindings",
        ),
        "style-debugger-rust/README.md": ("make -C style-debugger-rust install",),
        "libs/common-qt-qml/README.md": ("make test-commonui-parity",),
        "scripts/check-commonui-style.sh": (
            "make -C libs/common-qt plugin",
            "make -C libs/common-qt install-python-bindings",
        ),
        "scripts/run-cpp-tests.sh": ('make -C "$apps_root" test DOTFILES_TSAN=1',),
        "Makefile": ("bash scripts/lint-qml.sh", "print-commonui-style-dir"),
    }
    for relative, required in expectations.items():
        text = (APP_ROOT / relative).read_text(encoding="utf-8")
        missing = [item for item in required if item not in text]
        assert not missing, f"{relative} is missing {missing}"


def test_style_debugger_skip_messages_name_component_scoped_commands():
    expectations = {
        "tests/python/test_style_debugger.py": "make -C style-debugger-py test-app-integration",
        "tests/python/test_style_debugger_snapshots.py": "make -C style-debugger-py test-snapshots",
    }
    for relative, expected in expectations.items():
        text = (APP_ROOT / relative).read_text(encoding="utf-8")
        assert expected in text
        assert "make test-python-bindings" not in text


def test_qml_linting_docs_do_not_claim_eventcalendar_is_out_of_scope():
    lint_script = (APP_ROOT / "scripts/lint-qml.sh").read_text(encoding="utf-8")
    assert "including the maintained Event Calendar" in lint_script
    assert "intentionally out of scope" not in lint_script

    cursor_check = (APP_ROOT / "scripts/check-qml-click-cursors.py").read_text(encoding="utf-8")
    assert "linted by scripts/lint-qml.sh" in cursor_check
    assert "lint-qml.sh excludes them" not in cursor_check


def test_shared_repository_lock_comments_name_only_current_writers():
    files = (
        "docs/dotfiles-sync-readiness.md",
        "libs/go-common/filelock/filelock_linux.go",
        "rclone-go/mytoolbox/dotfiles/watcher.go",
        "watchers/src/sync_guard.rs",
        "scripts/setup_symlinks.py",
    )
    for relative in files:
        text = (APP_ROOT / relative).read_text(encoding="utf-8")
        assert "setup-symlinks.sh" not in text, relative

    assert ".git/dotfiles-sync.lock" in (APP_ROOT / "docs/dotfiles-sync-readiness.md").read_text(
        encoding="utf-8"
    )
    assert "dotfiles-sync-gate" in (APP_ROOT / "rclone-go/mytoolbox/dotfiles/watcher.go").read_text(
        encoding="utf-8"
    )
    sync_guard = (APP_ROOT / "watchers/src/sync_guard.rs").read_text(encoding="utf-8")
    assert "dotfiles-sync-gate" in sync_guard
    assert "MyToolbox" in sync_guard

    symlinks = (APP_ROOT / "scripts/setup_symlinks.py").read_text(encoding="utf-8")
    assert "private" not in symlinks.split('"""', 2)[1]
    assert "setup-symlinks.lock" in symlinks


def test_spotify_setup_uses_manual_permission_guidance():
    manage = (APP_ROOT / "watchers/spotify/manage.sh").read_text(encoding="utf-8")
    assert "ensure_spotify_permissions" not in manage
    assert "/usr/local/bin/dotfiles-spotify-permissions" not in manage
    assert "make setup-sudoers" not in manage
    assert "(( EUID != 0 ))" in manage
    assert "make -C watchers install-spotify" in manage
    assert "make -C watchers link-spotify" in manage

    readme = (APP_ROOT / "watchers/spotify/README.md").read_text(encoding="utf-8")
    assert "sudo chmod a+wr /opt/spotify" in readme
    assert "sudo chmod a+wr /opt/spotify/Apps -R" in readme
    assert "make -C watchers install-spotify" in readme
    assert "make -C watchers link-spotify" in readme
    assert "dotfiles-spotify-permissions" not in readme


def test_mymedia_contract_mismatch_recommends_the_repository_root_script():
    gate = (APP_ROOT / "mymedia/src/core/contractgate.cpp").read_text(encoding="utf-8")
    assert "scripts/contract-revision.sh --write" in gate
    assert "repository root" in gate
    assert "apps root" not in gate


def test_component_readme_commands_state_their_working_directory():
    watchlistd = (APP_ROOT / "watchlistd/README.md").read_text(encoding="utf-8")
    assert "`make -C watchlistd generate-watchlist-api`" in watchlistd
    assert "`make -C watchlistd install`" in watchlistd
    assert "`make generate-watchlist-api`" not in watchlistd
    assert "`make install`" not in watchlistd

    everything = (APP_ROOT / "everything-search/README.md").read_text(encoding="utf-8")
    assert "Run the commands in this file from this `everything-search/` directory" in everything
    tools = (APP_ROOT / "everything-search/tools/README.md").read_text(encoding="utf-8")
    assert "Run the commands in this file from the parent `everything-search/` directory" in tools
    storage = (APP_ROOT / "everything-search/tools/benchmark-storage.sh").read_text(
        encoding="utf-8"
    )
    assert "from the everything-search directory" in storage
    makefile = (APP_ROOT / "everything-search/Makefile").read_text(encoding="utf-8")
    assert "from the everything-search directory" in makefile

    rclone = (APP_ROOT / "rclone-go/README.md").read_text(encoding="utf-8")
    assert "Run these from `rclone-go/`:" in rclone
    dolphin = (APP_ROOT / "rclone-go/dolphin-omnitray-rclone-plugin/README.md").read_text(
        encoding="utf-8"
    )
    assert "From this directory:" in dolphin

    userscripts = (APP_ROOT / "userscripts/README.md").read_text(encoding="utf-8")
    assert "make build APP=userscripts" in userscripts
    assert "regenerates the watchlist API client" in userscripts
    assert "private local" not in userscripts


def test_repository_docs_and_helper_comments_use_repository_wording():
    files = (
        "style-debugger/README.md",
        "style-debugger/CMakeLists.txt",
        "libs/common-qt/scripts/wheel_smoke.sh",
        "libs/common-qt/scripts/package_smoke.sh",
        "libs/common-qt/scripts/python_bindings_test.sh",
        "libs/common-qt/scripts/gen_api_docs.py",
        "userscripts/README.md",
    )
    for relative in files:
        text = (APP_ROOT / relative).read_text(encoding="utf-8")
        assert "monorepo" not in text.lower(), relative

    style_readme = (APP_ROOT / "style-debugger/README.md").read_text(encoding="utf-8")
    assert "standalone checkout of this app directory" in style_readme
    assert "shared repository build" in style_readme


def test_style_debugger_rust_readme_links_existing_cpp_sources():
    readme_path = APP_ROOT / "style-debugger-rust/README.md"
    readme = readme_path.read_text(encoding="utf-8")
    sources = re.findall(r"`(\.\./style-debugger/src/[^`]+)`", readme)
    assert len(sources) == 9, sources
    for source in sources:
        assert (readme_path.parent / source).is_file(), source
    assert not re.search(r"`(?:tabs|components)/[^`]+`", readme)


def test_qml_readme_describes_the_current_eventcalendar_import():
    readme = (APP_ROOT / "libs/common-qt-qml/README.md").read_text(encoding="utf-8")
    assert "plasmoids/org.kde.plasma.eventcalendarfork" in readme
    assert "imports `CommonUi 1.0 as UI`" in readme
    assert "plasmoids/eventcalendar`" not in readme
    assert "theme/Theme.qml" not in readme


def test_qml_and_common_qt_readmes_scope_commands_and_api_links():
    qml_readme = (APP_ROOT / "libs/common-qt-qml/README.md").read_text(encoding="utf-8")
    assert "Run `make` commands in this README from the repository root." in qml_readme
    assert qml_readme.count("[`API.md`](../common-qt/API.md)") == 2
    assert "every `API.md` header" not in qml_readme
    assert (APP_ROOT / "libs/common-qt/API.md").is_file()

    common_readme = (APP_ROOT / "libs/common-qt/README.md").read_text(encoding="utf-8")
    assert "From this directory,\n`make wheel-smoke`" in common_readme
    assert "Run these commands\nfrom `libs/common-qt/`;" in common_readme
    contributing = (APP_ROOT / "libs/common-qt/CONTRIBUTING.md").read_text(encoding="utf-8")
    assert "Run the Make targets in this section from `libs/common-qt/`." in contributing
    assert "Contributions are licensed under GPL-3.0-or-later" in contributing
    assert "Contributions are MIT" not in contributing


def test_build_helper_comments_do_not_name_retired_batch_targets():
    checks = {
        "cmake/CompilerOptions.cmake": ("test-cpp-asan", "test-cpp-tsan"),
        "make/superbuild.mk": ("install-native", "test-common-qt", "test-cpp-asan", "test-cpp-tsan"),
        "make/ram-build.mk": ("install-native", "eleven"),
        "libs/common-qt/Makefile": ("install-native",),
        "tests/shell/test-ram-build-dirs.sh": ("make test-cpp",),
        "tests/shell/test-ram-build-budget.sh": ("make test-shell",),
    }
    for relative, forbidden in checks.items():
        text = (APP_ROOT / relative).read_text(encoding="utf-8")
        present = [item for item in forbidden if item in text]
        assert not present, f"{relative} still names retired target(s): {present}"
