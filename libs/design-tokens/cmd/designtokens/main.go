// Command-line entry point and flags for the design-token generator.

package main

import (
	"flag"
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

type stringSliceFlag []string

func (s *stringSliceFlag) String() string {
	return strings.Join(*s, ",")
}

func (s *stringSliceFlag) Set(value string) error {
	*s = append(*s, value)
	return nil
}

func main() {
	var (
		resolverPath = flag.String("resolver", "kanagawa-wave.resolver.json", "Path to DTCG resolver JSON file")
		schemasDir   = flag.String("schemas", filepath.Join("..", "schemas"), "Directory containing design-tokens-*.schema.json")
		contractsDir = flag.String("contracts", "contracts", "Directory containing component YAML contracts")
		tokensDir    = flag.String("tokens-dir", "", "Directory containing *.tokens.json (default: <resolver dir>/tokens)")
		cppOut       = flag.String("cpp-out", filepath.Join("..", "common-qt", "include", "common-qt", "design_tokens.h"), "Output C++ header path")
		qmlOut       = flag.String("qml-out", filepath.Join("..", "common-qt-qml", "CommonUi", "Tokens.qml"), "Output QML singleton path")
		pythonOut    = flag.String("python-out", filepath.Join("..", "common-qt", "bindings", "commonui_tokens.py"), "Output Python module path")
		rustOut      = flag.String("rust-out", filepath.Join("generated", "rust", "tokens.rs"), "Output Rust module path")
		slintOut     = flag.String("slint-out", filepath.Join("..", "common-qt-slint", "ui", "DesignTokens.slint"), "Output Slint token global path")
		webCSSOut    = flag.String("web-css-out", filepath.Join("..", "common-qt-wails", "src", "lib", "tokens", "tokens.css"), "Output CSS custom-property stylesheet path")
		webTSOut     = flag.String("web-ts-out", filepath.Join("..", "common-qt-wails", "src", "lib", "tokens", "tokens.ts"), "Output TypeScript token module path")
		// The declaration sits beside the stylesheet it types, so `import type { CssTokenName } from "./tokens.css"` resolves to it. A tokens.d.ts next to tokens.ts would be shadowed by the implementation file.
		webDTSOut          = flag.String("web-dts-out", filepath.Join("..", "common-qt-wails", "src", "lib", "tokens", "tokens.css.d.ts"), "Output CSS custom-property declaration path")
		fluidUIThemeOut    = flag.String("fluidui-theme-out", filepath.Join("..", "..", "style-debugger-wails-fluidui", "views", "themes", "kanagawa-wave.theme.json"), "Output FluidUI/Constructor theme JSON path")
		fluidUIGoOut       = flag.String("fluidui-go-out", filepath.Join("..", "..", "style-debugger-wails-fluidui", "internal", "tokens", "design_tokens.go"), "Output FluidUI Go token module path")
		zedOut             = flag.String("zed-out", filepath.Join("generated", "zed", "commonui-kanagawa-wave.json"), "Output Zed theme JSON path")
		wincOut            = flag.String("winc-out", filepath.Join("generated", "winc", "commonui-kanagawa-wave.json"), "Output Winc theme JSON path")
		kdeOutDir          = flag.String("kde-out-dir", filepath.Join("generated", "kde"), "Output directory for the KDE color scheme, Plasma desktop theme, and Konsole scheme")
		chromeOut          = flag.String("chrome-out", filepath.Join("generated", "chrome", "manifest.json"), "Output Chrome theme manifest path")
		vscodeOutDir       = flag.String("vscode-out-dir", filepath.Join("generated", "vscode"), "Output directory for the VS Code color theme extension package")
		themeAliases       = flag.String("theme-aliases", "theme-aliases.json", "Theme alias map shared by CommonQt and CommonUi")
		themeAliasesCppOut = flag.String("theme-aliases-cpp-out", filepath.Join("..", "common-qt", "src", "ui", "style", "generated_theme_aliases.h"), "Output generated CommonQt theme aliases")
		themeAliasesQmlOut = flag.String("theme-aliases-qml-out", filepath.Join("..", "common-qt-qml", "CommonUi", "ThemeAliases.js"), "Output generated CommonUi theme aliases")
		bundleOut          = flag.String("bundle-out", filepath.Join("generated", "design-tokens.bundle.json"), "Single-file token bundle for design tools (gitignored)")
		checkOnly          = flag.Bool("check", false, "Verify generated outputs match disk without writing")
		validateOnly       = flag.Bool("validate-only", false, "Validate schemas, tokens, and contracts without generating files")
		contexts           stringSliceFlag
	)
	flag.Var(&contexts, "context", "Modifier context selection in key=value form (repeatable)")
	flag.Parse()

	ctxMap := make(map[string]string, len(contexts))
	for _, entry := range contexts {
		key, val, ok := strings.Cut(entry, "=")
		if !ok || strings.TrimSpace(key) == "" || strings.TrimSpace(val) == "" {
			fmt.Fprintf(os.Stderr, "designtokens: invalid --context %q (expected key=value)\n", entry)
			os.Exit(2)
		}
		ctxMap[strings.TrimSpace(key)] = strings.TrimSpace(val)
	}

	tokensDirValue := *tokensDir
	if tokensDirValue == "" {
		tokensDirValue = filepath.Join(filepath.Dir(*resolverPath), "tokens")
	}

	if err := run(Config{
		ResolverPath:       *resolverPath,
		SchemasDir:         *schemasDir,
		ContractsDir:       *contractsDir,
		TokensDir:          tokensDirValue,
		CppOut:             *cppOut,
		QmlOut:             *qmlOut,
		PythonOut:          *pythonOut,
		RustOut:            *rustOut,
		SlintOut:           *slintOut,
		WebCSSOut:          *webCSSOut,
		WebTSOut:           *webTSOut,
		WebDTSOut:          *webDTSOut,
		FluidUIThemeOut:    *fluidUIThemeOut,
		FluidUIGoOut:       *fluidUIGoOut,
		ZedOut:             *zedOut,
		WincOut:            *wincOut,
		KdeOutDir:          *kdeOutDir,
		ChromeOut:          *chromeOut,
		VSCodeOutDir:       *vscodeOutDir,
		ThemeAliasesPath:   *themeAliases,
		ThemeAliasesCppOut: *themeAliasesCppOut,
		ThemeAliasesQmlOut: *themeAliasesQmlOut,
		BundleOut:          *bundleOut,
		Contexts:           ctxMap,
		CheckOnly:          *checkOnly,
		ValidateOnly:       *validateOnly,
	}); err != nil {
		fmt.Fprintf(os.Stderr, "designtokens: %v\n", err)
		os.Exit(1)
	}
}

type Config struct {
	ResolverPath       string
	SchemasDir         string
	ContractsDir       string
	TokensDir          string
	CppOut             string
	QmlOut             string
	PythonOut          string
	RustOut            string
	SlintOut           string
	WebCSSOut          string
	WebTSOut           string
	WebDTSOut          string
	FluidUIThemeOut    string
	FluidUIGoOut       string
	ZedOut             string
	WincOut            string
	KdeOutDir          string
	ChromeOut          string
	VSCodeOutDir       string
	ThemeAliasesPath   string
	ThemeAliasesCppOut string
	ThemeAliasesQmlOut string
	BundleOut          string
	Contexts           map[string]string
	CheckOnly          bool
	ValidateOnly       bool
}

func run(cfg Config) error {
	if cfg.ThemeAliasesPath == "" {
		cfg.ThemeAliasesPath = "theme-aliases.json"
	}
	if cfg.ThemeAliasesCppOut == "" {
		cfg.ThemeAliasesCppOut = filepath.Join("..", "common-qt", "src", "ui", "style", "generated_theme_aliases.h")
	}
	if cfg.ThemeAliasesQmlOut == "" {
		cfg.ThemeAliasesQmlOut = filepath.Join("..", "common-qt-qml", "CommonUi", "ThemeAliases.js")
	}
	v, err := NewValidator(cfg.SchemasDir)
	if err != nil {
		return err
	}

	resolved, err := ResolveFromFile(cfg.ResolverPath, cfg.Contexts, v)
	if err != nil {
		return err
	}

	if cfg.TokensDir != "" {
		if _, statErr := os.Stat(cfg.TokensDir); statErr == nil {
			if err := v.ValidateAllTokenFiles(cfg.TokensDir); err != nil {
				return err
			}
		} else if !os.IsNotExist(statErr) {
			return statErr
		}
	}

	var contracts map[string]componentContract
	if cfg.ContractsDir != "" {
		if _, statErr := os.Stat(cfg.ContractsDir); statErr == nil {
			contracts, err = v.loadContracts(cfg.ContractsDir, resolved)
			if err != nil {
				return err
			}
		} else if !os.IsNotExist(statErr) {
			return statErr
		}
	}

	zedTheme, err := RenderZedTheme(resolved)
	if err != nil {
		return err
	}
	zedLabel := cfg.ZedOut
	if zedLabel == "" {
		zedLabel = "commonui-kanagawa-wave.json"
	}
	if err := v.ValidateZedThemeBytes(zedLabel, []byte(zedTheme)); err != nil {
		return err
	}

	wincTheme, err := RenderWincTheme(resolved)
	if err != nil {
		return err
	}
	wincLabel := cfg.WincOut
	if wincLabel == "" {
		wincLabel = "commonui-kanagawa-wave.json"
	}
	if err := ValidateWincThemeBytes(wincLabel, []byte(wincTheme)); err != nil {
		return err
	}

	var chromeTheme string
	if cfg.ChromeOut != "" {
		chromeTheme, err = RenderChromeTheme(resolved)
		if err != nil {
			return err
		}
	}

	aliases, err := LoadThemeAliases(cfg.ThemeAliasesPath)
	if err != nil {
		return err
	}
	rolesCpp, rolesQml, err := renderThemeRoles(filepath.Dir(cfg.ResolverPath), resolved, aliases, contracts)
	if err != nil {
		return err
	}
	if cfg.ValidateOnly {
		fmt.Printf("ok: validated %d tokens against DTCG 2025.10 schemas\n", len(resolved.Tokens))
		return nil
	}
	webCSS, err := RenderWebCSS(resolved)
	if err != nil {
		return err
	}
	webTS, err := RenderWebTS(resolved)
	if err != nil {
		return err
	}

	outputs := []OutputTarget{
		{Path: filepath.Join(filepath.Dir(cfg.ThemeAliasesCppOut), "generated_theme_roles.h"), Content: rolesCpp},
		{Path: filepath.Join(filepath.Dir(cfg.QmlOut), "ThemePalette.qml"), Content: rolesQml},
		{Path: cfg.CppOut, Content: RenderCpp(resolved)},
		{Path: cfg.QmlOut, Content: RenderQml(resolved)},
		{Path: cfg.ThemeAliasesCppOut, Content: RenderThemeAliasesCpp(aliases)},
		{Path: cfg.ThemeAliasesQmlOut, Content: RenderThemeAliasesQml(aliases)},
		{Path: cfg.PythonOut, Content: RenderPython(resolved)},
		{Path: cfg.RustOut, Content: RenderRust(resolved)},
		{Path: cfg.SlintOut, Content: RenderSlint(resolved)},
		{Path: cfg.WebCSSOut, Content: webCSS},
		{Path: cfg.WebTSOut, Content: webTS},
		{Path: cfg.WebDTSOut, Content: RenderWebDTS(resolved)},
	}
	if cfg.FluidUIThemeOut != "" {
		fluidTheme, err := RenderFluidUIThemeJSON(resolved)
		if err != nil {
			return err
		}
		outputs = append(outputs, OutputTarget{Path: cfg.FluidUIThemeOut, Content: fluidTheme})
	}
	if cfg.FluidUIGoOut != "" {
		fluidGo, err := RenderFluidUIGo(resolved)
		if err != nil {
			return err
		}
		outputs = append(outputs, OutputTarget{Path: cfg.FluidUIGoOut, Content: fluidGo})
	}
	if cfg.ZedOut != "" {
		outputs = append(outputs, OutputTarget{Path: cfg.ZedOut, Content: zedTheme})
	}
	if cfg.WincOut != "" {
		outputs = append(outputs, OutputTarget{Path: cfg.WincOut, Content: wincTheme})
	}
	if cfg.KdeOutDir != "" {
		// These land inside the repository rather than in an external configuration checkout, so
		// they are always generated and always checked.
		kdeTargets, err := RenderKdeTargets(resolved, cfg.KdeOutDir)
		if err != nil {
			return err
		}
		outputs = append(outputs, kdeTargets...)
	}

	if cfg.ChromeOut != "" {
		outputs = append(outputs, OutputTarget{Path: cfg.ChromeOut, Content: chromeTheme})
	}
	if cfg.VSCodeOutDir != "" {
		vscodeTargets, err := RenderVSCodeTargets(resolved, cfg.VSCodeOutDir)
		if err != nil {
			return err
		}
		outputs = append(outputs, vscodeTargets...)
	}

	if cfg.CheckOnly {
		return CheckOutputs(outputs)
	}
	if err := WriteOutputs(outputs); err != nil {
		return err
	}
	return writeTokenBundle(cfg.BundleOut, resolved)
}

// writeTokenBundle emits the single-file import bundle. The bundle is a
// convenience artefact for design tools and is gitignored, so it is written
// only alongside a real generation run, never during --check or
// --validate-only.
func writeTokenBundle(path string, resolved *ResolvedDocument) error {
	if path == "" {
		return nil
	}
	content, err := RenderBundle(resolved)
	if err != nil {
		return err
	}
	return WriteOutputs([]OutputTarget{{Path: path, Content: content}})
}
