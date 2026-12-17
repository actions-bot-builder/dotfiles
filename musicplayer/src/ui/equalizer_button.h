#pragma once

#include <common-qt/equalizer_button.h>

class QMouseEvent;

class EqualizerButton : public CommonUi::EqualizerButton {
  Q_OBJECT
public:
  using CommonUi::EqualizerButton::EqualizerButton;

signals:
  void rightClicked();

protected:
  void mousePressEvent(QMouseEvent *event) override;
};
