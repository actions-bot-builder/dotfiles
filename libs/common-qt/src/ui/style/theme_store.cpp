#include "common-qt/theme.h"

#include "common-qt/design_tokens.h"
#include "common-qt/json_store.h"
#include "common-qt/row_selection_delegate.h"
#include "common-qt/text_utils.h"

#include <common-qt/widgets.h>
#include <QAbstractScrollArea>
#include <QAbstractButton>
#include <QApplication>
#include <QAbstractSlider>
#include <QAbstractSpinBox>
#include <QCache>
#include <QDebug>
#include <QFile>
#include <QIcon>
#include <QSet>
#include <QStyle>
#include <QPolygonF>
#include <QTabBar>
#include <QTableView>
#include <QStyledItemDelegate>
#include <QStyleOptionViewItem>
#include <QFileSystemWatcher>

#include "style_private.h"
#include "generated_theme_aliases.h"

#include <array>
#include <optional>
#include <string_view>

namespace CommonUi {

namespace {

/// Process-wide, because one QApplication renders one theme. Set before
/// applyTheme(); nothing restyles itself afterwards.
qreal g_uiScaleFactor = 1.0;

/// Runtime theme overrides. Empty until applyTheme() reads the shared file, so
/// a widget built before that still gets the Palette defaults.
ThemeConfig g_themeConfig;
bool g_themeConfigLoaded = false;
/// Expanded snippet -> the token source it was produced from, so applyTheme()
/// can re-expand a widget's stylesheet after the palette changes. Bounded: it
/// is a convenience for widgets that bypassed setThemedStyleSheet(), not an
/// authoritative registry, so the least recently used entries may be dropped.
QCache<QString, QString> g_themedStylesheetSources(512);

using ThemeCore::EditorToken;
using ThemeCore::kEditorTokens;
using ThemeCore::kThemeTokens;
using ThemeCore::roleToken;
using ThemeCore::ThemeToken;

using ThemeCore::defaultTokenHex;

QString resolveTokenValue(const QString &token) {
  return ThemeCore::resolveTokenValue(token, g_themeConfig.colors);
}

/// Longest token first: `@accent-text` must win over `@accent` and
/// `@selection-hover` over `@selection`, so a shorter name cannot eat the
/// prefix of a longer one.
const QVector<ThemeToken> &sortedThemeTokens() {
  static const QVector<ThemeToken> tokens = [] {
    QVector<ThemeToken> sorted(std::begin(kThemeTokens), std::end(kThemeTokens));
    for (const StylePrivate::ThemeAlias &alias : StylePrivate::kThemeAliases) {
      sorted.push_back({alias.token, {}});
    }
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const ThemeToken &lhs, const ThemeToken &rhs) {
                       return lhs.token.size() > rhs.token.size();
                     });
    return sorted;
  }();
  return tokens;
}

/// The stylesheet is authored in unscaled pixels and scaled once at the end.
/// Scaling the authored values (rather than measuring them at the target size)
/// keeps every proportion -- borders, paddings, control heights, radii -- in
/// step with the font, which is what a UI zoom is supposed to do.
QString scaleQssPixels(const QString &qss, qreal scale) {
  if (qFuzzyCompare(scale, 1.0)) {
    return qss;
  }
  static const QRegularExpression pxValue(QStringLiteral("(-?\\d+)px"));

  QString scaled;
  scaled.reserve(qss.size() + qss.size() / 20);
  qsizetype last = 0;
  QRegularExpressionMatchIterator it = pxValue.globalMatch(qss);
  while (it.hasNext()) {
    const QRegularExpressionMatch match = it.next();
    scaled += qss.mid(last, match.capturedStart() - last);
    bool ok = false;
    const int value = match.captured(1).toInt(&ok);
    scaled += ok ? QString::number(qRound(value * scale)) + QStringLiteral("px")
                 : match.captured(0);
    last = match.capturedEnd();
  }
  scaled += qss.mid(last);
  return scaled;
}

}
void setUiScaleFactor(qreal scale) {
  g_uiScaleFactor = std::clamp(scale, 0.75, 3.0);
}

qreal uiScaleFactor() { return g_uiScaleFactor; }

int scalePx(int basePixels) { return qRound(basePixels * g_uiScaleFactor); }

qreal emphasisBorderWidth() { return DesignTokens::Geometry::EmphasisBorderWidth * g_uiScaleFactor; }

const QString *themedStylesheetSource(const QString &expanded) {
  return g_themedStylesheetSources.object(expanded);
}

namespace {

void ensureThemeConfigLoaded() {
  if (!g_themeConfigLoaded) {
    g_themeConfig = loadThemeConfig();
    g_themeConfigLoaded = true;
  }
}

/// Two points below `basePx`, converted back to whole pixels at 96 DPI.
int hintPxForBase(int basePx) {
  constexpr double kPointsPerPixel = 72.0 / 96.0;
  return qRound((basePx * kPointsPerPixel - 2.0) / kPointsPerPixel);
}

/// Metrics the theme editor can change, expanded like the colour tokens so an
/// app snippet can ask for the shared radius/height instead of guessing one.
QVector<QPair<QString, QString>> metricTokens() {
  ensureThemeConfigLoaded();
  const int radius = std::max(0, g_themeConfig.cornerRadiusPx);
  const int controlHeight = std::max(16, g_themeConfig.controlHeightPx);
  const int baseFont = std::clamp(g_themeConfig.baseFontPx, 9, 24);
  const auto pxToken = [](int value) {
    return QString::number(value) + QStringLiteral("px");
  };
  QVector<QPair<QString, QString>> tokens = {
      {QStringLiteral("@radius-lg"), QString::number(radius + 1) + QStringLiteral("px")},
      {QStringLiteral("@radius-sm"),
       QString::number(std::max(0, radius - 1)) + QStringLiteral("px")},
      {QStringLiteral("@radius-xs"),
       QString::number(std::max(0, radius - 2)) + QStringLiteral("px")},
      {QStringLiteral("@radius"), QString::number(radius) + QStringLiteral("px")},
      {QStringLiteral("@control-height"), QString::number(controlHeight) + QStringLiteral("px")},
      {QStringLiteral("@control-content-height"),
       QString::number(std::max(8, controlHeight - 4)) + QStringLiteral("px")},
  };
  // Type scale, derived from the user's base size so the steps keep their
  // proportions: 10 11 12 13 14 16 20 24 at the default 13 px.
  for (const ThemeCore::ThemeFontStep &step : ThemeCore::fontSteps) {
    tokens.append({QString::fromLatin1(step.token),
                   pxToken(std::max(ThemeCore::minimumFontPx, baseFont + step.delta))});
  }
  for (const auto &[token, value] : {
           std::pair{"@space-2", DesignTokens::Spacing::Space2},
           std::pair{"@space-4", DesignTokens::Spacing::Space4},
           std::pair{"@space-8", DesignTokens::Spacing::Space8},
           std::pair{"@space-12", DesignTokens::Spacing::Space12},
           std::pair{"@space-16", DesignTokens::Spacing::Space16},
           std::pair{"@space-24", DesignTokens::Spacing::Space24},
           std::pair{"@space-32", DesignTokens::Spacing::Space32},
           std::pair{"@space-48", DesignTokens::Spacing::Space48},
       }) {
    tokens.append({QString::fromLatin1(token), pxToken(value)});
  }
  return tokens;
}

}
namespace {

QString g_themeConfigPathOverride;

}

void setThemeConfigFile(const QString &path) { g_themeConfigPathOverride = path; }

QString themeConfigFile() { return g_themeConfigPathOverride; }

QString themeConfigPath() {
  if (!g_themeConfigPathOverride.isEmpty()) {
    return g_themeConfigPathOverride;
  }
  return JsonStore::configPath(QStringLiteral("commonui"),
                               QStringLiteral("theme.json"));
}

QStringList themeColorTokenNames() {
  QStringList names;
  for (const EditorToken &entry : kEditorTokens) {
    names.append(QString::fromLatin1(entry.name.data(),
                                    static_cast<qsizetype>(entry.name.size())));
  }
  return names;
}

QString themeColorTokenLabel(const QString &token) {
  for (const EditorToken &entry : kEditorTokens) {
    if (token == QLatin1String(entry.name.data(),
                               static_cast<qsizetype>(entry.name.size()))) {
      return QString::fromLatin1(entry.label.data(),
                                 static_cast<qsizetype>(entry.label.size()));
    }
  }
  return token;
}

ThemeConfig defaultThemeConfig() {
  ThemeConfig config;
  for (const EditorToken &entry : kEditorTokens) {
    const QString token = QStringLiteral("@") +
        QLatin1String(entry.name.data(),
                      static_cast<qsizetype>(entry.name.size()));
    const std::optional<std::string_view> hex = defaultTokenHex(token);
    if (hex) {
      config.colors.insert(
          QString::fromLatin1(entry.name.data(),
                              static_cast<qsizetype>(entry.name.size())),
          QColor(QString::fromLatin1(hex->data(),
                                    static_cast<qsizetype>(hex->size()))));
    }
  }
  config.scoreColors = ThemeCore::defaultScoreStops();
  return config;
}

ThemeConfig themeConfigFromJson(const QJsonObject &stored) {
  ThemeConfig config = ThemeCore::readOverrides(stored);
  auto defaults = defaultThemeConfig();
  defaults.colors.insert(config.colors);
  config.colors = std::move(defaults.colors);
  if (config.scoreColors.isEmpty())
    config.scoreColors = std::move(defaults.scoreColors);
  return config;
}

QJsonObject themeConfigToJson(const ThemeConfig &config) {
  QJsonObject colors;
  for (auto it = config.colors.begin(); it != config.colors.end(); ++it) {
    colors.insert(it.key(), it.value().name());
  }
  QJsonObject scoreColors;
  for (auto it = config.scoreColors.cbegin(); it != config.scoreColors.cend(); ++it) {
    if (std::isfinite(it.key()) && it.value().isValid()) {
      scoreColors.insert(QString::number(it.key(), 'g', 6), it.value().name());
    }
  }
  QJsonObject root;
  root.insert(QStringLiteral("colors"), colors);
  root.insert(QStringLiteral("score_colors"), scoreColors);
  for (const auto &metric : ThemeCore::metrics)
    root.insert(QString::fromLatin1(metric.name),
                std::clamp(config.*metric.field, metric.minimum, metric.maximum));
  return root;
}

ThemeConfig loadThemeConfig() {
  return themeConfigFromJson(JsonStore::read(themeConfigPath()));
}

bool saveThemeConfig(const ThemeConfig &config) {
  return JsonStore::write(themeConfigPath(), themeConfigToJson(config));
}

std::span<const ThemeMetricDescriptor> themeMetricDescriptors() {
  return ThemeCore::metrics;
}

QVector<ThemeConfigChange> diffThemeConfigs(const ThemeConfig &before,
                                            const ThemeConfig &after) {
  QVector<ThemeConfigChange> changes;
  for (const QString &token : themeColorTokenNames()) {
    const QColor beforeColor = before.colors.value(token);
    const QColor afterColor = after.colors.value(token);
    if (beforeColor == afterColor) {
      continue;
    }
    changes.append({themeColorTokenLabel(token), beforeColor.name(), afterColor.name(),
                    beforeColor, afterColor});
  }
  QSet<double> scoreThresholds;
  for (auto it = before.scoreColors.cbegin(); it != before.scoreColors.cend(); ++it) {
    scoreThresholds.insert(it.key());
  }
  for (auto it = after.scoreColors.cbegin(); it != after.scoreColors.cend(); ++it) {
    scoreThresholds.insert(it.key());
  }
  QList<double> sortedThresholds(scoreThresholds.cbegin(), scoreThresholds.cend());
  std::sort(sortedThresholds.begin(), sortedThresholds.end());
  for (const double threshold : sortedThresholds) {
    const QColor beforeColor = before.scoreColors.value(threshold);
    const QColor afterColor = after.scoreColors.value(threshold);
    if (beforeColor == afterColor) {
      continue;
    }
    changes.append({QStringLiteral("Score %1").arg(QString::number(threshold, 'g', 6)),
                    beforeColor.isValid() ? beforeColor.name() : QStringLiteral("unset"),
                    afterColor.isValid() ? afterColor.name() : QStringLiteral("unset"),
                    beforeColor, afterColor});
  }

  for (const ThemeMetricDescriptor &metric : themeMetricDescriptors()) {
    const int beforeValue = before.*metric.field;
    const int afterValue = after.*metric.field;
    if (beforeValue == afterValue) {
      continue;
    }
    const auto text = [&metric](int value) {
      if (*metric.minimumLabel && value <= metric.minimum) {
        return QString::fromUtf8(metric.minimumLabel);
      }
      return QString::number(value) + QStringLiteral(" px");
    };
    changes.append({QString::fromUtf8(metric.label), text(beforeValue), text(afterValue),
                    QColor(), QColor()});
  }
  return changes;
}

ThemeConfig currentThemeConfig() {
  ensureThemeConfigLoaded();
  return g_themeConfig;
}

void applyThemeConfig(const ThemeConfig &config) {
  g_themeConfig = config;
  g_themeConfigLoaded = true;

  // A live preview (a theme editor) changes the running config without writing
  // theme.json, so the file watcher never fires. Notify the installed style
  // explicitly: widgets such as ScoreBadge repaint from its themeChanged().
  auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
  QStyle *style = app ? app->style() : nullptr;
  if (style && style->metaObject()->indexOfSignal("themeChanged()") >= 0) {
    QMetaObject::invokeMethod(style, "themeChanged", Qt::DirectConnection);
  }
}

ThemeConfig reloadThemeConfig() {
  g_themeConfig = loadThemeConfig();
  g_themeConfigLoaded = true;
  return g_themeConfig;
}

ThemeWatcher &themeWatcher() {
  // Owned by the application, not by a function-local static: a static QObject
  // outlives QCoreApplication and then tears down its QFileSystemWatcher after
  // the event dispatcher is gone. QPointer covers the call before an
  // application exists (and a rebuilt one in tests).
  static QPointer<ThemeWatcher> watcher;
  if (!watcher) {
    watcher = new ThemeWatcher(QCoreApplication::instance());
  }
  return *watcher;
}

QString themedQss(const QString &qss) {
  ensureThemeConfigLoaded();
  QString expanded = qss;
  for (const ThemeToken &token : sortedThemeTokens()) {
    const QLatin1StringView tokenView(
        token.token.data(), static_cast<qsizetype>(token.token.size()));
    const QString value = resolveTokenValue(QString::fromLatin1(
        token.token.data(), static_cast<qsizetype>(token.token.size())));
    const QString replacement =
        value.isEmpty()
            ? QString::fromLatin1(token.hex.data(),
                                  static_cast<qsizetype>(token.hex.size()))
            : value;
    expanded.replace(tokenView, replacement);
  }
  // Longest token first, so `@space-48` cannot be eaten by `@space-4`.
  QVector<QPair<QString, QString>> metrics = metricTokens();
  std::stable_sort(metrics.begin(), metrics.end(),
                   [](const auto &lhs, const auto &rhs) {
                     return lhs.first.size() > rhs.first.size();
                   });
  for (const auto &metric : metrics) {
    expanded.replace(metric.first, metric.second);
  }
  if (expanded != qss) {
    g_themedStylesheetSources.insert(expanded, new QString(qss));
  }
  return expanded;
}

void setThemedStyleSheet(QWidget *widget, const QString &qss) {
  if (widget) {
    widget->setProperty(CommonUi::StyleProperties::ThemeQss, qss);
    widget->setStyleSheet(themedQss(qss));
  }
}

namespace {

void syncButtonInk(QAbstractButton *button) {
  if (!button) {
    return;
  }
  const QColor ink = StylePrivate::buttonInk(
      button, button->isEnabled(), button->isCheckable() && button->isChecked());
  if (!ink.isValid()) {
    return;
  }
  QPalette palette = button->palette();
  palette.setColor(QPalette::ButtonText, ink);
  button->setPalette(palette);
  // The icon is tinted where it is painted (StylePrivate::paintIcon), so the
  // button keeps the source artwork: a theme change or a disable re-inks it
  // without rewriting button->icon(), and other consumers of the icon still see
  // the original colours.
}

} // namespace

QIcon checkmarkIcon() {
  // Painted, not written out: an icon takes pixels directly, so nothing has to
  // hit the filesystem (and no per-process directory has to be cleaned up).
  constexpr int kExtent = 16;
  QPixmap pixmap(kExtent, kExtent);
  pixmap.fill(Qt::transparent);

  QPainter painter(&pixmap);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(themeColor(ColorRole::PrimaryText), 2.0, Qt::SolidLine, Qt::RoundCap,
                      Qt::RoundJoin));
  QPolygonF checkmark;
  checkmark << QPointF(3.2, 8.4) << QPointF(6.4, 11.8) << QPointF(12.8, 4.2);
  painter.drawPolyline(checkmark);
  painter.end();

  return QIcon(pixmap);
}

QString getApplicationStylesheet(const QString &extraRules) {
  // The style paints every widget now: the only rules left are an app's own
  // additions, still expanded through the shared tokens so they follow theme
  // changes.
  if (extraRules.isEmpty()) {
    return QString();
  }
  return scaleQssPixels(themedQss(extraRules), g_uiScaleFactor);
}

int smallControlHeight() {
  ensureThemeConfigLoaded();
  return scalePx(std::max(16, g_themeConfig.controlHeightPx));
}

int tabBarGap() {
  ensureThemeConfigLoaded();
  return scalePx(DesignTokens::Tabs::Gap);
}

int themeFontPixelSize() {
  ensureThemeConfigLoaded();
  return scalePx(g_themeConfig.baseFontPx);
}

int hintFontPixelSize() {
  ensureThemeConfigLoaded();
  return scalePx(hintPxForBase(g_themeConfig.baseFontPx));
}

void setCompact(QWidget *widget, bool compact) {
  if (!widget) {
    return;
  }
  // Removing the property (rather than writing false) is what restores the
  // widget's regular metrics, and it is a geometry contract property, so the
  // event filter re-measures the control.
  widget->setProperty(StyleProperties::Compact, compact ? QVariant(true) : QVariant());
}

void setValidationError(QWidget *widget, bool error) {
  if (!widget) {
    return;
  }
  widget->setProperty(StyleProperties::Validation, error ? QVariant(true) : QVariant());
}

void recolorButtonIcon(QAbstractButton *button) {
  if (!button) {
    return;
  }
  const QIcon source = button->icon();
  if (source.isNull()) {
    return;
  }
  // Match the shared button-label painter. The palette's default ButtonText
  // can stay light even when a variant uses a light fill and dark foreground.
  const QColor ink = StylePrivate::buttonInk(
      button, button->isEnabled(), button->isCheckable() && button->isChecked());
  if (!ink.isValid()) {
    return;
  }
  const QSize size = button->iconSize().isValid()
                         ? button->iconSize()
                         : source.actualSize(QSize(DesignTokens::Button::IconSize,
                                                   DesignTokens::Button::IconSize));
  if (size.isEmpty()) {
    return;
  }
  const qreal dpr = button->devicePixelRatioF();
  const QPixmap pixmap = source.pixmap(size, dpr, QIcon::Normal);
  if (pixmap.isNull()) {
    return;
  }

  // Keep multi-colour artwork intact; one-colour glyphs use the same ink as
  // the label and retain their antialiased alpha.
  const QPixmap tinted = StylePrivate::recolorMonochromeIcon(pixmap, ink);
  if (tinted.cacheKey() != pixmap.cacheKey()) {
    button->setIcon(QIcon(tinted));
  }
}

QString themeColorToken(ColorRole role) {
  const char *token = roleToken(role);
  return token ? QString::fromLatin1(token) : QString();
}

namespace {

int fontScaleDelta(FontScale scale) {
  for (const ThemeCore::ThemeFontStep &step : ThemeCore::fontSteps) {
    if (step.scale == scale) {
      return step.delta;
    }
  }
  return StylePrivate::kInheritedFontScale;
}

}

QFont themeFont(FontScale scale, bool bold) {
  const int delta = fontScaleDelta(scale);
  // A default-constructed QFont starts from the application font, which the
  // style sizes to base_font_px. Inherit must leave the pixel size unset so
  // the caller's font supplies it.
  QFont font = delta == StylePrivate::kInheritedFontScale ? QFont(QString()) : QFont();
  if (delta != StylePrivate::kInheritedFontScale) {
    font.setPixelSize(
        std::max(ThemeCore::minimumFontPx, themeFontPixelSize() + scalePx(delta)));
  }
  font.setBold(bold);
  return font;
}

void setTextStyle(QWidget *widget, const TextStyle &style) {
  if (!widget) {
    return;
  }
  // Properties, not a stylesheet: the style resolves them at polish time and
  // re-resolves them when the theme changes.
  widget->setProperty(StyleProperties::TextRole, static_cast<int>(style.colour));
  widget->setProperty(StyleProperties::FontScale, fontScaleDelta(style.scale));
  widget->setProperty(StyleProperties::Bold, style.bold);
  widget->setProperty(StyleProperties::Mono, style.monospace);
  StylePrivate::applyTextStyle(widget);
  widget->update();
}

void makeFlat(QWidget *widget) {
  if (!widget) {
    return;
  }
  setStyleVariant(widget, StyleVariant::Flat);
  // A flat widget paints nothing behind itself, but Qt's auto-fill would still
  // paint the palette's window colour over what is behind it. That is how a
  // scroll area's content widget (filled by setWidget()) put a lighter box
  // under a popover's text.
  if (widget->autoFillBackground()) {
    widget->setAutoFillBackground(false);
  }
  if (auto *area = qobject_cast<QAbstractScrollArea *>(widget)) {
    // A scroll area keeps its frame and fills its viewport even with a
    // transparent background, so clear both explicitly.
    area->setFrameShape(QFrame::NoFrame);
    if (QWidget *viewport = area->viewport()) {
      viewport->setAutoFillBackground(false);
    }
  }
}

void setInstanceColors(QWidget *widget, const QColor &fill, const QColor &border,
                       const QColor &ink) {
  if (!widget) {
    return;
  }
  if (!fill.isValid() && !border.isValid() && !ink.isValid()) {
    // No instance colours at all - a swatch that was cleared back to its empty
    // variant. The properties are *removed* rather than set to invalid colours,
    // so a stale ink from the previous value cannot outlive it.
    for (const char *name : {StyleProperties::Fill, StyleProperties::Border, StyleProperties::Ink}) {
      widget->setProperty(name, QVariant());
    }
    StylePrivate::applyTextStyle(widget);
    if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
      syncButtonInk(button);
    }
    widget->update();
    return;
  }
  // Otherwise the border is always written, even when it is invalid:
  // `commonUiBorder` present-but-transparent is how a widget asks for no
  // hairline, which is not the same as "use the variant's" (the property being
  // absent).
  widget->setProperty(StyleProperties::Fill, fill);
  widget->setProperty(StyleProperties::Border, border.isValid() ? border : QColor(Qt::transparent));
  if (ink.isValid()) {
    widget->setProperty(StyleProperties::Ink, ink);
  }
  StylePrivate::applyTextStyle(widget);
  if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
    syncButtonInk(button);
  }
  widget->update();
}

void setInstanceRadius(QWidget *widget, int radiusPx) {
  if (!widget) {
    return;
  }
  widget->setProperty(StyleProperties::Radius, radiusPx);
  widget->update();
}

void setInstanceBorderWidth(QWidget *widget, int widthPx) {
  if (!widget) {
    return;
  }
  widget->setProperty(StyleProperties::BorderWidth, widthPx);
  widget->update();
}

namespace {

struct StyleVariantName {
  StyleVariant variant;
  const char *name;
};

#include "generated_style_variants.inc"

void applyStyleVariantProperty(QWidget *widget, const QVariant &value) {
  if (!widget || widget->property(StyleProperties::Variant) == value) {
    return;
  }
  widget->setProperty(StyleProperties::Variant, value);
  if (QStyle *style = widget->style()) {
    style->unpolish(widget);
    style->polish(widget);
  }
  if (auto *button = qobject_cast<QAbstractButton *>(widget)) {
    syncButtonInk(button);
  }
  widget->update();
}

} // namespace

QString StylePrivate::styleVariantName(StyleVariant variant) {
  for (const StyleVariantName &entry : kStyleVariantNames) {
    if (entry.variant == variant) {
      return QString::fromLatin1(entry.name);
    }
  }
  Q_UNREACHABLE();
}

std::optional<StyleVariant> StylePrivate::styleVariantFromName(const QString &name) {
  for (const StyleVariantName &entry : kStyleVariantNames) {
    if (name == QLatin1String(entry.name)) {
      return entry.variant;
    }
  }
  return std::nullopt;
}

void setStyleVariant(QWidget *widget, StyleVariant variant) {
  applyStyleVariantProperty(widget, StylePrivate::styleVariantName(variant));
}

void clearStyleVariant(QWidget *widget) {
  applyStyleVariantProperty(widget, QVariant());
}

QString styleVariantName(StyleVariant variant) {
  return StylePrivate::styleVariantName(variant);
}

std::optional<StyleVariant> styleVariant(const QWidget *widget) {
  if (!widget) {
    return std::nullopt;
  }
  return StylePrivate::styleVariantFromName(widget->property(StyleProperties::Variant).toString());
}

void setSegmentPosition(QWidget *widget, SegmentPosition position) {
  if (widget) {
    widget->setProperty(StyleProperties::SegmentPosition, static_cast<int>(position));
  }
}

QColor themeColor(ColorRole role) {
  ensureThemeConfigLoaded();
  if (const char *token = roleToken(role)) {
    const QString value = resolveTokenValue(QLatin1String(token));
    if (!value.isEmpty()) {
      return QColor(value);
    }
  }
  return QColor();
}

namespace {

QColor mix(const QColor &from, const QColor &to, double factor) {
  return QColor(qRound(from.red() + factor * (to.red() - from.red())),
                qRound(from.green() + factor * (to.green() - from.green())),
                qRound(from.blue() + factor * (to.blue() - from.blue())));
}

}
QColor rowHoverColor() {
  // Keep reading ColorRole::RowHover so user overrides of `@row-hover` keep
  // their shared translucent alpha; neutral list/table hover reads
  // ThemeCore::TableRowHover directly in PE_PanelItemViewItem.
  QColor color = themeColor(ColorRole::RowHover);
  color.setAlpha(DesignTokens::Color::SurfaceRowHoverAlpha);
  return color;
}

QColor tintedSurface(const QColor &tint, double amount) {
  return mix(themeColor(ColorRole::WindowBackground), tint, std::clamp(amount, 0.0, 1.0));
}

QString scrimCss(int alpha) {
  return rgbaCss(themeColor(ColorRole::WindowBackground), alpha);
}

QString rgbaCss(const QColor &color, int alpha) {
  return QStringLiteral("rgba(%1, %2, %3, %4)")
      .arg(color.red())
      .arg(color.green())
      .arg(color.blue())
      .arg(std::clamp(alpha, 0, 255));
}
QColor contrastTextColor(const QColor &background) {
  return ThemeCore::contrast(background, themeColor(ColorRole::PrimaryText),
                             themeColor(ColorRole::TextOnAccent));
}

QColor interpolateColorRamp(double value, const QVector<QPair<double, QColor>> &stops) {
  if (stops.isEmpty()) {
    return QColor();
  }

  if (value <= stops.first().first) {
    return stops.first().second;
  }
  if (value >= stops.last().first) {
    return stops.last().second;
  }

  for (qsizetype i = 1; i < stops.size(); ++i) {
    const auto &[fromValue, fromColor] = stops.at(i - 1);
    const auto &[toValue, toColor] = stops.at(i);
    if (value <= toValue) {
      if (toValue <= fromValue) {
        return toColor;
      }
      return mix(fromColor, toColor, (value - fromValue) / (toValue - fromValue));
    }
  }
  return stops.last().second;
}

QColor scoreColor(double scoreOutOfTen) {
  ensureThemeConfigLoaded();
  return ThemeCore::scoreColor(scoreOutOfTen, g_themeConfig.scoreColors,
                               themeColor(ColorRole::ElevatedSurface));
}

QColor scoreInkColor(double scoreOutOfTen) {
  if (scoreOutOfTen >= DesignTokens::Badge::ScoreThresholdExcellent) {
    return themeColor(ColorRole::ScoreExcellentInk);
  }
  return contrastTextColor(scoreColor(scoreOutOfTen));
}
namespace {

/// Shortest distance between two hues, in degrees.
double hueDistance(double lhs, double rhs) {
  const double delta = std::fmod(std::abs(lhs - rhs), 360.0);
  return delta > 180.0 ? 360.0 - delta : delta;
}

/// Hues a tag can be, evenly spread so no two are neighbours on the wheel. The
/// theme's eight accents are *not* evenly spread (amber/orange, blue/violet and
/// teal/cyan nearly coincide), so one bucket per accent made some tags
/// indistinguishable whatever the hash said.
constexpr int kTagHueCount = 8;
/// Two tints per hue: the chip stays a tint of an accent, and tags that land on
/// the same hue still differ in lightness.
constexpr int kTagTints = 2;
constexpr double kTagShadeTintStep = 0.16;
/// Faint chips: the second shade lightens the fill, so its ink lightens too.
constexpr int kTagShadeInkLightening = 115;

}

TagStyle getTagStyle(const QString &tag) {
  // Rebuilt per call so theme.json edits apply to existing tag chips immediately.
  struct Accent {
    QColor fill;
    QColor border;
    QColor text;
    double tint;
    double hue;
  };
  const auto hueOf = [](const QColor &colour) {
    return colour.hsvHueF() < 0 ? 0.0 : colour.hsvHueF() * 360.0;
  };
  const QColor green = themeColor(ColorRole::Success);
  const QColor accent = themeColor(ColorRole::Accent);
  const QColor gold = themeColor(ColorRole::Warning);
  const QColor violet = themeColor(ColorRole::Violet);
  const QColor teal = themeColor(ColorRole::Teal);
  const QColor rose = themeColor(ColorRole::Rose);
  const QColor cyan = themeColor(ColorRole::Info);
  const QColor orange = themeColor(ColorRole::Orange);
  const QVector<Accent> accents = {
      {green, green, themeColor(ColorRole::SuccessText), 0.32, hueOf(green)},
      {accent, accent, themeColor(ColorRole::AccentText), 0.35, hueOf(accent)},
      {gold, themeColor(ColorRole::WarningBorder), gold, 0.30, hueOf(gold)},
      {violet, violet, violet.lighter(112), 0.35, hueOf(violet)},
      {teal, teal, cyan, 0.32, hueOf(teal)},
      {rose, rose, rose.lighter(112), 0.32, hueOf(rose)},
      {cyan, cyan, cyan.lighter(108), 0.32, hueOf(cyan)},
      {orange, orange, orange.lighter(108), 0.30, hueOf(orange)},
  };

  // FNV-1a alone leaves the low bits of short strings correlated, so words that
  // share a prefix ("anime", "action", "adult") landed in the same bucket far
  // more often than chance, which is why tags looked alike. A finalizer over the
  // whole word scatters them before a slot is taken.
  const QByteArray key = tag.trimmed().toUpper().toUtf8();
  quint64 hash = 14695981039346656037ull;
  for (const unsigned char byte : key) {
    hash = (hash ^ byte) * 1099511628211ull;
  }
  hash += 0x9e3779b97f4a7c15ull;
  hash = (hash ^ (hash >> 30)) * 0xbf58476d1ce4e5b9ull;
  hash = (hash ^ (hash >> 27)) * 0x94d049bb133111ebull;
  hash ^= hash >> 31;

  const quint64 slot = hash % static_cast<quint64>(kTagHueCount * kTagTints);
  const double slotHue = static_cast<double>(slot % kTagHueCount) * (360.0 / kTagHueCount);
  const bool lighterShade = slot >= static_cast<quint64>(kTagHueCount);

  // The slot takes its richness from the accent nearest its hue, so the chips
  // still read as tints of the theme rather than a separate rainbow.
  const Accent *nearest = &accents.first();
  for (const Accent &accent : accents) {
    if (hueDistance(slotHue, accent.hue) < hueDistance(slotHue, nearest->hue)) {
      nearest = &accent;
    }
  }

  int hue = 0;
  int saturation = 0;
  int value = 0;
  nearest->fill.getHsv(&hue, &saturation, &value);
  const QColor fill = QColor::fromHsvF(slotHue / 360.0, saturation / 255.0, value / 255.0);
  const double tint = nearest->tint + (lighterShade ? kTagShadeTintStep : 0.0);
  const QColor ink = lighterShade ? nearest->text.lighter(kTagShadeInkLightening) : nearest->text;
  return {tintedSurface(fill, tint), nearest->border, ink};
}

ThemeWatcher::ThemeWatcher(QObject *parent) : QObject(parent) {
  m_debounce.setSingleShot(true);
  m_debounce.setInterval(80);
  connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_debounce,
          qOverload<>(&QTimer::start));
  connect(&m_debounce, &QTimer::timeout, this, &ThemeWatcher::themeChanged);
}

ThemeWatcher::~ThemeWatcher() { stop(); }

bool ThemeWatcher::start() {
  const QString directory = QFileInfo(themeConfigPath()).absolutePath();
  if (m_started && directory == m_watchedDirectory) {
    return true;
  }
  if (m_started) {
    m_watcher.removePath(m_watchedDirectory);
    m_started = false;
  }
  if (!QDir().mkpath(directory)) {
    return false;
  }
  m_watchedDirectory = directory;
  m_started = m_watcher.addPath(m_watchedDirectory);
  return m_started;
}

void ThemeWatcher::stop() {
  if (m_started) {
    m_watcher.removePath(m_watchedDirectory);
    m_started = false;
  }
}

}
