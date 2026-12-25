# Style Debugger (Wails v3.2.0 FluidUI + Constructor)

Pure-Go GPU-rendered port of `style-debugger-wails` using Wails v3.2.0 FluidUI
and Constructor, with zero HTML, CSS, JavaScript, or webview overhead.

## Design tokens

Tokens are generated from `libs/design-tokens` via `designtokens` (run from repo
root with `./scripts/gen-design-tokens.sh`, or `make tokens` inside this folder):

- `views/themes/kanagawa-wave.theme.json`: Constructor / `skins.ParseTheme` theme file.
- `internal/tokens/design_tokens.go`: typed Go constants (`color.NRGBA`, hex strings,
  spacing, radii, typography, motion, score thresholds, and component geometry).

Run `make tokens` before building or testing if those generated files are not yet
present in your checkout.

## Commands

```sh
# Regenerate tokens from libs/design-tokens
make tokens

# Run headless unit & layout tests (no display or GPU required)
make test

# Run with live reload
make dev

# Open the Constructor view & theme files
make constructor

# Build native binary (or purego on Linux without C compiler)
make build
make build-purego
```

Install the matching CLI with `make install-wails-cli`; Wails 3.2 requires
`WAILS_EXP_USE_WAKE=1` for manifest-based CLI commands. The `dev` and
`constructor` targets set it automatically.

On headless Linux/Windows without a GPU, run with `WAILS_FLUIDUI_SOFTWARE=1`.
For live agent automation during development, run with `WAILS_FLUIDUI_MCP=127.0.0.1:8765`.
On Linux, the native renderer needs GTK4 and libxkbcommon; WebKitGTK is not
used. Add a working OpenGL driver for GPU rendering.

## Structure

- `main.go`: Wails v3.2.0 `application.New` + `NewFluidUIWindow` + embedded `kanagawa-wave.theme.json`.
- `views/`: Constructor view (`style-debugger.view.json`), reusable components (`score-badge.component.json`, `stat-panel.component.json`), and generated `themes/kanagawa-wave.theme.json`.
- `internal/domain/`: 10,000-row virtualized sample model, folder tree, and stats (no Wails dependency).
- `internal/services/`: `GalleryService` and locked, atomic, versioned `SettingsService` session persistence. Settings use `schema_version`, preserve unknown fields, and refuse malformed or newer files.
- `internal/theme/`: `QColor::darker`/`lighter`, `PressedShade`, WCAG contrast, exact 64-bit FNV-1a + SplitMix64 `GetTagStyle`, score bands, and live `fluidui.Theme` mapping from generated tokens.
- `internal/ui/`: all 8 gallery tabs, reusable custom-painted CommonUI controls, modals (`ThemeEditor`, `ComponentDebug`, `Issues`, `ErrorDetails`, `Shortcuts`, `UiSettings`, `Preview`), toast stack, and headless tests.

Session settings are stored under the app-specific XDG config directory
(`$XDG_CONFIG_HOME/style-debugger-wails-fluidui/session.json`) so this Wails
3.2.0 port does not share mutable state with the separate Wails 3.1 app.
