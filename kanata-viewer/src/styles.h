#pragma once

#include "models.h"
#include <common-qt/theme.h>
#include <QColor>
#include <QString>

// Colour scheme for Kanata keyboard rendering.

struct KeyColorScheme {
  QColor bg;
  QColor border;
  QColor action;
  QColor primary;
  QColor sub;
};

namespace KanataStyle {

/// A keycap tinted with one theme accent: the surface is the accent mixed into
/// the window background, so a palette change in libs/common-qt reaches the
/// keyboard instead of a second colour table living here.
inline KeyColorScheme accented(const QColor &accent) {
  return {CommonUi::tintedSurface(accent, 0.20), CommonUi::tintedSurface(accent, 0.55), accent,
          CommonUi::themeColor(CommonUi::ColorRole::PrimaryText),
          CommonUi::themeColor(CommonUi::ColorRole::SecondaryText)};
}

/// Muted keys (transparent, no-op) keep the surface and drop the saturation.
inline KeyColorScheme muted(double surfaceAmount) {
  const QColor ink = CommonUi::themeColor(CommonUi::ColorRole::PrimaryText);
  return {CommonUi::tintedSurface(ink, surfaceAmount),
          CommonUi::tintedSurface(ink, surfaceAmount + 0.06),
          CommonUi::themeColor(CommonUi::ColorRole::DimText),
          CommonUi::themeColor(CommonUi::ColorRole::DimText),
          CommonUi::themeColor(CommonUi::ColorRole::DimText)};
}

} // namespace KanataStyle

inline KeyColorScheme getKeyColorScheme(KeyCategory cat) {
  switch (cat) {
  case KeyCategory::Modifier:
    return KanataStyle::accented(CommonUi::themeColor(CommonUi::ColorRole::Accent));
  case KeyCategory::LayerNav:
    return KanataStyle::accented(CommonUi::themeColor(CommonUi::ColorRole::Violet));
  case KeyCategory::TapHold:
    return KanataStyle::accented(CommonUi::themeColor(CommonUi::ColorRole::Success));
  case KeyCategory::Cmd:
    return KanataStyle::accented(CommonUi::themeColor(CommonUi::ColorRole::Error));
  case KeyCategory::MediaHw:
    return KanataStyle::accented(CommonUi::themeColor(CommonUi::ColorRole::Warning));
  case KeyCategory::Special:
    return KanataStyle::accented(CommonUi::themeColor(CommonUi::ColorRole::Orange));
  case KeyCategory::Trans:
    return KanataStyle::muted(0.04);
  case KeyCategory::Noop:
    return KanataStyle::muted(0.02);
  case KeyCategory::Default:
  default:
    return {CommonUi::themeColor(CommonUi::ColorRole::Surface),
            CommonUi::themeColor(CommonUi::ColorRole::Border),
            CommonUi::themeColor(CommonUi::ColorRole::Accent),
            CommonUi::themeColor(CommonUi::ColorRole::PrimaryText),
            CommonUi::themeColor(CommonUi::ColorRole::SecondaryText)};
  }
}
