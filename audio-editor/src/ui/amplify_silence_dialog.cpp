#include "amplify_silence_dialog.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QLabel>
#include <QListWidget>
#include <QPointer>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <algorithm>

AmplifySilenceDialog::AmplifySilenceDialog(TimelineDocument *timeline,
                                           const AmplifySilenceOptions &initialOptions,
                                           QWidget *parent)
    : QDialog(parent),
      m_timeline(timeline),
      m_rangeStartFrame(std::max<qint64>(0, std::min(initialOptions.rangeStartFrame,
                                                     initialOptions.rangeEndFrame))),
      m_rangeEndFrame(std::max(initialOptions.rangeStartFrame, initialOptions.rangeEndFrame)) {
  setWindowTitle(QStringLiteral("Amplify Silence"));
  m_previewTimer = new QTimer(this);
  m_previewTimer->setSingleShot(true);
  m_previewTimer->setInterval(500);
  connect(m_previewTimer, &QTimer::timeout, this,
          &AmplifySilenceDialog::startAsyncPreview);
  setupUi(initialOptions);
  schedulePreview(0);
}

AmplifySilenceDialog::~AmplifySilenceDialog() {
  if (m_previewCancel) {
    m_previewCancel->store(true);
  }
}

void AmplifySilenceDialog::setupUi(const AmplifySilenceOptions &initialOptions) {
  auto *layout = CommonUi::initDialog(this, QStringLiteral("Amplify Silence"), 460, 0);

  const int sr = m_timeline ? m_timeline->sampleRate() : 48000;
  const auto fmtTime = [sr](qint64 frames) {
    const double sec = static_cast<double>(frames) / std::max(1, sr);
    const qint64 whole = static_cast<qint64>(sec);
    const int ms = qRound((sec - static_cast<double>(whole)) * 1000.0) % 1000;
    return QStringLiteral("%1.%2")
        .arg(CommonUi::Text::formatClockSeconds(whole))
        .arg(ms, 3, 10, QLatin1Char('0'));
  };

  auto *caption = new QLabel(
      QStringLiteral("Boosts quiet passages inside selection %1 – %2 up to the baseline level:")
          .arg(fmtTime(m_rangeStartFrame), fmtTime(m_rangeEndFrame)),
      this);
  caption->setWordWrap(true);
  CommonUi::setTextStyle(caption, CommonUi::TextStyles::Caption);
  layout->addWidget(caption);

  m_trackList = new QListWidget(this);
  m_trackList->setObjectName(QStringLiteral("amplifySilenceTrackList"));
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

  auto *form = new QFormLayout();
  form->setContentsMargins(0, 4, 0, 4);
  form->setSpacing(6);

  m_targetSpin = new QDoubleSpinBox(this);
  m_targetSpin->setObjectName(QStringLiteral("amplifySilenceTargetSpin"));
  m_targetSpin->setRange(-60.0, 0.0);
  m_targetSpin->setSingleStep(1.0);
  m_targetSpin->setDecimals(1);
  m_targetSpin->setSuffix(QStringLiteral(" dB"));
  m_targetSpin->setValue(std::clamp(initialOptions.targetBaselineDb, -60.0, 0.0));
  form->addRow(QStringLiteral("Target baseline:"), m_targetSpin);

  m_thresholdSpin = new QDoubleSpinBox(this);
  m_thresholdSpin->setObjectName(QStringLiteral("amplifySilenceThresholdSpin"));
  m_thresholdSpin->setRange(-96.0, 0.0);
  m_thresholdSpin->setSingleStep(1.0);
  m_thresholdSpin->setDecimals(1);
  m_thresholdSpin->setSuffix(QStringLiteral(" dB"));
  m_thresholdSpin->setValue(std::clamp(initialOptions.thresholdDb, -96.0, 0.0));
  form->addRow(QStringLiteral("Quiet threshold:"), m_thresholdSpin);

  m_floorSpin = new QDoubleSpinBox(this);
  m_floorSpin->setObjectName(QStringLiteral("amplifySilenceFloorSpin"));
  m_floorSpin->setRange(-120.0, -10.0);
  m_floorSpin->setSingleStep(2.0);
  m_floorSpin->setDecimals(1);
  m_floorSpin->setSuffix(QStringLiteral(" dB"));
  m_floorSpin->setValue(std::clamp(initialOptions.floorDb, -120.0, -10.0));
  m_floorSpin->setToolTip(
      QStringLiteral("Audio quieter than the noise floor (true digital silence) is left untouched."));
  form->addRow(QStringLiteral("Noise floor:"), m_floorSpin);

  m_maxGainSpin = new QDoubleSpinBox(this);
  m_maxGainSpin->setObjectName(QStringLiteral("amplifySilenceMaxGainSpin"));
  m_maxGainSpin->setRange(0.0, AudioClip::kMaxGainDb);
  m_maxGainSpin->setSingleStep(1.0);
  m_maxGainSpin->setDecimals(1);
  m_maxGainSpin->setSuffix(QStringLiteral(" dB"));
  m_maxGainSpin->setValue(std::clamp(initialOptions.maxGainDb, 0.0, AudioClip::kMaxGainDb));
  form->addRow(QStringLiteral("Max boost:"), m_maxGainSpin);

  m_detectionCombo = new QComboBox(this);
  m_detectionCombo->setObjectName(QStringLiteral("amplifySilenceDetectionCombo"));
  m_detectionCombo->addItem(QStringLiteral("Peak amplitude"), false);
  m_detectionCombo->addItem(QStringLiteral("RMS energy"), true);
  m_detectionCombo->setCurrentIndex(initialOptions.useRms ? 1 : 0);
  form->addRow(QStringLiteral("Level detection:"), m_detectionCombo);

  m_minDurationSpin = new QDoubleSpinBox(this);
  m_minDurationSpin->setObjectName(QStringLiteral("amplifySilenceMinDurationSpin"));
  m_minDurationSpin->setRange(5.0, 10000.0);
  m_minDurationSpin->setSingleStep(5.0);
  m_minDurationSpin->setDecimals(0);
  m_minDurationSpin->setSuffix(QStringLiteral(" ms"));
  m_minDurationSpin->setValue(std::clamp(initialOptions.minDurationMs, 5.0, 10000.0));
  form->addRow(QStringLiteral("Min quiet duration:"), m_minDurationSpin);

  m_windowSpin = new QDoubleSpinBox(this);
  m_windowSpin->setObjectName(QStringLiteral("amplifySilenceWindowSpin"));
  m_windowSpin->setRange(1.0, 200.0);
  m_windowSpin->setSingleStep(1.0);
  m_windowSpin->setDecimals(1);
  m_windowSpin->setSuffix(QStringLiteral(" ms"));
  m_windowSpin->setValue(std::clamp(initialOptions.analysisWindowMs, 1.0, 200.0));
  form->addRow(QStringLiteral("Analysis window:"), m_windowSpin);

  layout->addLayout(form);

  m_previewLabel = new QLabel(this);
  m_previewLabel->setObjectName(QStringLiteral("amplifySilencePreviewLabel"));
  m_previewLabel->setWordWrap(true);
  CommonUi::setTextStyle(m_previewLabel, CommonUi::TextStyles::Caption);
  layout->addWidget(m_previewLabel);

  m_applyButton = CommonUi::addDialogButtons(layout, this, QStringLiteral("Apply"));
  m_applyButton->setObjectName(QStringLiteral("amplifySilenceApplyButton"));
  connect(m_applyButton, &QPushButton::clicked, this, &QDialog::accept);

  auto triggerDebounce = [this]() { schedulePreview(500); };
  connect(m_trackList, &QListWidget::itemChanged, this, triggerDebounce);
  connect(m_targetSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_thresholdSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_floorSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_maxGainSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_detectionCombo, &QComboBox::currentIndexChanged, this, triggerDebounce);
  connect(m_minDurationSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_windowSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
}

AmplifySilenceOptions AmplifySilenceDialog::options() const {
  AmplifySilenceOptions opts;
  if (m_trackList) {
    for (int i = 0; i < m_trackList->count(); ++i) {
      QListWidgetItem *item = m_trackList->item(i);
      if (item && item->checkState() == Qt::Checked) {
        opts.selectedTrackIds.append(item->data(Qt::UserRole).toULongLong());
      }
    }
  }
  opts.rangeStartFrame = m_rangeStartFrame;
  opts.rangeEndFrame = m_rangeEndFrame;
  opts.targetBaselineDb = m_targetSpin->value();
  opts.thresholdDb = m_thresholdSpin->value();
  opts.floorDb = m_floorSpin->value();
  opts.maxGainDb = m_maxGainSpin->value();
  opts.useRms = m_detectionCombo->currentData().toBool();
  opts.minDurationMs = m_minDurationSpin->value();
  opts.analysisWindowMs = m_windowSpin->value();
  return opts;
}

void AmplifySilenceDialog::schedulePreview(int delayMs) {
  if (!m_timeline || !m_previewLabel) {
    return;
  }
  if (m_previewCancel) {
    m_previewCancel->store(true);
  }
  ++m_previewGen;
  if (m_applyButton) {
    m_applyButton->setEnabled(false);
  }
  m_previewLabel->setText(delayMs > 0 ? QStringLiteral("Waiting to analyze…")
                                      : QStringLiteral("Analyzing selection…"));
  if (delayMs <= 0) {
    if (m_previewTimer) {
      m_previewTimer->stop();
    }
    QTimer::singleShot(0, this, &AmplifySilenceDialog::startAsyncPreview);
  } else if (m_previewTimer) {
    m_previewTimer->start(delayMs);
  }
}

void AmplifySilenceDialog::startAsyncPreview() {
  if (!m_timeline || !m_previewLabel) {
    return;
  }
  const AmplifySilenceOptions opts = options();
  if (opts.selectedTrackIds.isEmpty()) {
    m_previewLabel->setText(QStringLiteral("Select at least one track section."));
    if (m_applyButton) {
      m_applyButton->setEnabled(false);
    }
    return;
  }

  m_previewLabel->setText(QStringLiteral("Analyzing selection…"));
  if (m_previewCancel) {
    m_previewCancel->store(true);
  }
  auto cancel = std::make_shared<std::atomic_bool>(false);
  m_previewCancel = cancel;
  const quint64 gen = ++m_previewGen;
  const QList<AudioTrack> tracks = m_timeline->tracks();
  const TimelineDocument::Snapshot snapshot = m_timeline->mixSnapshot();
  const int rate = m_timeline->sampleRate();

  struct PreviewResult {
    int regions = 0;
    double maxBoostDb = 0.0;
  };

  auto *watcher = new QFutureWatcher<PreviewResult>(this);
  QPointer<AmplifySilenceDialog> self(this);
  connect(watcher, &QFutureWatcher<PreviewResult>::finished, this,
          [self, watcher, gen, cancel]() {
            const PreviewResult res = watcher->result();
            watcher->deleteLater();
            if (!self || gen != self->m_previewGen || cancel->load()) {
              return;
            }
            if (res.regions <= 0) {
              self->m_previewLabel->setText(
                  QStringLiteral("No quiet regions in selection need boosting."));
            } else {
              self->m_previewLabel->setText(
                  QStringLiteral("%1 quiet region(s) in selection will be boosted (max +%2 dB).")
                      .arg(res.regions)
                      .arg(res.maxBoostDb, 0, 'f', 1));
            }
            if (self->m_applyButton) {
              self->m_applyButton->setEnabled(res.regions > 0);
            }
          });
  watcher->setFuture(QtConcurrent::run([tracks, clips = snapshot.clips, rate, opts, cancel]() {
    PreviewResult res;
    res.regions = TimelineDocument::previewAmplifySilenceSnapshot(
        tracks, clips, rate, opts, &res.maxBoostDb, cancel.get());
    return res;
  }));
}
