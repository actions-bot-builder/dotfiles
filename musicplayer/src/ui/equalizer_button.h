#pragma once

#include <common-qt/equalizer_button.h>

// Toolbar button toggling the equalizer popover.

class QMouseEvent;
class QPaintEvent;

class EqualizerButton : public CommonUi::EqualizerButton {
  Q_OBJECT
public:
  using CommonUi::EqualizerButton::EqualizerButton;

  void setBypassed(bool bypassed);
  bool bypassed() const { return m_bypassed; }

signals:
  void rightClicked();

protected:
  void mousePressEvent(QMouseEvent *event) override;
  void paintEvent(QPaintEvent *event) override;

private:
  bool m_bypassed = false;
};
