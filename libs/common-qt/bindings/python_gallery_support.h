#pragma once

#include <common-qt/clipboard.h>
#include <common-qt/color_picker.h>
#include <common-qt/color_utils.h>
#include <common-qt/context_menu.h>
#include <common-qt/icons.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/issue_log.h>
#include <common-qt/model_utils.h>
#include <common-qt/theme.h>

#include <QMenu>
#include <QAbstractItemView>
#include <QApplication>
#include <QJsonDocument>
#include <QString>
#include <QWidget>

namespace CommonUi {

/// Direct access to the shared theme algorithms for PySide6 apps: the same
/// color/contrast/tag/type functions a C++ consumer calls.
class ThemeTools final {
public:
  static QColor scoreColor(double score) { return CommonUi::scoreColor(score); }
  static QColor scoreInkColor(double score) { return CommonUi::scoreInkColor(score); }
  static QColor themeColor(ColorRole role) { return CommonUi::themeColor(role); }
  static double colorContrastRatio(const QColor &first, const QColor &second) {
    return CommonUi::ColorUtils::colorContrastRatio(first, second);
  }
  static QColor contrastTextColor(const QColor &color) {
    return CommonUi::contrastTextColor(color);
  }
  static TagStyle tagStyle(const QString &tag) { return CommonUi::getTagStyle(tag); }
  static QStringList themeColorTokenNames() { return CommonUi::themeColorTokenNames(); }
  static QString themeColorTokenLabel(const QString &token) {
    return CommonUi::themeColorTokenLabel(token);
  }
  static ThemeConfig defaultThemeConfig() { return CommonUi::defaultThemeConfig(); }
  static ThemeConfig currentThemeConfig() { return CommonUi::currentThemeConfig(); }
  static ThemeConfig loadThemeConfig() { return CommonUi::loadThemeConfig(); }
  static QVector<ThemeConfigChange> diffThemeConfigs(const ThemeConfig &before,
                                                      const ThemeConfig &after) {
    return CommonUi::diffThemeConfigs(before, after);
  }
  static QString themeConfigPath() { return CommonUi::themeConfigPath(); }
  static bool saveThemeConfig(const ThemeConfig &config) {
    return CommonUi::saveThemeConfig(config);
  }
  static QString themeConfigJson(const ThemeConfig &config) {
    return QString::fromUtf8(
        QJsonDocument(CommonUi::themeConfigToJson(config)).toJson(QJsonDocument::Compact));
  }
  static void applyThemeConfig(const ThemeConfig &config) {
    CommonUi::applyThemeConfig(config);
  }
  static QColor pickColor(const QColor &initial, QWidget *parent, const QString &title) {
    ColorPicker::Options options;
    options.title = title;
    return ColorPicker::pick(initial, parent, options);
  }

  /// The shared icon chain, so a Python painter draws the same pixmap as the
  /// C++ gallery instead of resolving a theme name on its own.
  static QIcon icon(const QString &name) {
    if (name == QLatin1String("play")) {
      return Icons::play();
    }
    if (name == QLatin1String("pin")) {
      return Icons::pin();
    }
    if (name == QLatin1String("remove")) {
      return Icons::remove();
    }
    if (name == QLatin1String("open-folder")) {
      return Icons::openFolder();
    }
    if (name == QLatin1String("folder")) {
      return Icons::themeIcon({QStringLiteral("folder")}, QStyle::SP_DirIcon);
    }
    if (name == QLatin1String("save")) {
      return Icons::themeIcon({QStringLiteral("document-save")}, QStyle::SP_DialogSaveButton);
    }
    return Icons::themeIcon({name});
  }

  /// Style-contract helpers, so a PySide6 app calls the same C++ implementation
  /// as a linked app instead of re-implementing token expansion in Python.
  static QString themedQss(const QString &qss) { return CommonUi::themedQss(qss); }

  static void setThemedStyleSheet(QWidget *widget, const QString &qss) {
    CommonUi::setThemedStyleSheet(widget, qss);
  }

  /// The CommonUi::setTextStyle() contract: text role, type-scale step and
  /// weight, resolved by the style and re-resolved when the theme changes.
  static void applyTextStyle(QWidget *widget, ColorRole role, FontScale scale,
                             bool bold, bool monospace) {
    CommonUi::setTextStyle(widget, {role, scale, bold, monospace});
  }

  /// Instance colours for a surface whose colour is data.
  static void setInstanceColors(QWidget *widget, const QColor &fill,
                                const QColor &border = QColor(),
                                const QColor &ink = QColor()) {
    CommonUi::setInstanceColors(widget, fill, border, ink);
  }

  /// Applies a built-in role from the shared theme to a widget.
  static void setStyleVariant(QWidget *widget, StyleVariant variant) {
    CommonUi::setStyleVariant(widget, variant);
  }

  /// Marks a field as failing validation, or clears the mark.
  static void setValidationError(QWidget *widget, bool error = true) {
    CommonUi::setValidationError(widget, error);
  }

};

/// Small wrappers for namespace helpers that are awkward to call from Python.
class DesktopActions final {
public:
  static void populateStandardFileActions(QMenu *menu, const QString &filePath,
                                          const QString &url) {
    ContextMenu::populateStandardFileActions(menu, filePath, url);
  }
  static bool sendNotification(const QString &title, const QString &body) {
    return Notification::sendNotification(title, body);
  }
  static QIcon issueSeverityIcon(IssueSeverity severity) {
    return CommonUi::issueSeverityIcon(severity);
  }
  static void postInAppToastStacked(QWidget *host, const QString &title,
                                    const QString &message, ToastSeverity severity,
                                    int durationMs = 5000) {
    InAppToast::postStacked(host, title, message, severity, durationMs);
  }
  static bool copySelectedRowsText(const QAbstractItemView *view) {
    return ModelUtils::copySelectedRowsText(view);
  }
};

} // namespace CommonUi
