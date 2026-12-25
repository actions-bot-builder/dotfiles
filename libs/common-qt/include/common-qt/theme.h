#pragma once

#include <common-qt/design_tokens.h>
#include <common-qt/style_contract.h>
#include <common-qt/tag_names.h>

#include <QColor>
#include <QFont>
#include <QFileSystemWatcher>
#include <QHash>
#include <QIcon>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVector>

#include <optional>
#include <span>

class QAbstractButton;
class QApplication;
class QLabel;
class QPainter;
class QRectF;
class QTableView;
class QTextDocument;
class QWidget;

namespace CommonUi {

class ThemeWatcher;

/// The shared theme: a soft, azure-leaning Kanagawa Wave variant.
///
/// This struct is backed by the DTCG-generated DesignTokens constants as the
/// compile-time defaults. Application code should ask for a ColorRole
/// (`themeColor()`) or write `@role` tokens in a stylesheet (`themedQss()`);
/// only the stylesheet builder and the few places that need a raw value read
/// these constants. That way changing a colour in the design tokens restyles
/// every app without touching the apps.
struct Palette {
  static constexpr const char *BgPressed = DesignTokens::Palette::BgPressed;
  static constexpr const char *BgDark = DesignTokens::Palette::BgDark;
  static constexpr const char *BgAlternateRow = DesignTokens::Palette::BgAlternateRow;
  static constexpr const char *BgInput = DesignTokens::Palette::BgInput;
  static constexpr const char *BgInputIdle = DesignTokens::Palette::BgInputIdle;
  static constexpr const char *BgInputHover = DesignTokens::Palette::BgInputHover;
  static constexpr const char *BgButton = DesignTokens::Palette::BgButton;
  static constexpr const char *BgWindow = DesignTokens::Palette::BgWindow;
  static constexpr const char *BgScrollbar = DesignTokens::Palette::BgScrollbar;
  static constexpr const char *BgHover = DesignTokens::Palette::BgHover;
  static constexpr const char *BgRaised = DesignTokens::Palette::BgRaised;
  static constexpr const char *BgComboPopup = DesignTokens::Palette::BgComboPopup;
  static constexpr const char *BgComboPopupDropdown = DesignTokens::Palette::BgComboPopupDropdown;
  static constexpr const char *BgFocused = DesignTokens::Palette::BgFocused;
  static constexpr const char *BgSelected = DesignTokens::Palette::BgSelected;
  static constexpr const char *BgSelectedHover = DesignTokens::Palette::BgSelectedHover;
  // Hover over a toggled control: one step brighter than BgSelected, so the
  // button still reads as pressable once it is on.
  static constexpr const char *BgSelectedToggleHover = DesignTokens::Palette::BgSelectedToggleHover;
  static constexpr const char *BgSelectedInactive = DesignTokens::Palette::BgSelectedInactive;
  static constexpr const char *DiskUsageFill = DesignTokens::Palette::DiskUsageFill;
  // Row under the pointer in a table; painted as a translucent band so the
  // row's own fill (a status colour, an alternate row) still shows through.
  static constexpr const char *BgRowHover = DesignTokens::Palette::BgRowHover;

  static constexpr const char *BorderSubtle = DesignTokens::Palette::BorderSubtle;
  static constexpr const char *BorderNormal = DesignTokens::Palette::BorderNormal;
  static constexpr const char *PaneTabBorder = DesignTokens::Palette::PaneTabBorder;
  static constexpr const char *ArtworkBorder = DesignTokens::Palette::ArtworkBorder;
  static constexpr const char *BorderHover = DesignTokens::Palette::BorderHover;
  static constexpr const char *BorderActive = DesignTokens::Palette::BorderActive;
  static constexpr const char *TableHeaderSeparator = DesignTokens::Palette::TableHeaderSeparator;

  static constexpr const char *TextPrimary = DesignTokens::Palette::TextPrimary;
  static constexpr const char *TextMuted = DesignTokens::Palette::TextMuted;
  static constexpr const char *TextDim = DesignTokens::Palette::TextDim;
  static constexpr const char *TextAccent = DesignTokens::Palette::TextAccent;
  static constexpr const char *TextOnAccent = DesignTokens::Palette::TextOnAccent;

  static constexpr const char *AccentGreen = DesignTokens::Palette::AccentGreen;
  static constexpr const char *AccentGreenHover = DesignTokens::Palette::AccentGreenHover;
  static constexpr const char *AccentGreenDeep = DesignTokens::Palette::AccentGreenDeep;
  static constexpr const char *AccentGreenDeepHover = DesignTokens::Palette::AccentGreenDeepHover;
  static constexpr const char *AccentRed = DesignTokens::Palette::AccentRed;
  static constexpr const char *AccentRedHover = DesignTokens::Palette::AccentRedHover;
  static constexpr const char *AccentRedDeep = DesignTokens::Palette::AccentRedDeep;
  static constexpr const char *AccentGold = DesignTokens::Palette::AccentGold;
  static constexpr const char *AccentGoldHover = DesignTokens::Palette::AccentGoldHover;
  static constexpr const char *AccentGoldBorder = DesignTokens::Palette::AccentGoldBorder;
  static constexpr const char *AccentOrange = DesignTokens::Palette::AccentOrange;
  static constexpr const char *AccentCyan = DesignTokens::Palette::AccentCyan;
  static constexpr const char *AccentTeal = DesignTokens::Palette::AccentTeal;
  static constexpr const char *AccentViolet = DesignTokens::Palette::AccentViolet;
  static constexpr const char *AccentVioletDeep = DesignTokens::Palette::AccentVioletDeep;
  static constexpr const char *AccentRose = DesignTokens::Palette::AccentRose;
  static constexpr const char *ErrorText = DesignTokens::Palette::ErrorText;
  static constexpr const char *ErrorSurface = DesignTokens::Palette::ErrorSurface;

  // Muted dusty rose (<6.0), warm neutral (6.0-7.4), and slate-sage (7.5-7.9)
  // keep decent ratings (e.g. 70-74% anime) out of error red.
  static constexpr const char *ScoreLow = DesignTokens::Palette::ScoreLow;
  static constexpr const char *ScoreMid = DesignTokens::Palette::ScoreMid;
  static constexpr const char *ScoreGood = DesignTokens::Palette::ScoreGood;
  // The 8.0-<9.0 band: a pale sage that no other fill uses, so a well-rated
  // episode is recognisable at a glance.
  static constexpr const char *ScoreHigh = DesignTokens::Palette::ScoreHigh;
  // At 9.0 and above the badge uses the excellent blue.
  static constexpr const char *ScoreExcellent = DesignTokens::Palette::ScoreExcellent;
  static constexpr const char *ScoreExceptional = DesignTokens::Palette::ScoreExceptional;
  static constexpr const char *ScoreExcellentInk = DesignTokens::Palette::ScoreExcellentInk;
};

/// Spacing scale for layout code, in unscaled pixels: pick a step instead of
/// an arbitrary pixel count.
namespace Spacing {
inline constexpr int Xxs = DesignTokens::Spacing::Space2;
inline constexpr int Xs = DesignTokens::Spacing::Space4;
inline constexpr int Sm = DesignTokens::Spacing::Space8;
inline constexpr int Md = DesignTokens::Spacing::Space12;
inline constexpr int Lg = DesignTokens::Spacing::Space16;
inline constexpr int Xl = DesignTokens::Spacing::Space24;
inline constexpr int Xxl = DesignTokens::Spacing::Space32;
inline constexpr int Xxxl = DesignTokens::Spacing::Space48;
} // namespace Spacing

struct TagStyle {
  QColor bg;
  QColor border;
  QColor text;
};

/// Ask for a role, not a raw Palette value: the colour's meaning stays in one
/// place, so a theme or system colour-scheme change reaches every surface.
/// Values come from Palette; the names are the stable part.
enum class ColorRole {
  WindowBackground, ///< desktop-level background behind panels
  Surface,          ///< lists, tables, text inputs
  ElevatedSurface,  ///< hover, headers
  RaisedSurface,    ///< muted buttons, separators on a surface
  PressedSurface,   ///< palette dark step; a button deepens its own fill instead
  FocusedSurface,   ///< checked/active controls
  Selection,        ///< selected rows and chips
  SelectionHover,
  InactiveSelection, ///< selection while the widget does not have focus
  RowHover,         ///< band over the row under the pointer in a table
  PrimaryText,
  SecondaryText,
  DimText, ///< disabled or de-emphasised text
  AccentText,
  TextOnAccent, ///< ink for text drawn on a pastel accent fill
  Accent,       ///< links, focus rings, selected affordances
  AccentHover,
  Border,
  BorderSubtle,
  Success, ///< filled success surface
  SuccessText,
  Warning, ///< filled warning surface
  WarningText,
  WarningBorder,
  Error, ///< filled error surface
  ErrorText,
  ErrorSurface, ///< failed-row fill behind ErrorText ink
  Info,
  Violet, ///< accent for tags and category badges
  VioletDeep,
  Orange,
  Teal,
  Rose,
  ScoreHigh, ///< 8.0-<9.0 of the score thresholds
  ScoreExcellent, ///< 9.0+ score threshold
  ScoreExceptional, ///< 10.0, the brightest step above 9.0
  ScoreExcellentInk,
  /// Focused fill for text editors. Appended rather than slotted in beside
  /// `Surface` because this enum travels in widget properties as an int.
  InputSurface,
  InputIdleSurface,
  InputHoverSurface,
  ButtonSurface,
  TableHeaderSeparator, ///< inner rule between adjacent table header sections
  PaneTabBorder, ///< quiet outline around pane tabs and their page
  ArtworkBorder, ///< artwork frame and table header divider
  ScrollbarTrack, ///< dark rail and corner behind scrollbar handles
  AlternateRow, ///< alternate row in a striped item view
  DiskUsage, ///< filled part of the disk meter in the Places sidebar
  ToggledButtonHover, ///< hover over a checked/toggled button
  ComboPopupSurface, ///< resting combo fields, distinct from table cells
  ComboPopupBackground, ///< the dropdown panel behind the combo box's rows
  /// Appended so existing ColorRole integer property values stay stable.
  RowHoverNeutral,
  ButtonSuccessTint,
  ButtonWarningTint,
  ButtonAccentTint,
  ButtonDangerTint,
  ButtonSuccessTintBorder,
  ButtonWarningTintBorder,
  ButtonAccentTintBorder,
  ButtonDangerTintBorder,
  ScoreLow,
  ScoreMid,
  ScoreGood,
};

/// User-editable part of the theme, persisted to a file shared by every app
/// (`~/.config/commonui/theme.json`). Only the tokens the theme
/// editor exposes are stored; everything else keeps its Palette default.
struct ThemeConfig {
  /// Canonical token name without the leading '@' -> colour.
  QHash<QString, QColor> colors;
  /// Score threshold -> colour stops (`score_colors` in theme.json).
  QMap<double, QColor> scoreColors;
  int baseFontPx = DesignTokens::Geometry::BaseFontPx;
  int hintIndentPx = DesignTokens::Geometry::HintIndentPx;
  /// Corner radius shared by inputs, buttons, lists and menus. Smaller radii
  /// (`@radius-sm`, `@radius-xs`) and a larger one (`@radius-lg`) derive from
  /// it in stylesheets, so one setting reshapes every control.
  int cornerRadiusPx = DesignTokens::Geometry::CornerRadiusPx;
  /// Height of the dense controls (SmallButton and the `compact` variant).
  int controlHeightPx = DesignTokens::Geometry::ControlHeightPx;
  /// Table row height; 0 keeps Qt's font-derived height.
  int tableRowHeightPx = DesignTokens::Geometry::TableRowHeightPx;
  /// Pixel size for code editors, diffs and previews.
  int codeFontPx = DesignTokens::Geometry::CodeFontPx;
};

/// Converts between the editable theme fields and the JSON object persisted in
/// theme.json. Unknown colour tokens and invalid score stops are ignored when
/// reading, and metric values are clamped to the editor's supported ranges.
QJsonObject themeConfigToJson(const ThemeConfig &config);
ThemeConfig themeConfigFromJson(const QJsonObject &json);

/// The editable range and display names of one theme metric.
struct ThemeMetricDescriptor {
  const char *name;
  int ThemeConfig::*field;
  int minimum;
  int maximum;
  const char *label;
  const char *objectName;
  const char *tooltip;
  const char *minimumLabel;
};

std::span<const ThemeMetricDescriptor> themeMetricDescriptors();

/// One difference between two ThemeConfigs, for the theme editor's save
/// preview. `beforeColor`/`afterColor` are invalid for scalar settings.
struct ThemeConfigChange {
  QString label;
  QString before;
  QString after;
  QColor beforeColor;
  QColor afterColor;
};

/// Every setting that differs between `before` and `after`, colours first (in
/// editor order) then scalar metrics. Empty when the two configs are equal.
QVector<ThemeConfigChange> diffThemeConfigs(const ThemeConfig &before,
                                            const ThemeConfig &after);

QString themeConfigPath();

/// Canonical, user-editable colour tokens in editor order.
QStringList themeColorTokenNames();
QString themeColorTokenLabel(const QString &token);

ThemeConfig defaultThemeConfig();

/// Reads the shared theme file; a missing or malformed file yields defaults.
ThemeConfig loadThemeConfig();
bool saveThemeConfig(const ThemeConfig &config);

/// The config currently in effect for this process (loaded at applyTheme()).
ThemeConfig currentThemeConfig();

/// Makes `config` the runtime theme without touching the file. Callers must
/// regenerate their stylesheet (applyTheme/ getApplicationStylesheet) after.
/// The installed style's themeChanged() is emitted so widgets that repaint from
/// it follow a live preview without waiting for a theme.json write.
void applyThemeConfig(const ThemeConfig &config);

/// Colour for `role` in the current application theme.
QColor themeColor(ColorRole role);

/// Translucent band over the row under the pointer in a table. The alpha lives
/// here so `@row-hover` stays readable over every row fill.
QColor rowHoverColor();

/// `tint` mixed over the window background, for tinted panels (an error box,
/// a badge behind muted text) that should follow the palette instead of
/// hard-coding a second background. `amount` 0 keeps the background, 1 the
/// pure tint.
QColor tintedSurface(const QColor &tint, double amount);

/// Paint a rounded recessed surface while preserving the painter's clip.
void paintInsetSurface(QPainter *painter, const QRectF &rect, const QColor &fill, qreal radius);

/// `color` as a CSS `rgba()` string for a translucent surface in a
/// stylesheet, where a hex value cannot carry the alpha.
QString rgbaCss(const QColor &color, int alpha = 255);

/// A translucent scrim over the window, for modal-looking overlays (a poster
/// hover, a drop-shade behind a badge) that follow the theme instead of
/// hard-coding black.
QString scrimCss(int alpha = 70);

/// Expands the `@role` tokens in a stylesheet snippet to the current theme's
/// colours, so an app's own rules follow the shared palette:
///
///   @window @surface @input-surface @elevated @raised @pressed @focused
///   @scrollbar-track
///   @selection @selection-hover @selection-inactive @row-hover @alternate-row
///   @disk-usage
///   @border @border-subtle @border-hover @accent @accent-hover
///   @text @muted @dim @accent-text @on-accent
///   @success @success-hover @success-deep @success-deep-hover
///   @danger @danger-hover @warning @warning-hover @warning-border
///   @orange @cyan @teal @violet @violet-deep @rose
///
/// Metric tokens resolve to the theme's measurements: `@radius`, `@radius-sm`,
/// `@radius-xs`, `@radius-lg`, `@control-height`, `@control-content-height`,
/// the type scale (`@font-2xs` … `@font-2xl`, derived from the base font size)
/// and the spacing scale (`@space-2` … `@space-48`).
///
/// A snippet with no tokens is returned unchanged.
QString themedQss(const QString &qss);

/// `themedQss(qss)` applied to `widget`.
void setThemedStyleSheet(QWidget *widget, const QString &qss);

/// Steps of the shared type scale, one per `@font-*` token. `Inherit` leaves
/// the widget's size alone.
enum class FontScale { Inherit, Xxs, Xs, Sm, Base, Md, Lg, Xl, Xxl };

/// A font at a step of the shared type scale, for painters and delegates that
/// do not go through setTextStyle(). `Inherit` leaves the pixel size unset so
/// the caller's font supplies it.
QFont themeFont(FontScale scale = FontScale::Base, bool bold = false);

/// The `@token` a colour role is spelled with (`@muted`, `@accent`, …), for
/// snippets that need the token itself rather than its current value.
QString themeColorToken(ColorRole role);

/// Ink, type-scale step and weight for a piece of text. Apps should pass a
/// preset from TextStyles rather than filling this in by hand.
struct TextStyle {
  ColorRole colour = ColorRole::PrimaryText;
  FontScale scale = FontScale::Inherit;
  bool bold = false;
  bool monospace = false;
};

/// The named text styles the suite shares. Use one of these instead of writing
/// `color:`/`font-size:` rules for each label: the declarations live in the
/// theme, so a change reaches every app at once.
namespace TextStyles {
/// Regular body text: the theme's default ink, size unchanged.
inline constexpr TextStyle Body{ColorRole::PrimaryText};
/// Quiet text at the body size (a subtitle, a count, a path).
inline constexpr TextStyle Muted{ColorRole::SecondaryText};
/// One step down from the body: status lines, metadata, field help.
inline constexpr TextStyle Caption{ColorRole::SecondaryText, FontScale::Xs};
/// Small accent heading above a group of controls.
inline constexpr TextStyle Section{ColorRole::Accent, FontScale::Xs, true};
/// Accent heading at body size, for a pane's own title.
inline constexpr TextStyle SectionWide{ColorRole::Accent, FontScale::Base, true};
/// Emphasised body text (a value, a name) in the primary ink.
inline constexpr TextStyle Title{ColorRole::PrimaryText, FontScale::Base, true};
/// Code, keys and other machine text in the body ink.
inline constexpr TextStyle Mono{ColorRole::PrimaryText, FontScale::Xs, false, true};
} // namespace TextStyles

/// Applies a text style as a themed stylesheet, so it re-expands when the theme
/// changes. `TextStyles::Body` is the theme's default ink at its default size.
void setTextStyle(QWidget *widget, const TextStyle &style);

/// Makes `widget` a flat surface: no fill and no border, so whatever is behind
/// it shows through. That includes the automatic background fill Qt applies to
/// a widget whose `autoFillBackground` is on (a scroll area's content widget is
/// switched on by `setWidget()`), so call it after installing the content. A
/// scroll area also loses its frame and viewport fill, which a `background:
/// transparent` rule on the widget alone does not clear.
void makeFlat(QWidget *widget);

/// A check mark for a selected row or chip, painted in memory: the shared look
/// draws its own glyphs, so this replaces the generated PNG the stylesheet used
/// to reference by url. The style re-inks it to the label's colour when it
/// paints the icon.
QIcon checkmarkIcon();

QString getApplicationStylesheet(const QString &extraRules = QString());

/// Reloads the theme config from disk and returns the new config.
/// Call this when the theme watcher emits themeChanged(), then regenerate
/// stylesheets by calling applyTheme() or getApplicationStylesheet().
ThemeConfig reloadThemeConfig();

/// Returns the process-wide watcher. applyTheme() connects it automatically so
/// applications reload the config and repaint their themed widgets on change.
ThemeWatcher &themeWatcher();

/// Puts `widget` on the dense control metrics (`compact`): the small control
/// height and type step shared by SmallButton and every widget beside it.
/// `false` removes the property, restoring the regular metrics.
void setCompact(QWidget *widget, bool compact = true);

/// Marks a field as failing validation, or clears the mark. The style paints
/// the error underline and tint from the same contract property the forms use,
/// so callers never set `commonUiValidation` by hand.
void setValidationError(QWidget *widget, bool error = true);

/// Applies a built-in role from the shared theme to a widget. The `compact`
/// variant uses smallControlHeight() for dense controls. A button's label and
/// monochrome icon share the foreground resolved by the theme.
void setStyleVariant(QWidget *widget, StyleVariant variant);
/// Removes the widget's variant and restores its default style.
void clearStyleVariant(QWidget *widget);
/// Returns the typed built-in variant, if one is applied to `widget`.
std::optional<StyleVariant> styleVariant(const QWidget *widget);
/// Canonical name at Qt/Python serialization boundaries and in diagnostics.
QString styleVariantName(StyleVariant variant);

/// Assigns the position of a button in a connected segmented control.
void setSegmentPosition(QWidget *widget, SegmentPosition position);

/// Instance colours, for a surface whose colour is *data* rather than a look:
/// a tag chip in its own tint, a colour swatch, an error toast, a score disc.
/// The style stays the painter, so the radius, hairline and hover behaviour are
/// still the shared ones; only the colours are the instance's.
///
/// - `commonUiFill`   fill of a panel (a `QFrame`/`QLabel`, with or without a
///                    frame shape, or a `variant="panel"` widget) or of a button
/// - `commonUiBorder` its hairline; a transparent colour asks for none
/// - `commonUiInk`    its text and icon colour, overriding the role or variant
/// - `commonUiTextAlign` (`Qt::Alignment`) where a button's label starts
/// - `commonUiRadius` corner radius in unscaled pixels; negative asks for a
///                    pill (and a disc on a square widget)
/// - `commonUiBorderWidth` hairline width in unscaled pixels (default 1)
///
/// Setting them after the widget is polished is enough: they are contract
/// properties, so the style repaints and a theme change keeps the rest.
void setInstanceColors(QWidget *widget, const QColor &fill, const QColor &border = QColor(),
                       const QColor &ink = QColor());

/// The corner radius of an instance-coloured surface, in unscaled pixels. A
/// negative value asks for a pill, which is a disc on a square widget (a score
/// badge, a page indicator). Unset means the style's own radius for the widget.
void setInstanceRadius(QWidget *widget, int radiusPx);

/// The hairline width of an instance-coloured surface, in unscaled pixels. The
/// default is one; a score disc rings itself in the surface colour at two.
void setInstanceBorderWidth(QWidget *widget, int widthPx);

/// Repaints a one-colour icon in the exact foreground used by the shared button
/// label painter. This follows the button's variant or `commonUiInk`; it does
/// not use the palette's default ButtonText, which may not contrast with the
/// variant fill. Multi-colour artwork remains unchanged.
///
/// The style already tints a button's icon when it paints it, so a styled
/// button needs no call: this is for code that hands the recoloured QIcon to a
/// consumer the style does not paint.
void recolorButtonIcon(QAbstractButton *button);

/// Process-wide UI scale factor. The shared stylesheet multiplies every pixel
/// value by it, and widgets that draw themselves use scalePx() for their
/// metrics, so a change made before applyTheme() scales the whole UI instead of
/// asking the compositor to stretch (and blur) the window.
///
/// Values are clamped to 0.75..3.0. No stylesheet is regenerated on its own:
/// set the factor during startup, then call applyTheme().
void setUiScaleFactor(qreal scale);
qreal uiScaleFactor();

/// A base pixel measurement scaled by uiScaleFactor().
int scalePx(int basePixels);

/// Thin width for accent outlines around selected list cards and compact
/// component controls, scaled with the rest of the UI.
qreal emphasisBorderWidth();

/// Height of the dense controls, shared by SmallButton and every widget given
/// the `compact` variant, so a small search box and the small buttons beside it
/// line up on the same row.
int smallControlHeight();

/// Space between tabs in a pane-style tab bar (the `pane` tab variant), scaled
/// with the rest of the UI. The bar paints the pane frame around its selected
/// tab, so it and the style have to agree on this gap: take it from here rather
/// than repeating the number.
int tabBarGap();

/// Pixel size of the regular UI text the shared stylesheet gives widgets.
int themeFontPixelSize();

/// Help text size: two points below themeFontPixelSize(). Used by the `hint`
/// label variant and by FormField's help line.
int hintFontPixelSize();

/// Applies the shared compact table style: themed rows, no outer frame or grid,
/// and a dense header with minimal vertical padding. A non-positive
/// `fontPointSize` selects one point less than the theme's 14 px UI font.
void applyTableStyle(QTableView *view, qreal fontPointSize = -1.0);

/// Applies the application palette and widget rules, keeping the desktop's
/// general font -- overriding the user's choice isn't the app's call; see
/// applyBrandingFont().
void applyTheme(QApplication *app, const QString &extraRules = QString());

/// Sets the window icon used by the title bar, task switcher and dialogs from
/// `iconName`: the desktop theme's icon when it provides one, otherwise the
/// icon the app embeds at :/icons/<iconName>.svg (or .png) through its
/// resources.qrc. Naming it after the .desktop entry's Icon= keeps KWin's
/// app-id lookup (taskbar) and the window icon on the same artwork.
void setApplicationIcon(QApplication *app, const QString &iconName);

/// Makes Shift+wheel scroll sideways in every scroll area of `app`.
///
/// Qt keeps scrolling vertically with Shift held, which is the opposite of the
/// desktop convention: a shifted wheel over a wide table (an episode heatmap, a
/// long track list) should walk its columns. Installed by applyTheme(); calling
/// it twice is a no-op.
void installShiftWheelHorizontalScroll(QApplication *app);

/// Stops a wheel notch over a value control (combo box, spin box, slider, dial,
/// tab bar) from changing it; the wheel scrolls the enclosing scroll area
/// instead. Installed by applyTheme(), so every app in the suite gets it.
void installWheelValueGuard(QApplication *app);

/// Opt-in branding font, separate from applyTheme() so the
/// system font stays the default.
void applyBrandingFont(QApplication *app);

/// Family asked for by code editors and previews, matching the desktop's
/// VS Code `editor.fontFamily` setting.
QString codeFontFamily();

inline constexpr int kCodeFontPixelSize = DesignTokens::Geometry::CodeFontPx;

/// The theme's code font size (ThemeConfig::codeFontPx).
int codeFontPixelSize();

/// Pass a non-positive `pixelSize` to follow the theme's code font size.
void applyCodeFont(QTextDocument *document, int pixelSize = -1);

void applyCodeFont(QWidget *widget, int pixelSize = -1);

/// TextPrimary, or TextOnAccent when the background is light enough that the
/// warm off-white would be the lower WCAG contrast of the two.
QColor contrastTextColor(const QColor &background);

/// Colour of a 0–10 score badge from `ThemeConfig::scoreColors`, indexing the
/// highest configured threshold <= `scoreOutOfTen` (clamped to the lowest).
QColor scoreColor(double scoreOutOfTen);

/// Ink for a score badge drawn with scoreColor(): `ScoreExcellentInk` at
/// `>= 9.0`, otherwise whichever of the theme's text colours contrasts better.
QColor scoreInkColor(double scoreOutOfTen);

/// Interpolates `value` across value/colour `stops`, applied in value order;
/// out-of-range values clamp to the end colours.
QColor interpolateColorRamp(double value, const QVector<QPair<double, QColor>> &stops);

/// The chip a tag is drawn in. The hue comes from the tag itself (a well-mixed
/// hash over the whole word, one of eight evenly spread hues) so two tags are
/// told apart by colour even when their names share a prefix; the tint, border
/// and ink come from the shared accents, so chips still follow the theme.
TagStyle getTagStyle(const QString &tag);

/// A themed tag chip: a QLabel filled with the tag's own colour, sharing the
/// border radius and hint font of the rest of the suite. Apps use this instead
/// of writing the chip stylesheet themselves.
QLabel *createTagBadge(const QString &tag, QWidget *parent = nullptr);

/// Watches the shared theme.json directory for changes (including atomic file
/// replacement) and emits a debounced themeChanged() signal. Event-driven, with
/// no polling while the theme is unchanged.
class ThemeWatcher : public QObject {
  Q_OBJECT
public:
  explicit ThemeWatcher(QObject *parent = nullptr);
  ~ThemeWatcher() override;

  /// Starts watching the theme config directory. Returns false if it cannot be
  /// watched; starting an already active watcher succeeds.
  bool start();

  /// Stops watching.
  void stop();

signals:
  /// Emitted when the theme.json file changes. Connected apps should call
  /// applyTheme() or regenerate their stylesheets.
  void themeChanged();

private:
  QFileSystemWatcher m_watcher;
  QTimer m_debounce;
  QString m_watchedDirectory;
  bool m_started = false;
};

}
