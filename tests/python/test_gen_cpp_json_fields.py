import importlib.util
import re
import subprocess
import sys
from pathlib import Path

import pytest
import yaml


APP_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = APP_ROOT / "scripts/gen-cpp-json-fields.py"
SPEC = APP_ROOT / "watchlistd/openapi.yaml"
SPEC_LOADER = importlib.util.spec_from_file_location("gen_cpp_json_fields", SCRIPT)
assert SPEC_LOADER and SPEC_LOADER.loader
generator = importlib.util.module_from_spec(SPEC_LOADER)
# dataclasses resolves the defining module, so it has to be importable by name.
sys.modules[SPEC_LOADER.name] = generator
SPEC_LOADER.loader.exec_module(generator)


def write_spec(path: Path, schemas: dict) -> Path:
    path.write_text(
        yaml.safe_dump({"components": {"schemas": schemas}}, sort_keys=False),
        encoding="utf-8",
    )
    return path


def widget_spec() -> dict:
    return {
        "Widget": {
            "type": "object",
            "properties": {
                "first_air_date": {"type": "string"},
                "cover_url": {"type": "string", "nullable": True},
                "episode_count": {"type": "integer"},
            },
        }
    }


@pytest.mark.parametrize(
    ("property_name", "expected"),
    [
        ("imdb_id", "imdbId"),
        ("first_publish_year", "firstPublishYear"),
        ("id_mal", "idMal"),
        ("tconst", "tconst"),
    ],
)
def test_member_names_are_the_camel_case_form(property_name, expected):
    assert generator.camel_case(property_name) == expected


def test_renders_a_field_per_property(tmp_path):
    spec = write_spec(tmp_path / "spec.yaml", widget_spec())

    text = generator.render(spec, (generator.Model("Widget", "Widget"),))

    assert "template <> struct Fields<Widget> {" in text
    declarations = [
        'field("first_air_date", &Widget::firstAirDate)',
        'field("cover_url", &Widget::coverUrl)',
        'field("episode_count", &Widget::episodeCount)',
    ]
    for declaration in declarations:
        assert declaration in text


def test_renames_and_skips_are_applied(tmp_path):
    spec = write_spec(tmp_path / "spec.yaml", widget_spec())

    model = generator.Model(
        "Widget", "Widget", renames={"cover_url": "coverImage"}, skip=("episode_count",)
    )
    text = generator.render(spec, (model,))

    assert 'field("cover_url", &Widget::coverImage)' in text
    assert "episodeCount" not in text
    assert 'field("first_air_date", &Widget::firstAirDate)' in text


def test_rejects_a_schema_the_spec_does_not_have(tmp_path):
    spec = write_spec(tmp_path / "spec.yaml", widget_spec())

    with pytest.raises(generator.GenerationError, match="not in the spec"):
        generator.render(spec, (generator.Model("Missing", "Missing"),))


@pytest.mark.parametrize(
    ("model", "stale_property"),
    [
        (generator.Model("Widget", "Widget", renames={"poster_url": "posterUrl"}), "poster_url"),
        (generator.Model("Widget", "Widget", skip=("last_seen",)), "last_seen"),
    ],
    ids=["rename", "skip"],
)
def test_rejects_a_stale_rename_or_skip(tmp_path, model, stale_property):
    spec = write_spec(tmp_path / "spec.yaml", widget_spec())

    with pytest.raises(generator.GenerationError, match=f"no property '{stale_property}'"):
        generator.render(spec, (model,))


def test_rejects_two_properties_landing_in_one_member(tmp_path):
    spec = write_spec(
        tmp_path / "spec.yaml",
        {
            "Widget": {
                "type": "object",
                "properties": {"id_mal": {"type": "integer"}, "idMal": {"type": "integer"}},
            }
        },
    )

    with pytest.raises(generator.GenerationError, match="maps idMal twice"):
        generator.render(spec, (generator.Model("Widget", "Widget"),))


def test_rejects_a_schema_without_properties(tmp_path):
    spec = write_spec(tmp_path / "spec.yaml", {"Widget": {"type": "object"}})

    with pytest.raises(generator.GenerationError, match="no properties"):
        generator.render(spec, (generator.Model("Widget", "Widget"),))


@pytest.mark.parametrize("existing", [True, False], ids=["stale", "missing"])
def test_check_fails_when_the_output_is_not_what_the_spec_generates(tmp_path, capsys, existing):
    spec = write_spec(tmp_path / "spec.yaml", widget_spec())
    output = tmp_path / "fields.h"
    if existing:
        output.write_text("// stale\n", encoding="utf-8")
    models = (generator.Model("Widget", "Widget"),)

    status = generator.emit(spec, output, check=True, models=models)

    assert status == 1
    assert "out of date" in capsys.readouterr().err


def test_generation_is_idempotent_and_checkable(tmp_path):
    spec = write_spec(tmp_path / "spec.yaml", widget_spec())
    output = tmp_path / "fields.h"
    models = (generator.Model("Widget", "Widget"),)

    assert generator.emit(spec, output, models=models) == 0
    written = output.read_text(encoding="utf-8")
    assert 'field("episode_count", &Widget::episodeCount)' in written
    assert generator.emit(spec, output, models=models) == 0
    assert output.read_text(encoding="utf-8") == written
    assert generator.emit(spec, output, check=True, models=models) == 0


def test_allof_and_ref_schemas_flatten_properties(tmp_path):
    spec = write_spec(
        tmp_path / "spec.yaml",
        {
            "Base": {"type": "object", "properties": {"id": {"type": "string"}}},
            "Extended": {
                "allOf": [
                    {"$ref": "#/components/schemas/Base"},
                    {"type": "object", "properties": {"extra_name": {"type": "string"}}},
                ]
            },
        },
    )

    text = generator.render(spec, (generator.Model("Extended", "Extended"),))

    assert 'field("id", &Extended::id)' in text
    assert 'field("extra_name", &Extended::extraName)' in text


def test_rejects_cyclic_allof_refs(tmp_path):
    spec = write_spec(
        tmp_path / "spec.yaml",
        {
            "A": {"allOf": [{"$ref": "#/components/schemas/B"}]},
            "B": {"allOf": [{"$ref": "#/components/schemas/A"}]},
        },
    )

    with pytest.raises(generator.GenerationError, match="cyclic allOf"):
        generator.render(spec, (generator.Model("A", "A"),))


def test_x_cpp_extension_discovers_models_and_headers(tmp_path):
    spec = write_spec(
        tmp_path / "spec.yaml",
        {
            "DynamicItem": {
                "type": "object",
                "x-cpp": {
                    "type": "DynamicItem",
                    "header": "core/dynamic.h",
                    "renames": {"raw_name": "displayName"},
                    "skip": ["ignored_field"],
                },
                "properties": {
                    "raw_name": {"type": "string"},
                    "ignored_field": {"type": "string"},
                    "item_count": {"type": "integer"},
                },
            }
        },
    )

    text = generator.render(spec, ())

    assert '#include "core/dynamic.h"' in text
    assert "template <> struct Fields<DynamicItem> {" in text
    assert 'field("raw_name", &DynamicItem::displayName)' in text
    assert 'field("item_count", &DynamicItem::itemCount)' in text
    assert "ignored_field" not in text


def test_committed_header_matches_the_checked_in_spec():
    """The header in the tree is what the checked-in spec generates, from the
    same relative paths the Makefile uses."""
    result = subprocess.run(
        [sys.executable, str(SCRIPT), "--check"],
        cwd=APP_ROOT,
        capture_output=True,
        text=True,
        check=False,
    )

    assert result.returncode == 0, result.stderr


def test_generated_header_uses_a_portable_source_path():
    generated = generator.render(SPEC)

    assert "// Generated by scripts/gen-cpp-json-fields.py from watchlistd/openapi.yaml." in generated
    assert str(SPEC.resolve()) not in generated


def test_every_wire_property_is_mapped_or_deliberately_skipped():
    """No schema field can disappear: it is either in the table or in `skip`."""
    schemas = generator.load_schemas(SPEC)
    for model in generator.MODELS:
        properties = set(generator.schema_properties(model.schema, schemas))
        mapped = {wire for wire, _ in generator.model_fields(model, schemas)}
        assert properties == mapped | set(model.skip)
        assert not mapped & set(model.skip)


def test_media_item_json_fields_matches_spec():
    """MediaItem::jsonFields() stays in sync with openapi.yaml MediaItem."""
    schemas = generator.load_schemas(SPEC)
    spec_properties = set(generator.schema_properties("MediaItem", schemas))
    models_text = (APP_ROOT / "mymedia/src/core/models.h").read_text(encoding="utf-8")
    media_item = re.search(r"\bstruct\s+MediaItem\s*\{", models_text)
    assert media_item is not None
    match = re.search(
        r"static const auto &jsonFields\(\)\s*\{(.*?)\n  \}",
        models_text[media_item.end() :],
        re.DOTALL,
    )
    assert match is not None
    mapped = set(re.findall(r'field\("([^"]+)",\s*&MediaItem::', match.group(1)))
    # These are intentionally handled outside jsonFields(): local_path is
    # resolved from marked folders and derived evaluation is read-only daemon
    # data parsed in MediaItem::fromJsonObject(). The C++ rules test covers the
    # derived parse and confirms it is not sent back in writes.
    separately_handled = {"local_path", "derived"}
    assert mapped | separately_handled == spec_properties
    assert not mapped & separately_handled
    assert "local_path" not in mapped

