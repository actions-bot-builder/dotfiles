import json
import sys
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(APP_ROOT / "scripts"))

from tidy_autogen_info import filter_missing_version_stamp_sources


def test_filters_only_missing_generated_version_stamp_sources(tmp_path):
    existing_stamp = tmp_path / "existing_version_stamp.cpp"
    existing_stamp.write_text("// generated\n", encoding="utf-8")
    missing_stamp = tmp_path / "missing_version_stamp.cpp"
    missing_qt_source = tmp_path / "missing_widget.cpp"
    info = tmp_path / "AutogenInfo.json"
    original = {
        "SOURCES": [
            [str(existing_stamp), "MU", None],
            [str(missing_stamp), "MU", None],
            [str(missing_qt_source), "MU", None],
            ["relative_version_stamp.cpp", "MU", None],
        ],
        "OTHER": "kept",
    }
    info.write_text(json.dumps(original), encoding="utf-8")

    assert filter_missing_version_stamp_sources(info) == 1
    updated = json.loads(info.read_text(encoding="utf-8"))
    assert updated["SOURCES"] == [
        [str(existing_stamp), "MU", None],
        [str(missing_qt_source), "MU", None],
        ["relative_version_stamp.cpp", "MU", None],
    ]
    assert updated["OTHER"] == "kept"


def test_leaves_autogen_metadata_unchanged_when_stamp_exists(tmp_path):
    stamp = tmp_path / "build_version_stamp.cpp"
    stamp.write_text("// generated\n", encoding="utf-8")
    info = tmp_path / "AutogenInfo.json"
    original = {"SOURCES": [[str(stamp), "MU", None]]}
    info.write_text(json.dumps(original), encoding="utf-8")
    before = info.read_bytes()

    assert filter_missing_version_stamp_sources(info) == 0
    assert info.read_bytes() == before
