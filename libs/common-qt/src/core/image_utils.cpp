#include <common-qt/image_utils.h>

#include <QImageReader>

#include <algorithm>

namespace CommonUi {
namespace ImageUtils {

QImage centerCropSquare(const QImage &image, int sidePx) {
  if (image.isNull() || sidePx <= 0) {
    return {};
  }
  const int side = std::min({image.width(), image.height(), sidePx});
  return image.copy((image.width() - side) / 2, (image.height() - side) / 2, side, side);
}

QPixmap fitToSize(const QImage &image, const QSize &target, Qt::AspectRatioMode mode, qreal dpr) {
  if (image.isNull() || target.isEmpty()) {
    return {};
  }
  const qreal ratio = dpr > 0 ? dpr : 1.0;
  const QSize deviceSize(qMax(1, qRound(target.width() * ratio)),
                         qMax(1, qRound(target.height() * ratio)));
  const QPixmap pixmap = QPixmap::fromImage(image.scaled(deviceSize, mode, Qt::SmoothTransformation));
  if (!pixmap.isNull()) {
    QPixmap result = pixmap;
    result.setDevicePixelRatio(ratio);
    return result;
  }
  return {};
}

QImage readScaledToFit(const QString &path, const QSize &target, qreal dpr) {
  if (path.isEmpty() || target.isEmpty()) {
    return {};
  }
  const qreal ratio = dpr > 0 ? dpr : 1.0;
  const QSize deviceSize(qMax(1, qRound(target.width() * ratio)),
                         qMax(1, qRound(target.height() * ratio)));

  QImageReader reader(path);
  reader.setAutoTransform(true);
  const QSize intrinsic = reader.size();
  if (intrinsic.isEmpty()) {
    return reader.read();
  }
  if (intrinsic.width() > deviceSize.width() || intrinsic.height() > deviceSize.height()) {
    reader.setScaledSize(intrinsic.scaled(deviceSize, Qt::KeepAspectRatio));
  }
  return reader.read();
}

} }