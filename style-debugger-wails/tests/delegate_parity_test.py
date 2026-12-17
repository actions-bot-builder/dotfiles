#!/usr/bin/env python3
"""Pin the Svelte table delegate to the pixels the C++ style paints.

`views-delegates.png` draws the "Editable table cells" table through
`CommonUi::ComboBoxDelegate`: the status column is a filled `#29364d` cell edge
to edge, full row height, with no input underline. This test reads those
expected values from the C++ reference and asserts the Wails `table-combo`
baseline uses the same colours and geometry, so a style regression cannot pass
just because both sides of the Wails baseline changed together.

    python3 apps/style-debugger-wails/tests/delegate_parity_test.py
"""

from __future__ import annotations

import sys

from PySide6.QtGui import QImage

from snapshot_support import APP_ROOT

REFERENCE = APP_ROOT / "tests" / "snapshots" / "style-debugger" / "views-delegates.png"
BASELINE = APP_ROOT / "tests" / "snapshots" / "style-debugger-wails" / "table-combo.png"

FILL = (41, 54, 77)  # semantic.color.surface.combo-popup
HEADER = (42, 52, 68)  # component.table.header-bg
BODY = (22, 26, 34)  # semantic.color.surface.default


def rgb(image: QImage, x: int, y: int) -> tuple[int, int, int]:
    color = image.pixelColor(x, y)
    return color.red(), color.green(), color.blue()


def color_box(image: QImage, color: tuple[int, int, int], area: tuple[int, int, int, int]):
    left, top, right, bottom = area
    points = [
        (x, y)
        for y in range(top, bottom)
        for x in range(left, right)
        if rgb(image, x, y) == color
    ]
    if not points:
        return None
    xs = [point[0] for point in points]
    ys = [point[1] for point in points]
    return min(xs), min(ys), max(xs), max(ys)


def bands(image: QImage, color: tuple[int, int, int]):
    """Rows holding a wide run of `color`, grouped into contiguous cells."""
    wide_rows = []
    for y in range(50, image.height()):
        count = sum(1 for x in range(0, image.width()) if rgb(image, x, y) == color)
        if count > 50:
            wide_rows.append(y)
    groups: list[list[int]] = []
    for y in wide_rows:
        if groups and y == groups[-1][-1] + 1:
            groups[-1].append(y)
        else:
            groups.append([y])
    return groups


def main() -> int:
    reference = QImage(str(REFERENCE))
    baseline = QImage(str(BASELINE))
    if reference.isNull() or baseline.isNull():
        print("missing reference or baseline image", file=sys.stderr)
        return 1

    failures: list[str] = []

    # Expected values are sampled from the C++ screenshot, not hard-coded.
    ref_fill = rgb(reference, 1150, 580)
    ref_header = rgb(reference, 800, 550)
    ref_body = rgb(reference, 900, 600)
    if ref_fill != FILL or ref_header != HEADER or ref_body != BODY:
        failures.append(
            f"reference probes moved: fill={ref_fill} header={ref_header} body={ref_body}"
        )

    table = color_box(baseline, ref_header, (0, 40, baseline.width(), 100))
    if table is None:
        print("no table header found in table-combo baseline", file=sys.stderr)
        return 1
    table_left, table_top, table_right, _ = table
    if rgb(baseline, table_left + 280, table_top + 40) != ref_body:
        failures.append("table body does not use the reference row surface")

    cells = bands(baseline, ref_fill)
    if len(cells) != 3:
        failures.append(f"expected 3 filled status cells, found {len(cells)}")
    if cells:
        first = cells[0]
        middle = (first[0] + first[-1]) // 2
        filled = next(
            (
                x
                for x in range(table_right, table_left, -1)
                if rgb(baseline, x, middle) == ref_fill
            ),
            None,
        )
        if filled is None:
            failures.append("status cells are not filled with the reference combo surface")
        elif rgb(baseline, filled, middle) != ref_fill:
            failures.append("status cell fill does not match the reference")
    for index, cell in enumerate(cells):
        top, bottom = cell[0], cell[-1]
        height = bottom - top + 1
        xs = [
            x
            for y in range(top, bottom + 1)
            for x in range(table_right - 260, table_right + 1)
            if rgb(baseline, x, y) == ref_fill
        ]
        if not xs:
            failures.append(f"row {index}: no fill run found")
            continue
        if height < 24:
            failures.append(f"row {index}: fill only {height}px tall")
        if table_right - max(xs) > 4:
            failures.append(
                f"row {index}: fill ends {table_right - max(xs)}px before the table edge"
            )
        # The Qt delegate paints no input underline; a bright accent bar would
        # sit in the bottom rows of the cell.
        bright = [
            rgb(baseline, x, y)
            for y in range(max(top, bottom - 2), bottom + 1)
            for x in range(min(xs) + 10, max(xs) - 10)
            if rgb(baseline, x, y)[0] > 80
        ]
        if bright:
            failures.append(f"row {index}: found {len(bright)} accent underline pixels")

    if failures:
        for failure in failures:
            print(f"FAIL {failure}", file=sys.stderr)
        return 1
    print(
        f"table delegate matches the C++ reference: fill {ref_fill}, "
        f"header {ref_header}, body {ref_body}, {len(cells)} cells"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
