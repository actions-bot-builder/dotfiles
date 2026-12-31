# CommonUI Design Tokens

Framework-independent DTCG 2025.10 design tokens, component contracts, and the
code generator for CommonUI across Qt Widgets (C++ / PySide6), Qt Quick (QML),
Rust / Slint, web (CSS/TypeScript), Zed, Winc, and KDE Plasma 6.

## Structure

- `kanagawa-wave.resolver.json`: DTCG 2025.10 resolver entry point.
- `tokens/primitive/`: raw palette, spacing, radius, typography, and motion scales.
- `tokens/semantic/`: purpose-driven color, typography, and geometry tokens.
- `tokens/components/`: component-level defaults shared across frameworks.
- `contracts/`: machine-readable behavioral and layout contracts per component.
- `cmd/designtokens/`: Go validator, DTCG resolver, and target code generator.

## Usage

From the repository root:

```sh
./scripts/gen-design-tokens.sh
./scripts/gen-design-tokens.sh --check
```

Or directly inside this module:

```sh
go test ./...
go run ./cmd/designtokens
```

## KDE outputs

`--kde-out-dir` (default `generated/kde`) renders the CommonUI Kanagawa Wave
desktop artifacts from the same semantic colors:

- `color-schemes/CommonUiKanagawaWave.colors`: the Plasma color scheme.
- `plasma/desktoptheme/CommonUiKanagawaWave/{colors,metadata.json,plasmarc}`:
  a Plasma desktop theme package with **no SVGs**, so every widget falls back to
  stock Breeze `default/`.
- `konsole/CommonUiKanagawaWave.colorscheme`: the Konsole scheme.

They live in the repository rather than in an external configuration checkout,
so `gen-design-tokens.sh --check` verifies them in CI. `make install-design-tokens`
regenerates the outputs and links them into the corresponding `XDG_DATA_HOME`
directories. It does not
change the active Plasma color scheme, desktop theme, widget style, or window
decoration; choose the generated theme in Plasma System Settings when you want
to activate it.

## Zed theme

`--zed-out` defaults to `generated/zed/commonui-kanagawa-wave.json`. It is
generated and checked with the other outputs. Run `make install-design-tokens`
to link it into `~/.config/zed/themes/commonui-kanagawa-wave.json`; the setup
command refuses to replace a different custom file and upgrades an identical
generated copy to a symlink.

## Winc theme

`--winc-out` defaults to `generated/winc/commonui-kanagawa-wave.json`. It is a
Winc v0.4.0 custom theme file using the `winc-night` base, generated and
checked with the other outputs. Run `make install-design-tokens` to copy it to
`~/.config/winc/themes/commonui-kanagawa-wave.json`; Winc ignores symlinked
theme files, so this file is a regular copy tracked by a hidden generated-content
hash. The setup command refuses to overwrite a customized file and updates an
unmodified generated copy when the theme changes. In Winc, choose **CommonUI
Kanagawa Wave** as the theme (or set `"darkTheme": "commonui-kanagawa-wave"` in
`~/.config/winc/config.json`).

The generated C++ theme role table and QML `ThemePalette.qml` use the same
`theme-roles.json` role list. QML controls read the same role values, component
color mappings, and live `theme.json` overrides as CommonQt's `QProxyStyle`.
Regenerate and check both sets through `make generate-tokens` and
`make check-design-tokens`.

Plasma widgets in app releases import the host's `CommonUi` QML module from
`commonui-sdk`. Their runtime bundle records the minimum SDK version, and the
CommonUI installer checks that version before replacing installed widgets.
The source checkout still links `plasmoids/common-ui` to the local module for
development. Older downloaded bundles that include their own CommonUi files
remain supported during upgrades.

## Chrome theme

`--chrome-out` (default `generated/chrome/manifest.json`) generates a native
Google Chrome theme from the resolved CommonUI Kanagawa Wave semantic colors.
It includes window frames, active and inactive tabs, incognito frames, the
toolbar, bookmarks, the address bar, and the new tab page, subject to Chrome's
supported theme color roles.

The manifest is generated and checked alongside the other design-token outputs.
It requires no JavaScript, images, extension permissions, or additional Go
dependencies.

To install the generated theme:

1. Run `./scripts/gen-design-tokens.sh` from the repository root.
2. Open `chrome://extensions` in Google Chrome.
3. Enable Developer mode.
4. Click Load unpacked and select `libs/design-tokens/generated/chrome`.

After changing the design tokens, regenerate the manifest and reload or reinstall
the unpacked theme. Chrome controls the appearance of browser elements not
exposed through its theme manifest; website content is not restyled.

Pass `--chrome-out=` when invoking the Go generator directly to disable this
output.

## VS Code theme

`--vscode-out-dir` (default `generated/vscode`) emits a declarative,
zero-JavaScript local VS Code color theme package generated from the resolved
CommonUI Kanagawa Wave semantic colors:

- `package.json`: minimal extension manifest (`categories: ["Themes"]`, no
  activation events or runtime code).
- `themes/commonui-kanagawa-wave-color-theme.json`: the color theme and
  TextMate token rules (`semanticHighlighting: false`).

To install it locally without pasting color overrides into `settings.json`:

1. Run `./scripts/gen-design-tokens.sh` from the repository root.
2. Symlink `libs/design-tokens/generated/vscode` into
   `~/.vscode-insiders/extensions/commonui-kanagawa-wave-theme` (or
   `~/.vscode/extensions/commonui-kanagawa-wave-theme`).
3. Set `"workbench.colorTheme": "CommonUI Kanagawa Wave"` in `settings.json`
   and remove any `workbench.colorCustomizations` /
   `editor.tokenColorCustomizations` overrides.

Pass `--vscode-out-dir=` when invoking the Go generator directly to disable
this output.
