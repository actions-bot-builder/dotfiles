import importlib.util
import json
import os
import stat
import subprocess
import sys
from pathlib import Path

import pytest


APPS_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APPS_ROOT / "scripts" / "license-notices-go.py"
SPEC = importlib.util.spec_from_file_location("license_notices_go", SCRIPT)
license_notices = importlib.util.module_from_spec(SPEC)
assert SPEC.loader is not None
sys.modules[SPEC.name] = license_notices
SPEC.loader.exec_module(license_notices)


def package_record(import_path, directory, *, standard=False, module=None):
    result = {"ImportPath": import_path, "Dir": str(directory), "Standard": standard}
    if module is not None:
        result["Module"] = module
    return result


def test_generation_command_matches_packages_tags_and_readonly_mode(tmp_path):
    command = license_notices.generation_command(
        "go", ["./cmd/app", "./internal/worker"], ["production", "linux", "production"]
    )

    assert command == [
        "go",
        "list",
        "-mod=readonly",
        "-deps",
        "-json",
        "-tags",
        "linux,production",
        "./cmd/app",
        "./internal/worker",
    ]


def test_json_stream_parser_handles_concatenated_objects_and_rejects_bad_records():
    records = license_notices._decode_package_stream(
        '{"ImportPath":"fmt"}\n {"ImportPath":"net/http"}\n'
    )
    assert [record["ImportPath"] for record in records] == ["fmt", "net/http"]

    with pytest.raises(ValueError, match="invalid package JSON"):
        license_notices._decode_package_stream('{"ImportPath":"fmt"}\nnot-json')
    with pytest.raises(ValueError, match="package error"):
        license_notices._decode_package_stream(
            json.dumps({"ImportPath": "bad/pkg", "Error": {"Err": "no source"}})
        )


def test_collect_licenses_uses_linked_modules_stdlib_and_vendored_stdlib(tmp_path):
    goroot = tmp_path / "goroot"
    goroot.mkdir()
    (goroot / "LICENSE").write_text("Go standard library license <text>\n", encoding="utf-8")
    stdlib_dir = goroot / "src" / "fmt"
    stdlib_dir.mkdir(parents=True)
    vendor_dir = goroot / "src" / "vendor" / "golang.org" / "x" / "net"
    vendor_dir.mkdir(parents=True)
    (vendor_dir / "http2").mkdir()
    (vendor_dir / "LICENSE").write_text("Go vendored net license", encoding="utf-8")
    module_dir = tmp_path / "modules" / "example.com" / "dependency"
    module_dir.mkdir(parents=True)
    (module_dir / "LICENSE").write_text("External license <terms>", encoding="utf-8")
    first_party_dir = tmp_path / "repo" / "go-common"
    first_party_dir.mkdir(parents=True)
    first_party_license = tmp_path / "repo" / "Apache-2.0.txt"
    first_party_license.write_text("First-party Apache terms", encoding="utf-8")
    adapter_dir = tmp_path / "modules" / "github.com" / "go-llsqlite" / "adapter"
    adapter_dir.mkdir(parents=True)
    (adapter_dir / "LICENSE").write_text("Adapter packaged MPL license text", encoding="utf-8")

    records = [
        package_record("fmt", stdlib_dir, standard=True),
        package_record(
            "vendor/golang.org/x/net/http2",
            vendor_dir / "http2",
            standard=True,
        ),
        package_record(
            "example.com/dependency/api",
            module_dir / "api",
            module={"Path": "example.com/dependency", "Version": "v1.2.3", "Dir": str(module_dir)},
        ),
        package_record(
            "github.com/actions-bot-builder/dotfiles/libs/go-common/paths",
            first_party_dir / "paths",
            module={
                "Path": "github.com/actions-bot-builder/dotfiles/libs/go-common",
                "Main": True,
                "Dir": str(first_party_dir),
            },
        ),
        package_record(
            "github.com/go-llsqlite/adapter",
            adapter_dir,
            module={
                "Path": "github.com/go-llsqlite/adapter",
                "Version": "v0.2.0",
                "Dir": str(adapter_dir),
            },
        ),
    ]

    licenses = license_notices.collect_licenses(
        records,
        goroot=goroot,
        go_version="go1.27.3",
        first_party_license=first_party_license,
    )
    rendered = license_notices.render_notice("sample-app", "go1.27.3", licenses)

    assert "Go standard library license &lt;text&gt;" in rendered
    assert "Go vendored net license" in rendered
    assert "External license &lt;terms&gt;" in rendered
    assert "example.com/dependency v1.2.3" in rendered
    assert "First-party Apache terms" in rendered
    assert "github.com/actions-bot-builder/dotfiles/libs/go-common local module" in rendered
    assert "Adapter packaged MPL license text" in rendered
    assert "github.com/go-llsqlite/adapter v0.2.0" in rendered
    assert "MPL-2.0 (vendored upstream license)" not in rendered
    assert "Go 1.27.3 standard library (2 linked packages)" in rendered


def test_collect_licenses_reads_arch_packaged_standard_library_license(tmp_path, monkeypatch):
    goroot = tmp_path / "goroot"
    stdlib_dir = goroot / "src" / "fmt"
    stdlib_dir.mkdir(parents=True)
    packaged_license = tmp_path / "usr" / "share" / "licenses" / "go" / "LICENSE"
    packaged_license.parent.mkdir(parents=True)
    packaged_license.write_text("Packaged Go standard library license", encoding="utf-8")
    monkeypatch.setattr(license_notices, "_GO_LICENSE_FALLBACKS", (packaged_license,))

    licenses = license_notices.collect_licenses(
        [package_record("fmt", stdlib_dir, standard=True)],
        goroot=goroot,
        go_version="go1.27.5",
    )

    standard_library = next(
        entry for entry in licenses if entry.title == "Go standard library LICENSE"
    )
    assert standard_library.text == "Packaged Go standard library license"
    assert standard_library.used_by == {"Go 1.27.5 standard library (1 linked packages)"}


def test_standard_library_license_still_fails_closed_when_missing(tmp_path, monkeypatch):
    goroot = tmp_path / "goroot"
    stdlib_dir = goroot / "src" / "fmt"
    stdlib_dir.mkdir(parents=True)
    missing_fallback = tmp_path / "missing" / "LICENSE"
    monkeypatch.setattr(license_notices, "_GO_LICENSE_FALLBACKS", (missing_fallback,))

    with pytest.raises(ValueError, match="Go standard library license is missing"):
        license_notices.collect_licenses(
            [package_record("fmt", stdlib_dir, standard=True)],
            goroot=goroot,
            go_version="go1.27.5",
        )


def test_unknown_missing_go_license_fails_closed(tmp_path):
    package_dir = tmp_path / "example-missing-license"
    package_dir.mkdir()
    records = [
        package_record(
            "example.com/unlicensed",
            package_dir / "pkg",
            module={"Path": "example.com/unlicensed", "Version": "v2.0.0", "Dir": str(package_dir)},
        )
    ]

    with pytest.raises(ValueError, match="has no root license or notice text"):
        license_notices.collect_licenses(records, goroot=Path("/tmp/goroot"), go_version="go1.27")


def test_adapter_without_packaged_license_fails_closed_even_at_known_version(tmp_path):
    module_dir = tmp_path / "adapter"
    module_dir.mkdir()
    record = package_record(
        "github.com/go-llsqlite/adapter",
        module_dir,
        module={
            "Path": "github.com/go-llsqlite/adapter",
            "Version": "v0.2.0",
            "Dir": str(module_dir),
        },
    )

    with pytest.raises(ValueError, match="has no root license or notice text"):
        license_notices.collect_licenses([record], goroot=tmp_path / "goroot", go_version="go1.27")


def test_generation_sets_offline_environment_and_writes_atomically(tmp_path, monkeypatch):
    monkeypatch.setenv("GOTOOLCHAIN", "auto")
    module_dir = tmp_path / "module"
    module_dir.mkdir()
    (module_dir / "go.mod").write_text("module github.com/example/sample\n", encoding="utf-8")
    goroot = tmp_path / "goroot"
    (goroot / "LICENSE").parent.mkdir(parents=True)
    (goroot / "LICENSE").write_text("Go license text", encoding="utf-8")
    app_dir = module_dir / "app"
    app_dir.mkdir()
    project_license = tmp_path / "Apache-2.0.txt"
    project_license.write_text("Project license text", encoding="utf-8")
    package_json = json.dumps(
        package_record(
            "github.com/example/sample",
            app_dir,
            module={"Path": "github.com/example/sample", "Main": True, "Dir": str(module_dir)},
        )
    )
    stdlib_json = json.dumps(package_record("fmt", goroot / "src" / "fmt", standard=True))
    calls = []

    def runner(command, **kwargs):
        calls.append((command, kwargs))
        if command[1] == "list":
            return subprocess.CompletedProcess(command, 0, stdout=package_json + "\n" + stdlib_json, stderr="")
        if command[1:3] == ["env", "GOROOT"]:
            return subprocess.CompletedProcess(command, 0, stdout=f"{goroot}\n", stderr="")
        if command[1] == "version":
            return subprocess.CompletedProcess(command, 0, stdout="go version go1.27.3 linux/amd64\n", stderr="")
        raise AssertionError(f"unexpected command: {command}")

    output = tmp_path / "stage" / "notices.html"
    result = license_notices.generate_notice_file(
        "sample-app",
        module_dir,
        ["."],
        output,
        tags=["production"],
        goos="linux",
        goarch="amd64",
        cgo_enabled=False,
        first_party_license=project_license,
        runner=runner,
    )

    assert result == output.resolve()
    assert "Project license text" in output.read_text(encoding="utf-8")
    assert stat.S_IMODE(output.stat().st_mode) == 0o644
    assert calls[0][0] == ["go", "list", "-mod=readonly", "-deps", "-json", "-tags", "production", "."]
    environment = calls[0][1]["env"]
    assert environment["GOPROXY"] == "off"
    assert environment.get("GOSUMDB") == os.environ.get("GOSUMDB")
    assert environment["GOTOOLCHAIN"] == "auto"
    assert environment["GOOS"] == "linux"
    assert environment["GOARCH"] == "amd64"
    assert environment["CGO_ENABLED"] == "0"
    assert calls[0][1]["cwd"] == module_dir.resolve()


def test_generation_failure_does_not_replace_existing_notice(tmp_path):
    module_dir = tmp_path / "module"
    module_dir.mkdir()
    (module_dir / "go.mod").write_text("module example.com/app\n", encoding="utf-8")
    output = tmp_path / "notice.html"
    output.write_text("preserve this notice\n", encoding="utf-8")

    def runner(command, **kwargs):
        if command[1] == "list":
            missing = tmp_path / "missing"
            missing.mkdir()
            bad = package_record(
                "example.com/missing-license",
                missing,
                module={"Path": "example.com/missing-license", "Version": "v1.0.0", "Dir": str(missing)},
            )
            return subprocess.CompletedProcess(command, 0, stdout=json.dumps(bad), stderr="")
        if command[1:3] == ["env", "GOROOT"]:
            return subprocess.CompletedProcess(command, 0, stdout=f"{tmp_path / 'goroot'}\n", stderr="")
        if command[1] == "version":
            return subprocess.CompletedProcess(command, 0, stdout="go version go1.27.3 linux/amd64\n", stderr="")
        raise AssertionError(f"unexpected command: {command}")

    with pytest.raises(ValueError, match="has no root license or notice text"):
        license_notices.generate_notice_file(
            "sample-app", module_dir, ["."], output, runner=runner
        )

    assert output.read_text(encoding="utf-8") == "preserve this notice\n"
