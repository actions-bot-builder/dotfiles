import importlib.util
import json
import stat
import subprocess
import tomllib
from pathlib import Path

import pytest


APPS_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APPS_ROOT / "scripts" / "license-notices-rust.py"
SPEC = importlib.util.spec_from_file_location("license_notices_rust", SCRIPT)
license_notices = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
SPEC.loader.exec_module(license_notices)


def sample_report():
    return {
        "overview": [],
        "licenses": [
            {
                "name": "MIT License",
                "id": "MIT",
                "first_of_kind": True,
                "text": "Permission is hereby granted <to everyone> & friends.",
                "used_by": [
                    {
                        "crate": {
                            "name": "example-dependency",
                            "version": "1.2.3",
                            "source": "registry+https://github.com/rust-lang/crates.io-index",
                            "repository": "https://example.test/example-dependency",
                        },
                        "path": None,
                    }
                ],
            }
        ],
        "crates": [],
    }


def make_runner(report, *, version="cargo-about 0.9.3\n"):
    commands = []

    def run(command, **kwargs):
        commands.append((command, kwargs))
        if command[-1] == "--version":
            return subprocess.CompletedProcess(command, 0, stdout=version, stderr="")
        report_path = Path(command[command.index("--output-file") + 1])
        report_path.write_text(json.dumps(report), encoding="utf-8")
        return subprocess.CompletedProcess(command, 0, stdout="", stderr="")

    return run, commands


def test_about_config_selects_linux_release_dependencies_and_supported_licenses():
    config = tomllib.loads((APPS_ROOT / "LICENSES/about.toml").read_text(encoding="utf-8"))

    assert config["targets"] == ["x86_64-unknown-linux-gnu"]
    assert config["ignore-dev-dependencies"] is True
    assert config["ignore-build-dependencies"] is False
    assert config["ignore-transitive-dependencies"] is False
    assert "LGPL-3.0-only" in config["accepted"]
    assert "MPL-2.0" in config["accepted"]
    assert config["accepted"].index("GPL-3.0-only") < config["accepted"].index(
        "LicenseRef-Slint-Royalty-free-2.0"
    )


def test_generation_command_is_locked_and_fails_on_unresolved_licenses(tmp_path):
    command = license_notices.generation_command(
        "cargo-about",
        tmp_path / "Cargo.toml",
        tmp_path / "about.toml",
        tmp_path / "licenses.json",
    )

    assert command == [
        "cargo-about",
        "generate",
        "--manifest-path",
        str(tmp_path / "Cargo.toml"),
        "--config",
        str(tmp_path / "about.toml"),
        "--locked",
        "--fail",
        "--format",
        "json",
        "--output-file",
        str(tmp_path / "licenses.json"),
    ]


def test_generation_renders_full_license_and_package_attribution_atomically(tmp_path):
    manifest = tmp_path / "Cargo.toml"
    manifest.write_text("[package]\nname = \"test-app\"\n", encoding="utf-8")
    output = tmp_path / "stage/test-app-license-rust.html"
    runner, commands = make_runner(sample_report())

    result = license_notices.generate_notice_file(
        "test-app",
        manifest,
        output,
        cargo_about="cargo-about-test",
        config_path=APPS_ROOT / "LICENSES/about.toml",
        runner=runner,
    )

    assert result == output.resolve()
    rendered = output.read_text(encoding="utf-8")
    assert "Third-party licenses for test-app" in rendered
    assert "cargo-about 0.9.3" in rendered
    assert "example-dependency 1.2.3" in rendered
    assert "https://example.test/example-dependency" in rendered
    assert "&lt;to everyone&gt; &amp; friends" in rendered
    assert "Permission is hereby granted &lt;to everyone&gt; &amp; friends." in rendered
    assert stat.S_IMODE(output.stat().st_mode) == 0o644
    assert len(commands) == 2
    assert commands[0][0] == ["cargo-about-test", "--version"]
    assert commands[1][1]["cwd"] == manifest.parent


def test_wrong_cargo_about_version_does_not_replace_existing_notice(tmp_path):
    manifest = tmp_path / "Cargo.toml"
    manifest.write_text("[package]\nname = \"test-app\"\n", encoding="utf-8")
    output = tmp_path / "notice.html"
    output.write_text("existing notice\n", encoding="utf-8")
    runner, commands = make_runner(sample_report(), version="cargo-about 0.9.4\n")

    with pytest.raises(ValueError, match="0.9.3 is required"):
        license_notices.generate_notice_file(
            "test-app",
            manifest,
            output,
            config_path=APPS_ROOT / "LICENSES/about.toml",
            runner=runner,
        )

    assert output.read_text(encoding="utf-8") == "existing notice\n"
    assert len(commands) == 1


@pytest.mark.parametrize(
    "report, message",
    [
        ({"licenses": []}, "no dependency license entries"),
        (
            {
                "licenses": [
                    {"name": "MIT", "id": "MIT", "text": "full text", "used_by": []}
                ]
            },
            "no crate attribution",
        ),
    ],
)
def test_incomplete_cargo_about_report_is_rejected_without_writing_output(
    tmp_path, report, message
):
    manifest = tmp_path / "Cargo.toml"
    manifest.write_text("[package]\nname = \"test-app\"\n", encoding="utf-8")
    output = tmp_path / "notice.html"
    runner, _ = make_runner(report)

    with pytest.raises(ValueError, match=message):
        license_notices.generate_notice_file(
            "test-app",
            manifest,
            output,
            config_path=APPS_ROOT / "LICENSES/about.toml",
            runner=runner,
        )

    assert not output.exists()
