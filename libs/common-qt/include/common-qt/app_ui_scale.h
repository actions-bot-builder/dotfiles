#pragma once

#include <common-qt/settings_dialog_base.h>

#include <QString>
#include <QWidget>

class QSpinBox;

namespace CommonUi {

/// Per-application UI scale in `$XDG_CONFIG_HOME/<appName>/ui.json`. Apply the
/// stored percent with setUiScaleFactor() before applyTheme(); changes take
/// effect on the next start.
int loadUiScalePercent(const QString &appName);

/// Stores `percent` for `appName`; clamped to 75..300. Returns false when the
/// file could not be written.
bool saveUiScalePercent(const QString &appName, int percent);

QString uiScaleConfigPath(const QString &appName);

/// Numeric percent control with one-percent increments.
class UiScaleSelector : public QWidget {
  Q_OBJECT
public:
  explicit UiScaleSelector(QWidget *parent = nullptr);

  int percent() const;
  /// Unknown values are rounded to the nearest offered step.
  void setPercent(int percent);

signals:
  void percentChanged(int percent);

private:
  QSpinBox *m_spinBox = nullptr;
};

/// Small settings dialog for applications that have no settings UI of their own.
/// Saves the value on accept; nothing is applied until the app restarts.
class UiSettingsDialog : public SettingsDialogBase {
  Q_OBJECT
public:
  explicit UiSettingsDialog(const QString &appName, const QString &title,
                            QWidget *parent = nullptr);

  int uiScalePercent() const;
  void setUiScalePercent(int percent);
};

}
