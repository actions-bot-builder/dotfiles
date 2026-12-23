import { tokens } from "../tokens/tokens";
import { getTagStyle, toCssRgba } from "./color";
import { scoreFill, scoreInk } from "./metrics";

export type ColorRole =
  | "WindowBackground"
  | "Surface"
  | "ElevatedSurface"
  | "RaisedSurface"
  | "PressedSurface"
  | "FocusedSurface"
  | "Selection"
  | "SelectionHover"
  | "ToggledButtonHover"
  | "InactiveSelection"
  | "DiskUsage"
  | "RowHover"
  | "AlternateRow"
  | "PrimaryText"
  | "SecondaryText"
  | "DimText"
  | "AccentText"
  | "TextOnAccent"
  | "Accent"
  | "AccentHover"
  | "Border"
  | "BorderSubtle"
  | "TableHeaderSeparator"
  | "PaneTabBorder"
  | "ArtworkBorder"
  | "ScrollbarTrack"
  | "Success"
  | "SuccessText"
  | "Warning"
  | "WarningText"
  | "WarningBorder"
  | "Error"
  | "ErrorText"
  | "ErrorSurface"
  | "Info"
  | "Violet"
  | "VioletDeep"
  | "Orange"
  | "Teal"
  | "Rose"
  | "InputSurface"
  | "InputIdleSurface"
  | "InputHoverSurface"
  | "ButtonSurface"
  | "ComboPopupSurface"
  | "ComboPopupBackground";

export interface ThemeConfig {
  colors: Record<string, string>;
  score_colors: Record<string, string>;
  base_font_px: number;
  hint_indent_px: number;
  corner_radius_px: number;
  control_height_px: number;
  table_row_height_px: number;
  code_font_px: number;
}

export interface ThemeConfigChange {
  label: string;
  before: string;
  after: string;
  beforeColor?: string;
  afterColor?: string;
}

export interface EditorTokenMeta {
  name: string;
  label: string;
}

export const EDITOR_TOKENS: EditorTokenMeta[] = [
  { name: "window", label: "Window background" },
  { name: "surface", label: "Surface" },
  { name: "combo-popup-surface", label: "Combo field surface" },
  { name: "combo-popup-background", label: "Combo popup background" },
  { name: "input-surface", label: "Input surface" },
  { name: "elevated", label: "Elevated surface" },
  { name: "raised", label: "Raised surface" },
  { name: "pressed", label: "Dark palette step" },
  { name: "focused", label: "Focused surface" },
  { name: "selection", label: "Selection" },
  { name: "selection-hover", label: "Selection hover" },
  { name: "selection-toggled-hover", label: "Selection toggled hover" },
  { name: "selection-inactive", label: "Selection inactive" },
  { name: "row-hover", label: "Row hover" },
  { name: "alternate-row", label: "Alternate row" },
  { name: "disk-usage", label: "Disk usage" },
  { name: "border", label: "Border" },
  { name: "border-subtle", label: "Border subtle" },
  { name: "border-hover", label: "Accent hover" },
  { name: "accent", label: "Accent" },
  { name: "accent-text", label: "Accent text" },
  { name: "text", label: "Text" },
  { name: "muted", label: "Muted text" },
  { name: "dim", label: "Dim text" },
  { name: "on-accent", label: "Text on accent" },
  { name: "success", label: "Success" },
  { name: "success-hover", label: "Success hover" },
  { name: "success-deep", label: "Success deep" },
  { name: "success-deep-hover", label: "Success deep hover" },
  { name: "danger", label: "Danger" },
  { name: "danger-hover", label: "Danger hover" },
  { name: "warning", label: "Warning" },
  { name: "warning-hover", label: "Warning hover" },
  { name: "warning-border", label: "Warning border" },
  { name: "orange", label: "Orange" },
  { name: "cyan", label: "Cyan" },
  { name: "teal", label: "Teal" },
  { name: "violet", label: "Violet" },
  { name: "violet-deep", label: "Violet deep" },
  { name: "rose", label: "Rose" },
  { name: "score-excellent-ink", label: "Score excellent ink" },
  { name: "error-surface", label: "Error surface" },
];

export function defaultThemeConfig(): ThemeConfig {
  return {
    colors: {
      window: tokens["semantic.color.surface.window"],
      surface: tokens["semantic.color.surface.default"],
      "combo-popup-surface": tokens["semantic.color.surface.combo-popup"],
      "combo-popup-background": tokens["semantic.color.surface.combo-popup-background"],
      "input-surface": tokens["semantic.color.surface.input"],
      elevated: tokens["semantic.color.surface.elevated"],
      raised: tokens["semantic.color.surface.raised"],
      pressed: tokens["semantic.color.surface.pressed"],
      focused: tokens["semantic.color.surface.focused"],
      selection: tokens["semantic.color.surface.selection"],
      "selection-hover": tokens["semantic.color.surface.selection-hover"],
      "selection-toggled-hover": tokens["semantic.color.surface.selection-toggled-hover"],
      "selection-inactive": tokens["semantic.color.surface.selection-inactive"],
      "row-hover": tokens["primitive.color.bg-row-hover"],
      "alternate-row": tokens["semantic.color.surface.alternate-row"],
      "disk-usage": tokens["semantic.color.surface.disk-usage"],
      border: tokens["semantic.color.border.default"],
      "border-subtle": tokens["semantic.color.border.subtle"],
      "border-hover": tokens["semantic.color.border.hover"],
      accent: tokens["semantic.color.accent.primary"],
      "accent-text": tokens["semantic.color.text.accent"],
      text: tokens["semantic.color.text.primary"],
      muted: tokens["semantic.color.text.secondary"],
      dim: tokens["semantic.color.text.dim"],
      "on-accent": tokens["semantic.color.text.on-accent"],
      success: tokens["semantic.color.accent.success"],
      "success-hover": tokens["semantic.color.accent.success-hover"],
      "success-deep": tokens["semantic.color.accent.success-deep"],
      "success-deep-hover": tokens["semantic.color.accent.success-deep-hover"],
      danger: tokens["semantic.color.accent.danger"],
      "danger-hover": tokens["semantic.color.accent.danger-hover"],
      warning: tokens["semantic.color.accent.warning"],
      "warning-hover": tokens["semantic.color.accent.warning-hover"],
      "warning-border": tokens["semantic.color.border.warning"],
      orange: tokens["semantic.color.accent.orange"],
      cyan: tokens["semantic.color.accent.info"],
      teal: tokens["semantic.color.accent.teal"],
      violet: tokens["semantic.color.accent.violet"],
      "violet-deep": tokens["semantic.color.accent.violet-deep"],
      rose: tokens["semantic.color.accent.rose"],
      "score-excellent-ink": tokens["semantic.color.score.excellent-ink"],
      "error-surface": tokens["semantic.color.surface.error"],
    },
    score_colors: {
      "5": tokens["semantic.color.accent.danger"],
      "7.5": tokens["semantic.color.accent.orange"],
      "8": tokens["semantic.color.score.high"],
      "9": tokens["semantic.color.score.excellent"],
      "10": tokens["semantic.color.score.exceptional"],
    },
    base_font_px: tokens["semantic.geometry.base-font-px"],
    hint_indent_px: tokens["semantic.geometry.hint-indent-px"],
    corner_radius_px: tokens["semantic.geometry.corner-radius-px"],
    control_height_px: tokens["semantic.geometry.control-height-px"],
    table_row_height_px: tokens["semantic.geometry.table-row-height-px"],
    code_font_px: tokens["semantic.geometry.code-font-px"],
  };
}

export function cloneThemeConfig(cfg: ThemeConfig): ThemeConfig {
  return {
    colors: { ...cfg.colors },
    score_colors: { ...cfg.score_colors },
    base_font_px: cfg.base_font_px,
    hint_indent_px: cfg.hint_indent_px,
    corner_radius_px: cfg.corner_radius_px,
    control_height_px: cfg.control_height_px,
    table_row_height_px: cfg.table_row_height_px,
    code_font_px: cfg.code_font_px,
  };
}

export function diffThemeConfigs(before: ThemeConfig, after: ThemeConfig): ThemeConfigChange[] {
  const changes: ThemeConfigChange[] = [];
  for (const entry of EDITOR_TOKENS) {
    const b = (before.colors[entry.name] ?? "").toLowerCase();
    const a = (after.colors[entry.name] ?? "").toLowerCase();
    if (b !== a) {
      changes.push({
        label: entry.label,
        before: b,
        after: a,
        beforeColor: b,
        afterColor: a,
      });
    }
  }

  const thresholds = Array.from(
    new Set([...Object.keys(before.score_colors), ...Object.keys(after.score_colors)].map(Number)),
  )
    .filter(Number.isFinite)
    .sort((a, b) => a - b);

  const findScore = (scores: Record<string, string>, target: number): string => {
    for (const [k, v] of Object.entries(scores)) {
      if (Number(k) === target) return v.toLowerCase();
    }
    return "";
  };

  for (const t of thresholds) {
    const b = findScore(before.score_colors, t);
    const a = findScore(after.score_colors, t);
    if (b !== a) {
      changes.push({
        label: `Score ${t}`,
        before: b || "unset",
        after: a || "unset",
        beforeColor: b || undefined,
        afterColor: a || undefined,
      });
    }
  }

  const pushMetric = (label: string, b: number, a: number) => {
    if (b !== a) {
      changes.push({ label, before: `${b} px`, after: `${a} px` });
    }
  };
  pushMetric("Base font size", before.base_font_px, after.base_font_px);
  pushMetric("Help text indent", before.hint_indent_px, after.hint_indent_px);
  pushMetric("Corner radius", before.corner_radius_px, after.corner_radius_px);
  pushMetric("Control height", before.control_height_px, after.control_height_px);
  if (before.table_row_height_px !== after.table_row_height_px) {
    changes.push({
      label: "Table row height",
      before: before.table_row_height_px > 0 ? `${before.table_row_height_px} px` : "automatic",
      after: after.table_row_height_px > 0 ? `${after.table_row_height_px} px` : "automatic",
    });
  }
  pushMetric("Code font size", before.code_font_px, after.code_font_px);
  return changes;
}

const TOKEN_TO_CSS_VARS: Record<string, string[]> = {
  window: ["--semantic-color-surface-window"],
  surface: ["--semantic-color-surface-default"],
  "combo-popup-surface": ["--semantic-color-surface-combo-popup"],
  "combo-popup-background": ["--semantic-color-surface-combo-popup-background"],
  "input-surface": ["--semantic-color-surface-input"],
  elevated: ["--semantic-color-surface-elevated", "--component-table-header-bg"],
  raised: ["--semantic-color-surface-raised"],
  pressed: ["--semantic-color-surface-pressed", "--component-meter-track-color"],
  focused: ["--semantic-color-surface-focused"],
  selection: ["--semantic-color-surface-selection"],
  "selection-hover": ["--semantic-color-surface-selection-hover"],
  "selection-toggled-hover": ["--semantic-color-surface-selection-toggled-hover"],
  "selection-inactive": ["--semantic-color-surface-selection-inactive"],
  "alternate-row": ["--semantic-color-surface-alternate-row", "--component-table-row-alternate-bg"],
  "disk-usage": ["--semantic-color-surface-disk-usage"],
  border: [
    "--semantic-color-border-default",
    "--component-card-border-color",
    "--component-scrollbar-handle-color",
  ],
  "border-subtle": ["--semantic-color-border-subtle", "--component-table-header-border"],
  "border-hover": [
    "--semantic-color-border-hover",
    "--semantic-color-accent-hover",
    "--component-scrollbar-handle-hover-color",
  ],
  accent: [
    "--semantic-color-accent-primary",
    "--semantic-color-border-active",
    "--component-meter-fill-color",
  ],
  "accent-text": ["--semantic-color-text-accent"],
  text: ["--semantic-color-text-primary"],
  muted: ["--semantic-color-text-secondary"],
  dim: ["--semantic-color-text-dim"],
  "on-accent": ["--semantic-color-text-on-accent"],
  success: ["--semantic-color-accent-success"],
  "success-hover": ["--semantic-color-accent-success-hover"],
  "success-deep": ["--semantic-color-accent-success-deep"],
  "success-deep-hover": ["--semantic-color-accent-success-deep-hover"],
  danger: ["--semantic-color-accent-danger"],
  "danger-hover": ["--semantic-color-accent-danger-hover"],
  warning: ["--semantic-color-accent-warning"],
  "warning-hover": ["--semantic-color-accent-warning-hover"],
  "warning-border": ["--semantic-color-border-warning"],
  orange: ["--semantic-color-accent-orange"],
  cyan: ["--semantic-color-accent-info"],
  teal: ["--semantic-color-accent-teal"],
  violet: ["--semantic-color-accent-violet"],
  "violet-deep": ["--semantic-color-accent-violet-deep"],
  rose: ["--semantic-color-accent-rose"],
  "score-excellent-ink": ["--semantic-color-score-excellent-ink"],
  "error-surface": ["--semantic-color-surface-error"],
};

export function syncDocumentCssVars(cfg: ThemeConfig): void {
  if (typeof document === "undefined") return;
  const style = document.documentElement.style;
  for (const [token, cssVars] of Object.entries(TOKEN_TO_CSS_VARS)) {
    const val = cfg.colors[token];
    if (!val) continue;
    for (const name of cssVars) {
      style.setProperty(name, val);
    }
  }
  if (cfg.colors["row-hover"]) {
    style.setProperty(
      "--semantic-color-surface-row-hover",
      toCssRgba(cfg.colors["row-hover"], tokens["semantic.color.surface.row-hover"] ? 140 : 140),
    );
  }

  const base = Math.max(9, Math.min(24, cfg.base_font_px));
  const step = (delta: number) => `${Math.max(9, base + delta)}px`;
  style.setProperty("--semantic-geometry-base-font-px", `${base}px`);
  style.setProperty("--semantic-font-size-2xs", step(-3));
  style.setProperty("--semantic-font-size-xs", step(-2));
  style.setProperty("--semantic-font-size-sm", step(-1));
  style.setProperty("--semantic-font-size-base", step(0));
  style.setProperty("--semantic-font-size-md", step(1));
  style.setProperty("--semantic-font-size-title", step(2));
  style.setProperty("--semantic-font-size-lg", step(3));
  style.setProperty("--semantic-font-size-xl", step(7));
  style.setProperty("--semantic-font-size-2xl", step(11));

  const codePx = Math.max(9, Math.min(32, cfg.code_font_px));
  style.setProperty("--semantic-geometry-code-font-px", `${codePx}px`);
  style.setProperty("--semantic-geometry-hint-indent-px", `${cfg.hint_indent_px}px`);

  const r = Math.max(0, Math.min(24, cfg.corner_radius_px));
  const rSm = Math.max(0, r - 1);
  const rXs = Math.max(0, r - 2);
  style.setProperty("--semantic-geometry-corner-radius-px", `${r}px`);
  style.setProperty("--semantic-geometry-radius-base", `${r}px`);
  style.setProperty("--semantic-geometry-radius-sm", `${rSm}px`);
  style.setProperty("--semantic-geometry-radius-xs", `${rXs}px`);
  style.setProperty("--semantic-geometry-radius-lg", `${r + 1}px`);
  style.setProperty("--semantic-geometry-radius-card", `${r + 1}px`);
  style.setProperty("--component-button-radius", `${r}px`);
  style.setProperty("--component-button-radius-compact", `${rSm}px`);
  style.setProperty("--component-input-radius", `${r}px`);
  style.setProperty("--component-input-radius-compact", `${rSm}px`);
  style.setProperty("--component-badge-radius", `${rXs}px`);
  style.setProperty("--component-badge-tag-radius", `${rSm}px`);
  style.setProperty("--component-popover-radius", `${r + 1}px`);

  const h = Math.max(16, Math.min(48, cfg.control_height_px));
  style.setProperty("--semantic-geometry-control-height-px", `${h}px`);
  style.setProperty("--component-button-height-compact", `${h}px`);
  style.setProperty("--semantic-geometry-table-row-height-px", `${cfg.table_row_height_px}px`);
}

class ReactiveThemeStore {
  config = $state<ThemeConfig>(defaultThemeConfig());

  apply(next: ThemeConfig) {
    this.config = cloneThemeConfig(next);
    syncDocumentCssVars(this.config);
  }
}

export const themeStore = new ReactiveThemeStore();

export function themeColor(role: ColorRole): string {
  const c = themeStore.config.colors;
  const get = (k: string, fb: string) => c[k] || fb;
  switch (role) {
    case "WindowBackground":
      return get("window", tokens["semantic.color.surface.window"]);
    case "Surface":
      return get("surface", tokens["semantic.color.surface.default"]);
    case "ElevatedSurface":
      return get("elevated", tokens["semantic.color.surface.elevated"]);
    case "RaisedSurface":
      return get("raised", tokens["semantic.color.surface.raised"]);
    case "PressedSurface":
      return get("pressed", tokens["semantic.color.surface.pressed"]);
    case "FocusedSurface":
      return get("focused", tokens["semantic.color.surface.focused"]);
    case "Selection":
      return get("selection", tokens["semantic.color.surface.selection"]);
    case "SelectionHover":
      return get("selection-hover", tokens["semantic.color.surface.selection-hover"]);
    case "ToggledButtonHover":
      return get("selection-toggled-hover", tokens["semantic.color.surface.selection-toggled-hover"]);
    case "InactiveSelection":
      return get("selection-inactive", tokens["semantic.color.surface.selection-inactive"]);
    case "DiskUsage":
      return get("disk-usage", tokens["semantic.color.surface.disk-usage"]);
    case "RowHover":
      return get("row-hover", tokens["primitive.color.bg-row-hover"]);
    case "AlternateRow":
      return get("alternate-row", tokens["semantic.color.surface.alternate-row"]);
    case "PrimaryText":
      return get("text", tokens["semantic.color.text.primary"]);
    case "SecondaryText":
      return get("muted", tokens["semantic.color.text.secondary"]);
    case "DimText":
      return get("dim", tokens["semantic.color.text.dim"]);
    case "AccentText":
      return get("accent-text", tokens["semantic.color.text.accent"]);
    case "TextOnAccent":
      return get("on-accent", tokens["semantic.color.text.on-accent"]);
    case "Accent":
      return get("accent", tokens["semantic.color.accent.primary"]);
    case "AccentHover":
      return get("border-hover", tokens["semantic.color.border.hover"]);
    case "Border":
      return get("border", tokens["semantic.color.border.default"]);
    case "BorderSubtle":
      return get("border-subtle", tokens["semantic.color.border.subtle"]);
    case "TableHeaderSeparator":
      return tokens["semantic.color.border.table-header-separator"];
    case "PaneTabBorder":
      return tokens["semantic.color.border.pane-tab"];
    case "ArtworkBorder":
      return tokens["semantic.color.border.artwork"];
    case "ScrollbarTrack":
      return tokens["semantic.color.surface.scrollbar-track"];
    case "Success":
      return get("success", tokens["semantic.color.accent.success"]);
    case "SuccessText":
      return get("success-hover", tokens["semantic.color.accent.success-hover"]);
    case "Warning":
      return get("warning", tokens["semantic.color.accent.warning"]);
    case "WarningText":
      return get("warning-hover", tokens["semantic.color.accent.warning-hover"]);
    case "WarningBorder":
      return get("warning-border", tokens["semantic.color.border.warning"]);
    case "Error":
      return get("danger", tokens["semantic.color.accent.danger"]);
    case "ErrorText":
      return get("danger-hover", tokens["semantic.color.accent.danger-hover"]);
    case "ErrorSurface":
      return get("error-surface", tokens["semantic.color.surface.error"]);
    case "Info":
      return get("cyan", tokens["semantic.color.accent.info"]);
    case "Violet":
      return get("violet", tokens["semantic.color.accent.violet"]);
    case "VioletDeep":
      return get("violet-deep", tokens["semantic.color.accent.violet-deep"]);
    case "Orange":
      return get("orange", tokens["semantic.color.accent.orange"]);
    case "Teal":
      return get("teal", tokens["semantic.color.accent.teal"]);
    case "Rose":
      return get("rose", tokens["semantic.color.accent.rose"]);
    case "InputSurface":
      return get("input-surface", tokens["semantic.color.surface.input"]);
    case "InputIdleSurface":
      return tokens["semantic.color.surface.input-idle"];
    case "InputHoverSurface":
      return tokens["semantic.color.surface.input-hover"];
    case "ButtonSurface":
      return tokens["semantic.color.surface.button"];
    case "ComboPopupSurface":
      return get("combo-popup-surface", tokens["semantic.color.surface.combo-popup"]);
    case "ComboPopupBackground":
      return get("combo-popup-background", tokens["semantic.color.surface.combo-popup-background"]);
  }
}

export function currentScoreColor(score: number): string {
  return scoreFill(
    score,
    themeStore.config.score_colors,
    themeColor("ElevatedSurface"),
  );
}

export function currentScoreInkColor(score: number): string {
  return scoreInk(
    score,
    themeStore.config.score_colors,
    themeStore.config.colors["score-excellent-ink"] || tokens["semantic.color.score.excellent-ink"],
    themeColor("PrimaryText"),
    themeColor("TextOnAccent"),
    themeColor("ElevatedSurface"),
  );
}

export function currentTagStyle(tag: string) {
  return getTagStyle(tag, themeStore.config.colors);
}
