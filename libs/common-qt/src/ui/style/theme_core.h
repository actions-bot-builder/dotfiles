#pragma once

// Value-only theme logic shared by the Widgets style and the QML bridge.
// This header deliberately requires only Qt Core and Gui.
#include "generated_theme_roles.h"
#include "generated_theme_aliases.h"
#include <algorithm>
#include <cmath>

namespace CommonUi::ThemeCore {

inline std::optional<std::string_view> defaultTokenHex(const QString &token) {
  for (const ThemeToken &entry : kThemeTokens) {
    if (token == QLatin1String(entry.token.data(),
                               static_cast<qsizetype>(entry.token.size()))) {
      return entry.hex;
    }
  }
  return std::nullopt;
}

inline QString resolveTokenValue(const QString &token, const QHash<QString, QColor> &colors,
                                 int depth = 0) {
  const QString name = token.startsWith(QLatin1Char('@')) ? token.mid(1) : token;
  if (colors.contains(name)) {
    return colors.value(name).name();
  }
  if (depth < 4) {
    for (const StylePrivate::ThemeAlias &alias : StylePrivate::kThemeAliases) {
      if (token == QLatin1String(alias.token.data(),
                                 static_cast<qsizetype>(alias.token.size()))) {
        return resolveTokenValue(
            QLatin1String(alias.target.data(),
                          static_cast<qsizetype>(alias.target.size())),
            colors, depth + 1);
      }
    }
  }
  const std::optional<std::string_view> fallback = defaultTokenHex(token);
  return fallback
             ? QString::fromLatin1(fallback->data(),
                                   static_cast<qsizetype>(fallback->size()))
             : QString();
}

struct ThemeFontStep {
  FontScale scale;
  const char *token;
  int delta;
};

#include "generated_theme_font_steps.inc"
#include "generated_theme_metrics.inc"

// Keep sparse overrides separate from the desktop defaults. The QML API
// exposes missing keys as undefined, including invalid metric values.
inline ThemeConfig readOverrides(const QJsonObject &stored, QVariantMap *present = nullptr) {
  ThemeConfig config;
  const auto colors = stored.value(QStringLiteral("colors")).toObject();
  for (const auto &entry : kEditorTokens) {
    const auto name = QString::fromLatin1(entry.name.data(), entry.name.size());
    const QColor color(colors.value(name).toString());
    if (color.isValid())
      config.colors.insert(name, color);
  }
  const auto scores = stored.value(QStringLiteral("score_colors")).toObject();
  for (auto it = scores.begin(); it != scores.end(); ++it) {
    bool ok = false;
    const auto threshold = it.key().toDouble(&ok);
    const QColor color(it.value().toString());
    if (ok && std::isfinite(threshold) && color.isValid())
      config.scoreColors.insert(threshold, color);
  }
  for (const ThemeMetricDescriptor &metric : metrics) {
    const QString key = QString::fromLatin1(metric.name);
    const auto value = stored.value(key);
    const double n = value.toDouble();
    if (!value.isDouble() || !std::isfinite(n) || std::floor(n) != n)
      continue;
    const auto bounded = static_cast<int>(std::clamp(n, double(metric.minimum), double(metric.maximum)));
    config.*metric.field = bounded;
    if (present)
      present->insert(key, bounded);
  }
  return config;
}

inline QMap<double, QColor> defaultScoreStops() {
  // REGRESSION GUARD: 6.0-7.4 ratings (e.g. 70-74% AniList titles) use warm
  // neutral ScoreMid, NOT AccentRed. Reserve muted ScoreLow strictly for < 6.0.
  return {
      {DesignTokens::Badge::ScoreThresholdLow, QColor(Palette::ScoreLow)},
      {DesignTokens::Badge::ScoreThresholdDecent, QColor(Palette::ScoreMid)},
      {DesignTokens::Badge::ScoreThresholdMid, QColor(Palette::ScoreGood)},
      {DesignTokens::Badge::ScoreThresholdHigh, QColor(Palette::ScoreHigh)},
      {DesignTokens::Badge::ScoreThresholdExcellent, QColor(Palette::ScoreExcellent)},
      {DesignTokens::Badge::ScoreThresholdExceptional, QColor(Palette::ScoreExceptional)},
  };
}

inline QColor scoreColor(double score, const QMap<double, QColor> &stops, const QColor &empty) {
  if (!(score > 0.0) || stops.isEmpty())
    return empty;
  const auto upper = stops.upperBound(score);
  return upper == stops.cbegin() ? upper.value() : std::prev(upper).value();
}

inline double linearChannel(double srgb) {
  return srgb <= 0.03928 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
}

inline double relativeLuminance(const QColor &color) {
  return 0.2126 * linearChannel(color.redF()) + 0.7152 * linearChannel(color.greenF()) +
         0.0722 * linearChannel(color.blueF());
}

inline double contrastRatio(const QColor &first, const QColor &second) {
  const double a = relativeLuminance(first);
  const double b = relativeLuminance(second);
  return (std::max(a, b) + 0.05) / (std::min(a, b) + 0.05);
}

inline QColor contrast(const QColor &background, const QColor &primary, const QColor &onAccent) {
  if (!background.isValid())
    return primary;
  return contrastRatio(background, onAccent) >= contrastRatio(background, primary) ? onAccent : primary;
}

inline QColor mixColor(const QColor &from, const QColor &to, qreal amount) {
  const qreal t = std::clamp(amount, 0.0, 1.0);
  return QColor(qRound(from.red() + t * (to.red() - from.red())),
                qRound(from.green() + t * (to.green() - from.green())),
                qRound(from.blue() + t * (to.blue() - from.blue())),
                qRound(from.alpha() + t * (to.alpha() - from.alpha())));
}

inline QColor pressedShade(const QColor &fill) {
  // Derived from the button's own fill, so a green button presses onto a deeper
  // green and a pastel accent keeps its hue instead of jumping to a palette
  // colour that belongs to no variant.
  return fill.isValid() ? fill.darker(ButtonPressedShadePercent) : fill;
}

inline QColor buttonFill(bool enabled, bool checked, const QColor &rest,
                         const QColor &hovered, const QColor &disabled,
                         const QColor &selected, const QColor &selectedHover,
                         qreal hover, qreal press) {
  if (!enabled)
    return disabled;
  const auto interpolate = [](const QColor &from, const QColor &to, qreal amount) {
    if (amount <= 0)
      return from;
    if (amount >= 1)
      return to;
    return mixColor(from, to, amount);
  };
  if (checked)
    return interpolate(selected, selectedHover, hover);
  return interpolate(interpolate(rest, hovered, hover), pressedShade(rest), press);
}

struct VariantColors {
  QColor fill;
  QColor hoverFill;
  QColor border;
  QColor ink;
  bool dashed = false;
  bool transparent = false;
};

template <typename Color>
VariantColors buttonVariant(std::optional<StyleVariant> variant, bool small, Color colour) {
  VariantColors result{colour(ButtonRest), colour(small ? ButtonCompactHover : ButtonHover),
                       colour(ColorRole::Border), colour(ColorRole::PrimaryText)};
  const auto contrastTextColor = [&](const QColor &fill) {
    return contrast(fill, colour(ColorRole::PrimaryText), colour(ColorRole::TextOnAccent));
  };
  const auto tintedSurface = [&](const QColor &tint, double amount) {
    return mixColor(colour(ColorRole::WindowBackground), tint, amount);
  };
  const auto set = [&result](const QColor &fill, const QColor &hover, const QColor &ink) {
    result.fill = fill;
    result.hoverFill = hover;
    result.ink = ink;
  };

  if (!variant) {
    return result;
  }

  switch (*variant) {
  case StyleVariant::Success: {
    const QColor fill = colour(ColorRole::Success);
    set(fill, colour(ColorRole::SuccessText), contrastTextColor(fill));
    break;
  }
  case StyleVariant::Danger: {
    const QColor fill = colour(ColorRole::Error);
    set(fill, colour(ColorRole::ErrorText), contrastTextColor(fill));
    break;
  }
  case StyleVariant::Error:
    result.fill = tintedSurface(colour(ColorRole::Error), 0.22);
    result.hoverFill = tintedSurface(colour(ColorRole::Error), 0.34);
    result.border = colour(ColorRole::ErrorText);
    result.ink = colour(ColorRole::ErrorText);
    break;
  case StyleVariant::Primary: {
    const QColor fill = colour(ColorRole::Accent);
    set(fill, colour(ColorRole::AccentHover), contrastTextColor(fill));
    break;
  }
  case StyleVariant::Accent:
    result.fill = colour(ColorRole::FocusedSurface);
    result.hoverFill = colour(ColorRole::Selection);
    result.border = colour(ColorRole::Accent);
    result.ink = colour(ColorRole::PrimaryText);
    break;
  case StyleVariant::Muted:
    result.fill = colour(ColorRole::RaisedSurface);
    result.hoverFill = colour(ColorRole::InactiveSelection);
    result.border = colour(ColorRole::Border);
    result.ink = colour(ColorRole::SecondaryText);
    break;
  case StyleVariant::PanelButton:
    result.fill = mixColor(colour(ColorRole::Surface), colour(ColorRole::RaisedSurface), 0.12);
    result.hoverFill =
        mixColor(colour(ColorRole::Surface), colour(ColorRole::ElevatedSurface), 0.5);
    result.border = Qt::transparent;
    result.ink = colour(ColorRole::SecondaryText);
    break;
  // REGRESSION GUARD: Secondary semantic variants (Gold, Warning, DarkGreen,
  // Purple, Error) use tinted dark surfaces + accent ink/border instead of
  // solid pastel fills so controls do not compete with content.
  case StyleVariant::Gold:
  case StyleVariant::Warning: {
    result.fill = colour(ColorRole::ButtonWarningTint);
    result.hoverFill = mixColor(colour(ColorRole::ButtonWarningTint), colour(ColorRole::Warning), 0.28);
    result.border = colour(ColorRole::ButtonWarningTintBorder);
    result.ink = colour(ColorRole::Warning);
    break;
  }
  case StyleVariant::DarkGreen: {
    result.fill = colour(ColorRole::ButtonSuccessTint);
    result.hoverFill = mixColor(colour(ColorRole::ButtonSuccessTint), colour(ColorRole::Success), 0.28);
    result.border = colour(ColorRole::ButtonSuccessTintBorder);
    result.ink = colour(ColorRole::Success);
    break;
  }
  case StyleVariant::Purple:
    result.fill = tintedSurface(colour(ColorRole::VioletDeep), 0.35);
    result.hoverFill = tintedSurface(colour(ColorRole::Violet), 0.28);
    result.border = colour(ColorRole::VioletDeep);
    result.ink = colour(ColorRole::Violet);
    break;
  case StyleVariant::Blue:
    result.fill = colour(ColorRole::Selection);
    result.hoverFill = colour(ColorRole::SelectionHover);
    result.border = colour(ColorRole::AccentHover);
    result.ink = colour(ColorRole::PrimaryText);
    break;
  case StyleVariant::Pill:
    result.fill = colour(ColorRole::RaisedSurface);
    result.hoverFill = colour(ColorRole::Selection);
    result.border = colour(ColorRole::Border);
    result.ink = colour(ColorRole::AccentText);
    break;
  case StyleVariant::ColorPickerEmpty:
    result.fill = colour(ColorRole::FocusedSurface);
    result.hoverFill = colour(ColorRole::Selection);
    result.border = colour(ColorRole::Border);
    result.ink = colour(ColorRole::SecondaryText);
    result.dashed = true;
    break;
  case StyleVariant::DashedAdd:
    result.fill = colour(ColorRole::RaisedSurface);
    result.hoverFill = colour(ColorRole::FocusedSurface);
    result.border = Qt::transparent;
    result.ink = colour(ColorRole::AccentText);
    break;
  case StyleVariant::Flat:
    result.fill = Qt::transparent;
    result.hoverFill = Qt::transparent;
    result.border = Qt::transparent;
    result.transparent = true;
    break;
  default:
    break;
  }
  return result;
}

} // namespace CommonUi::ThemeCore
