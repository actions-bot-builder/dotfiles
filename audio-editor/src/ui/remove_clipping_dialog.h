#pragma once

#include "../audio/clip_timeline.h"

#include <QDialog>

#include <atomic>
#include <memory>

// Dialog for choosing clipping repair settings.

class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QListWidget;
class QPushButton;
class QTimer;

class RemoveClippingDialog : public QDialog {
  Q_OBJECT

public:
  RemoveClippingDialog(TimelineDocument *timeline,
                       const RemoveClippingOptions &initialOptions,
                       QWidget *parent = nullptr);
  ~RemoveClippingDialog() override;

  RemoveClippingOptions options() const;

private:
  void setupUi(const RemoveClippingOptions &initialOptions);
  void schedulePreview(int delayMs = 500);
  void startAsyncPreview();

  TimelineDocument *m_timeline = nullptr;
  bool m_hasTimeSelection = false;
  qint64 m_rangeStartFrame = 0;
  qint64 m_rangeEndFrame = -1;

  QListWidget *m_trackList = nullptr;
  QCheckBox *m_selectionOnlyCheck = nullptr;
  QDoubleSpinBox *m_ceilingSpin = nullptr;
  QCheckBox *m_declipCheck = nullptr;
  QDoubleSpinBox *m_declipSensSpin = nullptr;
  QCheckBox *m_declickCheck = nullptr;
  QDoubleSpinBox *m_declickSensSpin = nullptr;
  QDoubleSpinBox *m_smoothSpin = nullptr;
  QLabel *m_previewLabel = nullptr;
  QPushButton *m_applyButton = nullptr;
  QTimer *m_previewTimer = nullptr;
  std::shared_ptr<std::atomic_bool> m_previewCancel;
  quint64 m_previewGen = 0;
};
