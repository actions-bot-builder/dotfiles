#pragma once

#include <common-qt/effect_slider_popover.h>

// Volume slider popover.

class VolumePopover : public CommonUi::EffectSliderPopover {
  Q_OBJECT

public:
  explicit VolumePopover(QWidget *parent = nullptr);

  void setVolume(int volume);
  int volume() const;

signals:
  void volumeChanged(int volume);
};
