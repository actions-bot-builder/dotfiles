#include "common-qt/proxy_style.h"

#include "common-qt/row_selection_delegate.h"
#include "common-qt/theme.h"
#include "style_internal.h"
#include "style_private.h"
#include "client_window_chrome.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QCommonStyle>
#include <QDebug>
#include <QFileInfo>
#include <QFrame>
#include <QHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMenu>
#include <QMenuBar>
#include <QRegularExpression>
#include <QStyleFactory>
#include <QStyleOptionSlider>
#include <QToolButton>
#include <QWidget>

#include <algorithm>
#include <array>

namespace CommonUi {

namespace {

constexpr char kStyleKey[] = "commonui";

QPalette themedPalette() {
  QPalette palette;
  const auto colour = [](ColorRole role) { return themeColor(role); };

  palette.setColor(QPalette::Window, colour(ColorRole::WindowBackground));
  palette.setColor(QPalette::WindowText, colour(ColorRole::PrimaryText));
  palette.setColor(QPalette::Base, colour(ColorRole::Surface));
  palette.setColor(QPalette::AlternateBase, colour(ColorRole::AlternateRow));
  palette.setColor(QPalette::Button, colour(ColorRole::ButtonSurface));
  palette.setColor(QPalette::ButtonText, colour(ColorRole::PrimaryText));
  palette.setColor(QPalette::Text, colour(ColorRole::PrimaryText));
  palette.setColor(QPalette::PlaceholderText, colour(ColorRole::DimText));
  palette.setColor(QPalette::Highlight, colour(ColorRole::Selection));
  palette.setColor(QPalette::HighlightedText, colour(ColorRole::PrimaryText));
  palette.setColor(QPalette::Mid, colour(ColorRole::Border));
  palette.setColor(QPalette::Midlight, colour(ColorRole::BorderSubtle));
  palette.setColor(QPalette::Dark, colour(ColorRole::PressedSurface));
  palette.setColor(QPalette::Shadow, colour(ColorRole::WindowBackground));
  palette.setColor(QPalette::ToolTipBase, colour(ColorRole::Surface));
  palette.setColor(QPalette::ToolTipText, colour(ColorRole::PrimaryText));
  palette.setColor(QPalette::BrightText, colour(ColorRole::TextOnAccent));
  palette.setColor(QPalette::Link, colour(ColorRole::AccentText));
  palette.setColor(QPalette::LinkVisited, colour(ColorRole::Violet));

  // Qt fades the inactive group by default. The shared look keeps the same
  // colours while a window is unfocused, so a table does not wash out when the
  // pointer moves to another app.
  for (const QPalette::ColorRole role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText,
                                         QPalette::Base, QPalette::Button, QPalette::Window}) {
    palette.setColor(QPalette::Inactive, role, palette.color(QPalette::Active, role));
  }
  palette.setColor(QPalette::Inactive, QPalette::Highlight, colour(ColorRole::InactiveSelection));
  palette.setColor(QPalette::Inactive, QPalette::HighlightedText, colour(ColorRole::PrimaryText));

  const QColor dim = colour(ColorRole::DimText);
  for (const QPalette::ColorRole role :
       {QPalette::WindowText, QPalette::Text, QPalette::ButtonText, QPalette::PlaceholderText}) {
    palette.setColor(QPalette::Disabled, role, dim);
  }
  palette.setColor(QPalette::Disabled, QPalette::Base, colour(ColorRole::ElevatedSurface));
  palette.setColor(QPalette::Disabled, QPalette::Button, colour(ColorRole::PressedSurface));
  palette.setColor(QPalette::Disabled, QPalette::Highlight,
                   colour(ColorRole::InactiveSelection));
  palette.setColor(QPalette::Disabled, QPalette::HighlightedText, dim);
  return palette;
}

}

QString ProxyStyle::styleKey() { return QString::fromLatin1(kStyleKey); }

ProxyStyle::ProxyStyle(QObject *parent) : QProxyStyle(new QCommonStyle) {
  Q_UNUSED(parent);
  setObjectName(styleKey());
}

ProxyStyle::~ProxyStyle() = default;

qreal ProxyStyle::uiScale() const { return uiScaleFactor(); }

void ProxyStyle::setUiScale(qreal scale) {
  setUiScaleFactor(scale);
  refreshTheme();
}

QString ProxyStyle::themeConfigPath() const { return themeConfigFile(); }

void ProxyStyle::setThemeConfigPath(const QString &path) {
  setThemeConfigFile(path);
  refreshTheme();
}

void ProxyStyle::applyApplicationPalette() {
  if (auto *app = qobject_cast<QApplication *>(QCoreApplication::instance())) {
    app->setPalette(themedPalette());
  }
}

void ProxyStyle::applyApplicationFont() {
  auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
  if (!app) {
    return;
  }
  // Scale the application's chosen font, including an explicit branding font
  // applied after installing the style.
  QFont font = app->font();
  font.setPixelSize(themeFontPixelSize());
  app->setFont(font);
}

void ProxyStyle::refreshTheme() {
  reloadThemeConfig();
  themeWatcher().start();
  applyApplicationPalette();
  applyApplicationFont();
  for (QWidget *widget : QApplication::allWidgets()) {
    StylePrivate::refreshWidgetAppearance(widget);
    widget->update();
  }
  emit themeChanged();
}

void ProxyStyle::applyThemeToApplication() {
  auto *app = qobject_cast<QApplication *>(QCoreApplication::instance());
  if (!app) {
    return;
  }

  applyApplicationPalette();
  applyApplicationFont();
  app->setStyleSheet(getApplicationStylesheet());
  themeWatcher().start();

  if (!app->property(StyleProperties::ThemeWatcherConnected).toBool()) {
    QObject::connect(this, &ProxyStyle::themeChanged, app, [this, app]() {
      app->setStyleSheet(getApplicationStylesheet());
      for (QWidget *widget : QApplication::allWidgets()) {
        StylePrivate::refreshWidgetAppearance(widget);
        widget->update();
      }
    });
    app->setProperty(StyleProperties::ThemeWatcherConnected, true);
  }

  for (QWidget *widget : QApplication::allWidgets()) {
    StylePrivate::refreshWidgetAppearance(widget);
    widget->update();
  }
}

bool ProxyStyle::applyThemeConfigJson(const QString &json) {
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(json.toUtf8(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    return false;
  }
  applyThemeConfig(themeConfigFromJson(document.object()));
  applyThemeToApplication();
  return true;
}

QColor ProxyStyle::color(const QString &token) const {
  QString name = token.trimmed();
  while (name.startsWith(QLatin1Char('@'))) {
    name.remove(0, 1);
  }
  if (name.isEmpty()) {
    return QColor();
  }
  const QString expression = QStringLiteral("@%1").arg(name);
  const QString expanded = themedQss(expression);
  if (expanded == expression) {
    return QColor();
  }
  // Token values are #rrggbb, but a caller may have written a CSS rgba() value
  // in theme.json; accept that form too.
  if (expanded.startsWith(QLatin1String("rgba("), Qt::CaseInsensitive)) {
    static const QRegularExpression rgba(QStringLiteral(
        "rgba\\(\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,\\s*(\\d+)\\s*,\\s*(\\d+)\\s*\\)"));
    const QRegularExpressionMatch match = rgba.match(expanded);
    if (match.hasMatch()) {
      return QColor(match.captured(1).toInt(), match.captured(2).toInt(),
                    match.captured(3).toInt(), match.captured(4).toInt());
    }
  }
  return QColor(expanded);
}

QString ProxyStyle::expandQss(const QString &qss) const { return themedQss(qss); }

namespace {

struct TextStylePreset {
  QStringView name;
  TextStyle style;
};

/// Seven presets, so a linear scan is cheaper than a hash lookup and the table
/// is read-only data instead of a heap allocation on first call.
constexpr std::array<TextStylePreset, 7> kTextStylePresets = {{
    {u"body", TextStyles::Body},
    {u"muted", TextStyles::Muted},
    {u"caption", TextStyles::Caption},
    {u"section", TextStyles::Section},
    {u"sectionwide", TextStyles::SectionWide},
    {u"title", TextStyles::Title},
    {u"mono", TextStyles::Mono},
}};

} // namespace

void ProxyStyle::setTextStyle(QWidget *widget, const QString &preset) const {
  if (!widget) {
    return;
  }
  const QString key = preset.trimmed().toCaseFolded();
  const auto found =
      std::find_if(kTextStylePresets.cbegin(), kTextStylePresets.cend(),
                   [&key](const TextStylePreset &entry) {
                     return entry.name == key;
                   });
  if (found == kTextStylePresets.cend()) {
    qWarning() << "CommonUi::ProxyStyle::setTextStyle: unknown preset" << preset
               << "on" << widget->metaObject()->className();
    return;
  }
  CommonUi::setTextStyle(widget, found->style);
}

void ProxyStyle::setInstanceColors(QWidget *widget, const QColor &fill, const QColor &border,
                                   const QColor &ink) const {
  CommonUi::setInstanceColors(widget, fill, border, ink);
}

void ProxyStyle::applyTableStyle(QTableView *view, qreal fontPointSize) const {
  CommonUi::applyTableStyle(view, fontPointSize);
}

int ProxyStyle::scalePx(int pixels) const { return CommonUi::scalePx(pixels); }

void ProxyStyle::polish(QApplication *application) {
  QProxyStyle::polish(application);
  if (!application || m_applicationPolished) {
    return;
  }
  m_applicationPolished = true;
  m_originalPalette = application->palette();
  m_originalFont = application->font();

  applyApplicationFont();
  applyApplicationPalette();

  if (application->property("_commonUiThemedApplicationWindows").toBool()) {
    StylePrivate::installClientWindowChrome(application, this);
  }
  StylePrivate::installEventFilters(application, this);
  // Every QTreeView gets the one-bar row selection, including the ones a
  // PySide6 app builds after loading the plugin through QStyleFactory: the
  // style owns this, not the C++-only applyTheme().
  installRowSelection(application);

  auto &watcher = themeWatcher();
  connect(&watcher, &ThemeWatcher::themeChanged, this, &ProxyStyle::refreshTheme);
  watcher.stop();
  watcher.start();
}

void ProxyStyle::unpolish(QApplication *application) {
  QProxyStyle::unpolish(application);
  if (!application || !m_applicationPolished) {
    return;
  }
  m_applicationPolished = false;
  disconnect(&themeWatcher(), &ThemeWatcher::themeChanged, this, &ProxyStyle::refreshTheme);
  application->setPalette(m_originalPalette);
  application->setFont(m_originalFont);
}

QPalette ProxyStyle::standardPalette() const { return themedPalette(); }

void ProxyStyle::polish(QPalette &palette) {
  QProxyStyle::polish(palette);
  palette = themedPalette();
}

void ProxyStyle::polish(QWidget *widget) {
  if (qobject_cast<QMenu *>(widget) || StylePrivate::isComboPopupFrame(widget)
      || StylePrivate::isCalendarPopup(widget)) {
    // The platform surface needs an alpha buffer before the popup is created.
    widget->setWindowFlag(Qt::FramelessWindowHint);
    widget->setAttribute(Qt::WA_TranslucentBackground);
    widget->setAutoFillBackground(false);
  }
  if (qobject_cast<QMenuBar *>(widget)) {
    // QMenuBar defaults to the button fill even between its actions.
    widget->setBackgroundRole(QPalette::Window);
  }
  if (auto *area = qobject_cast<QAbstractScrollArea *>(widget)) {
    if (!styleVariant(widget)) {
      setStyleVariant(widget, StyleVariant::Panel);
    }
    if (StylePrivate::isItemViewPopup(area)) {
      area->setAttribute(Qt::WA_TranslucentBackground);
      area->setFrameShape(QFrame::StyledPanel);
    } else {
      area->setFrameShape(QFrame::NoFrame);
    }
  }
  QProxyStyle::polish(widget);
  if (auto *toolButton = qobject_cast<QToolButton *>(widget)) {
    if (toolButton->toolButtonStyle() == Qt::ToolButtonIconOnly
        || (toolButton->text().isEmpty() && !toolButton->icon().isNull())) {
      toolButton->setCursor(Qt::PointingHandCursor);
    }
  }
}

ProxyStyle *installProxyStyle(QApplication *app) {
  if (!app) {
    return nullptr;
  }
  if (app->property(StyleProperties::ProxyStyleInstalled).toBool()) {
    return proxyStyle(app);
  }
  auto *style = new ProxyStyle(app);
  app->setStyle(style);
  app->setProperty(StyleProperties::ProxyStyleInstalled, true);
  return style;
}

ProxyStyle *proxyStyle(QApplication *app) {
  if (!app) {
    return nullptr;
  }
  return qobject_cast<ProxyStyle *>(app->style());
}

QColor ProxyStyle::scoreBadgeFill(double scoreOutOfTen) const {
  return CommonUi::scoreColor(scoreOutOfTen);
}

QColor ProxyStyle::scoreBadgeInk(double scoreOutOfTen) const {
  return CommonUi::scoreInkColor(scoreOutOfTen);
}

QStyle::SubControl ProxyStyle::hitTestComplexControl(ComplexControl control,
                                             const QStyleOptionComplex *option,
                                             const QPoint &pos,
                                             const QWidget *widget) const {
  if (!option) {
    return QProxyStyle::hitTestComplexControl(control, option, pos, widget);
  }
  if (control == CC_Slider) {
    const auto *slider = qstyleoption_cast<const QStyleOptionSlider *>(option);
    if (!slider) {
      return QProxyStyle::hitTestComplexControl(control, option, pos, widget);
    }
    const QRect handle = subControlRect(CC_Slider, option, SC_SliderHandle, widget);
    if (handle.contains(pos)) {
      return SC_SliderHandle;
    }
    const QRect groove = subControlRect(CC_Slider, option, SC_SliderGroove, widget);
    if (groove.contains(pos)) {
      return SC_SliderGroove;
    }
    return SC_None;
  }
  return QProxyStyle::hitTestComplexControl(control, option, pos, widget);
}

}
