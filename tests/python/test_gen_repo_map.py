import csv
import importlib.util
import io
import sys
from pathlib import Path


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts/gen-repo-map.py"
SPEC = importlib.util.spec_from_file_location("gen_repo_map", SCRIPT)
assert SPEC and SPEC.loader
generator = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = generator
SPEC.loader.exec_module(generator)


def test_render_escapes_quotes_in_tsv_fields():
    purpose = (
        'Mock wl-copy: drains stdin and honours ES_MOCK_WLCOPY_FAIL so tests can '
        'cover the "copied nothing" path without a compositor.'
    )

    rendered = generator.render(
        [("everything-search-gui/tests/mock-bin/wl-copy", 16, purpose)]
    )

    assert (
        'everything-search-gui/tests/mock-bin/wl-copy\t16\t"Mock wl-copy: drains stdin '
        'and honours ES_MOCK_WLCOPY_FAIL so tests can cover the ""copied nothing"" '
        'path without a compositor."\n'
    ) in rendered
    assert list(csv.reader(io.StringIO(rendered), delimiter="\t", strict=True)) == [
        ["# path", "loc", "purpose"],
        ["everything-search-gui/tests/mock-bin/wl-copy", "16", purpose],
    ]


def test_render_does_not_add_a_trailing_tab_for_an_empty_purpose():
    assert generator.render([("plain-file", 2, "")]) == "# path\tloc\tpurpose\nplain-file\t2\n"


def test_go_leading_comment_skips_build_constraints():
    lines = [
        "//go:build linux",
        "",
        "// Linux file identity checks for journal scan validity.",
        "",
        "package watchlist",
    ]
    assert (
        generator.leading_comment(lines, "//", skip=("//go:", "// +build"))
        == "Linux file identity checks for journal scan validity."
    )


def test_cpp_source_purpose_skips_spdx_license_block():
    text = (
        "/*\n"
        "    SPDX-FileCopyrightText: 2026 CommonUI contributors\n"
        "    SPDX-License-Identifier: GPL-3.0-or-later\n"
        "*/\n"
        "#pragma once\n"
        "// Pinned thumbnail layout calculation.\n"
        "namespace PinnedThumbnail {}\n"
    )
    assert generator.cpp_source_purpose(text, "thumbnaillayout") == (
        "Pinned thumbnail layout calculation."
    )


def test_header_purpose_strips_brief_marker():
    text = (
        "// SPDX-License-Identifier: GPL-3.0-or-later\n"
        "#pragma once\n"
        "/**\n"
        " * @brief Dialog that manages saved settings.\n"
        " */\n"
        "class SettingsDialog {};\n"
    )
    assert generator.header_purpose(text, "settingsdialog") == (
        "Dialog that manages saved settings."
    )
