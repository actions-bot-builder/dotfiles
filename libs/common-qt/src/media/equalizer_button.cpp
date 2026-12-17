#include "common-qt/equalizer_button.h"

#include <QFile>
#include <QIcon>
#include <QPainter>
#include <QPixmap>

namespace CommonUi {

namespace {

QIcon resolveEqualizerIcon() {
  if (QFile::exists(QStringLiteral(":/icons/equalizer.svg"))) {
    return QIcon(QStringLiteral(":/icons/equalizer.svg"));
  }

  QPixmap glyph(24, 24);
  glyph.fill(Qt::transparent);
  QPainter painter(&glyph);
  painter.setRenderHint(QPainter::Antialiasing, true);
  painter.setPen(QPen(Qt::white, 2.0, Qt::SolidLine, Qt::RoundCap));
  painter.drawLine(6, 4, 6, 20);
  painter.drawLine(12, 4, 12, 20);
  painter.drawLine(18, 4, 18, 20);
  painter.setPen(Qt::NoPen);
  painter.setBrush(Qt::white);
  painter.drawRoundedRect(QRectF(3.5, 7.5, 5.0, 3.0), 1.0, 1.0);
  painter.drawRoundedRect(QRectF(9.5, 13.5, 5.0, 3.0), 1.0, 1.0);
  painter.drawRoundedRect(QRectF(15.5, 9.0, 5.0, 3.0), 1.0, 1.0);
  painter.end();
  return QIcon(glyph);
}

} // namespace

EqualizerButton::EqualizerButton(QWidget *parent) : BadgeButton(QString(), parent) {
  setToolTip(QStringLiteral("Equalizer"));
  setIcon(resolveEqualizerIcon());
}

} // namespace CommonUi
