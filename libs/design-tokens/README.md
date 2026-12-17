# CommonUI Design Tokens

Framework-independent DTCG 2025.10 design tokens, component contracts, and the
code generator for CommonUI across Qt Widgets (C++ / PySide6), Qt Quick (QML),
Rust / Slint, web (CSS/TypeScript), Zed, and KDE Plasma 6.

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

They live in the repository rather than in `external configuration checkout` so
`gen-design-tokens.sh --check` verifies them in CI. `setup-symlinks.sh` links
them into `~/.local/share/` and activates them; the widget style and window
decoration stay stock Breeze.

## Zed theme

`--zed-out` defaults to `generated/zed/commonui-kanagawa-wave.json`. It is
generated and checked with the other app-owned outputs, so an apps-only clone
does not need a external configuration checkout checkout. The private root Makefile mirrors that
file into its private Zed configuration for local installs.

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
