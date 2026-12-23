#pragma once

#include "popover_card.h"

class QLabel;
class QSlider;

namespace CommonUi {

/// Compact popover for one live performance value: a horizontal slider and its
/// numeric percentage. `signedValue` prints a "+" for pitch shifts above zero.
class EffectSliderPopover : public PopoverCard {
  Q_OBJECT

public:
  EffectSliderPopover(int minimum, int maximum, bool signedValue, QWidget *parent = nullptr);

  void setValue(int value);
  int value() const;

signals:
  void valueChanged(int value);

protected:
  void setValueLabelWidth(int width);

private:
  QSlider *m_slider = nullptr;
  QLabel *m_label = nullptr;
  bool m_signedValue = false;
};

} // namespace CommonUi
