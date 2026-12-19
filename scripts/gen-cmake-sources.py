#!/usr/bin/env python3
"""Generate the source inventories of the native C++ apps.

Most apps' CMakeLists.txt include a generated `cmake/sources.cmake` next to the
app instead of spelling out its .cpp/.h files by hand. The common-qt and
dotfiles-qt libraries read checked-in inventories directly so they can be
configured without repository helper scripts.

What is generated per app (see APPS below):
  <app>/cmake/sources.cmake   set(<PREFIX>_SOURCES ...)          every src file,
                              set(<PREFIX>_MAIN ...)             main.cpp only
                              set(<PREFIX>_CORE_SOURCES ...)     SOURCES - MAIN
                              set(<PREFIX>_TEST_SUPPORT_...)     tests/support/*
  libs/common-qt/cmake/sources.cmake additionally carries the per-group
                              inventories the split static libraries build from:
                              COMMON_QT_LIB_<GROUP>_SOURCES / _HEADERS.
                              COMMON_QT_HEADERS and COMMON_QT_TEST_SUITES cover
                              the whole library.

The lists are plain file names relative to the app directory, so the existing
target_include_directories()/target_link_libraries() wiring keeps working
unchanged; only the file lists move out of the CMakeLists.

Usage:
    python3 scripts/gen-cmake-sources.py            # write what changed
    python3 scripts/gen-cmake-sources.py --check    # fail if anything is stale
    python3 scripts/gen-cmake-sources.py --app mymedia

For apps using `dotfiles_load_app_sources`, CMake re-runs this script
automatically (CONFIGURE_DEPENDS glob + a configure dependency on the script).
For checked-in inventories, run `make generate-cmake-sources` after source or
header changes and `make check-cmake-sources` to verify them.
"""

import argparse
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent

# prefix: variable stem used in the generated file (matches the old hand-written
#         variable names where there were any).
# support: also inventory tests/support/ (shared test fixtures library).
APPS = {
    "cliphist-gui": {"prefix": "CLIPHIST_GUI", "support": False},
    "dotfiles-qt": {
        "prefix": "DOTFILES_QT",
        "path": "libs/dotfiles-qt",
        "support": False,
        "headers": True,
        "tests": True,
        "manual_inventory": True,
    },
    "everything-search-gui": {"prefix": "EVERYTHING_SEARCH_GUI", "support": False},
    "gitgui": {"prefix": "GITGUI", "support": False},
    "kanata-viewer": {"prefix": "KANATA_VIEWER", "support": False},
    "mymedia": {"prefix": "MYMEDIA", "support": True},
    "osd-overlay": {"prefix": "OSD_OVERLAY", "support": False},
    "pie_menu": {"prefix": "PIE_MENU", "support": False},
    "prompter": {"prefix": "PROMPTER", "support": False},
    "soundboard": {"prefix": "SOUNDBOARD", "support": False},
    "style-debugger": {"prefix": "STYLE_DEBUGGER", "support": False},
    "yek-prompt": {"prefix": "YEK_PROMPT", "support": False},
    "zettelkasten-app": {"prefix": "ZETTELKASTEN", "support": False},
}

COMMON_QT = "libs/common-qt"
SOURCE_SUFFIXES = (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx")
GENERATED_DIR = "src/gen"

# The implementation is split into four static libraries so an app that links
# one group does not relink when a file in another group changes. Public headers
# stay under include/common-qt/ (every app includes <common-qt/...> from there);
# each header belongs to the group its implementation is in.
COMMON_QT_GROUPS = ("core", "ui", "code", "media")
COMMON_QT_SOURCE_GROUPS = {
    "core": "src/core",
    "ui": "src/ui",
    "code": "src/code",
    "media": "src/media",
}

# Headers without an implementation file. A header with a matching .cpp is
# assigned to that source's group automatically.
COMMON_QT_HEADER_ONLY_GROUPS = {
    "core": {
        "api_error",
        "app_config",
        "async_asset_cache",
        "async_task",
        "auto_save_buffer",
        "core",
        "file_mtime_guard",
        "gtest_printers",
        "job_queue",
        "lru_cache",
        "pending_network_tracker",
        "prelude",
        "qt_queued_callable",
        "query_sequence",
    },
    "ui": {
        "async_search_picker_dialog",
        "card_action",
        "design_tokens",
        "entity_list_model",
        "gtest_gui_printers",
        "searchable_item_picker_dialog",
        "search_filter_header",
        "snapshot_undo_command",
        "style_contract",
        "state_history",
        "template_completer",
        "text_popover",
        "ui",
        "widgets",
        "window_chrome",
    },
    "code": {
        "code",
    },
    "media": {
        "file_preview_audio_provider",
        "media",
    },
}


def collect(directory: Path, base: Path) -> list[str]:
    """Source files under `directory`, as paths relative to `base` (the app root).

    `base` must be the app directory the CMake module anchors entries at, so
    an entry is always "src/foo.cpp" or "tests/support/bar.cpp" -- never
    prefixed with the app's own directory name.
    """
    if not directory.is_dir():
        return []
    files = [
        path.relative_to(base).as_posix()
        for path in directory.rglob("*")
        if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES
    ]
    return sorted(files)


def cmake_list(name: str, values: list[str], comment: str) -> str:
    lines = [comment, f"set({name}"]
    lines.extend(f"    {value}" for value in values)
    lines.append(")")
    return "\n".join(lines) + "\n"


def render_app(app: str, spec: dict) -> tuple[Path, str]:
    root = REPO_ROOT / spec.get("path", app)
    prefix = spec["prefix"]
    sources = [
        p for p in collect(root / "src", root) if not p.startswith(GENERATED_DIR + "/")
    ]
    mains = [p for p in sources if Path(p).name == "main.cpp"]
    core = [p for p in sources if p not in mains]

    inventory_note = (
        "# CMake reads this checked-in inventory directly.\n"
        if spec.get("manual_inventory")
        else "# CMake regenerates this inventory during configure.\n"
    )
    blocks = [
        "# Generated by scripts/gen-cmake-sources.py -- do not edit.\n"
        "# Re-run `make generate-cmake-sources` after adding/removing files.\n"
        + inventory_note,
        cmake_list(f"{prefix}_SOURCES", sources, "# Every source under src/."),
        cmake_list(f"{prefix}_MAIN", mains, "# Entry point(s)."),
        cmake_list(
            f"{prefix}_CORE_SOURCES",
            core,
            "# Sources without the entry point: link these into test binaries.",
        ),
    ]
    if spec["support"]:
        support = collect(root / "tests" / "support", root)
        blocks.append(
            cmake_list(
                f"{prefix}_TEST_SUPPORT_SOURCES", support, "# Shared test fixtures."
            )
        )
    if spec.get("headers"):
        headers = collect(root / "include", root)
        blocks.append(cmake_list(f"{prefix}_HEADERS", headers, "# Public headers."))
    if spec.get("tests"):
        suites = sorted(
            path.name for path in (root / "tests").glob("*_test.cpp") if path.is_file()
        )
        blocks.append(
            cmake_list(f"{prefix}_TEST_SUITES", suites, "# CTest suites.")
        )
    return root / "cmake" / "sources.cmake", "\n".join(blocks)


def render_common_qt() -> tuple[Path, str]:
    root = REPO_ROOT / COMMON_QT
    sources_by_group = {
        group: collect(root / directory, root)
        for group, directory in COMMON_QT_SOURCE_GROUPS.items()
    }

    every_source = collect(root / "src", root)
    grouped_sources = {
        source for sources in sources_by_group.values() for source in sources
    }
    stray_sources = sorted(set(every_source) - grouped_sources)
    if stray_sources:
        raise SystemExit(
            "libs/common-qt sources outside core/ui/code/media: "
            + ", ".join(stray_sources)
        )

    group_by_header_stem = {
        Path(source).stem: group
        for group, sources in sources_by_group.items()
        for source in sources
    }
    for group, stems in COMMON_QT_HEADER_ONLY_GROUPS.items():
        for stem in stems:
            if stem in group_by_header_stem:
                raise SystemExit(
                    f"libs/common-qt/{stem}.h is listed twice: "
                    "header-only groups must not repeat an implementation"
                )
            group_by_header_stem[stem] = group

    headers = collect(root / "include", root)
    headers_by_group = {group: [] for group in COMMON_QT_GROUPS}
    unassigned_headers = []
    for header in headers:
        group = group_by_header_stem.get(Path(header).stem)
        if group is None:
            unassigned_headers.append(header)
        else:
            headers_by_group[group].append(header)
    if unassigned_headers:
        raise SystemExit(
            "libs/common-qt headers without a group: " + ", ".join(unassigned_headers)
        )

    sources = sorted(
        source for group in COMMON_QT_GROUPS for source in sources_by_group[group]
    )
    suites = sorted(
        path.name for path in (root / "tests").glob("*_test.cpp") if path.is_file()
    )

    blocks = [
        "# Generated by scripts/gen_sources.py -- do not edit.\n"
        "# Re-run `make generate-sources` after adding/removing files.\n"
        "# CMake reads this checked-in inventory directly.\n"
    ]
    for group in COMMON_QT_GROUPS:
        blocks.append(
            cmake_list(
                f"COMMON_QT_LIB_{group.upper()}_SOURCES",
                sources_by_group[group],
                f"# {group} implementation.",
            )
        )
    for group in COMMON_QT_GROUPS:
        blocks.append(
            cmake_list(
                f"COMMON_QT_LIB_{group.upper()}_HEADERS",
                headers_by_group[group],
                f"# {group} public headers (AUTOMOC input).",
            )
        )
    blocks.append(
        cmake_list("COMMON_QT_SOURCES", sources, "# Every implementation file.")
    )
    blocks.append(cmake_list("COMMON_QT_HEADERS", headers, "# Every public header."))
    blocks.append(
        cmake_list(
            "COMMON_QT_TEST_SUITES",
            suites,
            "# One test binary per tests/<name>.cpp -> target common-qt-<name>.",
        )
    )
    return root / "cmake" / "sources.cmake", "\n".join(blocks)


def write_if_changed(path: Path, content: str, check: bool) -> bool:
    current = path.read_text(encoding="utf-8") if path.exists() else None
    if current == content:
        return False
    if check:
        print(f"stale: {path.relative_to(REPO_ROOT)}", file=sys.stderr)
        return True
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")
    print(f"wrote {path.relative_to(REPO_ROOT)}")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--check", action="store_true", help="fail when a file is stale"
    )
    parser.add_argument("--app", action="append", help="only this app (repeatable)")
    args = parser.parse_args()

    wanted = args.app or list(APPS) + [COMMON_QT, "musicplayer"]
    unknown = [name for name in wanted if name not in APPS and name not in {COMMON_QT, "musicplayer"}]
    if unknown:
        parser.error(f"unknown app(s): {', '.join(unknown)}")

    changed = False
    for name in wanted:
        if name == "musicplayer":
            result = subprocess.run(
                [sys.executable, str(REPO_ROOT / "musicplayer/scripts/gen_sources.py")]
                + (["--check"] if args.check else []),
                check=False,
            )
            if result.returncode:
                return result.returncode
            continue
        path, content = (
            render_common_qt() if name == COMMON_QT else render_app(name, APPS[name])
        )
        changed |= write_if_changed(path, content, args.check)

    if args.check and changed:
        print("Run: make generate-cmake-sources", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
