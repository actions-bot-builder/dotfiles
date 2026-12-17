#include "equalizer_button.h"

#include <QMouseEvent>

void EqualizerButton::mousePressEvent(QMouseEvent *event) {
  if (event->button() == Qt::RightButton) {
    emit rightClicked();
    event->accept();
    return;
  }
  CommonUi::EqualizerButton::mousePressEvent(event);
}
