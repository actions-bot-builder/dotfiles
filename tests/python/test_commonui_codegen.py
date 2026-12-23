"""Regression cases for CommonUI's generator inputs and output checks."""
import json
from pathlib import Path
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET


ROOT = Path(__file__).resolve().parents[2]


def run_script(path, *args):
    return subprocess.run([sys.executable, str(path), *map(str, args)],
                          capture_output=True, text=True)


def test_exports_detect_stale_output_and_commented_singletons(tmp_path):
    module = tmp_path / "CommonUi"
    shutil.copytree(ROOT / "libs/common-qt-qml/CommonUi", module)
    scripts = tmp_path / "scripts"
    scripts.mkdir()
    tests = tmp_path / "tests"
    tests.mkdir()
    native = tmp_path / "native"
    native.mkdir()
    script = scripts / "gen_exports.py"
    shutil.copy2(ROOT / "libs/common-qt-qml/scripts/gen_exports.py", script)
    for header in (ROOT / "libs/common-qt-qml/native").glob("*.h"):
        shutil.copy2(header, native)
    (module / "Example.qml").write_text("pragma Singleton // example\nimport QtQml\nQtObject {}\n")
    stale = run_script(script, "--check")
    assert stale.returncode == 1
    assert "qmldir" in stale.stdout
    result = run_script(script)
    assert result.returncode == 0, result.stderr
    assert "singleton Example 1.0 Example.qml" in (module / "qmldir").read_text()
    assert '"Example"' not in (tests / "PublicTypes.js").read_text()
    assert run_script(script, "--check").returncode == 0

    forwarder = module / "NetworkImageCache.qml"
    script.write_text(script.read_text().replace('    "NetworkImageCache": "NativeAssetCache",\n', ''))
    stale = run_script(script, "--check")
    assert stale.returncode == 1
    assert "Remove obsolete generated CommonUi forwarders: NetworkImageCache.qml" in stale.stderr
    assert forwarder.is_file()



def test_bindings_inventory_derives_nested_types_and_filters_optional_adapter(tmp_path):
    bindings = ROOT / "libs/common-qt/bindings"
    for optional in (False, True):
        output = tmp_path / ("minimal.cmake" if optional else "full.cmake")
        flags = ["--without-syntax-highlighting"] if optional else []
        result = run_script(bindings / "binding_inventory.py", bindings / "typesystem_commonui.xml",
                            output, *flags)
        assert not result.returncode, result.stderr
        inventory = output.read_text()
        assert "commonui_inlinecompleter_suggestion" in inventory
        assert "commonui_searchlistcontroller_options" in inventory
        assert ("commonui_syntaxhighlighteradapter" in inventory) != optional
    filtered = ET.parse(tmp_path / "typesystem_commonui.xml")
    assert filtered.find(".//object-type[@name='SyntaxHighlighterAdapter']") is None


def test_style_generator_validates_explicit_enum_values_metric_members_and_font_steps(tmp_path):
    common = ROOT / "libs/common-qt"
    root = tmp_path / "libs/common-qt"
    copies = ("scripts/gen_style_contract.py", "style-contract.json",
              "include/common-qt/style_contract.h", "include/common-qt/theme.h")
    for relative in copies:
        target = root / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(common / relative, target)
    qml = tmp_path / "libs/common-qt-qml/CommonUi/ThemeTypeScale.js"
    qml.parent.mkdir(parents=True)
    (root / "bindings").mkdir()
    (root / "src/ui/style").mkdir(parents=True)
    header = root / "include/common-qt/style_contract.h"
    header.write_text(header.read_text().replace("  Panel,", "  Panel = 0, // stable"))
    script = root / "scripts/gen_style_contract.py"
    result = run_script(script)
    assert result.returncode == 0, result.stderr
    assert run_script(script, "--check").returncode == 0
    assert "var minimumPx = 9" in qml.read_text()
    assert "var Xxs = -3" in qml.read_text()
    contract = root / "style-contract.json"
    original = contract.read_text()
    data = json.loads(original)
    data["typography"]["steps"][0]["delta"] = -4
    contract.write_text(json.dumps(data))
    stale = run_script(script, "--check")
    assert stale.returncode == 1
    assert "ThemeTypeScale.js" in stale.stdout
    assert run_script(script).returncode == 0, result.stderr
    assert "var Xxs = -4" in qml.read_text()
    data["typography"]["steps"][0]["member"] = "Unknown"
    contract.write_text(json.dumps(data))
    assert "FontScale members" in run_script(script).stderr
    contract.write_text(original.replace('"baseFontPx"', '"unknownField"'))
    assert "unknown ThemeConfig fields" in run_script(script).stderr


def test_snapshot_inventory_detects_missing_and_duplicate_cases(tmp_path, monkeypatch):
    tests = ROOT / "libs/common-qt-qml/tests"
    monkeypatch.syspath_prepend(str(tests))
    from snapshot_inventory import snapshot_inventory
    import pytest

    manifest = tmp_path / "items.txt"
    fixture = tmp_path / "ItemFixture.qml"
    manifest.write_text("button/changed 80 24\n")
    fixture.write_text('visible: root.itemId === "button/changed"\n')
    assert snapshot_inventory(manifest, fixture) == {"button/changed": (80, 24)}
    fixture.write_text(fixture.read_text() * 2)
    with pytest.raises(ValueError, match="duplicate.*button/changed"):
        snapshot_inventory(manifest, fixture)
    fixture.write_text("")
    with pytest.raises(ValueError, match="missing.*button/changed"):
        snapshot_inventory(manifest, fixture)
