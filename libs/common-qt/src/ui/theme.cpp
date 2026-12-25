#include "common-qt/theme.h"

#include "common-qt/design_tokens.h"
#include "common-qt/proxy_style.h"

#include "style/style_private.h"

#include "style/style_internal.h"

#include "common-qt/text_utils.h"

#include <array>
#include <common-qt/widgets.h>
#include <QApplication>
#include <QFile>
#include <QFontMetricsF>
#include <QIcon>
#include <QLabel>
#include <QPlainTextEdit>
#include <QTextDocument>
#include <QTextEdit>

#include <algorithm>
#include <string_view>

namespace CommonUi {
void installShiftWheelHorizontalScroll(QApplication *app) {
  StylePrivate::installEventFilters(app, proxyStyle(app));
}

void installWheelValueGuard(QApplication *app) {
  StylePrivate::installEventFilters(app, proxyStyle(app));
}

void setApplicationIcon(QApplication *app, const QString &iconName) {
  if (!app || iconName.isEmpty()) {
    return;
  }

  QIcon embedded;
  constexpr std::array<std::string_view, 2> iconSuffixes{".svg", ".png"};
  for (const std::string_view suffix : iconSuffixes) {
    const QLatin1String suffixView(suffix.data(),
                                   static_cast<qsizetype>(suffix.size()));
    const QString path = QStringLiteral(":/icons/%1%2").arg(iconName, suffixView);
    if (QFile::exists(path)) {
      embedded = QIcon(path);
      break;
    }
  }

  app->setWindowIcon(embedded.isNull() ? QIcon::fromTheme(iconName)
                                       : QIcon::fromTheme(iconName, embedded));
}

void applyTheme(QApplication *app, const QString &extraRules) {
  if (app) {
    app->setProperty(CommonUi::StyleProperties::ExtraThemeRules, extraRules);
    // The style owns the font, palette and theme watcher; installing it first
    // means the stylesheet below is generated against the live theme.
    ProxyStyle *style = installProxyStyle(app);
    app->setStyleSheet(getApplicationStylesheet(extraRules));
    installShiftWheelHorizontalScroll(app);
    installWheelValueGuard(app);
    themeWatcher().start();

    if (style && !app->property(CommonUi::StyleProperties::ThemeWatcherConnected).toBool()) {
      QObject::connect(style, &ProxyStyle::themeChanged, app, [app]() {
        applyTheme(app, app->property(CommonUi::StyleProperties::ExtraThemeRules).toString());
      });
      app->setProperty(CommonUi::StyleProperties::ThemeWatcherConnected, true);
    }

    // The style owns everything a theme change touches (fonts, property-driven
    // text, re-expanded snippets, table metrics), so the first pass reuses that
    // same path instead of repeating it here.
    for (QWidget *widget : QApplication::allWidgets()) {
      StylePrivate::refreshWidgetAppearance(widget);
    }
  }
}

void applyBrandingFont(QApplication *app) {
  if (!app) {
    return;
  }
  QFont font = app->font();
  const QString primarySans = QString::fromUtf8(DesignTokens::FontFamily::Sans[0]);
  const QString fallbackSans = QString::fromUtf8(DesignTokens::FontFamily::Sans[2]);
  if (QFontDatabase::hasFamily(primarySans)) {
    font.setFamily(primarySans);
    font.setWeight(QFont::Normal);
  } else if (QFontDatabase::hasFamily(fallbackSans)) {
    font.setFamily(fallbackSans);
    font.setWeight(QFont::Light);
  } else {
    // Neither family is installed. Keep the desktop's font instead of asking
    // fontconfig to substitute a family the app never installed.
    return;
  }
  app->setFont(font);
}

QString codeFontFamily() {
  return QString::fromUtf8(DesignTokens::FontFamily::Mono[0]);
}

int codeFontPixelSize() { return currentThemeConfig().codeFontPx; }

namespace {

QFont resolvedCodeFont(const QFont &base, int pixelSize) {
  QFont font = base;
  font.setStyleHint(QFont::Monospace);
  font.setFamily(codeFontFamily());
  // An unknown family resolves to whatever fontconfig substitutes, which is not
  // necessarily monospace, so the substitution is checked rather than trusted.
  if (!QFontInfo(font).fixedPitch()) {
    font.setFamily(QFontDatabase::systemFont(QFontDatabase::FixedFont).family());
  }
  font.setPixelSize(scalePx(pixelSize));
  return font;
}

}
void applyCodeFont(QTextDocument *document, int pixelSize) {
  if (!document) {
    return;
  }
  if (pixelSize <= 0) {
    pixelSize = codeFontPixelSize();
  }
  document->setDefaultFont(resolvedCodeFont(document->defaultFont(), pixelSize));
}

void applyCodeFont(QWidget *widget, int pixelSize) {
  if (!widget) {
    return;
  }
  if (pixelSize <= 0) {
    pixelSize = codeFontPixelSize();
  }
  const QFont font = resolvedCodeFont(widget->font(), pixelSize);
  widget->setFont(font);
  if (auto *plainEdit = qobject_cast<QPlainTextEdit *>(widget)) {
    plainEdit->document()->setDefaultFont(font);
    // A source tab is three columns wide, matching the three-space markers a
    // code editor draws instead of eight-character default stops.
    plainEdit->setTabStopDistance(QFontMetricsF(font).horizontalAdvance(QLatin1Char(' ')) * 3.0);
  } else if (auto *richEdit = qobject_cast<QTextEdit *>(widget)) {
    richEdit->document()->setDefaultFont(font);
  }
}
QLabel *createTagBadge(const QString &tag, QWidget *parent) {
  const TagStyle style = getTagStyle(tag);
  auto *badge = new QLabel(tag, parent);
  // The tag's palette is data, so it reaches the style as an instance fill and
  // ink. The shared panel painter supplies a soft inset shade without a border.
  setInstanceColors(badge, style.bg, QColor(), style.text);
  setInstanceRadius(badge, std::max(0, currentThemeConfig().cornerRadiusPx - 1));
  setTextStyle(badge, {ColorRole::SecondaryText, FontScale::Xs, true});
  // The sheet's `padding: 2px 8px`: the label's own text inset, since the style
  // paints the panel over the whole widget rect.
  badge->setContentsMargins(scalePx(DesignTokens::Badge::TagPaddingX),
                            scalePx(DesignTokens::Badge::TagPaddingY),
                            scalePx(DesignTokens::Badge::TagPaddingX),
                            scalePx(DesignTokens::Badge::TagPaddingY));
  return badge;
}

}
