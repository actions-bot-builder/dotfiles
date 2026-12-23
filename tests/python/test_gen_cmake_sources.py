import importlib.util
import subprocess
import sys
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts/gen-cmake-sources.py"
SPEC = importlib.util.spec_from_file_location("gen_cmake_sources", SCRIPT)
assert SPEC and SPEC.loader
generator = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = generator
SPEC.loader.exec_module(generator)


def test_render_app_inventories_sources_and_excludes_generated_code(tmp_path, monkeypatch):
    root = tmp_path / "sample"
    for relative in (
        "src/main.cpp",
        "src/core/helper.cpp",
        "src/core/helper.h",
        "src/gen/generated.cpp",
        "tests/support/fixture.cpp",
        "tests/sample_test.cpp",
        "include/sample/app.h",
    ):
        path = root / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("// fixture\n", encoding="utf-8")
    monkeypatch.setattr(generator, "REPO_ROOT", tmp_path)

    path, content = generator.render_app(
        "sample",
        {"prefix": "SAMPLE", "support": True, "headers": True, "tests": True},
    )

    assert path == root / "cmake/sources.cmake"
    assert "set(SAMPLE_SOURCES\n    src/core/helper.cpp\n    src/core/helper.h\n    src/main.cpp\n)" in content
    assert "src/gen/generated.cpp" not in content
    assert "set(SAMPLE_MAIN\n    src/main.cpp\n)" in content
    main_block = content.split("set(SAMPLE_MAIN", 1)[1].split(")", 1)[0]
    core_block = content.split("set(SAMPLE_CORE_SOURCES", 1)[1].split(")", 1)[0]
    assert "src/main.cpp" in main_block
    assert "src/main.cpp" not in core_block
    assert "src/core/helper.cpp" in core_block
    assert "set(SAMPLE_TEST_SUPPORT_SOURCES\n    tests/support/fixture.cpp\n)" in content
    assert "set(SAMPLE_HEADERS\n    include/sample/app.h\n)" in content
    assert "set(SAMPLE_TEST_SUITES\n    sample_test.cpp\n)" in content


def test_checked_in_component_inventories_use_their_own_generators():
    for app in ("libs/common-qt", "musicplayer"):
        result = subprocess.run(
            [sys.executable, str(SCRIPT), "--check", "--app", app],
            cwd=APP_ROOT,
            capture_output=True,
            text=True,
            check=False,
        )
        assert result.returncode == 0, (app, result.stdout, result.stderr)


def test_unknown_app_is_rejected():
    result = subprocess.run(
        [sys.executable, str(SCRIPT), "--check", "--app", "not-an-app"],
        cwd=APP_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )
    assert result.returncode != 0
    assert "unknown app(s): not-an-app" in result.stderr
