#pragma once

#include <QColor>
#include <QImage>
#include <QPainter>
#include <QPixmap>
#include <QRect>

namespace CommonUi::MediaArtwork {

/// Paints an image clipped to a rounded rectangle, with optional fill and border.
void drawRoundedImage(QPainter *painter, const QRect &target, const QImage &image,
                      qreal cornerRadius, bool grayscale = false,
                      const QColor &fallbackFill = QColor(),
                      const QColor &borderColor = QColor(), qreal borderWidth = 0.0);

/// A transparent square pixmap with `image` clipped to a centered circle.
/// `sidePx` is logical pixels and the returned pixmap carries `dpr`. An
/// optional border is drawn inside the edge.
QPixmap circularPixmap(const QImage &image, int sidePx, qreal dpr,
                       const QColor &borderColor = QColor(), qreal borderWidth = 0.0);

} // namespace CommonUi::MediaArtwork
