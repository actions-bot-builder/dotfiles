#include "common-qt/app_ui_scale.h"

#include "common-qt/form_field.h"
#include "common-qt/json_store.h"

#include <common-qt/widgets.h>

namespace CommonUi {

namespace {

constexpr int kMinScalePercent = 75;
constexpr int kMaxScalePercent = 300;
constexpr int kUiScaleDataRevision = 1;

}
QString uiScaleConfigPath(const QString &appName) {
  return JsonStore::configPath(appName, QStringLiteral("ui.json"));
}

int loadUiScalePercent(const QString &appName) {
  const QJsonObject stored = JsonStore::read(uiScaleConfigPath(appName));
  const int percent = stored.value(QStringLiteral("ui_scale")).toInt(100);
  return std::clamp(percent, kMinScalePercent, kMaxScalePercent);
}

bool saveUiScalePercent(const QString &appName, int percent) {
  const int clamped = std::clamp(percent, kMinScalePercent, kMaxScalePercent);
  return JsonStore::saveShared(
      uiScaleConfigPath(appName),
      {{QStringLiteral("ui_scale"), clamped}},
      kUiScaleDataRevision);
}

UiScaleSelector::UiScaleSelector(QWidget *parent) : QWidget(parent) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  m_spinBox = new QSpinBox(this);
  m_spinBox->setRange(kMinScalePercent, kMaxScalePercent);
  m_spinBox->setSingleStep(1);
  m_spinBox->setSuffix(QStringLiteral("%"));
  m_spinBox->setAccelerated(true);
  layout->addWidget(m_spinBox);

  connect(m_spinBox, &QSpinBox::valueChanged, this, &UiScaleSelector::percentChanged);
}

int UiScaleSelector::percent() const { return m_spinBox->value(); }

void UiScaleSelector::setPercent(int percent) {
  m_spinBox->setValue(std::clamp(percent, kMinScalePercent, kMaxScalePercent));
}

UiSettingsDialog::UiSettingsDialog(const QString &appName, const QString &title,
                                   QWidget *parent)
    : SettingsDialogBase(title, parent) {
  setFooterLabels(QStringLiteral("Save"), QStringLiteral("Cancel"));
  setSaveOnReject(false);
  setSaveOnClose(false);

  auto *tab = addTab(QStringLiteral("UI"));
  auto *scale = new UiScaleSelector(this);
  scale->setPercent(loadUiScalePercent(appName));
  addField(tab, QStringLiteral("UI Scale:"), scale,
           QStringLiteral("Applies the next time the application starts."));
  tab->addStretch(1);

  addSaveHandler([appName, scale]() { saveUiScalePercent(appName, scale->percent()); });

  resize(460, 300);
}

int UiSettingsDialog::uiScalePercent() const {
  const auto *selector = findChild<UiScaleSelector *>();
  return selector ? selector->percent() : 100;
}

void UiSettingsDialog::setUiScalePercent(int percent) {
  if (auto *selector = findChild<UiScaleSelector *>()) {
    selector->setPercent(percent);
  }
}

}
