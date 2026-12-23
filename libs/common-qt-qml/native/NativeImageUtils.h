#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QVariantMap>

/// QML bridge over CommonUi::ImageUtils and CommonUi::MediaArtwork. Images
/// cross the boundary as base64 PNG data URLs, the same shape the audio
/// metadata bridge uses, because QML cannot hold a QImage or QPixmap.
class NativeImageUtils : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeImageUtils)
    QML_SINGLETON

public:
    explicit NativeImageUtils(QObject *parent = nullptr);

    /// The largest centered square in the image, capped at `sidePx`.
    Q_INVOKABLE QVariantMap centerCropSquare(const QString &dataBase64, int sidePx) const;

    /// `mode` is a Qt::AspectRatioMode value (0 ignore, 1 keep, 2 expand).
    Q_INVOKABLE QVariantMap fitToSize(const QString &dataBase64, int targetWidth, int targetHeight,
                                      int mode, qreal dpr = 1.0) const;

    /// Decodes `path` straight to a size that fits the target, so a large photo
    /// never exists in memory at full resolution.
    Q_INVOKABLE QVariantMap readScaledToFit(const QString &path, int targetWidth,
                                            int targetHeight, qreal dpr = 1.0) const;

    /// Paints the image clipped to a rounded rectangle, with optional grayscale,
    /// fallback fill and border. An empty `dataBase64` uses the fallback fill.
    Q_INVOKABLE QVariantMap drawRoundedImage(const QString &dataBase64, int targetWidth,
                                             int targetHeight, qreal cornerRadius,
                                             bool grayscale = false,
                                             const QString &fallbackFill = QString(),
                                             const QString &borderColor = QString(),
                                             qreal borderWidth = 0.0) const;
};
