# style-debugger-rust-slint

> **Status: experimental — excluded from the repository parity gates.**
>
> This port is kept as a record of what Slint can and cannot express, not as a
> shipping gallery. It is not a candidate for the shared CommonUI front end and
> receives no further parity work. Its suite runs on demand with
> `make test-style-debugger-slint`; `make test` does not run it. The Wails v3 +
> Svelte 5 gallery in
> `style-debugger-wails` (with the reusable library in
> `libs/common-qt-wails`) is the replacement.
>
> The measurements below are still accurate for the pinned versions, and the
> "Framework limits" section is the evidence behind the decision: Slint has no
> colour arithmetic, no grid-fitted text, and no way to express the C++
> `QProxyStyle` relief without an overlay, so per-control parity needs a
> hand-written painter per widget and still lands above the 1% budget on every
text item.

A Slint counterpart of `style-debugger` (and the QML
`style-debugger-rust`). It shows the same six galleries — standard widgets,
views and delegates, ratings and meters, theme contrast, editor syntax, dialogs
and toasts — built from the repository's DTCG design tokens.

## Tokens

`ui/DesignTokens.slint` is generated, not edited:

```sh
make generate-tokens
```

`libs/design-tokens` resolves `tokens/**/*.tokens.json` and writes a Slint
global beside the C++ header, QML singleton, Python module and Rust constants.
The property names mirror the QML singleton (`DesignTokens.colorSurfaceWindow`
is `Tokens.colorSurfaceWindow` in QML), and colours are emitted as CSS-shaped
`#rrggbbaa` because that is Slint's literal order.

This is the same shape as the `DesignTokens` global produced by the Slint 1.12
Figma plugin's project export, so a design handoff can be compared with, or
substituted for, the generated file without renaming properties in the pages.

## Interaction tests

`tests/interaction_test.rs` drives the pages through Slint's testing backend:
each dialog button must open its own dialog, the tag picker must land under its
trigger, the file menu must open at the pointer, the toast buttons must post
into the stack, and the table must keep its editors closed until a cell is
double-clicked. A snapshot cannot catch a trigger that does nothing, which is
how the dialogs tab shipped broken.

The same tests hold the controls that were painted but inert: the theme slider
must move the score and its label, the contrast picker must recompute the ratio
and flip the AA badge, the tag field must update the preview chip, a page combo
must close on a click away, a click must dismiss a toast, clicking another cell
must close the table's status card, and the tree's root chevron must collapse
the tree without changing the selection. They also pin the standard widget
behaviours: the three radios behave as one `QButtonGroup`, the spin boxes step
from their chevrons (and the disabled one does not), the clear button empties
its field, the selection combo offers the QML gallery's third option, the font
combo redraws the preview in the chosen face, and the standard and views
toolbars report the actions their QML counterparts announce.

Every window is compiled with debug info
(`slint_build::CompilerConfiguration::with_debug_info`) so the tests can find a
control by its accessible label and click it. Kit's build helper compiles one
root per call, so all three windows are re-exported from `ui/roots.slint` and
the debug info is turned on for the whole graph; the cost is a larger binary,
not a different picture.

## Slint Kit

The app and [`slint-kit`](https://slint-kit.dev/) `0.9.0` are licensed under
GPL-3.0-only. Slint's GPL option is version 3 only, so the combined executable
uses the same version-specific terms.

- `build.rs` compiles `ui/roots.slint` through `slint_kit_build`, because that
  helper is what registers the `@kit` import alias. It compiles a single root,
  so `ui/roots.slint` re-exports the application window, the snapshot host and
  the per-item host, and Rust includes the one generated module (`kit-app.rs`)
  in place of the per-root files `slint_build` used to emit.
- `ui/kit-bootstrap.slint` instantiates a zero-size hidden `KitButton` in each
  root. That is what materialises the kit's `KitThemes` and `KitThemeContext`
  globals in the generated window types.
- `src/kit_theme.rs` is the customisation bridge: it copies the shipped
  `KitThemes.dark` (so every nested group stays complete) and replaces its
  semantic colours with the same generated DTCG tokens the C++ style and the
  QML singleton read. `slint_kit::install` and `kit_theme::apply` run before any
  window is shown, in `src/main.rs` and in every test renderer, so the kit and
  the hand-painted pages share one palette instead of the kit's Tailwind one.
  `kit_theme_carries_design_tokens` pins the canvas, accent and ink to the
  tokens and asserts the shipped canvas was actually replaced.

`Button` is the first migrated control. It keeps the QProxyStyle fill, relief
and text, and adds a transparent `KitButton` over them: kit owns pointer and
keyboard activation, focus, disabled handling and the accessible name, while
the recipe makes every fill transparent and the label empty. Two things forced
that composition rather than a plain `KitButton`:

- A kit button paints its own Tailwind relief, which is not the C++ inset
  relief the item references measure; a straight swap took `button/primary`
  from 10.1% to 57.4% and `button/accent` to 98.3%.
- A kit button used as the layout item resists the gallery's stretch-based
  layouts: in the dialogs grid its columns collapsed to the intrinsic width,
  and in the views toolbar it filled the row. Keeping the port's own `Text` as
  the sizing child restores both, and the overlay fills the resolved button.

The remaining controls follow the same pattern: keep the painter that matches
the C++ references, and put the kit primitive over it for behavior, focus and
accessibility. `kit_button_activates_with_space` pins the keyboard activation
that the overlay adds.

## Controls

`ui/components.slint` ports the CommonUi QML controls, which document the C++
`QProxyStyle` painters:

- `Button`: borderless rounded fill, 2px relief bands, `default`/`primary`/
  `success`/`warning`/`danger`/`muted`/`accent`/`flat` variants, compact and
  segmented positions. Behavior, focus and the accessible name come from a
  transparent `KitButton` overlay (see Slint Kit).
- `TextField`: input idle/hover/focus fills, 1px border underline that becomes
  2px accent on focus, invalid tint, optional compact mode, and `clearable` for
  QLineEdit's clear button (a × that empties the field and keeps its gutter
  reserved so the text does not jump).
- `CheckBox` (16px), `RadioButton` (18px, with `managed` for a `QButtonGroup`
  whose owner holds the index), `Slider` (4px rail, ringed handle), and
  `ComboBox` with the combo-card popup (`ComboDropdown`). A page that needs the
  popup inside its own surface - so it is clamped to the page and appears in a
  page snapshot, the way the QML `Popup` does - sets `host-popup` and draws
  `ComboDropdown` at the position `open-requested` reports. Without it the field
  opens the native `PopupWindow`, which is what a standalone control uses.
- `TabBar`/`TabButton`: pane tabs sized to their label, open at the bottom, with
  the selected tab joined to the framed page.
- `GroupBox`, `Card`, `Badge`, `TagBadge`, `ScoreBadge`, `MeterBar`, `SpinBox`
  (editor panel plus two 6x3 chevrons in a 16px column) and `FooterPanel`
  (surface, panel shade, label, divider, panel action).
- `ToastCard` is `InAppToast`: the plain surface with a 4px severity stripe, the
  panel inset shade and the severity glyph. `ErrorToastCard` is the other toast
  variant, `CommonUi::ErrorToast`: a red-washed panel with a danger hairline and
  one wrapped message.
- `ListRow` follows `StandardListItemDelegate`: a 36px row, title in the body
  face over the muted subtitle, a hairline under it and no leading swatch.
- `Table`/`TableHeader`/`TableRow`: the widget table's sections and rows. A
  double click on the title, rating or status cell opens the shared `TextField`
  or `ComboBox` inside that cell; the table owns the edit state (`editing-row`,
  `editing-column`) and reports `cell-edited(row, column, value)`, so a page
  cannot leave an editor open by forgetting to wire it. A line edit commits on
  Enter **and** on a click anywhere else in the table (the widget table's
  focus-out trigger), and any row click closes the open editor, including the
  status cell's combo. The status cell's option card is hosted by the page
  (`status-dropdown-open`, `status-card-*`) rather than drawn in a popup
  window, so it can extend past the last row and is clamped to the page the way
  the QML popup is clamped to its window.
- `TreeRow`: a folder row for a tree pane - 26px tall, indented by its depth, a
  chevron on the branches that opens and closes them, the count and type in the
  caption ink, and the selection fill when current. The views page builds its
  folder tree from these; the QML counterpart is the `ListView` delegate in
  `style-debugger-rust/src/qml/ViewsDelegatesGallery.qml`.
- `SelectionPanel`: the body of `CommonUi::SelectionPopupBox` - heading, compact
  search field, 24px rows with the selection fill and a tick, an optional Clear
  row. `SelectionPanel` is placed at an absolute page coordinate by its page,
  which is how the widget popup lands under the trigger instead of centred.
- `MenuPanel` (context menu rows with an optional divider), `HoverPopover` (a
  card anchored to a point) and `ChromeDialog` (the window chrome framing an
  in-app dialog, with `content-top` for the owner's content).

## Theme and contrast

`ui/pages/ThemeContrastPage.slint` is a live calculator, not a picture. The
slider drives `score` and therefore the "x.x / 10.0" label and the score badge;
the two pickers open a page-level swatch `SelectionPanel` and feed WCAG 2.1
relative luminance, so the sample rectangle, the ratio text and the AA/AAA
badges all follow the chosen pair; and the tag field drives the preview chip
that replaced the inert SAMPLE button. The rest pair is the C++ tab's own green
and white (`QColor(46, 125, 50)`), so its 5.13:1 reading stays exact.

Slint reads a colour's `red`/`green`/`blue` as 0..255 floats, not the 0..1 the
QML side uses, so the page normalises before the sRGB transfer function.
`getTagStyle()`'s FNV-1a hash needs 64-bit integers, which Slint does not have,
so the preview chip shows the live label on one theme tone instead of claiming
to reproduce the C++ palette (the QML gallery makes the same exception).

### Per-item parity

A tab cannot be held to 1%: two ports that lay the same buttons out 40px apart
differ in more pixels than they share. So the painters are measured one control
at a time. `style-debugger/tests/component_items_snapshot_test.cpp` renders
33 controls with the C++ style, one per canvas at a published size, and writes
both the PNGs and `tests/snapshots/style-debugger/items/items.txt`.
`tests/component_items_render.rs` draws the same control at the same size from
`ui/items.slint`, and `tests/component_items_test.py` compares the pairs.

```sh
make -C style-debugger-rust-slint snapshot-items
```

The items cover the button family and its relief, text fields, checkbox and
radio marks, combo, slider, meter, score badge, tab bar, group box, spin box,
vertical scroll bar, tag badge, error toast and the footer strip.

Shape-only items are held to the sampler's 1%: `scrollbar/vertical` lands at
0.2%, `slider/horizontal` at 1.7% and `meter/bar` at 1.7%, the last two at the
ceiling the rounded ends' antialiasing sets. Text items carry a measured
ceiling, because Qt Widgets hints and grid-fits every glyph while Slint's
rasterizer does not: the same 13px font draws "Unchecked" 57px wide in Qt
Widgets and 62px in Slint, which alone is 15% of a checkbox item. Each entry in
`TEXT_HEAVY_CEILINGS` records the measurement it came from; re-measure and
tighten them when an item improves.

### Framework limits

These are properties of the two toolkits, measured here, not gaps in the port.
They are why an item's ceiling is not always zero:

- **Slint has no colour arithmetic.** There is no `mix`, `lighter` or `brighter`
in 1.12's standard library, so a shade the C++ computes (`QColor::lighter(112)`
for the meter face, `pressedShade()` for a pressed fill) has to be a literal or
an overlay - and an overlay is not the same result: `lighter(112)` turns
`#94b4ea` into `#a6caff`, while a 12% white overlay gives `#a1bded`. `MeterBar`
exposes `highlight-color` so a caller with a non-accent fill passes its own
lightened stop instead of inheriting the accent's.
- **Children default to the parent's centre.** A `Rectangle` with no explicit
`x`/`y` is centred in its parent rather than placed at `0,0`, so a painter that
draws from the parent's origin writes `x: 0px; y: 0px` on every layer. This put
the inset-shadow bands across the middle of a surface and centred the meter
chunk before it was fixed.
- **`@children` only works in the root element.** Content declared inside a
nested element is re-parented to the window; in the chrome that landed the page
over the title bar and clipped the title to half its height.
- **`Path` scales its `commands` to the element box.** A 6px chevron drawn in a
16px `Path` is stretched to 16px, so the element has to be the ink's own size.
A flat command has no height to scale, which is why the minimize glyph was a
rule on the centre line: it is a 10x1.6 rectangle now, and the close cross is a
9x9 box.
- **A child with no explicit width fills its parent.** Positioning a badge with
only `x`/`y` stretched it across the whole list row; the pill's width is written
out where it is not inside a layout.
- **Text is not grid-fitted.** Qt Widgets rounds each glyph advance and origin
to the pixel grid; Slint (like Qt Quick) does not. Same font, same size, same
position, different coverage - the reason every text item carries a measured
ceiling instead of the 1% budget.
- **Lengths do not mix with numbers.** `floor()`/`min()` return plain numbers,
so a length arithmetic result is `floor((height - 1px) / 1px / 2) * 1px`.

## Window chrome

`ui/window-chrome.slint` is a port of
`libs/common-qt/src/ui/style/client_window_chrome.cpp`: a frameless window
with a 24px elevated titlebar, 16px icon, centred 11px demi-bold title and three
32x24 control cells. The titlebar drags with `WindowMoveArea`; minimize,
maximize/restore and close are wired to `slint::Window` in `src/main.rs`.

The frame is the component's root, because Slint accepts `@children` only in the
root element (see the limits above). Declaring the application's content inside a frame child moved it
back to the window, where it was centred over the bar and clipped the title to
half its height; the content now sits under `content-top`, the bar's published
height. `tests/snapshot_test.py` photographs the whole window as
`tests/snapshots/baselines/window.png` so a clipped bar or a content area that
starts in the wrong place shows up as an image diff.

The QML counterpart is `CommonUi/ClientWindowChrome.qml`, used by
`style-debugger-rust/src/qml/Main.qml`.

## Build

```sh
make -C style-debugger-rust-slint              # debug binary
make -C style-debugger-rust-slint test         # cargo test + tab and item snapshots
make -C style-debugger-rust-slint snapshot     # tab baselines and C++ tab references (views-delegates: 13.1%)
make -C style-debugger-rust-slint snapshot-items  # one control per canvas vs C++
make -C style-debugger-rust-slint lint         # clippy
```

The Makefile builds into the repository RAM tree when `RAM_BUILD=1` (the
default outside `host-a`), like the other Rust apps.
