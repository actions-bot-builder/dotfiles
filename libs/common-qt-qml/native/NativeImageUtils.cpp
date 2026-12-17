#include "NativeImageUtils.h"

#include "common-qt/image_utils.h"
#include "common-qt/media_artwork.h"

#include <QBuffer>
#include <QColor>
#include <QImage>
#include <QImageReader>
#include <QImageWriter>
#include <QPainter>
#include <QPixmap>
#include <QUrl>

namespace {

constexpr int kMaximumImageBytes = 32 * 1024 * 1024;

QVariantMap failure(const QString &error) {
    return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), error}};
}

QByteArray decodeBase64(const QString &dataBase64) {
    QString payload = dataBase64.trimmed();
    const int marker = payload.indexOf(QStringLiteral(";base64,"));
    if (marker >= 0) {
        payload = payload.mid(marker + 8);
    }
    return QByteArray::fromBase64(payload.toLatin1());
}

QImage decodeImage(const QString &dataBase64) {
    const QByteArray bytes = decodeBase64(dataBase64);
    if (bytes.isEmpty()) {
        return {};
    }
    return QImage::fromData(bytes);
}

QVariantMap imageToMap(const QImage &image, qreal dpr = 1.0) {
    if (image.isNull()) {
        return failure(QStringLiteral("Image could not be decoded"));
    }
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly)) {
        return failure(QStringLiteral("Image could not be encoded"));
    }
    QImageWriter writer(&buffer, "PNG");
    if (!writer.write(image)) {
        return failure(QStringLiteral("Image could not be encoded"));
    }
    if (png.size() > kMaximumImageBytes) {
        return failure(QStringLiteral("Image exceeds the %1 byte limit").arg(kMaximumImageBytes));
    }
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("dataUrl"),
             QStringLiteral("data:image/png;base64,%1").arg(QString::fromLatin1(png.toBase64()))},
            {QStringLiteral("width"), image.width()},
            {QStringLiteral("height"), image.height()},
            {QStringLiteral("devicePixelRatio"), dpr}};
}

} // namespace

NativeImageUtils::NativeImageUtils(QObject *parent) : QObject(parent) {}

QVariantMap NativeImageUtils::centerCropSquare(const QString &dataBase64, int sidePx) const {
    const QImage image = decodeImage(dataBase64);
    if (image.isNull()) {
        return failure(QStringLiteral("Image could not be decoded"));
    }
    if (sidePx <= 0) {
        return failure(QStringLiteral("sidePx must be positive"));
    }
    return imageToMap(CommonUi::ImageUtils::centerCropSquare(image, sidePx));
}

QVariantMap NativeImageUtils::fitToSize(const QString &dataBase64, int targetWidth,
                                        int targetHeight, int mode, qreal dpr) const {
    const QImage image = decodeImage(dataBase64);
    if (image.isNull()) {
        return failure(QStringLiteral("Image could not be decoded"));
    }
    if (targetWidth <= 0 || targetHeight <= 0) {
        return failure(QStringLiteral("Target size must be positive"));
    }
    const auto aspectMode = static_cast<Qt::AspectRatioMode>(mode);
    const QPixmap pixmap = CommonUi::ImageUtils::fitToSize(
        image, QSize(targetWidth, targetHeight), aspectMode, dpr);
    if (pixmap.isNull()) {
        return failure(QStringLiteral("Image could not be scaled"));
    }
    return imageToMap(pixmap.toImage(), pixmap.devicePixelRatio());
}

QVariantMap NativeImageUtils::readScaledToFit(const QString &path, int targetWidth,
                                              int targetHeight, qreal dpr) const {
    if (targetWidth <= 0 || targetHeight <= 0) {
        return failure(QStringLiteral("Target size must be positive"));
    }
    // QML callers pass Qt.resolvedUrl() results, which are file: URLs.
    QString resolvedPath = path;
    if (path.startsWith(QLatin1String("file:"))) {
        const QUrl url(path);
        if (url.isLocalFile()) {
            resolvedPath = url.toLocalFile();
        }
    }
    const QImage image = CommonUi::ImageUtils::readScaledToFit(
        resolvedPath, QSize(targetWidth, targetHeight), dpr);
    if (image.isNull()) {
        return failure(QStringLiteral("Image could not be read"));
    }
    return imageToMap(image, dpr);
}

QVariantMap NativeImageUtils::drawRoundedImage(const QString &dataBase64, int targetWidth,
                                               int targetHeight, qreal cornerRadius,
                                               bool grayscale, const QString &fallbackFill,
                                               const QString &borderColor,
                                               qreal borderWidth) const {
    if (targetWidth <= 0 || targetHeight <= 0) {
        return failure(QStringLiteral("Target size must be positive"));
    }
    const QImage image = dataBase64.isEmpty() ? QImage() : decodeImage(dataBase64);
    if (!dataBase64.isEmpty() && image.isNull()) {
        return failure(QStringLiteral("Image could not be decoded"));
    }

    QImage canvas(targetWidth, targetHeight, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    CommonUi::MediaArtwork::drawRoundedImage(&painter, QRect(0, 0, targetWidth, targetHeight),
                                             image, cornerRadius, grayscale,
                                             QColor(fallbackFill), QColor(borderColor),
                                             borderWidth);
    painter.end();
    return imageToMap(canvas);
}
