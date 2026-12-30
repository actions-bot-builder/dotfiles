#include "NativeMediaPreview.h"

#include "NativeMediaHub.h"

#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace {

QRectF centeredCropRect(const QSizeF &imageSize, qreal targetRatio) {
    const qreal imageRatio = imageSize.width() / imageSize.height();
    QRectF sourceRect(0.0, 0.0, imageSize.width(), imageSize.height());
    if (imageRatio > targetRatio) {
        const qreal sourceWidth = imageSize.height() * targetRatio;
        sourceRect.setX((imageSize.width() - sourceWidth) / 2.0);
        sourceRect.setWidth(sourceWidth);
    } else if (imageRatio < targetRatio) {
        const qreal sourceHeight = imageSize.width() / targetRatio;
        sourceRect.setY((imageSize.height() - sourceHeight) / 2.0);
        sourceRect.setHeight(sourceHeight);
    }
    return sourceRect;
}

QImage buildAmbientBackdrop(const QImage &image, qreal targetRatio) {
    const QRect cropRect = centeredCropRect(image.size(), targetRatio)
                               .toAlignedRect()
                               .intersected(image.rect());
    if (cropRect.isEmpty()) {
        return {};
    }

    constexpr int kBlurHeight = 20;
    constexpr int kRadius = 2;
    constexpr int kPasses = 2;
    const int blurWidth = qBound(1, static_cast<int>(qRound(kBlurHeight * targetRatio)), 64);
    QImage small = image.copy(cropRect)
                       .scaled(blurWidth, kBlurHeight, Qt::IgnoreAspectRatio,
                               Qt::SmoothTransformation)
                       .convertToFormat(QImage::Format_ARGB32_Premultiplied);
    const int w = small.width();
    const int h = small.height();
    QImage temp(w, h, QImage::Format_ARGB32_Premultiplied);

    for (int pass = 0; pass < kPasses; ++pass) {
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                qreal rSum = 0.0;
                qreal gSum = 0.0;
                qreal bSum = 0.0;
                qreal aSum = 0.0;
                int count = 0;
                for (int dx = -kRadius; dx <= kRadius; ++dx) {
                    const QColor c = small.pixelColor(qBound(0, x + dx, w - 1), y);
                    const qreal a = c.alphaF();
                    rSum += c.redF() * a;
                    gSum += c.greenF() * a;
                    bSum += c.blueF() * a;
                    aSum += a;
                    ++count;
                }
                const qreal avgA = count > 0 ? aSum / count : 0.0;
                temp.setPixelColor(x, y,
                                   aSum > 0.0
                                       ? QColor::fromRgbF(rSum / aSum, gSum / aSum,
                                                          bSum / aSum, avgA)
                                       : QColor(Qt::transparent));
            }
        }
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                qreal rSum = 0.0;
                qreal gSum = 0.0;
                qreal bSum = 0.0;
                qreal aSum = 0.0;
                int count = 0;
                for (int dy = -kRadius; dy <= kRadius; ++dy) {
                    const QColor c = temp.pixelColor(x, qBound(0, y + dy, h - 1));
                    const qreal a = c.alphaF();
                    rSum += c.redF() * a;
                    gSum += c.greenF() * a;
                    bSum += c.blueF() * a;
                    aSum += a;
                    ++count;
                }
                const qreal avgA = count > 0 ? aSum / count : 0.0;
                small.setPixelColor(x, y,
                                    aSum > 0.0
                                        ? QColor::fromRgbF(rSum / aSum, gSum / aSum,
                                                           bSum / aSum, avgA)
                                        : QColor(Qt::transparent));
            }
        }
    }
    return small;
}

} // namespace

NativeMediaPreview::NativeMediaPreview(QQuickItem *parent) : QQuickPaintedItem(parent) {
    setFlag(ItemHasContents, true);
}

QObject *NativeMediaPreview::hub() const {
    return m_hub.data();
}

void NativeMediaPreview::setHub(QObject *hub) {
    NativeMediaHub *nativeHub = qobject_cast<NativeMediaHub *>(hub);
    if (m_hub == nativeHub) {
        return;
    }
    if (m_hub) {
        disconnect(m_hub, nullptr, this, nullptr);
    }
    m_hub = nativeHub;
    if (m_hub) {
        connect(m_hub, &NativeMediaHub::previewChanged, this,
                [this](const QString &playerId) {
                    if (playerId == m_playerId) {
                        refresh();
                    }
                });
    }
    emit hubChanged();
    clearImage();
}

QString NativeMediaPreview::playerId() const {
    return m_playerId;
}

void NativeMediaPreview::setPlayerId(const QString &playerId) {
    if (m_playerId == playerId) {
        return;
    }
    m_playerId = playerId;
    emit playerIdChanged();
    clearImage();
}

bool NativeMediaPreview::hasImage() const {
    QMutexLocker locker(&m_imageMutex);
    return !m_image.isNull();
}

bool NativeMediaPreview::livePreview() const {
    return m_livePreview;
}

void NativeMediaPreview::setLivePreview(bool livePreview) {
    if (m_livePreview == livePreview) {
        return;
    }
    m_livePreview = livePreview;
    emit livePreviewChanged();
    refresh();
}

qreal NativeMediaPreview::cornerRadius() const {
    return m_cornerRadius;
}

void NativeMediaPreview::setCornerRadius(qreal cornerRadius) {
    const qreal clamped = qMax<qreal>(0.0, cornerRadius);
    if (qFuzzyCompare(m_cornerRadius, clamped)) {
        return;
    }
    m_cornerRadius = clamped;
    emit cornerRadiusChanged();
    update();
}

void NativeMediaPreview::clearImage() {
    bool hadImage = false;
    {
        QMutexLocker locker(&m_imageMutex);
        hadImage = !m_image.isNull();
        m_image = QImage();
        m_backdrop = QImage();
        m_backdropImageKey = 0;
        m_backdropTargetRatio = 0.0;
    }
    update();
    if (hadImage) {
        emit hasImageChanged();
    }
    refresh();
}

void NativeMediaPreview::refresh() {
    bool needsImage = false;
    {
        QMutexLocker locker(&m_imageMutex);
        needsImage = m_livePreview || m_image.isNull();
    }
    if (!needsImage) {
        return;
    }

    QImage next;
    if (m_hub && !m_playerId.isEmpty()) {
        next = m_hub->previewImage(m_playerId);
    }

    bool hadImage = false;
    bool hasImageNow = false;
    {
        QMutexLocker locker(&m_imageMutex);
        hadImage = !m_image.isNull();
        if (m_livePreview || m_image.isNull()) {
            if (m_image.cacheKey() != next.cacheKey()) {
                m_backdrop = QImage();
                m_backdropImageKey = 0;
                m_backdropTargetRatio = 0.0;
            }
            m_image = next;
        }
        hasImageNow = !m_image.isNull();
    }
    update();
    if (hadImage != hasImageNow) {
        emit hasImageChanged();
    }
}

void NativeMediaPreview::paint(QPainter *painter) {
    QImage image;
    {
        QMutexLocker locker(&m_imageMutex);
        image = m_image;
    }
    if (image.isNull() || width() <= 0 || height() <= 0) {
        return;
    }

    const QSizeF imageSize = image.size();
    const QRectF targetRect(0.0, 0.0, width(), height());
    const qreal targetRatio = width() / height();
    const qreal imageRatio = imageSize.width() / imageSize.height();
    const bool useBackdrop = imageRatio < targetRatio * 0.85;

    painter->save();
    if (m_cornerRadius > 0.0) {
        QPainterPath clipPath;
        clipPath.addRoundedRect(targetRect, m_cornerRadius, m_cornerRadius);
        painter->setClipPath(clipPath);
        painter->setRenderHint(QPainter::Antialiasing, true);
    }
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);

    if (useBackdrop) {
        QImage backdrop;
        const qint64 imageKey = image.cacheKey();
        {
            QMutexLocker locker(&m_imageMutex);
            if (m_backdropImageKey == imageKey &&
                std::abs(m_backdropTargetRatio - targetRatio) < 0.01 &&
                !m_backdrop.isNull()) {
                backdrop = m_backdrop;
            }
        }
        if (backdrop.isNull()) {
            backdrop = buildAmbientBackdrop(image, targetRatio);
            QMutexLocker locker(&m_imageMutex);
            if (m_image.cacheKey() == imageKey) {
                m_backdrop = backdrop;
                m_backdropImageKey = imageKey;
                m_backdropTargetRatio = targetRatio;
            }
        }

        if (!backdrop.isNull()) {
            painter->drawImage(targetRect, backdrop);
        }
        painter->fillRect(targetRect, QColor(0, 0, 0, 96));

        const qreal fitHeight = height();
        const qreal fitWidth = fitHeight * imageRatio;
        const QRectF fitRect((width() - fitWidth) / 2.0, 0.0, fitWidth, fitHeight);

        painter->fillRect(QRectF(fitRect.left() - 3.0, 0.0, fitRect.width() + 6.0, fitHeight),
                          QColor(0, 0, 0, 48));
        painter->fillRect(QRectF(fitRect.left() - 1.5, 0.0, fitRect.width() + 3.0, fitHeight),
                          QColor(0, 0, 0, 72));
        painter->drawImage(fitRect, image, QRectF(0.0, 0.0, imageSize.width(), imageSize.height()));

        painter->setPen(QPen(QColor(255, 255, 255, 36), 1.0));
        painter->drawLine(QPointF(fitRect.left(), 0.0), QPointF(fitRect.left(), fitHeight));
        painter->drawLine(QPointF(fitRect.right(), 0.0), QPointF(fitRect.right(), fitHeight));
    } else {
        painter->drawImage(targetRect, image, centeredCropRect(imageSize, targetRatio));
    }
    painter->restore();
}
