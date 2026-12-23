#pragma once

#include "config.h"

#include <common-qt/app_ui_scale.h>
#include <common-qt/settings_dialog_base.h>

// Application settings dialog.

class QComboBox;
class QDoubleSpinBox;

class SettingsDialog : public CommonUi::SettingsDialogBase {
  Q_OBJECT

public:
  explicit SettingsDialog(EditorConfig *config, QWidget *parent = nullptr);

signals:
  void configSaved();

private:
  void setupUi();
  void save();

  EditorConfig *m_config = nullptr;
  QComboBox *m_sampleRateCombo = nullptr;
  QDoubleSpinBox *m_normalizeDbSpin = nullptr;
  QComboBox *m_clippingPolicyCombo = nullptr;
  CommonUi::UiScaleSelector *m_uiScale = nullptr;
};
