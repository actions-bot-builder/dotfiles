#pragma once

#include <common-qt/theme.h>

#include <QLabel>

// App-side shorthand for the shared theme helpers. Every colour in this app
// comes from CommonUi::ColorRole (or a `@role` token in a stylesheet), so the
// palette in libs/common-qt restyles mymedia without touching these files.
using CommonUi::ColorRole;
using enum CommonUi::ColorRole;
using CommonUi::FontScale;
using CommonUi::makeFlat;
using CommonUi::rgbaCss;
using CommonUi::setTextStyle;
using CommonUi::TextStyle;
namespace TextStyles = CommonUi::TextStyles;
using CommonUi::themeColor;
using CommonUi::tintedSurface;

inline QString getApplicationStylesheet() {
  return CommonUi::getApplicationStylesheet();
}

inline QLabel *createTagBadge(const QString &tag, QWidget *parent = nullptr) {
  return CommonUi::createTagBadge(tag, parent);
}
