#include "remove_clipping_dialog.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>

#include <QCheckBox>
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

RemoveClippingDialog::RemoveClippingDialog(TimelineDocument *timeline,
                                           const RemoveClippingOptions &initialOptions,
                                           QWidget *parent)
    : QDialog(parent),
      m_timeline(timeline),
      m_hasTimeSelection(initialOptions.rangeEndFrame > initialOptions.rangeStartFrame),
      m_rangeStartFrame(std::max<qint64>(0, initialOptions.rangeStartFrame)),
      m_rangeEndFrame(initialOptions.rangeEndFrame) {
  setWindowTitle(QStringLiteral("Remove Clipping & Distortion"));
  m_previewTimer = new QTimer(this);
  m_previewTimer->setSingleShot(true);
  m_previewTimer->setInterval(500);
  connect(m_previewTimer, &QTimer::timeout, this,
          &RemoveClippingDialog::startAsyncPreview);
  setupUi(initialOptions);
  schedulePreview(0);
}

RemoveClippingDialog::~RemoveClippingDialog() {
  if (m_previewCancel) {
    m_previewCancel->store(true);
  }
}

void RemoveClippingDialog::setupUi(const RemoveClippingOptions &initialOptions) {
  auto *layout =
      CommonUi::initDialog(this, QStringLiteral("Remove Clipping & Distortion"), 470, 0);

  auto *caption = new QLabel(
      QStringLiteral("Repairs over-full-scale clipping, flat-topped peaks, clicks/pops, "
                     "and harsh distortion on selected track sections:"),
      this);
  caption->setWordWrap(true);
  CommonUi::setTextStyle(caption, CommonUi::TextStyles::Caption);
  layout->addWidget(caption);

  m_trackList = new QListWidget(this);
  m_trackList->setObjectName(QStringLiteral("removeClippingTrackList"));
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
    m_selectionOnlyCheck->setObjectName(QStringLiteral("removeClippingSelectionOnlyCheck"));
    m_selectionOnlyCheck->setChecked(true);
    layout->addWidget(m_selectionOnlyCheck);
  }

  auto *form = new QFormLayout();
  form->setContentsMargins(0, 4, 0, 4);
  form->setSpacing(6);

  m_ceilingSpin = new QDoubleSpinBox(this);
  m_ceilingSpin->setObjectName(QStringLiteral("removeClippingCeilingSpin"));
  m_ceilingSpin->setRange(-24.0, 0.0);
  m_ceilingSpin->setSingleStep(0.5);
  m_ceilingSpin->setDecimals(1);
  m_ceilingSpin->setSuffix(QStringLiteral(" dBFS"));
  m_ceilingSpin->setValue(std::clamp(initialOptions.repair.ceilingDb, -24.0, 0.0));
  m_ceilingSpin->setToolTip(
      QStringLiteral("Smooth lookahead limiter ceiling; peaks above this are brought down without hard clipping."));
  form->addRow(QStringLiteral("Peak ceiling:"), m_ceilingSpin);

  m_declipCheck =
      new QCheckBox(QStringLiteral("Reconstruct flat-top clipped peaks (declip)"), this);
  m_declipCheck->setObjectName(QStringLiteral("removeClippingDeclipCheck"));
  m_declipCheck->setChecked(initialOptions.repair.declipFlatTops);
  layout->addWidget(m_declipCheck);

  m_declipSensSpin = new QDoubleSpinBox(this);
  m_declipSensSpin->setObjectName(QStringLiteral("removeClippingDeclipSensitivitySpin"));
  m_declipSensSpin->setRange(0.0, 100.0);
  m_declipSensSpin->setSingleStep(5.0);
  m_declipSensSpin->setDecimals(0);
  m_declipSensSpin->setSuffix(QStringLiteral("%"));
  m_declipSensSpin->setValue(
      std::clamp(initialOptions.repair.declipSensitivity, 0.0, 1.0) * 100.0);
  m_declipSensSpin->setEnabled(m_declipCheck->isChecked());
  form->addRow(QStringLiteral("Declip sensitivity:"), m_declipSensSpin);

  m_declickCheck =
      new QCheckBox(QStringLiteral("Remove clicks & gain-step pops (declick)"), this);
  m_declickCheck->setObjectName(QStringLiteral("removeClippingDeclickCheck"));
  m_declickCheck->setChecked(initialOptions.repair.removeClicks);
  layout->addWidget(m_declickCheck);

  m_declickSensSpin = new QDoubleSpinBox(this);
  m_declickSensSpin->setObjectName(QStringLiteral("removeClippingDeclickSensitivitySpin"));
  m_declickSensSpin->setRange(0.0, 100.0);
  m_declickSensSpin->setSingleStep(5.0);
  m_declickSensSpin->setDecimals(0);
  m_declickSensSpin->setSuffix(QStringLiteral("%"));
  m_declickSensSpin->setValue(
      std::clamp(initialOptions.repair.declickSensitivity, 0.0, 1.0) * 100.0);
  m_declickSensSpin->setEnabled(m_declickCheck->isChecked());
  form->addRow(QStringLiteral("Declick sensitivity:"), m_declickSensSpin);

  m_smoothSpin = new QDoubleSpinBox(this);
  m_smoothSpin->setObjectName(QStringLiteral("removeClippingSmoothSpin"));
  m_smoothSpin->setRange(0.0, 100.0);
  m_smoothSpin->setSingleStep(5.0);
  m_smoothSpin->setDecimals(0);
  m_smoothSpin->setSuffix(QStringLiteral("%"));
  m_smoothSpin->setValue(
      std::clamp(initialOptions.repair.distortionSmoothing, 0.0, 1.0) * 100.0);
  m_smoothSpin->setToolTip(
      QStringLiteral("Adaptive smoothing on high-frequency harshness / buzz distortion."));
  form->addRow(QStringLiteral("Distortion smoothing:"), m_smoothSpin);

  layout->addLayout(form);

  m_previewLabel = new QLabel(this);
  m_previewLabel->setObjectName(QStringLiteral("removeClippingPreviewLabel"));
  m_previewLabel->setWordWrap(true);
  CommonUi::setTextStyle(m_previewLabel, CommonUi::TextStyles::Caption);
  layout->addWidget(m_previewLabel);

  m_applyButton = CommonUi::addDialogButtons(layout, this, QStringLiteral("Apply"));
  m_applyButton->setObjectName(QStringLiteral("removeClippingApplyButton"));
  connect(m_applyButton, &QPushButton::clicked, this, &QDialog::accept);

  connect(m_declipCheck, &QCheckBox::toggled, m_declipSensSpin, &QWidget::setEnabled);
  connect(m_declickCheck, &QCheckBox::toggled, m_declickSensSpin, &QWidget::setEnabled);

  auto triggerDebounce = [this]() { schedulePreview(500); };
  connect(m_trackList, &QListWidget::itemChanged, this, triggerDebounce);
  if (m_selectionOnlyCheck) {
    connect(m_selectionOnlyCheck, &QCheckBox::toggled, this, triggerDebounce);
  }
  connect(m_ceilingSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_declipCheck, &QCheckBox::toggled, this, triggerDebounce);
  connect(m_declipSensSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_declickCheck, &QCheckBox::toggled, this, triggerDebounce);
  connect(m_declickSensSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
  connect(m_smoothSpin, &QDoubleSpinBox::valueChanged, this, triggerDebounce);
}

RemoveClippingOptions RemoveClippingDialog::options() const {
  RemoveClippingOptions opts;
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
  opts.repair.ceilingDb = m_ceilingSpin->value();
  opts.repair.declipFlatTops = m_declipCheck->isChecked();
  opts.repair.declipSensitivity = m_declipSensSpin->value() / 100.0;
  opts.repair.removeClicks = m_declickCheck->isChecked();
  opts.repair.declickSensitivity = m_declickSensSpin->value() / 100.0;
  opts.repair.distortionSmoothing = m_smoothSpin->value() / 100.0;
  return opts;
}

void RemoveClippingDialog::schedulePreview(int delayMs) {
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
                                      : QStringLiteral("Analyzing audio…"));
  if (delayMs <= 0) {
    if (m_previewTimer) {
      m_previewTimer->stop();
    }
    QTimer::singleShot(0, this, &RemoveClippingDialog::startAsyncPreview);
  } else if (m_previewTimer) {
    m_previewTimer->start(delayMs);
  }
}

void RemoveClippingDialog::startAsyncPreview() {
  if (!m_timeline || !m_previewLabel) {
    return;
  }
  const RemoveClippingOptions opts = options();
  if (opts.selectedTrackIds.isEmpty()) {
    m_previewLabel->setText(QStringLiteral("Select at least one track section to analyze."));
    if (m_applyButton) {
      m_applyButton->setEnabled(false);
    }
    return;
  }

  m_previewLabel->setText(QStringLiteral("Analyzing audio…"));
  if (m_previewCancel) {
    m_previewCancel->store(true);
  }
  auto cancel = std::make_shared<std::atomic_bool>(false);
  m_previewCancel = cancel;
  const quint64 gen = ++m_previewGen;
  const QList<AudioTrack> tracks = m_timeline->tracks();
  const TimelineDocument::Snapshot snapshot = m_timeline->mixSnapshot();
  const int rate = m_timeline->sampleRate();

  auto *watcher = new QFutureWatcher<AudioRepair::ScanSummary>(this);
  QPointer<RemoveClippingDialog> self(this);
  connect(watcher, &QFutureWatcher<AudioRepair::ScanSummary>::finished, this,
          [self, watcher, gen, cancel]() {
            const AudioRepair::ScanSummary summary = watcher->result();
            watcher->deleteLater();
            if (!self || gen != self->m_previewGen || cancel->load()) {
              return;
            }
            if (summary.totalIssues() == 0) {
              self->m_previewLabel->setText(
                  QStringLiteral("No clipping or distortion detected with these settings."));
            } else {
              self->m_previewLabel->setText(
                  QStringLiteral("Detected: %1 clipped sample(s), %2 flat-top(s), %3 click(s)/pop(s), %4 harsh block(s).")
                      .arg(summary.clippedSamples)
                      .arg(summary.flatTopRuns)
                      .arg(summary.clickGlitches)
                      .arg(summary.harshBlocks));
            }
            if (self->m_applyButton) {
              self->m_applyButton->setEnabled(summary.totalIssues() > 0);
            }
          });
  watcher->setFuture(QtConcurrent::run([tracks, clips = snapshot.clips, opts, rate, cancel]() {
    return AudioRepair::analyzeRange(tracks, clips, opts.selectedTrackIds,
                                     opts.rangeStartFrame, opts.rangeEndFrame,
                                     opts.repair, rate, cancel.get());
  }));
}
