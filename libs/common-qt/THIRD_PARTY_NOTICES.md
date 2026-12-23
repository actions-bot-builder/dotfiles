# Third-party notices

CommonUI is licensed under GPL-3.0-or-later. The following assets and build
dependencies keep their own licenses.

## Assets

- `tests/snapshots/fonts/AtkinsonHyperlegibleNext-*.ttf`:
  Atkinson Hyperlegible Next, Copyright (c) 2020 Braille Institute of America,
  Inc. Licensed under the SIL Open Font License 1.1. The full text is in
  `tests/snapshots/fonts/Atkinson-OFL.txt`. The fonts are used only by the
  snapshot suite and are not installed by CMake.
- `icons/fluent_arrow_shuffle*.svg`: Fluent UI System Icons, Copyright (c)
  Microsoft Corporation, MIT License. The license text is in
  `licenses/FluentUI-MIT.txt`.
- The other 24×24 symbolic icons in `icons/` are derived from Google Material
  Design Icons, Copyright (c) Google LLC, Apache License 2.0. The license text
  is in `licenses/Material-Icons-Apache-2.0.txt`.

## Build and runtime dependencies

CommonUI links against Qt 6 and KDE Frameworks 6. Those libraries are not
included in this package; consumers obtain them from their distribution and
must follow their licenses (Qt is available under LGPL-3.0/GPL-3.0/commercial
terms, and individual KDE Frameworks modules carry their own licenses).

PySide6 and Shiboken6 are required only for the optional Python bindings and
are not included in this package.
