#pragma once

#include "../audio/clip_timeline.h"

#include <QFrame>

class ClipTimelineWidget;
class QLabel;
class QPushButton;

namespace CommonUi {
class CompactDoubleSpinBox;
class CompactSpinBox;
class SmallButton;
}

/// Audacity-style effect & clip inspector bar synced to the active clip.
///
/// Only the parameters without a menu or on-clip control live here: gain,
/// Rubber Band stretch, crossjoin and reset. Normalize is in the Clip & Effects
/// menu, fades in the timeline context menu, and the crossjoin overlap is the
/// selected range's length rather than a number to type in.
class ClipInspectorBar : public QFrame {
  Q_OBJECT

public:
  explicit ClipInspectorBar(TimelineDocument *timeline, QWidget *parent = nullptr);

  void setSelectedClipId(quint64 clipId);
  void setTimelineWidget(ClipTimelineWidget *timelineWidget);
  void refreshFromClip();

signals:
  void crossjoinRequested(quint64 clipId);

private:
  void applyGainFromSpin();
  void applyStretchFromControls();

  TimelineDocument *m_timeline = nullptr;
  ClipTimelineWidget *m_timelineWidget = nullptr;
  quint64 m_clipId = 0;
  bool m_syncing = false;

  QLabel *m_clipNameLabel = nullptr;
  CommonUi::CompactDoubleSpinBox *m_gainSpin = nullptr;
  CommonUi::CompactSpinBox *m_tempoSpin = nullptr;
  CommonUi::CompactDoubleSpinBox *m_pitchSpin = nullptr;
  CommonUi::SmallButton *m_crossjoinButton = nullptr;
  CommonUi::SmallButton *m_resetButton = nullptr;
};
