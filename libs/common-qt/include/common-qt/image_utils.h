#pragma once

#include <QImage>
#include <QPixmap>
#include <QSize>
#include <QString>

namespace CommonUi {
namespace ImageUtils {

/// The largest centered square in `image`, capped at `sidePx`. This crops but
/// does not resize the image.
QImage centerCropSquare(const QImage &image, int sidePx);

/// `image` fitted into `target` (measured in logical pixels) at `dpr`, with
/// the device-pixel ratio set on the returned pixmap.
QPixmap fitToSize(const QImage &image, const QSize &target, Qt::AspectRatioMode mode,
                  qreal dpr = 1.0);

/// Decodes `path` straight to a size that fits `target`: the reader is told the
/// scaled size before decoding, so a large photo never exists in memory at full
/// resolution. Returns a null image when the file cannot be read.
QImage readScaledToFit(const QString &path, const QSize &target, qreal dpr = 1.0);

} }
