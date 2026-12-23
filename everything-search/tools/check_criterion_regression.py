#!/usr/bin/env python3
import argparse
import json
import sys
from pathlib import Path


def point_estimate(document: dict) -> float:
    for key in ("mean", "median"):
        value = document.get(key)
        if isinstance(value, dict) and isinstance(
            value.get("point_estimate"), (int, float)
        ):
            return float(value["point_estimate"])

    raise ValueError("missing mean.point_estimate or median.point_estimate")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Fail when Criterion reports a measured regression above a limit."
    )
    parser.add_argument("--criterion-dir", type=Path, required=True)
    parser.add_argument("--limit-percent", type=float, default=15.0)
    parser.add_argument(
        "--include",
        default="",
        help="Only inspect Criterion result paths containing this text.",
    )
    args = parser.parse_args()

    if args.limit_percent < 0:
        parser.error("--limit-percent must be non-negative")

    patterns = list(args.criterion_dir.rglob("change/estimates.json"))

    if args.include:
        patterns = [path for path in patterns if args.include in str(path)]

    if not patterns:
        print(
            "ERROR: no Criterion change estimates found; run benchmark comparison first.",
            file=sys.stderr,
        )
        return 2

    limit = args.limit_percent / 100.0
    regressions: list[tuple[str, float]] = []
    measured = 0

    for path in sorted(patterns):
        try:
            change = point_estimate(
                json.loads(path.read_text(encoding="utf-8"))
            )
        except (OSError, ValueError, json.JSONDecodeError) as error:
            print(f"ERROR: cannot parse {path}: {error}", file=sys.stderr)
            return 2

        measured += 1
        relative_name = path.relative_to(args.criterion_dir).parent.parent
        percent = change * 100.0

        print(f"{relative_name}: mean change {percent:+.2f}%")

        if change > limit:
            regressions.append((str(relative_name), percent))

    if regressions:
        print(
            f"ERROR: {len(regressions)} benchmark(s) exceeded "
            f"the {args.limit_percent:.2f}% regression limit:",
            file=sys.stderr,
        )
        for name, percent in regressions:
            print(f"  {name}: {percent:+.2f}%", file=sys.stderr)
        return 1

    print(
        f"PASS: {measured} benchmark comparison(s) are within "
        f"{args.limit_percent:.2f}%."
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
