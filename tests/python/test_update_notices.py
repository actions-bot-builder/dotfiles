"""Guard startup update notices on every C++ app that links dotfiles-qt."""

import json
import re
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
SOURCE_SUFFIXES = ("*.cpp", "*.cc", "*.cxx", "*.h", "*.hh", "*.hpp")
IGNORED_PARTS = {"tests", "test", "build", "target", "node_modules", ".build", "dotfiles-apps"}


def production_sources(app_dir: Path):
    for suffix in SOURCE_SUFFIXES:
        for path in sorted(app_dir.rglob(suffix)):
            relative_parts = path.relative_to(app_dir).parts
            if any(
                part in IGNORED_PARTS or part.startswith(("build-", "cmake-build-"))
                for part in relative_parts[:-1]
            ):
                continue
            yield path, path.read_text(encoding="utf-8", errors="replace")


def attaches_update_notice(app_dir: Path) -> bool:
    for path, source in production_sources(app_dir):
        for line in source.splitlines():
            stripped = line.lstrip()
            if stripped.startswith(("//", "/*", "*")):
                continue
            if "DotfilesQt::UpdateNotice::attachTo(" in line:
                return True
    return False


def test_every_cpp_app_linking_dotfiles_qt_attaches_update_notice_and_stamps_release():
    manifest = json.loads((APP_ROOT / "release-components.json").read_text(encoding="utf-8"))
    components = manifest["components"]
    checked = set()

    for component in components:
        if component.get("language") != "cpp" or not component.get("release"):
            continue
        app_dir = APP_ROOT / component["path"]
        cmake_path = app_dir / "CMakeLists.txt"
        if not cmake_path.is_file():
            continue
        cmake = cmake_path.read_text(encoding="utf-8")
        depends_on_dotfiles_qt = "dotfiles-qt" in component.get("depends_on", [])
        links_dotfiles_qt = "dotfiles-qt" in cmake
        if not depends_on_dotfiles_qt and not links_dotfiles_qt:
            continue

        identifier = component["id"]
        checked.add(identifier)
        assert links_dotfiles_qt, f"{identifier} must link dotfiles-qt in its CMakeLists"
        assert depends_on_dotfiles_qt, (
            f"{identifier} links dotfiles-qt but release-components.json does not depend on it"
        )
        assert attaches_update_notice(app_dir), (
            f"{identifier} links dotfiles-qt but never calls DotfilesQt::UpdateNotice::attachTo"
        )
        stamp = re.compile(
            r"dotfiles_version_stamp\s*\([^)]*\bRELEASE_COMPONENT\s+"
            + re.escape(identifier)
            + r"\b",
            re.DOTALL,
        )
        assert stamp.search(cmake), (
            f"{identifier} must stamp its release component with dotfiles_version_stamp"
        )

    expected = {
        component["id"]
        for component in components
        if component.get("language") == "cpp"
        and component.get("release")
        and "dotfiles-qt" in component.get("depends_on", [])
    }
    assert checked == expected
    assert len(checked) >= 12
