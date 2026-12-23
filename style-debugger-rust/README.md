# Style Debugger (Rust / QML)

> **EXPERIMENTAL.** This port is excluded from local aggregate tests
> and CI test plans. It is not a parity gate; the C++ debugger remains the
> reference implementation.

`style-debugger` rebuilt as a Rust + Qt Quick app: this is the working
proof that the `qtbridge` path (Rust backend, QML front end, shared `CommonUi`
module) renders the suite's look. The port is in progress, tab by tab:

| Tab | File | C++ source |
|---|---|---|
| Standard Widgets | `src/qml/StandardWidgetsGallery.qml` | `../style-debugger/src/tabs/standard_widgets_tab.cpp` |
| Views && Delegates | `src/qml/ViewsDelegatesGallery.qml` | `../style-debugger/src/tabs/views_delegates_tab.cpp` |
| Components | `src/qml/CommonComponentsGallery.qml` | `../style-debugger/src/tabs/common_components_tab.cpp` |
| Component Matrix | `src/qml/ComponentMatrixGallery.qml` | `../style-debugger/src/tabs/component_matrix_tab.cpp`, `../style-debugger/src/components/component_catalog.cpp` |
| Dialogs && Toasts | `src/qml/DialogsToastsGallery.qml` | `../style-debugger/src/tabs/dialogs_toasts_tab.cpp` |
| Score Badges && Meters | `src/qml/RatingsMetersGallery.qml` | `../style-debugger/src/tabs/ratings_meters_tab.cpp` |
| Theme && Contrast | `src/qml/ThemeContrastGallery.qml` | `../style-debugger/src/tabs/theme_matrix_tab.cpp` |
| Editor && Syntax | `src/qml/EditorSyntaxGallery.qml` | `../style-debugger/src/tabs/editor_syntax_tab.cpp` |

`src/qml/Main.qml` is the shell: the shared `TabBar`/`TabButton` (pane tabs) and
a `StackLayout` inside the pane. All eight C++ gallery tabs are now represented.
The Components page uses the shared QML controls in the C++ split-pane layout;
the Component Matrix includes all 76 catalog configurations across 61 classes.
The tag-chip palette is shared through the pure-QML `TagStyle` port, and the
editor uses the `Watchers.Native` KSyntaxHighlighting adapter on Qt Quick's
`TextEdit.textDocument`, with the same theme roles as the C++ editor.

The pages import `CommonUi` from `../libs/common-qt-qml`, the same module the
Plasma widgets use, so a change to the shared theme or a control shows up here
without per-app code.
`src/backend.rs` exposes a QML singleton whose `announce()`/`reportError()`
slots drive the status line, standing in for the C++ tab's `statusMessage`
signal.

## Parity limits

The Components page preserves the C++ master/detail, tag editors, resizable
notes, path completion, autosave, status, search/list and inset-panel examples.
The multiline editor displays its configured items and preserves resizing.
The matrix preserves every catalog ID, group, label and note and maps all 76
rows to a CommonUi control or an intentional composite. The popover, scale,
preview, settings and combo-delegate rows instantiate their matching shared
types. The modal examples have buttons so their real popup/dialog behavior can
be tested without appearing in the stable page snapshots. `ErrorDetailsDialog`,
`ShortcutHelpDialog`, `SettingsDialogBase` and `IssuesDialog` have separate
CommonUi dialogs.
The `TableWidget` rows use the shared Quick `Table`'s `hoverRowHighlight` and
`dividerAfterRow` options to demonstrate those behaviors.

Standard Widgets includes QML examples for the LCD readout, date/time editing,
command links and key-sequence capture. `Dial` and `FontComboBox` use their
shared controls. The C++ tab remains the reference for widget-specific details;
`libs/common-qt-qml/README.md` lists each CommonUi component's parity and
evidence.

## Tests

The test suite is retained as development material. The folder's `make test`,
repository aggregate test commands and CI test plans skip it.

`tests/tst_galleries.qml` loads every tab page and asserts it constructs, lays
out and has content, checks all 76 matrix configurations have a mapped sample,
and covers the table's in-cell editing that Views && Delegates relies on.

`tests/snapshot_test.py` renders each page at 1200x1000 offscreen and compares
it with its QML snapshot. Seven tabs also have a corresponding C++ snapshot;
the Component Matrix has no C++ reference image yet. The Component Matrix gets a 1200x1500
QML capture so its SearchBar grammar, help, history and filter examples appear
in a regression image; the standard C++ gallery viewport cuts off at the start
of that section. The standard tabs are compared twice:

- against `tests/snapshots/baselines/<tab>.png`, the committed QML render, with a
  0.5% pixel budget. This is the regression gate: any change to a control or the
  layout fails with the pixel count.
- against the C++ original `tests/snapshots/style-debugger/<tab>.png` for the
  seven tabs with committed C++ references. Cross-language renders differ, so
  each tab has a ceiling in `CEILINGS` recorded from the last review; a tab that
  drifts past it fails. Current measured drift is Dialogs 2.7%, Editor 3.0%,
  Theme 6.7%, Components 8.2%, Ratings 7.4%, Standard 13.7%, and Views 14.5%. Remaining
  differences come from font rasterization, widget metrics and components with
  no direct Qt Quick counterpart; the ceilings keep those differences bounded.

The renderer fails on any QML error it can see, and on a single-colour frame, so
a page that breaks is reported instead of baselined.

## Requirements

- Qt 6.10 or newer with `qtbase`, `qtbase-private` and `qtdeclarative`
  development files (`qtbridge` requirement), plus Kirigami for the shared
  button's themed icons.
- KF6 Syntax Highlighting development files for building `Watchers.Native`,
  and its runtime library wherever `CodeEditor` is used.
- CMake, `pkg-config`, LuaJIT, and TagLib development files to build the shared
  native QML plugin.
- Rust 1.88 or newer and a C++ toolchain; Python 3 for `make build-release` and
  snapshot tooling.

## Build and run

```sh
cargo build
cargo run
```

`make` uses the repository's RAM build directory (`make run`), and `make
install` from this directory (or `make -C style-debugger-rust install` from the
repository root) copies the binary to `~/.local/bin/style-debugger-rust`.

The app loads `src/qml/Main.qml` from the source tree and adds
`../libs/common-qt-qml` as a QML import path. `make run` builds the shared
`Watchers.Native` service plugin and adds its build directory; `make install`
also installs that plugin under `~/.local/lib/qt6/qml` so native-backed shared
controls can resolve it outside the checkout. `make build-release` bundles the
shared QML module together with its `CommonUi.Helpers`, `CommonUi.ThemeBridge`,
and `Watchers.Native` plugins so the standalone runtime resolves the same
native utility and theme APIs.

QML warnings and errors go to stderr, so a headless smoke run is:

```sh
QT_FORCE_STDERR_LOGGING=1 QT_QPA_PLATFORM=offscreen timeout 5 ./target/debug/style-debugger-rust
```

`QT_FORCE_STDERR_LOGGING=1` matters: Qt Quick installs a message handler that
otherwise swallows QML output in this process. Nothing on stderr means every
import resolved and the gallery built its items.
