#include "settings_dialog.h"

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QVBoxLayout>

SettingsDialog::SettingsDialog(EditorConfig *config, QWidget *parent)
    : CommonUi::SettingsDialogBase(QStringLiteral("Audio Editor Settings"), parent),
      m_config(config) {
  resize(480, 380);
  setSaveOnReject(false);
  setSaveOnClose(false);
  addSaveHandler([this]() { save(); });
  setupUi();
}

void SettingsDialog::setupUi() {
  auto *audioTab = addTab(QStringLiteral("Audio && Export"));

  m_sampleRateCombo = new QComboBox(this);
  m_sampleRateCombo->addItem(QStringLiteral("Automatic (source rate)"), 0);
  for (int rate : {44100, 48000, 96000}) {
    m_sampleRateCombo->addItem(QStringLiteral("%1 Hz").arg(rate), rate);
  }
  const int requestedRate = m_config->automaticSampleRate ? 0 : m_config->sampleRate;
  const int rateIdx = m_sampleRateCombo->findData(requestedRate);
  m_sampleRateCombo->setCurrentIndex(rateIdx >= 0 ? rateIdx : 0);
  addField(audioTab, QStringLiteral("Project sample rate:"), m_sampleRateCombo,
           QStringLiteral("Automatic adopts the first source rate; later imports match the project."));

  m_normalizeDbSpin = new QDoubleSpinBox(this);
  m_normalizeDbSpin->setRange(-24.0, 0.0);
  m_normalizeDbSpin->setSingleStep(0.5);
  m_normalizeDbSpin->setDecimals(1);
  m_normalizeDbSpin->setSuffix(QStringLiteral(" dBFS"));
  m_normalizeDbSpin->setValue(m_config->normalizeTargetDb);
  addField(audioTab, QStringLiteral("Normalize peak target:"), m_normalizeDbSpin);

  m_clippingPolicyCombo = new QComboBox(this);
  m_clippingPolicyCombo->addItem(QStringLiteral("Warn and abort"), 0);
  m_clippingPolicyCombo->addItem(QStringLiteral("Reduce gain to avoid clipping"), 1);
  m_clippingPolicyCombo->addItem(QStringLiteral("Hard clip"), 2);
  const int clippingIndex = m_clippingPolicyCombo->findData(m_config->clippingPolicy);
  m_clippingPolicyCombo->setCurrentIndex(clippingIndex >= 0 ? clippingIndex : 0);
  addField(audioTab, QStringLiteral("Export clipping policy:"), m_clippingPolicyCombo,
           QStringLiteral("Audio above full scale is analyzed before encoding."));
  audioTab->addStretch(1);

  auto *uiTab = addTab(QStringLiteral("UI"));
  m_uiScale = new CommonUi::UiScaleSelector(this);
  m_uiScale->setPercent(CommonUi::loadUiScalePercent(QStringLiteral("audioeditor")));
  addField(uiTab, QStringLiteral("UI Scale:"), m_uiScale,
           QStringLiteral("Applies the next time Audio Editor starts."));
  uiTab->addStretch(1);
}

void SettingsDialog::save() {
  if (!m_config) {
    return;
  }
  const int selectedRate = m_sampleRateCombo->currentData().toInt();
  m_config->automaticSampleRate = selectedRate == 0;
  if (selectedRate > 0) {
    m_config->sampleRate = selectedRate;
  }
  m_config->normalizeTargetDb = m_normalizeDbSpin->value();
  m_config->clippingPolicy = m_clippingPolicyCombo->currentData().toInt();
  m_config->save();
  if (m_uiScale) {
    CommonUi::saveUiScalePercent(QStringLiteral("audioeditor"), m_uiScale->percent());
  }
  emit configSaved();
}
