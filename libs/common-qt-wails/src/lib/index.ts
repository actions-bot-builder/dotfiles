// CommonUI for Wails v3. Applications import this package rather than Bits UI
// or other headless primitives directly, keeping interaction primitives as an
// implementation detail while preserving Qt ProxyStyle geometry and tokens.

export { default as Button, type ButtonVariant } from "./components/Button.svelte";
export { default as SmallButton } from "./components/SmallButton.svelte";
export { default as BadgeButton } from "./components/BadgeButton.svelte";
export { default as ConfirmButton } from "./components/ConfirmButton.svelte";
export { default as FeedbackButton } from "./components/FeedbackButton.svelte";
export { default as ButtonGroup, type SegmentItem } from "./components/ButtonGroup.svelte";
export { default as TextInput, type Validation } from "./components/TextInput.svelte";
export { default as NumberInput } from "./components/NumberInput.svelte";
export { default as CheckBox } from "./components/CheckBox.svelte";
export { default as RadioGroup, type RadioOption } from "./components/RadioGroup.svelte";
export { default as Toggle } from "./components/Toggle.svelte";
export { default as Slider } from "./components/Slider.svelte";
export { default as MeterBar } from "./components/MeterBar.svelte";
export { default as ProgressBar } from "./components/ProgressBar.svelte";
export { default as Badge, type BadgeVariant } from "./components/Badge.svelte";
export { default as ScoreBadge } from "./components/ScoreBadge.svelte";
export { default as TagBadge } from "./components/TagBadge.svelte";
export { default as Card } from "./components/Card.svelte";
export { default as GroupBox } from "./components/GroupBox.svelte";
export { default as TabBar, type TabDefinition } from "./components/TabBar.svelte";
export { default as ComboBox, type ComboOption } from "./components/ComboBox.svelte";
export { default as DataTable, type TableColumn, type TableColumnType } from "./components/DataTable.svelte";
export { default as Tree, type TreeNode } from "./components/Tree.svelte";
export { default as ListRow } from "./components/ListRow.svelte";
export {
  default as StandardListView,
  type StandardListItem,
  type CardAction,
} from "./components/StandardListView.svelte";
export { default as Dialog } from "./components/Dialog.svelte";
export { default as Toast, type ToastSeverity } from "./components/Toast.svelte";
export { default as ToastStack } from "./components/ToastStack.svelte";
export { default as UndoToast } from "./components/UndoToast.svelte";
export { default as ErrorToast } from "./components/ErrorToast.svelte";
export { default as Tooltip } from "./components/Tooltip.svelte";
export { default as Menu, type MenuEntry } from "./components/Menu.svelte";
export { default as ContextMenu } from "./components/ContextMenu.svelte";
export { default as SplitPane } from "./components/SplitPane.svelte";
export { default as PopoverCard } from "./components/PopoverCard.svelte";
export { default as EmptyState } from "./components/EmptyState.svelte";
export { default as FormField } from "./components/FormField.svelte";
export { default as FooterPanel } from "./components/FooterPanel.svelte";
export { default as InsetPanel } from "./components/InsetPanel.svelte";
export { default as SearchBar } from "./components/SearchBar.svelte";
export { default as SearchFilterHeader } from "./components/SearchFilterHeader.svelte";
export { default as FilterPillBar, type FilterPillItem } from "./components/FilterPillBar.svelte";
export { default as InlineLabelEdit } from "./components/InlineLabelEdit.svelte";
export { default as ResizableTextEdit } from "./components/ResizableTextEdit.svelte";
export { default as PathInputRow } from "./components/PathInputRow.svelte";
export { default as PathListEditor } from "./components/PathListEditor.svelte";
export { default as ColorSwatchButton } from "./components/ColorSwatchButton.svelte";
export { default as ColorField } from "./components/ColorField.svelte";
export { default as ColorPickerDialog } from "./components/ColorPickerDialog.svelte";
export { default as TagChipEditor } from "./components/TagChipEditor.svelte";
export { default as SelectionPopupBox } from "./components/SelectionPopupBox.svelte";
export { default as TagPopupBox } from "./components/TagPopupBox.svelte";
export { default as EqualizerButton } from "./components/EqualizerButton.svelte";
export { default as EqualizerPanel } from "./components/EqualizerPanel.svelte";
export { default as EffectSliderPopover } from "./components/EffectSliderPopover.svelte";
export { default as WaveformBar } from "./components/WaveformBar.svelte";
export { default as HeatmapGrid, type HeatmapCell } from "./components/HeatmapGrid.svelte";
export { default as MediaCard } from "./components/MediaCard.svelte";
export { default as MediaHeaderPanel } from "./components/MediaHeaderPanel.svelte";
export { default as CodeTextEdit } from "./components/CodeTextEdit.svelte";
export { default as FindBar } from "./components/FindBar.svelte";
export { default as FilePreviewPane } from "./components/FilePreviewPane.svelte";
export { default as MasterDetailView } from "./components/MasterDetailView.svelte";
export { default as ErrorDetailsDialog, type ApiErrorInfo } from "./components/ErrorDetailsDialog.svelte";
export {
  default as IssuesDialog,
  type IssueEntry,
  type IssueSeverity,
} from "./components/IssuesDialog.svelte";
export { default as PreviewDialog } from "./components/PreviewDialog.svelte";
export {
  default as ShortcutHelpDialog,
  type ShortcutEntry,
} from "./components/ShortcutHelpDialog.svelte";
export { default as SettingsDialogBase } from "./components/SettingsDialogBase.svelte";
export { default as UiScaleSelector } from "./components/UiScaleSelector.svelte";
export { default as UiSettingsDialog } from "./components/UiSettingsDialog.svelte";
export { default as CalendarWidget } from "./components/CalendarWidget.svelte";
export { default as Dial } from "./components/Dial.svelte";
export { default as LcdNumber } from "./components/LcdNumber.svelte";
export { default as KeySequenceEdit } from "./components/KeySequenceEdit.svelte";
export { default as CommandLinkButton } from "./components/CommandLinkButton.svelte";
export { default as WindowTitleBar } from "./components/WindowTitleBar.svelte";
export { default as WindowChrome } from "./components/WindowChrome.svelte";
export { default as MenuBar, type MenuBarMenu } from "./components/MenuBar.svelte";
export { default as ToolBar } from "./components/ToolBar.svelte";
export { default as StatusBar, type StatusSeverity } from "./components/StatusBar.svelte";

export {
  contrastRatio,
  contrastTextColor,
  darker,
  findHighlightSpans,
  getTagStyle,
  hsvToRgb,
  lighter,
  mix,
  parseColor,
  parseHexColor,
  pressedShade,
  relativeLuminance,
  rgbToHsv,
  tintedSurface,
  toCssRgba,
  toHex,
  toHexString,
  type HighlightSpan,
  type HighlightTerm,
  type Rgba,
  type TagStyle,
} from "./utilities/color";

export {
  formatScore,
  rowHeight,
  scoreFill,
  scoreInk,
  tableGeometry,
  withinBudget,
} from "./utilities/metrics";

export {
  cloneThemeConfig,
  currentScoreColor,
  currentScoreInkColor,
  currentTagStyle,
  defaultThemeConfig,
  diffThemeConfigs,
  EDITOR_TOKENS,
  syncDocumentCssVars,
  themeColor,
  themeStore,
  type ColorRole,
  type EditorTokenMeta,
  type ThemeConfig,
  type ThemeConfigChange,
} from "./utilities/theme.svelte";

import { tokens, cssVar, type TokenName, type TokenValue } from "./tokens/tokens";
export { tokens, cssVar, type TokenName, type TokenValue };

type DotToDash<S extends string> = S extends `${infer Head}.${infer Tail}`
  ? `${Head}-${DotToDash<Tail>}`
  : S;
type TypographyField =
  | "font-family"
  | "font-size"
  | "font-weight"
  | "letter-spacing"
  | "line-height";
type TypographyTokenName = Extract<TokenName, `semantic.typography.${string}`>;

export type CssTokenName =
  | `--${DotToDash<Exclude<TokenName, TypographyTokenName>>}`
  | `--${DotToDash<TypographyTokenName>}-${TypographyField}`;
