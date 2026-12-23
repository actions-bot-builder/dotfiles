# Contributing to CommonUI

CommonUI is a Qt 6 widget and shared-style library with a PySide6 binding. It is
consumed two ways — as the CMake package `CommonQt::Core`/`UI`/`Code`/`Media`,
and as the `commonui` Python wheel — and both come from this source tree. A fix
that only reaches one of them is half a fix; say which one your change covers.

Linux only, Qt 6.5 or newer (developed against 6.12), CMake 3.20 or newer.
`BUILDING.md` has the package list and the full flag matrix.

For anything larger than a bug fix, open an issue first. The exported target
names and the style property contract are the public API: renaming a target,
removing a property, or changing what a property paints is a breaking change, and
it is much cheaper to agree on it before the PR.

## Build and test

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DCOMMON_QT_BUILD_TESTS=ON -DCOMMON_QT_BUILD_STYLE_PLUGIN=ON
cmake --build build --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
ctest --test-dir build --output-on-failure --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
```

CTest sets `QT_QPA_PLATFORM=offscreen` for every case, so no display or
compositor is needed. A suite that needs a session (the clipboard, a notification
bus, KIO) uses the test doubles in `tests/`; nothing may read or write the real
`~/.config`.

### Snapshots

The pixel suites compare PNGs, so their baselines are tied to one FreeType,
fontconfig and font set (the CI image pins `ttf-dejavu` + `ttf-liberation`). On a
machine with different fonts they fail for reasons that are not your change:

```sh
cmake -S . -B build -DCOMMON_QT_BUILD_TESTS=ON -DCOMMON_QT_BUILD_SNAPSHOT_TESTS=OFF
cmake --build build --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
ctest --test-dir build -LE snapshot
```

Regenerate baselines only when the style really changed, and review every diff:

```sh
COMMONUI_UPDATE_SNAPSHOTS=1 ctest --test-dir build -R common-qt-style-snapshot-test
```

A snapshot change is a visual change: mention it in the PR description so the
reviewer opens the images instead of trusting the diff stat.

## Generated files — never edit by hand

Run the Make targets in this section from `libs/common-qt/`.

| File | Regenerate | Verify |
| --- | --- | --- |
| `API.md` and locally generated `api/<stem>.md` | `make docs` (`scripts/gen_api_docs.py`) | `make check-docs` |
| `cmake/sources.cmake` | `make generate-sources` (`scripts/gen_sources.py`) | `make check-sources` |
| `VERSION` ↔ `pyproject.toml` | `scripts/check_version.py --set X.Y.Z` | `scripts/check_version.py` |

The three checks run in CI's `lint` job on every push; a stale API shard or a
missing source entry fails there rather than in a consumer's build.

Version numbers are not bumped by contributors. Releases are cut automatically
as `v0.0.<run number>`; see `CHANGELOG.md` and `.github/workflows/release.yml`.

## Style rules

This project does not run a formatter, on purpose: match the file you are in
(2-space C++ indentation, one blank line between out-of-line definitions, no
trailing whitespace). Then follow the style contract, which is what the whole
library looks like:

- **A widget carries no stylesheet of its own.** Everything a widget looks like
  lives in `src/ui/style/` (`style_controls`, `style_geometry`, `style_paint`,
  `style_events`, `style_animation`, `theme_store`), compiled once as an OBJECT
  library and shared by the archives and the `qcommonuistyle` plugin. A per-widget
  QSS rule wins over `QProxyStyle` and silently breaks that.
- **Ask through the property contract.** `variant`, `smallButton`/`compact`,
  `commonUiValidation`, `segmentPosition`, `segmentToggleColor`, `variant="panel"`
  and `variant="divider"`, the `splitter*` properties, `resizeGripBottom`. A new
  property joins the contract only when it is registered in `isContractProperty()`
  — and in `isGeometryProperty()` if it changes the size — in
  `src/ui/style/style_animation.cpp`.
- **Colours, radii, heights and type steps come from `themeColor()` and the
  `@token` names** documented in `include/common-qt/theme.h`. No literal hex in a
  painter or a widget.
- **A colour that is data is not a look.** A tag tint, a picked colour, a score
  disc: pass it through `setInstanceColors()` and friends. The widget names the
  colours; the style still paints the radius, hairline, hover lift and ink
  contrast.
- **Split files by responsibility.** The style sources and the app widgets are
  already split (events/actions/models/paint); keep a new feature in the file that
  owns its concern instead of growing one 2000-line widget.

## Tests

A test has to assert behaviour: a contract, an invariant, an edge case, a
regression. Tests that restate a constant, mirror the implementation, or mock
away the thing under test are rejected in review — they cost maintenance and prove
nothing.

- Domain logic and plain QtCore code: GoogleTest or QtTest without a widget.
- Widgets, models, HTTP: QtTest with `TestEnvironment`, `WidgetHarness`,
  `MockHttpServer`, `installModelTester`.
- Painted behaviour: paint it. Grab the widget and compare the pixels against
  `themeColor()` or the property it asked for; that is how a control that fell
  back to `QCommonStyle` gets caught.

Keep everything hermetic: temporary directories, stub servers, no live daemon,
no real clipboard, notification bus or window manager.

## Commits and pull requests

- One logical change per commit, imperative subject under ~72 characters, body
  says *why*. "Fix" is not a body.
- A PR that touches the public API, a property, a snapshot or a generated file
  says so in its description and lists what a consumer must change.
- CI must be green: `lint` (docs/sources/version, clang-tidy on the changed
  files), `test`, `sanitizers`, `python` (bindings + wheel smoke), `consumer`
  (`find_package` only), `gallery` (built against the installed package).

## Licence

Contributions are licensed under GPL-3.0-or-later, the project's licence
(`LICENSE`). Third-party code is listed in `THIRD_PARTY_NOTICES.md`; adding a
dependency with a different licence needs a note there and a mention in the PR.
