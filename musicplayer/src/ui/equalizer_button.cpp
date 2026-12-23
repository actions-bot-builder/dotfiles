#include "equalizer_button.h"

#include <common-qt/theme.h>

#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPen>

void EqualizerButton::setBypassed(bool bypassed) {
  if (m_bypassed == bypassed) {
    return;
  }
  m_bypassed = bypassed;
  update();
}

void EqualizerButton::mousePressEvent(QMouseEvent *event) {
  if (event->button() == Qt::RightButton) {
    emit rightClicked();
    event->accept();
    return;
  }
  CommonUi::EqualizerButton::mousePressEvent(event);
}

void EqualizerButton::paintEvent(QPaintEvent *event) {
  CommonUi::EqualizerButton::paintEvent(event);
  if (!m_bypassed) {
    return;
  }

  const QSize size = iconSize().expandedTo(QSize(12, 12));
  const QRect iconRect((width() - size.width()) / 2, (height() - size.height()) / 2,
                       size.width(), size.height());
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::DimText), 2.2,
                      Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(iconRect.topLeft() + QPoint(2, 2),
                   iconRect.bottomRight() - QPoint(2, 2));
}
