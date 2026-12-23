# Style Debugger (C++)

The C++ half of the CommonUI component gallery: every tab is built with the
same native widgets a C++ application links, so it is the visual reference the
PySide6 gallery (`style-debugger-py`) is snapshotted against. This Qt
application and CommonUI are licensed under GPL-3.0-or-later. See
[`../libs/common-qt/LICENSE`](../libs/common-qt/LICENSE) and its
[`THIRD_PARTY_NOTICES.md`](../libs/common-qt/THIRD_PARTY_NOTICES.md) for
third-party assets and notices.

## Build against an installed CommonQt

A standalone checkout of this app directory has no `../cmake` helpers and
defaults to the installed CMake package, so no extra flag is needed:

```sh
cmake -S . -B build -DBUILD_TESTING=ON
cmake --build build --target style-debugger
ctest --test-dir build --output-on-failure
```

Point `CMAKE_PREFIX_PATH` at the CommonQt install prefix when it is not
system-wide. Inside this repository the in-tree library is used instead
(`-DSTYLE_DEBUGGER_USE_INSTALLED_COMMONQT=OFF`, the default there); `make` in
this directory drives the shared repository build and is not required for a
standalone build.

## Snapshot baselines

`style-debugger-gallery-snapshot-test` compares each tab against the PNGs shared
with the PySide6 gallery. The default is `./snapshots/` when the checkout has
it, otherwise `../tests/snapshots/style-debugger` (the repository layout). When
the baselines live elsewhere, configure:

```sh
cmake -S . -B build -DSTYLE_DEBUGGER_SNAPSHOT_DIR=/path/to/snapshots
```

The baselines encode one machine's font rasterization and KF6 rendering; review
image diffs before replacing them, and skip the suite where that rendering is
not comparable.

### Per-item references

A tab compares layouts as much as painters, so a 1% budget is only meaningful
for one control on one canvas. `style-debugger-component-items-snapshot-test`
renders 33 controls (buttons and their relief, text fields, checkbox and radio,
combo, slider, meter, score badge, spin box, scroll bar, tag badge, toast, footer
strip, tab bar, group box) one at a time at a fixed size, writes them to `tests/snapshots/style-debugger/items/`, and gates
them at 1% of pixels. It also writes `items.txt`, the id/width/height manifest
that the QML and Slint ports render to so all three are compared at the same
size.

```sh
QT_QPA_PLATFORM=offscreen ./build/style-debugger-component-items-snapshot-test
QT_QPA_PLATFORM=offscreen STYLE_DEBUGGER_UPDATE_ITEMS=1 \
  ./build/style-debugger-component-items-snapshot-test   # rewrite the references
```

These PNGs are the style's own regression gate as well as the ports' target:
they are committed, so a change in `common-qt`'s painters has to be reviewed as
an image diff here first. The QML port runs them from
`libs/common-qt-qml/tests/item_snapshot_test.py`. The experimental Slint
port reads the same manifest from
`style-debugger-rust-slint/tests/component_items_test.py` on demand, but it
is not part of `make test`.
