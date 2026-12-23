#pragma once

#include "../audio/clip_timeline.h"

#include <QDialog>

#include <atomic>
#include <memory>

// Dialog for amplifying quiet regions of a clip.

class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTimer;

class AmplifySilenceDialog : public QDialog {
  Q_OBJECT

public:
  AmplifySilenceDialog(TimelineDocument *timeline, const AmplifySilenceOptions &initialOptions,
                       QWidget *parent = nullptr);
  ~AmplifySilenceDialog() override;

  AmplifySilenceOptions options() const;

private:
  void setupUi(const AmplifySilenceOptions &initialOptions);
  void schedulePreview(int delayMs = 500);
  void startAsyncPreview();

  TimelineDocument *m_timeline = nullptr;
  qint64 m_rangeStartFrame = 0;
  qint64 m_rangeEndFrame = 0;

  QListWidget *m_trackList = nullptr;
  QDoubleSpinBox *m_targetSpin = nullptr;
  QDoubleSpinBox *m_thresholdSpin = nullptr;
  QDoubleSpinBox *m_floorSpin = nullptr;
  QDoubleSpinBox *m_maxGainSpin = nullptr;
  QComboBox *m_detectionCombo = nullptr;
  QDoubleSpinBox *m_minDurationSpin = nullptr;
  QDoubleSpinBox *m_windowSpin = nullptr;
  QLabel *m_previewLabel = nullptr;
  QPushButton *m_applyButton = nullptr;
  QTimer *m_previewTimer = nullptr;
  std::shared_ptr<std::atomic_bool> m_previewCancel;
  quint64 m_previewGen = 0;
};
