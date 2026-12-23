#pragma once

#include <QColor>
#include <QFont>
#include <QPalette>
#include <QProxyStyle>
#include <QString>

class QApplication;
class QTableView;
class QWidget;

namespace CommonUi {

/// The shared application style.
///
/// Everything the suite looks like lives here instead of in a stylesheet, so
/// the same code renders C++ apps (linked through common-qt) and PySide6 apps
/// (loaded through the `qcommonuistyle` plugin) without a second copy.
///
/// The base is QCommonStyle on purpose: inheriting the desktop style would let
/// Breeze draw its own frames and press offsets on any control this class does
/// not cover, which is exactly the drift the shared style exists to prevent.
class ProxyStyle : public QProxyStyle {
  Q_OBJECT
  /// Multiplier applied to every theme metric. Replaces the process-wide
  /// factor: a style owns one application, so the value belongs to it.
  Q_PROPERTY(qreal uiScale READ uiScale WRITE setUiScale)
  /// The theme file to read. Empty means the shared theme.json location.
  Q_PROPERTY(QString themeConfigPath READ themeConfigPath WRITE setThemeConfigPath)
public:
  explicit ProxyStyle(QObject *parent = nullptr);
  ~ProxyStyle() override;

  /// The QStyleFactory key the plugin registers (`commonui`).
  static QString styleKey();

  qreal uiScale() const;
  void setUiScale(qreal scale);

  QString themeConfigPath() const;
  void setThemeConfigPath(const QString &path);

  /// Reloads theme.json, rebuilds the palette and repaints every window.
  Q_INVOKABLE void refreshTheme();

  /// Applies the application palette, fonts, shared stylesheet and theme
  /// watcher to this plugin instance without replacing the active style.
  Q_INVOKABLE void applyThemeToApplication();

  /// Previews a theme config JSON object in this plugin instance. Invalid JSON
  /// leaves the active theme unchanged.
  Q_INVOKABLE bool applyThemeConfigJson(const QString &json);

  // The theme helpers are invokable so a PySide6 process gets the whole theme
  // system from QApplication.style() alone, with no binding module: the plugin
  // is the only common-qt object it loads.

  /// The colour a theme token names: `"@accent"`, `"accent"`, `"accent-text"`,
  /// `"muted"`. Invalid for an unknown token.
  Q_INVOKABLE QColor color(const QString &token) const;

  /// Expands the `@token` placeholders in `qss` to the current theme's colours
  /// and metrics, exactly as setThemedStyleSheet() does.
  Q_INVOKABLE QString expandQss(const QString &qss) const;

  /// Applies one of the shared text presets: `body`, `muted`, `caption`,
  /// `section`, `sectionWide`, `title`, `mono`.
  Q_INVOKABLE void setTextStyle(QWidget *widget, const QString &preset) const;

  /// Instance colours for a surface whose colour is data (a tag tint, a picked
  /// colour, a score disc).
  Q_INVOKABLE void setInstanceColors(QWidget *widget, const QColor &fill,
                                     const QColor &border = QColor(),
                                     const QColor &ink = QColor()) const;

  /// The shared compact table styling; a non-positive point size follows the
  /// theme.
  Q_INVOKABLE void applyTableStyle(QTableView *view, qreal fontPointSize = -1.0) const;

  /// A theme measurement scaled by the current UI scale.
  Q_INVOKABLE int scalePx(int pixels) const;

  void polish(QApplication *application) override;
  void unpolish(QApplication *application) override;
  void polish(QWidget *widget) override;
  void polish(QPalette &palette) override;
  QPalette standardPalette() const override;

  void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                     const QWidget *widget = nullptr) const override;
  void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                   const QWidget *widget = nullptr) const override;
  void drawComplexControl(ComplexControl control, const QStyleOptionComplex *option,
                          QPainter *painter, const QWidget *widget = nullptr) const override;
  QRect subElementRect(SubElement element, const QStyleOption *option,
                       const QWidget *widget = nullptr) const override;
  QRect subControlRect(ComplexControl control, const QStyleOptionComplex *option,
                       SubControl subControl, const QWidget *widget = nullptr) const override;
  QSize sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size,
                         const QWidget *widget = nullptr) const override;
  int pixelMetric(PixelMetric metric, const QStyleOption *option = nullptr,
                  const QWidget *widget = nullptr) const override;
  int styleHint(StyleHint hint, const QStyleOption *option = nullptr,
                const QWidget *widget = nullptr,
                QStyleHintReturn *returnData = nullptr) const override;
  QStyle::SubControl hitTestComplexControl(ComplexControl control,
                                   const QStyleOptionComplex *option,
                                   const QPoint &pos,
                                   const QWidget *widget = nullptr) const override;

signals:
  void themeChanged();

private:
  // Kept invokable for widgets that use this style through the separate Qt
  // plugin, which owns its own theme state.
  Q_INVOKABLE QColor scoreBadgeFill(double scoreOutOfTen) const;
  Q_INVOKABLE QColor scoreBadgeInk(double scoreOutOfTen) const;
  void applyApplicationPalette();
  void applyApplicationFont();

  QString m_themeConfigPath;
  QPalette m_originalPalette;
  QFont m_originalFont;
  bool m_applicationPolished = false;
};

/// Installs the shared style on `app` unless it is already active.
ProxyStyle *installProxyStyle(QApplication *app);

/// The style installed on `app`, or nullptr when the application is still
/// using the desktop style (or a stylesheet wrapper).
ProxyStyle *proxyStyle(QApplication *app);

}
