#pragma once

#include <common-qt/popover_card.h>
#include <QLabel>
#include <QSlider>

class VolumePopover : public CommonUi::PopoverCard {
  Q_OBJECT

public:
  explicit VolumePopover(QWidget *parent = nullptr);

  void setVolume(int volume);
  int volume() const;

signals:
  void volumeChanged(int volume);

private:
  QSlider *m_slider = nullptr;
  QLabel *m_label = nullptr;
};
