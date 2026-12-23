#pragma once

#include "../audio/clip_timeline.h"

#include <QDialog>

// Dialog for removing silence from clips.

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;

class RemoveSilenceDialog : public QDialog {
  Q_OBJECT

public:
  RemoveSilenceDialog(TimelineDocument *timeline, const RemoveSilenceOptions &initialOptions,
                      QWidget *parent = nullptr);

  RemoveSilenceOptions options() const;

private:
  void setupUi(const RemoveSilenceOptions &initialOptions);
  void updatePreview();

  TimelineDocument *m_timeline = nullptr;
  bool m_hasTimeSelection = false;
  qint64 m_rangeStartFrame = 0;
  qint64 m_rangeEndFrame = -1;

  QListWidget *m_trackList = nullptr;
  QCheckBox *m_selectionOnlyCheck = nullptr;
  QDoubleSpinBox *m_thresholdSpin = nullptr;
  QComboBox *m_detectionCombo = nullptr;
  QDoubleSpinBox *m_minSilenceSpin = nullptr;
  QDoubleSpinBox *m_windowSpin = nullptr;
  QDoubleSpinBox *m_offsetSpin = nullptr;
  QDoubleSpinBox *m_paddingSpin = nullptr;
  QDoubleSpinBox *m_fadeSpin = nullptr;
  QCheckBox *m_ignoreEdgesCheck = nullptr;
  QLabel *m_previewLabel = nullptr;
  QPushButton *m_applyButton = nullptr;
};
