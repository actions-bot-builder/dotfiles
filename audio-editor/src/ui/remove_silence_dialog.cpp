#include "remove_silence_dialog.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <algorithm>

RemoveSilenceDialog::RemoveSilenceDialog(TimelineDocument *timeline,
                                         const RemoveSilenceOptions &initialOptions,
                                         QWidget *parent)
    : QDialog(parent),
      m_timeline(timeline),
      m_hasTimeSelection(initialOptions.rangeEndFrame > initialOptions.rangeStartFrame),
      m_rangeStartFrame(std::max<qint64>(0, initialOptions.rangeStartFrame)),
      m_rangeEndFrame(initialOptions.rangeEndFrame) {
  setWindowTitle(QStringLiteral("Remove Silence"));
  setupUi(initialOptions);
  updatePreview();
}

void RemoveSilenceDialog::setupUi(const RemoveSilenceOptions &initialOptions) {
  auto *layout = CommonUi::initDialog(this, QStringLiteral("Remove Silence"), 460, 0);

  auto *tracksCaption = new QLabel(
      QStringLiteral("Selected track sections (trimmed dynamically; all others trim left of each cut):"),
      this);
  tracksCaption->setWordWrap(true);
  CommonUi::setTextStyle(tracksCaption, CommonUi::TextStyles::Caption);
  layout->addWidget(tracksCaption);

  m_trackList = new QListWidget(this);
  m_trackList->setObjectName(QStringLiteral("removeSilenceTrackList"));
  if (m_timeline) {
    const QList<AudioTrack> &tracks = m_timeline->tracks();
    for (const AudioTrack &track : tracks) {
      const qsizetype clipCount = m_timeline->clipsOnTrack(track.id).size();
      auto *item = new QListWidgetItem(
          QStringLiteral("%1 (%2 clip(s))").arg(track.name).arg(clipCount), m_trackList);
      item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
      const bool checked = initialOptions.selectedTrackIds.contains(track.id);
      item->setCheckState(checked ? Qt::Checked : Qt::Unchecked);
      item->setData(Qt::UserRole, QVariant::fromValue(track.id));
    }
    const int rowH = m_trackList->sizeHintForRow(0) > 0 ? m_trackList->sizeHintForRow(0) : 22;
    m_trackList->setFixedHeight(
        std::clamp(static_cast<int>(tracks.size()) * rowH + 8, 56, 132));
  }
  layout->addWidget(m_trackList);

  if (m_hasTimeSelection) {
    const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
    const auto fmtTime = [sr](qint64 frames) {
      const double sec = static_cast<double>(frames) / std::max(1, sr);
      const qint64 whole = static_cast<qint64>(sec);
      const int ms = qRound((sec - static_cast<double>(whole)) * 1000.0) % 1000;
      return QStringLiteral("%1.%2")
          .arg(CommonUi::Text::formatClockSeconds(whole))
          .arg(ms, 3, 10, QLatin1Char('0'));
    };
    m_selectionOnlyCheck = new QCheckBox(
        QStringLiteral("Only within time selection (%1 – %2)")
            .arg(fmtTime(m_rangeStartFrame), fmtTime(m_rangeEndFrame)),
        this);
    m_selectionOnlyCheck->setObjectName(QStringLiteral("removeSilenceSelectionOnlyCheck"));
    m_selectionOnlyCheck->setChecked(true);
    layout->addWidget(m_selectionOnlyCheck);
  }

  auto *form = new QFormLayout();
  form->setContentsMargins(0, 4, 0, 4);
  form->setSpacing(6);

  m_thresholdSpin = new QDoubleSpinBox(this);
  m_thresholdSpin->setObjectName(QStringLiteral("removeSilenceThresholdSpin"));
  m_thresholdSpin->setRange(-96.0, 0.0);
  m_thresholdSpin->setSingleStep(1.0);
  m_thresholdSpin->setDecimals(1);
  m_thresholdSpin->setSuffix(QStringLiteral(" dB"));
  m_thresholdSpin->setValue(std::clamp(initialOptions.thresholdDb, -96.0, 0.0));
  form->addRow(QStringLiteral("Silence threshold:"), m_thresholdSpin);

  m_detectionCombo = new QComboBox(this);
  m_detectionCombo->setObjectName(QStringLiteral("removeSilenceDetectionCombo"));
  m_detectionCombo->addItem(QStringLiteral("Peak amplitude"), false);
  m_detectionCombo->addItem(QStringLiteral("RMS energy"), true);
  m_detectionCombo->setCurrentIndex(initialOptions.useRms ? 1 : 0);
  form->addRow(QStringLiteral("Level detection:"), m_detectionCombo);

  m_minSilenceSpin = new QDoubleSpinBox(this);
  m_minSilenceSpin->setObjectName(QStringLiteral("removeSilenceMinDurationSpin"));
  m_minSilenceSpin->setRange(5.0, 10000.0);
  m_minSilenceSpin->setSingleStep(10.0);
  m_minSilenceSpin->setDecimals(0);
  m_minSilenceSpin->setSuffix(QStringLiteral(" ms"));
  m_minSilenceSpin->setValue(std::clamp(initialOptions.minSilenceMs, 5.0, 10000.0));
  form->addRow(QStringLiteral("Min silence duration:"), m_minSilenceSpin);

  m_windowSpin = new QDoubleSpinBox(this);
  m_windowSpin->setObjectName(QStringLiteral("removeSilenceWindowSpin"));
  m_windowSpin->setRange(1.0, 200.0);
  m_windowSpin->setSingleStep(1.0);
  m_windowSpin->setDecimals(1);
  m_windowSpin->setSuffix(QStringLiteral(" ms"));
  m_windowSpin->setValue(std::clamp(initialOptions.analysisWindowMs, 1.0, 200.0));
  form->addRow(QStringLiteral("Analysis window:"), m_windowSpin);

  m_offsetSpin = new QDoubleSpinBox(this);
  m_offsetSpin->setObjectName(QStringLiteral("removeSilenceOffsetSpin"));
  m_offsetSpin->setRange(-10000.0, 10000.0);
  m_offsetSpin->setSingleStep(5.0);
  m_offsetSpin->setDecimals(1);
  m_offsetSpin->setSuffix(QStringLiteral(" ms"));
  m_offsetSpin->setValue(std::clamp(initialOptions.offsetMs, -10000.0, 10000.0));
  m_offsetSpin->setToolTip(
      QStringLiteral("Shifts where the matching trim length L is removed on non-selected tracks:\n"
                     "0 ms deletes [s - L, s) left of silence start s.\n"
                     "Negative shifts earlier; positive shifts later (e.g. +L aligns with [s, s + L))."));
  form->addRow(QStringLiteral("Other tracks offset:"), m_offsetSpin);

  m_paddingSpin = new QDoubleSpinBox(this);
  m_paddingSpin->setObjectName(QStringLiteral("removeSilencePaddingSpin"));
  m_paddingSpin->setRange(0.0, 2000.0);
  m_paddingSpin->setSingleStep(5.0);
  m_paddingSpin->setDecimals(0);
  m_paddingSpin->setSuffix(QStringLiteral(" ms"));
  m_paddingSpin->setValue(std::clamp(initialOptions.paddingMs, 0.0, 2000.0));
  form->addRow(QStringLiteral("Keep silence padding:"), m_paddingSpin);

  m_fadeSpin = new QDoubleSpinBox(this);
  m_fadeSpin->setObjectName(QStringLiteral("removeSilenceFadeSpin"));
  m_fadeSpin->setRange(0.0, 100.0);
  m_fadeSpin->setSingleStep(1.0);
  m_fadeSpin->setDecimals(1);
  m_fadeSpin->setSuffix(QStringLiteral(" ms"));
  m_fadeSpin->setValue(std::clamp(initialOptions.edgeFadeMs, 0.0, 100.0));
  form->addRow(QStringLiteral("Edge fade:"), m_fadeSpin);

  layout->addLayout(form);

  m_ignoreEdgesCheck = new QCheckBox(QStringLiteral("Ignore leading and trailing silence"), this);
  m_ignoreEdgesCheck->setObjectName(QStringLiteral("removeSilenceIgnoreEdgesCheck"));
  m_ignoreEdgesCheck->setChecked(initialOptions.ignoreEdgeSilence);
  layout->addWidget(m_ignoreEdgesCheck);

  m_previewLabel = new QLabel(this);
  m_previewLabel->setObjectName(QStringLiteral("removeSilencePreviewLabel"));
  m_previewLabel->setWordWrap(true);
  CommonUi::setTextStyle(m_previewLabel, CommonUi::TextStyles::Caption);
  layout->addWidget(m_previewLabel);

  m_applyButton = CommonUi::addDialogButtons(layout, this, QStringLiteral("Apply"));
  m_applyButton->setObjectName(QStringLiteral("removeSilenceApplyButton"));
  connect(m_applyButton, &QPushButton::clicked, this, &QDialog::accept);

  connect(m_trackList, &QListWidget::itemChanged, this, &RemoveSilenceDialog::updatePreview);
  if (m_selectionOnlyCheck) {
    connect(m_selectionOnlyCheck, &QCheckBox::toggled, this, &RemoveSilenceDialog::updatePreview);
  }
  connect(m_thresholdSpin, &QDoubleSpinBox::valueChanged, this,
          &RemoveSilenceDialog::updatePreview);
  connect(m_detectionCombo, &QComboBox::currentIndexChanged, this,
          &RemoveSilenceDialog::updatePreview);
  connect(m_minSilenceSpin, &QDoubleSpinBox::valueChanged, this,
          &RemoveSilenceDialog::updatePreview);
  connect(m_windowSpin, &QDoubleSpinBox::valueChanged, this,
          &RemoveSilenceDialog::updatePreview);
  connect(m_paddingSpin, &QDoubleSpinBox::valueChanged, this,
          &RemoveSilenceDialog::updatePreview);
  connect(m_ignoreEdgesCheck, &QCheckBox::toggled, this, &RemoveSilenceDialog::updatePreview);
}

RemoveSilenceOptions RemoveSilenceDialog::options() const {
  RemoveSilenceOptions opts;
  if (m_trackList) {
    for (int i = 0; i < m_trackList->count(); ++i) {
      QListWidgetItem *item = m_trackList->item(i);
      if (item && item->checkState() == Qt::Checked) {
        opts.selectedTrackIds.append(item->data(Qt::UserRole).toULongLong());
      }
    }
  }
  if (m_hasTimeSelection && m_selectionOnlyCheck && m_selectionOnlyCheck->isChecked()) {
    opts.rangeStartFrame = m_rangeStartFrame;
    opts.rangeEndFrame = m_rangeEndFrame;
  } else {
    opts.rangeStartFrame = 0;
    opts.rangeEndFrame = -1;
  }
  opts.thresholdDb = m_thresholdSpin->value();
  opts.useRms = m_detectionCombo->currentData().toBool();
  opts.minSilenceMs = m_minSilenceSpin->value();
  opts.analysisWindowMs = m_windowSpin->value();
  opts.offsetMs = m_offsetSpin->value();
  opts.paddingMs = m_paddingSpin->value();
  opts.edgeFadeMs = m_fadeSpin->value();
  opts.ignoreEdgeSilence = m_ignoreEdgesCheck->isChecked();
  return opts;
}

void RemoveSilenceDialog::updatePreview() {
  if (!m_timeline || !m_previewLabel) {
    return;
  }
  const RemoveSilenceOptions opts = options();
  if (opts.selectedTrackIds.isEmpty()) {
    m_previewLabel->setText(QStringLiteral("Select at least one track section to analyze."));
    if (m_applyButton) {
      m_applyButton->setEnabled(false);
    }
    return;
  }

  const QList<SilenceRegion> regions = m_timeline->detectSilenceRegions(opts);
  qint64 totalFrames = 0;
  for (const SilenceRegion &r : regions) {
    totalFrames += r.frameCount();
  }
  const int otherTracks = std::max(
      0, static_cast<int>(m_timeline->tracks().size()) -
             static_cast<int>(opts.selectedTrackIds.size()));
  const double totalSec =
      m_timeline->sampleRate() > 0
          ? static_cast<double>(totalFrames) / m_timeline->sampleRate()
          : 0.0;
  if (regions.isEmpty()) {
    m_previewLabel->setText(QStringLiteral("No silent fragments match these settings."));
  } else if (otherTracks > 0) {
    m_previewLabel->setText(
        QStringLiteral("%1 silent fragment(s) · %2 s will be removed (%3 other track(s) aligned left).")
            .arg(regions.size())
            .arg(totalSec, 0, 'f', 3)
            .arg(otherTracks));
  } else {
    m_previewLabel->setText(
        QStringLiteral("%1 silent fragment(s) · %2 s will be removed (all tracks selected).")
            .arg(regions.size())
            .arg(totalSec, 0, 'f', 3));
  }
  if (m_applyButton) {
    m_applyButton->setEnabled(!regions.isEmpty());
  }
}
