import importlib.util
import subprocess
import sys
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts/check-safecxx-unsafes.py"
SPEC = importlib.util.spec_from_file_location("check_safecxx_unsafes", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
checker = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = checker
SPEC.loader.exec_module(checker)


def test_inventory_skips_ignored_toolchains_and_build_trees(tmp_path, monkeypatch):
    subprocess.run(["git", "init", "-q"], cwd=tmp_path, check=True)
    (tmp_path / ".gitignore").write_text(
        ".cache/\ninstaller/src/\nbuild/\n", encoding="utf-8"
    )

    cached_header = tmp_path / ".cache/safe-c/lib/clang/24/include/safec.h"
    cached_header.parent.mkdir(parents=True)
    cached_header.write_text("__unsafe __unsafe __unsafe\n", encoding="utf-8")

    ignored_checkout = tmp_path / "installer/src/commonui-installer/app.cpp"
    ignored_checkout.parent.mkdir(parents=True)
    ignored_checkout.write_text("SAFE_CXX_VOUCHED bool f();\n", encoding="utf-8")

    build_source = tmp_path / "build-safecxx/generated.cpp"
    build_source.parent.mkdir(parents=True)
    build_source.write_text("__unsafe\n", encoding="utf-8")

    source = tmp_path / "libs/app.cpp"
    source.parent.mkdir(parents=True)
    source.write_text(
        "SAFE_CXX_VOUCHED bool f();\n__unsafe void g();\n", encoding="utf-8"
    )

    monkeypatch.setattr(checker, "APPS_ROOT", tmp_path)
    monkeypatch.setattr(checker, "REPO_ROOT", tmp_path)

    assert checker.inventory() == {"libs/app.cpp": 2}
