#include "volume_popover.h"

VolumePopover::VolumePopover(QWidget *parent)
    : CommonUi::EffectSliderPopover(0, 100, false, parent) {
  setValueLabelWidth(36);
  setValue(100);
  connect(this, &CommonUi::EffectSliderPopover::valueChanged, this, &VolumePopover::volumeChanged);
}

void VolumePopover::setVolume(int volume) { setValue(volume); }

int VolumePopover::volume() const { return value(); }
