#pragma once

#include <common-qt/audio_engine.h>
#include <QHBoxLayout>
#include <QPushButton>
#include <QWidget>

// A-B repeat controls for playback ranges.

namespace CommonUi {
class ButtonGroup;
}

class AbRepeatWidget : public QWidget {
  Q_OBJECT

public:
  explicit AbRepeatWidget(CommonUi::AudioEngine *engine, QWidget *parent = nullptr);

  void updateVisuals();

private slots:
  void onAbClicked();

private:
  void setupUi();

  CommonUi::AudioEngine *m_engine = nullptr;
  QPushButton *m_abBtn = nullptr;
  CommonUi::ButtonGroup *m_repeatGroup = nullptr;
  QPushButton *m_btnOff = nullptr;
  QPushButton *m_btnOne = nullptr;
  QPushButton *m_btnAll = nullptr;
};
