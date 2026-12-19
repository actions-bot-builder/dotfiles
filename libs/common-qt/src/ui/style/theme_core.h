#pragma once

// Value-only theme logic shared by the Widgets style and the QML bridge.
// This header deliberately requires only Qt Core and Gui.
#include "generated_theme_roles.h"
#include <algorithm>
#include <cmath>

namespace CommonUi::ThemeCore {

struct Metric {
  const char *name;
  int ThemeConfig::*field;
  int minimum;
  int maximum;
};

inline constexpr Metric metrics[] = {
    {"base_font_px", &ThemeConfig::baseFontPx, 9, 24},
    {"hint_indent_px", &ThemeConfig::hintIndentPx, 0, 40},
    {"corner_radius_px", &ThemeConfig::cornerRadiusPx, 0, 24},
    {"control_height_px", &ThemeConfig::controlHeightPx, 16, 48},
    {"table_row_height_px", &ThemeConfig::tableRowHeightPx, 0, 64},
    {"code_font_px", &ThemeConfig::codeFontPx, 9, 32},
};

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
  for (const Metric &metric : metrics) {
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

inline double linearChannel(double srgb) {
  return srgb <= 0.03928 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
}

inline double relativeLuminance(const QColor &color) {
  return 0.2126 * linearChannel(color.redF()) + 0.7152 * linearChannel(color.greenF()) +
         0.0722 * linearChannel(color.blueF());
}

inline QColor contrast(const QColor &background, const QColor &primary, const QColor &onAccent) {
  if (!background.isValid())
    return primary;
  const double backgroundLuminance = relativeLuminance(background);
  const auto contrastRatio = [backgroundLuminance](const QColor &text) {
    const double textLuminance = relativeLuminance(text);
    const double high = std::max(backgroundLuminance, textLuminance);
    const double low = std::min(backgroundLuminance, textLuminance);
    return (high + 0.05) / (low + 0.05);
  };
  return contrastRatio(onAccent) >= contrastRatio(primary) ? onAccent : primary;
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
  return fill.isValid() ? fill.darker(115) : fill;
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
  case StyleVariant::Gold:
  case StyleVariant::Warning: {
    const QColor fill = colour(ColorRole::Warning);
    result.fill = fill;
    result.hoverFill = colour(ColorRole::WarningText);
    result.border = colour(ColorRole::WarningBorder);
    result.ink = contrastTextColor(fill);
    break;
  }
  case StyleVariant::DarkGreen: {
    const QColor fill = colour(ColorRole::Success);
    result.fill = fill;
    result.hoverFill = colour(ColorRole::SuccessText);
    result.ink = contrastTextColor(fill);
    break;
  }
  case StyleVariant::Purple:
    result.fill = colour(ColorRole::VioletDeep);
    result.hoverFill = colour(ColorRole::Violet);
    result.ink = colour(ColorRole::PrimaryText);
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
