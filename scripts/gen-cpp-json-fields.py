#!/usr/bin/env python3
"""Generate the JSON field tables that map the daemon's wire schemas onto the
app's hand-written domain structs.

`openapi.yaml` already names every wire field; the C++ side used to repeat that
list by hand (`result.firstAirDate = api.is_first_air_date_Set() ? ... : QString()`),
which drifts silently whenever the spec gains or renames a field. This emits the
tables once, so a struct is one `fromJson<T>()` call away from its schema, and
`--check` keeps the emitted header in step with the spec: a property the
generator cannot place fails the run instead of being dropped.

The table itself carries no C++ types: `field()` deduces the member's type from
the pointer, so a renamed or missing member is a compile error, not a silently
empty mapping.
"""

from __future__ import annotations

import argparse
import sys
from dataclasses import dataclass, field
from pathlib import Path

import yaml


class GenerationError(RuntimeError):
    """The spec and the generator's model list no longer agree."""


@dataclass(frozen=True)
class Model:
    """One wire schema and the domain struct that receives it."""

    schema: str
    cpp_type: str
    # Wire property -> C++ member, for the few names that are not the camelCase
    # form of the property.
    renames: dict[str, str] = field(default_factory=dict)
    # Wire properties the domain struct deliberately does not carry, because the
    # value is unused on this side. Anything else must have a member.
    skip: tuple[str, ...] = ()


# Schemas whose shape is identical to the domain struct's. Structs that regroup
# or rename wire fields (WatchOrderRecord and its entries, MediaItem and the
# request inputs) stay hand-written: their layout is not the wire's.
MODELS: tuple[Model, ...] = (
    Model("GameSearchResult", "GameSearchResult"),
    Model("BookSearchResult", "BookSearchResult"),
    Model("ImdbSearchResult", "ImdbSearchResult"),
    Model("SeriesGraphSearchResult", "SeriesGraphSearchResult"),
    Model("SeriesGraphShow", "SeriesGraphShow"),
    Model("SeriesGraphEpisode", "SeriesGraphEpisode"),
    Model("SeriesGraphSeason", "SeriesGraphSeason"),
    Model("SeriesGraphSeries", "SeriesGraphSeries"),
    Model("ReadingSearchResult", "AniListMediaSearchResult"),
    Model(
        "AnimeRecommendation",
        "AniListRecommendation",
        renames={"cover_image_url": "coverImageMediumUrl"},
        # The card shows a romanized/English title; the provider's combined one
        # has no member to land in.
        skip=("title",),
    ),
    Model("AiringEpisode", "AniListAiringEpisode"),
    Model("AnimeAiringSchedule", "AniListAiringSchedule", skip=("site_url",)),
    Model("LANPeer", "WatchlistLANPeer", skip=("last_seen",)),
    # failing_since is parsed by Dates::instant (it accepts the millisecond
    # stamps the shared decoder does not), so the poller fills it itself.
    Model("HealthJob", "WatchlistJobHealth", skip=("failing_since",)),
)

# Includes the emitted header needs for the structs above, in include-path form.
HEADER_INCLUDES: tuple[str, ...] = (
    "core/anilistmodels.h",
    "core/models.h",
    "seriesgraph/seriesgraphmodel.h",
)


def camel_case(property_name: str) -> str:
    """`first_publish_year` -> `firstPublishYear`; untouched when already flat."""
    head, *rest = property_name.split("_")
    return head + "".join(part[:1].upper() + part[1:] for part in rest)


def load_schemas(spec_path: Path) -> dict:
    with spec_path.open("r", encoding="utf-8") as stream:
        document = yaml.safe_load(stream)
    try:
        schemas = document["components"]["schemas"]
    except (KeyError, TypeError) as error:
        raise GenerationError(f"{spec_path}: no components/schemas") from error
    if not isinstance(schemas, dict):
        raise GenerationError(f"{spec_path}: components/schemas is not a mapping")
    return schemas


def member_name(property_name: str, rename: dict[str, str]) -> str:
    return rename.get(property_name, camel_case(property_name))


def resolve_schema_ref(ref: str) -> str | None:
    prefix = "#/components/schemas/"
    if ref.startswith(prefix):
        return ref[len(prefix) :]
    return None


def schema_properties(
    schema_name: str, schemas: dict, seen: set[str] | None = None
) -> dict[str, dict]:
    if schema_name not in schemas:
        raise GenerationError(f"schema {schema_name!r} is not in the spec")
    visited = set() if seen is None else set(seen)
    if schema_name in visited:
        raise GenerationError(f"schema {schema_name!r} has a cyclic allOf reference")
    visited.add(schema_name)

    schema = schemas[schema_name]
    if not isinstance(schema, dict):
        raise GenerationError(f"schema {schema_name!r} is not an object")

    merged: dict[str, dict] = {}
    all_of = schema.get("allOf")
    if isinstance(all_of, list):
        for part in all_of:
            if not isinstance(part, dict):
                continue
            ref = part.get("$ref")
            if isinstance(ref, str):
                target = resolve_schema_ref(ref)
                if target is None:
                    raise GenerationError(
                        f"schema {schema_name!r} has unsupported $ref {ref!r}"
                    )
                merged.update(schema_properties(target, schemas, visited))
            part_props = part.get("properties")
            if isinstance(part_props, dict):
                merged.update(part_props)

    own_props = schema.get("properties")
    if isinstance(own_props, dict):
        merged.update(own_props)

    if not merged:
        raise GenerationError(f"schema {schema_name!r} has no properties mapping")
    return merged


def discover_models(
    schemas: dict, base_models: tuple[Model, ...] = MODELS
) -> tuple[tuple[Model, ...], tuple[str, ...]]:
    """Merge static MODELS with schemas annotated with `x-cpp` in the spec."""
    models = list(base_models)
    seen_schemas = {m.schema for m in base_models}
    includes = list(HEADER_INCLUDES) if base_models else []

    for schema_name, schema in schemas.items():
        if not isinstance(schema, dict):
            continue
        meta = schema.get("x-cpp")
        if not isinstance(meta, dict) or schema_name in seen_schemas:
            continue
        cpp_type = meta.get("type")
        if not isinstance(cpp_type, str) or not cpp_type.strip():
            raise GenerationError(
                f"schema {schema_name!r} x-cpp metadata must define a non-empty 'type'"
            )
        header = meta.get("header")
        if isinstance(header, str) and header.strip() and header.strip() not in includes:
            includes.append(header.strip())
        renames = meta.get("renames") or {}
        skip = tuple(meta.get("skip") or ())
        models.append(
            Model(
                schema=schema_name,
                cpp_type=cpp_type.strip(),
                renames=dict(renames),
                skip=skip,
            )
        )
        seen_schemas.add(schema_name)

    return tuple(models), tuple(includes)


def model_fields(model: Model, schemas: dict) -> list[tuple[str, str]]:
    """(wire property, C++ member) pairs, in spec order."""
    properties = list(schema_properties(model.schema, schemas))
    for name in (*model.renames, *model.skip):
        if name not in properties:
            # A stale entry would keep hiding a field the spec renamed.
            raise GenerationError(
                f"schema {model.schema!r} has no property {name!r} "
                f"({', '.join(properties) or 'none'})"
            )

    pairs = [
        (name, member_name(name, model.renames))
        for name in properties
        if name not in model.skip
    ]
    if not pairs:
        raise GenerationError(f"schema {model.schema!r} produced no fields")
    # A rename that collides with a generated name would silently map one member
    # twice, which compiles and returns whichever assignment runs last.
    members = [member for _, member in pairs]
    duplicates = {member for member in members if members.count(member) > 1}
    if duplicates:
        raise GenerationError(
            f"schema {model.schema!r} maps {', '.join(sorted(duplicates))} twice"
        )
    return pairs


def render(
    spec_path: Path,
    models: tuple[Model, ...] | None = None,
    includes: tuple[str, ...] | None = None,
) -> str:
    schemas = load_schemas(spec_path)
    base_models = MODELS if models is None else models
    resolved_models, discovered_includes = discover_models(schemas, base_models)
    resolved_includes = discovered_includes if includes is None else includes
    spec_path = Path(spec_path)
    app_root = Path(__file__).resolve().parents[1]
    try:
        displayed_spec_path = spec_path.resolve().relative_to(app_root).as_posix()
    except ValueError:
        # A caller may generate from an external spec; never bake its local
        # checkout path into a committed header.
        displayed_spec_path = spec_path.name
    lines = [
        "// Generated by scripts/gen-cpp-json-fields.py from"
        f" {displayed_spec_path}.",
        "// Do not edit: run `make generate-cpp-json-fields`."
        " `make check-cpp-json-fields` fails when this file is stale.",
        "#pragma once",
        "",
        "#include <common-qt/json_store.h>",
        "",
    ]
    lines.extend(f'#include "{include}"' for include in resolved_includes)
    lines.extend(["", "namespace CommonUi::JsonMapping {", ""])
    for model in resolved_models:
        pairs = model_fields(model, schemas)
        if model.schema != model.cpp_type:
            lines.append(f"/// {model.schema} (openapi.yaml).")
        lines.extend(
            [
                f"template <> struct Fields<{model.cpp_type}> {{",
                "  static constexpr bool present = true;",
                "  static const auto &get() {",
                "    static const auto fields = std::tuple{",
            ]
        )
        lines.extend(
            f'        field("{wire}", &{model.cpp_type}::{member}),' for wire, member in pairs
        )
        lines.extend(["    };", "    return fields;", "  }", "};", ""])
    lines.extend(["}", ""])
    return "\n".join(lines)


def emit(
    spec_path: Path,
    output_path: Path,
    *,
    check: bool = False,
    models: tuple[Model, ...] | None = None,
) -> int:
    """Write the header, or verify it in `check` mode. Returns a process status."""
    try:
        generated = render(spec_path, models)
    except GenerationError as error:
        print(f"gen-cpp-json-fields: {error}", file=sys.stderr)
        return 1

    current = output_path.read_text(encoding="utf-8") if output_path.exists() else None
    if check:
        if current != generated:
            print(
                f"gen-cpp-json-fields: {output_path} is out of date;"
                " run `make generate-cpp-json-fields`",
                file=sys.stderr,
            )
            return 1
        return 0

    if current == generated:
        return 0
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(generated, encoding="utf-8", newline="\n")
    print(f"Generated {output_path} from {spec_path}")
    return 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    app_root = Path(__file__).resolve().parents[1]
    parser.add_argument("--spec", type=Path, default=app_root / "watchlistd/openapi.yaml")
    parser.add_argument(
        "--output",
        type=Path,
        default=app_root / "mymedia/src/gen/apimodelfields.h",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Fail when the output file is not what the spec would generate.",
    )
    arguments = parser.parse_args(argv)
    return emit(arguments.spec, arguments.output, check=arguments.check)


if __name__ == "__main__":
    sys.exit(main())
