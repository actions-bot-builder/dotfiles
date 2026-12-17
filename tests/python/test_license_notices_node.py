import importlib.util
import json
import stat
import subprocess
import sys
from pathlib import Path

import pytest


APPS_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APPS_ROOT / "scripts" / "license-notices-node.py"
SPEC = importlib.util.spec_from_file_location("license_notices_node", SCRIPT)
license_notices = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
sys.modules[SPEC.name] = license_notices
SPEC.loader.exec_module(license_notices)


MIT_TEXT = """MIT License

Copyright (c) Example Author

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
"""


def make_workspace(tmp_path):
    workspace = tmp_path / "wails-workspace"
    package_dir = workspace / "frontend"
    package_dir.mkdir(parents=True)
    (workspace / "pnpm-workspace.yaml").write_text("packages:\n  - frontend\n", encoding="utf-8")
    (package_dir / "package.json").write_text(
        json.dumps({"name": "sample-frontend", "version": "1.0.0"}), encoding="utf-8"
    )
    return workspace, package_dir


def make_package(
    workspace,
    name,
    version,
    license_value="MIT",
    text=MIT_TEXT,
    license_filename="LICENSE",
):
    safe_name = name.replace("/", "+")
    root = workspace / "node_modules" / ".pnpm" / f"{safe_name}@{version}" / "node_modules" / name
    root.mkdir(parents=True)
    manifest = {"name": name, "version": version, "license": license_value}
    (root / "package.json").write_text(json.dumps(manifest), encoding="utf-8")
    if text is not None:
        (root / license_filename).write_text(text, encoding="utf-8")
    return root


def report_for(*packages):
    groups = {}
    for name, version, license_value, root in packages:
        groups.setdefault(license_value, []).append(
            {
                "name": name,
                "versions": [version],
                "paths": [str(root)],
                "license": license_value,
            }
        )
    return groups


def test_generation_command_is_production_only():
    assert license_notices.generation_command("pnpm") == [
        "pnpm",
        "licenses",
        "list",
        "--json",
        "--prod",
    ]


def test_collect_includes_full_text_and_exact_offline_fallbacks(tmp_path):
    workspace, _ = make_workspace(tmp_path)
    regular = make_package(
        workspace, "example-package", "1.2.3", license_filename="license"
    )
    fallbacks = []
    for name, version in license_notices.MISSING_LICENSES:
        fallbacks.append((name, version, "MIT", make_package(workspace, name, version, text=None)))
    report = report_for(("example-package", "1.2.3", "MIT", regular), *fallbacks)

    licenses = license_notices.collect_licenses(report, workspace_root=workspace)
    rendered = license_notices.render_notice("style-debugger-wails", licenses)

    assert "Permission is hereby granted" in rendered
    assert "Example Author" in rendered
    assert "@wailsio/runtime 3.1.0 (MIT)" in rendered
    assert "is-reference 3.0.3 (MIT)" in rendered
    assert "locate-character 3.0.0 (MIT)" in rendered
    assert "2018-Present Lea Anthony" in rendered
    assert "Copyright (c) Rich Harris" in rendered
    assert "https://github.com/wailsapp/wails/blob/v3.1.0/LICENSE" in rendered
    assert "https://gitlab.com/Rich-Harris/locate-character" in rendered


def test_identical_license_text_is_deduplicated_with_all_attribution(tmp_path):
    workspace, _ = make_workspace(tmp_path)
    first = make_package(workspace, "package-one", "1.0.0", text="Shared legal text")
    second = make_package(workspace, "package-two", "2.0.0", text="Shared legal text")
    licenses = license_notices.collect_licenses(
        report_for(("package-one", "1.0.0", "MIT", first), ("package-two", "2.0.0", "MIT", second)),
        workspace_root=workspace,
    )

    assert len(licenses) == 1
    assert licenses[0].used_by == {
        "package-one 1.0.0 (MIT)",
        "package-two 2.0.0 (MIT)",
    }


def test_unknown_missing_package_license_fails_closed(tmp_path):
    workspace, _ = make_workspace(tmp_path)
    package = make_package(workspace, "unreviewed-package", "9.0.0", text=None)

    with pytest.raises(ValueError, match="ships no root license text"):
        license_notices.collect_licenses(
            report_for(("unreviewed-package", "9.0.0", "MIT", package)),
            workspace_root=workspace,
        )


def test_inconsistent_pnpm_inventory_and_out_of_workspace_paths_fail(tmp_path):
    workspace, _ = make_workspace(tmp_path)
    package = make_package(workspace, "example-package", "1.0.0")
    mismatch = {
        "MIT": [
            {
                "name": "example-package",
                "versions": ["1.0.0", "2.0.0"],
                "paths": [str(package)],
                "license": "MIT",
            }
        ]
    }
    with pytest.raises(ValueError, match="versions and package paths do not match"):
        license_notices.collect_licenses(mismatch, workspace_root=workspace)

    outside = make_package(tmp_path, "external-package", "1.0.0")
    with pytest.raises(ValueError, match="escapes its workspace"):
        license_notices.collect_licenses(
            report_for(("external-package", "1.0.0", "MIT", outside)),
            workspace_root=workspace,
        )


def test_generate_runs_pnpm_offline_and_writes_production_notices(tmp_path):
    workspace, package_dir = make_workspace(tmp_path)
    package = make_package(workspace, "example-package", "1.2.3", text="Complete license text")
    report = report_for(("example-package", "1.2.3", "MIT", package))
    calls = []

    def runner(command, **kwargs):
        calls.append((command, kwargs))
        return subprocess.CompletedProcess(command, 0, stdout=json.dumps(report), stderr="")

    output = tmp_path / "stage" / "notices.html"
    result = license_notices.generate_notice_file(
        "sample-app", package_dir, output, pnpm="pnpm-test", runner=runner
    )

    assert result == output.resolve()
    assert "Complete license text" in output.read_text(encoding="utf-8")
    assert stat.S_IMODE(output.stat().st_mode) == 0o644
    assert calls[0][0] == ["pnpm-test", "licenses", "list", "--json", "--prod"]
    assert calls[0][1]["cwd"] == package_dir.resolve()
    assert calls[0][1]["env"]["npm_config_offline"] == "true"


def test_failed_inventory_preserves_previous_notice(tmp_path):
    _, package_dir = make_workspace(tmp_path)
    output = tmp_path / "notice.html"
    output.write_text("existing notice\n", encoding="utf-8")

    def runner(command, **kwargs):
        return subprocess.CompletedProcess(command, 1, stdout="", stderr="offline inventory failed")

    with pytest.raises(RuntimeError, match="offline inventory failed"):
        license_notices.generate_notice_file("sample-app", package_dir, output, runner=runner)

    assert output.read_text(encoding="utf-8") == "existing notice\n"


def test_missing_license_text_preserves_previous_notice(tmp_path):
    workspace, package_dir = make_workspace(tmp_path)
    package = make_package(workspace, "unreviewed-package", "9.0.0", text=None)
    report = report_for(("unreviewed-package", "9.0.0", "MIT", package))
    output = tmp_path / "notice.html"
    output.write_text("existing notice\n", encoding="utf-8")

    def runner(command, **kwargs):
        return subprocess.CompletedProcess(command, 0, stdout=json.dumps(report), stderr="")

    with pytest.raises(ValueError, match="ships no root license text"):
        license_notices.generate_notice_file(
            "sample-app", package_dir, output, runner=runner
        )

    assert output.read_text(encoding="utf-8") == "existing notice\n"
