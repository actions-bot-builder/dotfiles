import json
import subprocess
import sys
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts/manifest-version.py"


def write_manifest(path: Path) -> None:
    path.write_text(
        json.dumps(
            {
                "components": [
                    {"id": "app", "version": "v0.0.7", "release": True},
                    {"id": "lib", "version": "v0.0.9", "release": False},
                ]
            }
        ),
        encoding="utf-8",
    )


def run_version(manifest: Path, app: str) -> subprocess.CompletedProcess[str]:
    return subprocess.run(
        [sys.executable, str(SCRIPT), "--manifest", str(manifest), "--app", app],
        capture_output=True,
        text=True,
        check=False,
    )


def test_prints_release_component_version(tmp_path):
    manifest = tmp_path / "release-components.json"
    write_manifest(manifest)

    result = run_version(manifest, "app")

    assert result.returncode == 0
    assert result.stdout.strip() == "v0.0.7"


def test_ignores_non_release_components(tmp_path):
    manifest = tmp_path / "release-components.json"
    write_manifest(manifest)

    result = run_version(manifest, "lib")

    assert result.returncode == 0
    assert result.stdout.strip() == ""


def test_missing_manifest_or_component_prints_empty(tmp_path):
    assert run_version(tmp_path / "missing.json", "app").stdout.strip() == ""
    manifest = tmp_path / "release-components.json"
    write_manifest(manifest)
    assert run_version(manifest, "missing").stdout.strip() == ""


def test_component_makefiles_use_the_shared_helper():
    for relative in (
        "watchlistd/Makefile",
        "watchers/Makefile",
        "rclone-go/mytoolbox/Makefile",
        "style-debugger-rust/Makefile",
        "style-debugger-rust-slint/Makefile",
    ):
        makefile = (APP_ROOT / relative).read_text(encoding="utf-8")
        assert "manifest-version.py" in makefile, relative
        assert "import json,sys" not in makefile, relative
