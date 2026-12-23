#!/usr/bin/env python3
"""Report which paths fill the warm metadata index.

The warm index (``hdd_index.db``) answers every keystroke from RAM, so its size
is what the app pays in memory. This script reads it read-only and prints what
contributes the entries, biggest first, together with the exclude patterns that
would remove each cluster.

Usage:
    tools/index_breakdown.py                  # report on the configured index
    tools/index_breakdown.py --top 40         # longer lists
    tools/index_breakdown.py --depth 4        # finer subtree rollup
    tools/index_breakdown.py --db /path/to/hdd_index.db

Exclude patterns are matched per path component by the app, so a pattern like
``node_modules`` excludes every directory with that component, while
``.local/share/Steam`` excludes that exact sequence under any root.
"""

from __future__ import annotations

import argparse
import json
import os
import sqlite3
import sys
from collections import defaultdict
from pathlib import Path


# (label, path components that must appear in order, suggested exclude pattern)
# A `None` pattern means the cluster is a configured root rather than a glob.
NOISE = [
    ("Go module cache", ("go", "pkg", "mod"), "go/pkg/mod"),
    ("Wine / Proton prefixes", ("drive_c",), "**/drive_c"),
    ("Steam Proton prefixes", ("steamapps", "compatdata"), "**/steamapps/compatdata"),
    ("Steam workshop content", ("steamapps", "workshop"), "**/steamapps/workshop"),
    ("Steam shader caches", ("steamapps", "shadercache"), "**/shadercache"),
    ("Cargo registry", (".cargo", "registry"), ".cargo/registry"),
    ("Cargo target dirs", ("target", "debug"), "target"),
    ("Browser disk caches", ("Cache_Data",), "**/Cache_Data"),
    ("Electron caches", ("CacheStorage",), "**/CacheStorage"),
    ("Chrome caches", (".config", "google-chrome"), ".config/google-chrome"),
    ("VS Code extensions", (".vscode", "extensions"), ".vscode/extensions"),
    (
        "VS Code Insiders extensions",
        (".vscode-insiders", "extensions"),
        ".vscode-insiders/extensions",
    ),
    ("Python site-packages", ("site-packages",), "site-packages"),
    ("Python venvs", (".venv",), ".venv"),
    ("Python bytecode", ("__pycache__",), "__pycache__"),
    ("npm cache", (".npm", "_cacache"), ".npm/_cacache"),
    ("pnpm store", (".local", "share", "pnpm"), ".local/share/pnpm"),
    ("uv cache", (".local", "share", "uv"), ".local/share/uv"),
    ("Gradle caches", (".gradle", "caches"), ".gradle/caches"),
    ("Maven repository", (".m2", "repository"), ".m2/repository"),
    ("Trash", (".local", "share", "Trash"), "**/.local/share/Trash"),
    ("Snapshotted home copy", (".nosnap",), ".nosnap"),
    ("Node modules trees", ("node_modules",), "node_modules"),
    ("Git metadata", (".git",), ".git"),
]


def human_bytes(count: int) -> str:
    value = float(count)
    for unit in ("B", "KiB", "MiB", "GiB", "TiB"):
        if value < 1024 or unit == "TiB":
            return f"{value:.1f} {unit}" if unit != "B" else f"{int(value)} B"
        value /= 1024
    return f"{value:.1f} TiB"


def config_dir() -> Path:
    return Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config")) / (
        "everything-search"
    )


def read_config() -> dict:
    try:
        return json.loads((config_dir() / "config.json").read_text())
    except (OSError, ValueError):
        return {}


def default_db_path(config: dict) -> Path:
    """Mirror `configured_db_path()`: config override, else XDG data dir."""
    configured = config.get("hdd_index_path") or ""
    if configured:
        return Path(configured) / "hdd_index.db"
    data_dir = Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local" / "share"))
    return data_dir / "everything-search" / "hdd_index.db"


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Report which paths contribute the most entries to the warm index."
    )
    parser.add_argument("--db", type=Path, default=None, help="hdd_index.db path")
    parser.add_argument("--top", type=int, default=25, help="rows per table")
    parser.add_argument(
        "--depth", type=int, default=3, help="path components used for grouping"
    )
    parser.add_argument(
        "--root", default=None, help="only report one root, e.g. /home/testuser"
    )
    parser.add_argument(
        "--exclude",
        action="append",
        default=[],
        metavar="PATH",
        help="simulate an exclude given as literal components, e.g. go/pkg/mod "
        "(repeatable); prints what each removes and what would remain",
    )
    args = parser.parse_args()

    config = read_config()
    db_path = args.db or default_db_path(config)
    if not db_path.is_file():
        print(f"No index at {db_path}", file=sys.stderr)
        return 1

    excluded_patterns = list(config.get("exclude_patterns") or [])
    excluded_prefixes = list(config.get("exclude_path_prefixes") or [])
    hdd_roots = list(config.get("hdd_roots") or [])
    extra_roots = list(config.get("extra_roots") or [])

    # "/a/b/" needles: a C-speed substring test instead of per-component looping.
    needles = [
        (label, "/" + "/".join(parts) + "/", pattern)
        for label, parts, pattern in NOISE
    ]

    connection = sqlite3.connect(f"file:{db_path}?mode=ro", uri=True)
    connection.execute("PRAGMA query_only=ON")
    connection.execute("PRAGMA cache_size=-8192")

    where = "f.deleted = 0"
    params: tuple[str, ...] = ()
    if args.root:
        where += " AND d.root = ?"
        params = (args.root,)

    total_rows = 0
    total_bytes = 0
    roots: dict[str, list[int]] = defaultdict(lambda: [0, 0])
    first_level: dict[str, list[int]] = defaultdict(lambda: [0, 0])
    buckets: dict[str, list[int]] = defaultdict(lambda: [0, 0])
    dirs: dict[str, int] = defaultdict(int)
    extensions: dict[str, int] = defaultdict(int)
    noise: dict[str, list[int]] = defaultdict(lambda: [0, 0])
    noise_dirs: dict[str, set[str]] = defaultdict(set)

    # Directories are stored once and files point at them; the full path is
    # rebuilt here rather than repeated on every row.
    print(f"Reading {db_path} ...", file=sys.stderr)
    cursor = connection.execute(
        "SELECT d.root, (d.path || '/' || f.name), f.size, f.kind"
        f" FROM hdd_files f JOIN hdd_dirs d ON d.id = f.dir_id WHERE {where}",
        params,
    )

    for root, full_path, size, kind in cursor:
        total_rows += 1
        size = size or 0

        entry = roots[root]
        entry[0] += 1
        entry[1] += size

        relative = full_path[len(root) :].lstrip("/")
        components = relative.split("/")
        if components == [""]:
            components = []
        first = "/".join(components[:1]) or full_path
        entry = first_level[f"{root.rstrip('/')}/{first}"]
        entry[0] += 1
        entry[1] += size

        bucket_key = f"{root.rstrip('/')}/{('/'.join(components[: args.depth]) or '')}"
        entry = buckets[bucket_key.rstrip("/")]
        entry[0] += 1
        entry[1] += size

        if kind in (0, 5):  # regular file or hardlink
            total_bytes += size
            parent = full_path.rsplit("/", 1)[0]
            dirs[parent] += 1
            name = full_path.rsplit("/", 1)[-1]
            if "." in name[1:]:
                extensions[name.rsplit(".", 1)[-1].lower()] += 1

        haystack = full_path + "/"
        for label, needle, _pattern in needles:
            if needle in haystack:
                entry = noise[label]
                entry[0] += 1
                entry[1] += size
                noise_dirs[label].add(full_path.rsplit("/", 1)[0])

    def share(count: int) -> str:
        return f"{100.0 * count / total_rows:5.1f}%" if total_rows else "  0.0%"

    def already_excluded(pattern: str | None) -> str:
        if pattern and pattern in excluded_patterns:
            return "   (already excluded)"
        return ""

    print()
    print("=" * 108)
    print(f"Warm index: {total_rows:,} entries, {human_bytes(total_bytes)} of file data")
    print(f"Database:   {db_path} ({human_bytes(db_path.stat().st_size)})")
    if excluded_prefixes:
        print(f"Prefix-excluded: {', '.join(excluded_prefixes)}")
    if extra_roots:
        print(f"Extra roots: {', '.join(extra_roots)}")
    if hdd_roots:
        print(f"HDD roots:   {', '.join(hdd_roots)}")
    if excluded_patterns:
        print(f"Pattern-excluded: {', '.join(excluded_patterns)}")
    print("=" * 108)

    print(f"\n== Entries per root ==\n{'entries':>10}  {'share':>6}  {'size':>10}  path")
    for root, (count, size) in sorted(roots.items(), key=lambda item: -item[1][0]):
        print(f"{count:>10,}  {share(count)}  {human_bytes(size):>10}  {root}")

    print(
        "\n== First-level directories per root =="
        f"\n{'entries':>10}  {'share':>6}  {'size':>10}  path"
    )
    for path, (count, size) in sorted(first_level.items(), key=lambda item: -item[1][0])[
        : args.top
    ]:
        print(f"{count:>10,}  {share(count)}  {human_bytes(size):>10}  {path}")

    print(
        f"\n== Biggest subtrees ({args.depth} components below the root) =="
        f"\n{'entries':>10}  {'share':>6}  {'size':>10}  path"
    )
    for path, (count, size) in sorted(buckets.items(), key=lambda item: -item[1][0])[
        : args.top
    ]:
        print(f"{count:>10,}  {share(count)}  {human_bytes(size):>10}  {path}")

    print(f"\n== Biggest single directories ==\n{'entries':>10}  {'share':>6}  path")
    for directory, count in sorted(dirs.items(), key=lambda item: -item[1])[: args.top]:
        print(f"{count:>10,}  {share(count)}  {directory}")

    print(
        "\n== Known noise (candidates to exclude; findings overlap) =="
        f"\n{'entries':>10}  {'share':>6}  {'size':>10}  {'dirs':>7}  finding -> pattern"
    )
    for label, _parts, pattern in sorted(NOISE, key=lambda item: -noise[item[0]][0]):
        count, size = noise[label]
        if not count:
            continue
        print(
            f"{count:>10,}  {share(count)}  {human_bytes(size):>10}  "
            f"{len(noise_dirs[label]):>7,}  {label} -> {pattern}"
            f"{already_excluded(pattern)}"
        )

    print(
        "\n== Configured roots themselves ==\n"
        "   Entries whose root is one of these; removing the root drops them all."
    )
    suggested_roots = list(extra_roots) + list(hdd_roots)
    for root, (count, size) in sorted(roots.items(), key=lambda item: -item[1][0]):
        if root in suggested_roots or root in {"/tmp", "/dev/shm"}:
            print(f"{count:>10,}  {share(count)}  {human_bytes(size):>10}  {root}")

    print(
        "\n== Most common extensions ==" f"\n{'entries':>10}  {'share':>6}  extension"
    )
    for extension, count in sorted(extensions.items(), key=lambda item: -item[1])[:15]:
        print(f"{count:>10,}  {share(count)}  .{extension}")

    if args.exclude:
        print(
            "\n== Simulated excludes (literal path components) ==\n"
            f"{'entries':>10}  {'share':>6}  {'size':>10}  pattern"
        )
        like_clauses = []
        like_params: list[str] = []
        for pattern in args.exclude:
            needle = "%/" + pattern.strip("/") + "/%"
            count, size = connection.execute(
                "SELECT COUNT(*), COALESCE(SUM(f.size), 0) FROM hdd_files f"
                " JOIN hdd_dirs d ON d.id = f.dir_id"
                f" WHERE {where} AND (d.path || '/' || f.name) LIKE ?",
                params + (needle,),
            ).fetchone()
            print(f"{count:>10,}  {share(count)}  {human_bytes(size):>10}  /{pattern}")
            like_clauses.append("(d.path || '/' || f.name) LIKE ?")
            like_params.append(needle)

        remaining, remaining_size = connection.execute(
            "SELECT COUNT(*), COALESCE(SUM(f.size), 0) FROM hdd_files f"
            " JOIN hdd_dirs d ON d.id = f.dir_id"
            f" WHERE {where} AND NOT ({' OR '.join(like_clauses)})",
            params + tuple(like_params),
        ).fetchone()
        print(
            f"{total_rows - remaining:>10,}  {share(total_rows - remaining)}  "
            f"{'':>10}  combined (overlaps counted once)"
        )
        print(
            f"\n{remaining:,} entries would remain "
            f"({100.0 * remaining / total_rows:.1f}%, {human_bytes(remaining_size)} of file data)"
        )

    connection.close()
    print()
    return 0


if __name__ == "__main__":
    sys.exit(main())
