#pragma once

namespace CommonUi {

/// Dynamic properties shared by widgets, the common style, and application
/// code. These names are null-terminated for QObject's property API.
namespace StyleProperties {
inline constexpr char Variant[] = "variant";
inline constexpr char SmallButton[] = "smallButton";
inline constexpr char Validation[] = "commonUiValidation";
inline constexpr char SegmentPosition[] = "segmentPosition";
inline constexpr char SegmentToggleColor[] = "segmentToggleColor";
inline constexpr char ResizeGripBottom[] = "resizeGripBottom";
inline constexpr char SplitterLeft[] = "splitterLeft";
inline constexpr char SplitterRight[] = "splitterRight";
inline constexpr char SplitterTop[] = "splitterTop";
inline constexpr char SplitterBottom[] = "splitterBottom";
inline constexpr char Compact[] = "compact";
inline constexpr char TextRole[] = "commonUiTextRole";
inline constexpr char FontScale[] = "commonUiFontScale";
inline constexpr char Bold[] = "commonUiBold";
inline constexpr char Mono[] = "commonUiMono";
inline constexpr char Italic[] = "commonUiItalic";
inline constexpr char Fill[] = "commonUiFill";
inline constexpr char Border[] = "commonUiBorder";
inline constexpr char Ink[] = "commonUiInk";
inline constexpr char TextAlign[] = "commonUiTextAlign";
inline constexpr char Radius[] = "commonUiRadius";
inline constexpr char BorderWidth[] = "commonUiBorderWidth";
inline constexpr char TightTextInset[] = "commonUiTightTextInset";
inline constexpr char Borderless[] = "commonUiBorderless";
inline constexpr char PaneHorizontalInset[] = "commonUiPaneHorizontalInset";
inline constexpr char ThemeQss[] = "commonUiThemeQss";
inline constexpr char ExtraThemeRules[] = "commonUiExtraThemeRules";
inline constexpr char ThemeWatcherConnected[] = "commonUiThemeWatcherConnected";
inline constexpr char TableStyle[] = "commonUiTableStyle";
inline constexpr char TableFontPointSize[] = "commonUiTableFontPointSize";
inline constexpr char TableElideDelegate[] = "commonUiTableElideDelegate";
inline constexpr char AllowWheel[] = "commonUiAllowWheel";
inline constexpr char HasInlineSuggestion[] = "commonUiHasInlineSuggestion";
inline constexpr char CheckAnimated[] = "commonUiCheckAnimated";
inline constexpr char BranchAnimation[] = "commonUiBranchAnimation";
inline constexpr char GripSplitter[] = "commonUiGripSplitter";
inline constexpr char PopoverBorderEnabled[] = "commonUiPopoverBorderEnabled";
inline constexpr char ActionCursor[] = "commonUiActionCursor";
inline constexpr char TabWidget[] = "commonUiTabWidget";
inline constexpr char DefaultMenuFontPx[] = "commonUiDefaultMenuFontPx";
inline constexpr char StyleEventFilterInstalled[] = "commonUiStyleEventFilter";
inline constexpr char OriginalSectionSize[] = "commonUiSectionSizeBeforeTheme";
inline constexpr char RowSelectionDelegateInstalled[] = "commonUiRowSelectionDelegate";
inline constexpr char ProxyStyleInstalled[] = "commonUiProxyStyleInstalled";
inline constexpr char PaneBorderVisible[] = "paneBorderVisible";
inline constexpr char NeutralItemHighlight[] = "commonUiNeutralItemHighlight";
} // namespace StyleProperties

/// Built-in values accepted by setStyleVariant().
enum class StyleVariant {
  // Surface and layout variants.
  Panel,
  Divider,
  Pane,
  Card,
  Compact,
  Flat,
  // Button variants.
  Success,
  Danger,
  Error,
  Primary,
  Accent,
  Muted,
  Gold,
  Warning,
  DarkGreen,
  Purple,
  Blue,
  Pill,
  ColorPickerEmpty,
  DashedAdd,
  // Label variants.
  Section,
  Header,
  Title,
  TitleLarge,
  CardTitle,
  Status,
  StatusSuccess,
  Hint,
  Empty,
  Multiline,
  MultilineMuted,
  // Appended to preserve existing values; a quiet action button for inset panels.
  PanelButton,
};

/// The shape of one control in a connected ButtonGroup.
enum class SegmentPosition { Only = 0, First = 1, Middle = 2, Last = 3 };

} // namespace CommonUi
