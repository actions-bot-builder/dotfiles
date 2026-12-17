#include "clip_inspector_bar.h"

#include "clip_timeline_widget.h"

#include <common-qt/compact_spin_box.h>
#include <common-qt/small_button.h>
#include <common-qt/theme.h>

#include <QHBoxLayout>
#include <QLabel>

namespace {

QLabel *caption(const QString &text, QWidget *parent) {
  auto *label = new QLabel(text, parent);
  CommonUi::setTextStyle(
      label, {CommonUi::ColorRole::SecondaryText, CommonUi::FontScale::Xs, true});
  return label;
}

} // namespace

ClipInspectorBar::ClipInspectorBar(TimelineDocument *timeline, QWidget *parent)
    : QFrame(parent), m_timeline(timeline) {
  CommonUi::setStyleVariant(this, CommonUi::StyleVariant::Panel);

  auto *layout = new QHBoxLayout(this);
  layout->setContentsMargins(10, 6, 10, 6);
  layout->setSpacing(8);

  m_clipNameLabel = new QLabel(QStringLiteral("No clip selected"), this);
  m_clipNameLabel->setMinimumWidth(110);
  m_clipNameLabel->setMaximumWidth(200);
  CommonUi::setTextStyle(m_clipNameLabel, CommonUi::TextStyles::Section);
  layout->addWidget(m_clipNameLabel);

  // The clip header carries the per-clip M / P / T toggles; the inspector keeps
  // the parameter editors only. They are dense fields, so they share the height
  // of the Crossjoin and Reset buttons instead of setting the row's.
  layout->addWidget(caption(QStringLiteral("Amplify:"), this));
  m_gainSpin = new CommonUi::CompactDoubleSpinBox(this);
  m_gainSpin->setObjectName(QStringLiteral("inspectorGainSpin"));
  m_gainSpin->setRange(-36.0, 36.0);
  m_gainSpin->setSingleStep(0.5);
  m_gainSpin->setDecimals(1);
  m_gainSpin->setSuffix(QStringLiteral(" dB"));
  m_gainSpin->setToolTip(QStringLiteral("Clip gain adjustment (+/- dB)"));
  connect(m_gainSpin, &QDoubleSpinBox::valueChanged, this,
          [this](double) { applyGainFromSpin(); });
  layout->addWidget(m_gainSpin);

  layout->addWidget(caption(QStringLiteral("Tempo:"), this));
  m_tempoSpin = new CommonUi::CompactSpinBox(this);
  m_tempoSpin->setObjectName(QStringLiteral("inspectorTempoSpin"));
  m_tempoSpin->setRange(25, 400);
  m_tempoSpin->setSingleStep(5);
  m_tempoSpin->setValue(100);
  m_tempoSpin->setSuffix(QStringLiteral("%"));
  m_tempoSpin->setToolTip(QStringLiteral("Rubber Band R3 high-quality time stretch"));
  connect(m_tempoSpin, &QSpinBox::editingFinished, this,
          &ClipInspectorBar::applyStretchFromControls);
  layout->addWidget(m_tempoSpin);

  layout->addWidget(caption(QStringLiteral("Pitch:"), this));
  m_pitchSpin = new CommonUi::CompactDoubleSpinBox(this);
  m_pitchSpin->setObjectName(QStringLiteral("inspectorPitchSpin"));
  m_pitchSpin->setRange(-24.0, 24.0);
  m_pitchSpin->setSingleStep(0.5);
  m_pitchSpin->setDecimals(1);
  m_pitchSpin->setSuffix(QStringLiteral(" st"));
  m_pitchSpin->setToolTip(QStringLiteral("Rubber Band R3 pitch shift in semitones"));
  connect(m_pitchSpin, &QDoubleSpinBox::editingFinished, this,
          &ClipInspectorBar::applyStretchFromControls);
  layout->addWidget(m_pitchSpin);

  m_crossjoinButton = new CommonUi::SmallButton(QStringLiteral("Crossjoin"), this);
  m_crossjoinButton->setObjectName(QStringLiteral("inspectorCrossjoinButton"));
  m_crossjoinButton->setToolTip(
      QStringLiteral("Overlap the selected clip with its neighbour using an equal-power\n"
                     "crossfade: the selected range's length sets the overlap (Ctrl+J)"));
  connect(m_crossjoinButton, &QPushButton::clicked, this, [this]() {
    if (m_clipId != 0) {
      emit crossjoinRequested(m_clipId);
    }
  });
  layout->addWidget(m_crossjoinButton);

  m_resetButton = new CommonUi::SmallButton(QStringLiteral("Reset"), this);
  m_resetButton->setObjectName(QStringLiteral("inspectorResetButton"));
  m_resetButton->setToolTip(QStringLiteral("Reset gain, mute, fades and stretch on this clip"));
  connect(m_resetButton, &QPushButton::clicked, this, [this]() {
    if (m_timeline && m_clipId != 0) {
      m_timeline->resetClipEffects(m_clipId);
    }
  });
  layout->addWidget(m_resetButton);

  layout->addStretch(1);

  if (m_timeline) {
    connect(m_timeline, &TimelineDocument::timelineChanged, this,
            &ClipInspectorBar::refreshFromClip);
  }
  refreshFromClip();
}

void ClipInspectorBar::setSelectedClipId(quint64 clipId) {
  if (m_clipId == clipId) {
    return;
  }
  m_clipId = clipId;
  refreshFromClip();
}

void ClipInspectorBar::setTimelineWidget(ClipTimelineWidget *timelineWidget) {
  m_timelineWidget = timelineWidget;
  if (m_timelineWidget) {
    connect(m_timelineWidget, &ClipTimelineWidget::selectionChanged, this,
            [this](qint64, qint64) { refreshFromClip(); });
    connect(m_timelineWidget, &ClipTimelineWidget::activeTrackChanged, this,
            [this](quint64) { refreshFromClip(); });
  }
  refreshFromClip();
}

void ClipInspectorBar::refreshFromClip() {
  const AudioClip *clip = m_timeline ? m_timeline->clipById(m_clipId) : nullptr;
  bool hasSelectionTarget = false;
  if (m_timeline && m_timelineWidget && m_timelineWidget->hasSelection()) {
    const qint64 s = m_timelineWidget->selectionStartFrame();
    const qint64 e = m_timelineWidget->selectionEndFrame();
    const quint64 trackId = m_timelineWidget->activeTrackId();
    for (const AudioClip &c : m_timeline->clips()) {
      if ((trackId == 0 || c.trackId == trackId) && c.timelineStartFrame < e &&
          c.timelineEndFrame() > s) {
        hasSelectionTarget = true;
        if (!clip) {
          clip = &c;
        }
        break;
      }
    }
  }
  m_syncing = true;

  const bool hasClip = clip != nullptr;
  const bool hasStretchTarget = hasClip || hasSelectionTarget;
  m_gainSpin->setEnabled(hasClip);
  m_tempoSpin->setEnabled(hasStretchTarget);
  m_pitchSpin->setEnabled(hasStretchTarget);
  m_crossjoinButton->setEnabled(hasClip && m_timeline && m_timeline->clips().size() >= 2);
  m_resetButton->setEnabled(hasClip);

  if (!clip) {
    m_clipNameLabel->setText(QStringLiteral("No clip selected"));
    m_gainSpin->setValue(0.0);
    m_tempoSpin->setValue(100);
    m_pitchSpin->setValue(0.0);
    m_syncing = false;
    return;
  }

  m_clipNameLabel->setText(clip->name);
  m_clipNameLabel->setToolTip(clip->name);
  m_gainSpin->setValue(clip->gainDb);
  m_tempoSpin->setValue(qRound(clip->tempoRatio * 100.0));
  m_pitchSpin->setValue(clip->pitchSemitones);

  m_syncing = false;
}

void ClipInspectorBar::applyGainFromSpin() {
  if (!m_syncing && m_timeline && m_clipId != 0) {
    m_timeline->setClipGainDb(m_clipId, m_gainSpin->value());
  }
}

void ClipInspectorBar::applyStretchFromControls() {
  if (m_syncing || !m_timeline) {
    return;
  }
  const double tempo = m_tempoSpin->value() / 100.0;
  const double pitch = m_pitchSpin->value();
  if (m_timelineWidget && m_timelineWidget->hasSelection()) {
    const qint64 s = m_timelineWidget->selectionStartFrame();
    const qint64 e = m_timelineWidget->selectionEndFrame();
    const quint64 trackId = m_timelineWidget->activeTrackId();
    quint64 primaryId = 0;
    qint64 newStart = 0;
    qint64 newEnd = 0;
    if (m_timeline->stretchRange(s, e, tempo, pitch, trackId, &primaryId, &newStart, &newEnd)) {
      if (primaryId != 0) {
        m_timelineWidget->selectClip(primaryId);
      }
      if (newEnd > newStart) {
        m_timelineWidget->setSelection(newStart, newEnd);
      }
      return;
    }
  }
  if (m_clipId != 0) {
    m_timeline->setClipStretch(m_clipId, tempo, pitch);
  }
}
