#include "common-qt/media_artwork.h"

#include <QPainterPath>
#include <QPen>

#include <algorithm>

namespace CommonUi::MediaArtwork {

void drawRoundedImage(QPainter *painter, const QRect &target, const QImage &image,
                      qreal cornerRadius, bool grayscale, const QColor &fallbackFill,
                      const QColor &borderColor, qreal borderWidth) {
  if (!painter || !target.isValid() || target.isEmpty()) {
    return;
  }

  QPainterPath rounded;
  rounded.addRoundedRect(QRectF(target), cornerRadius, cornerRadius);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter->setClipPath(rounded, Qt::IntersectClip);
  if (!image.isNull()) {
    const QImage rendered = grayscale ? image.convertToFormat(QImage::Format_Grayscale8) : image;
    painter->drawImage(target, rendered);
  } else if (fallbackFill.isValid()) {
    painter->fillPath(rounded, fallbackFill);
  }
  painter->restore();

  if (!borderColor.isValid() || borderWidth <= 0.0) {
    return;
  }

  const qreal innerRadius = std::max<qreal>(0.0, cornerRadius - borderWidth / 2.0);
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(Qt::NoBrush);
  painter->setPen(QPen(borderColor, borderWidth));
  painter->drawRoundedRect(QRectF(target).adjusted(0.5, 0.5, -0.5, -0.5), innerRadius,
                           innerRadius);
  painter->restore();
}

void drawRoundedPixmap(QPainter *painter, const QRect &target, const QPixmap &pixmap,
                       qreal cornerRadius, bool grayscale, const QColor &fallbackFill,
                       const QColor &borderColor, qreal borderWidth) {
  if (!painter || !target.isValid() || target.isEmpty()) {
    return;
  }
  if (grayscale && !pixmap.isNull()) {
    drawRoundedImage(painter, target, pixmap.toImage(), cornerRadius, true, fallbackFill,
                     borderColor, borderWidth);
    return;
  }

  QPainterPath rounded;
  rounded.addRoundedRect(QRectF(target), cornerRadius, cornerRadius);

  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
  painter->setClipPath(rounded, Qt::IntersectClip);
  if (!pixmap.isNull()) {
    painter->drawPixmap(target, pixmap);
  } else if (fallbackFill.isValid()) {
    painter->fillPath(rounded, fallbackFill);
  }
  painter->restore();

  if (!borderColor.isValid() || borderWidth <= 0.0) {
    return;
  }

  const qreal innerRadius = std::max<qreal>(0.0, cornerRadius - borderWidth / 2.0);
  painter->save();
  painter->setRenderHint(QPainter::Antialiasing, true);
  painter->setBrush(Qt::NoBrush);
  painter->setPen(QPen(borderColor, borderWidth));
  painter->drawRoundedRect(QRectF(target).adjusted(0.5, 0.5, -0.5, -0.5), innerRadius,
                           innerRadius);
  painter->restore();
}

QPixmap circularPixmap(const QImage &image, int sidePx, qreal dpr,
                       const QColor &borderColor, qreal borderWidth) {
  const qreal ratio = dpr > 0.0 ? dpr : 1.0;
  const int side = std::max(1, qRound(sidePx * ratio));
  QPixmap pixmap(side, side);
  pixmap.fill(Qt::transparent);
  QPainter painter(&pixmap);
  drawRoundedImage(&painter, QRect(0, 0, side, side), image, side / 2.0, false, QColor(),
                   borderColor, borderWidth);
  painter.end();
  pixmap.setDevicePixelRatio(ratio);
  return pixmap;
}

} // namespace CommonUi::MediaArtwork
