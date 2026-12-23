#include "NativeMediaPreview.h"

#include "NativeMediaHub.h"

#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>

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
    const qreal targetRatio = width() / height();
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

    painter->save();
    if (m_cornerRadius > 0.0) {
        QPainterPath clipPath;
        clipPath.addRoundedRect(QRectF(0.0, 0.0, width(), height()),
                                m_cornerRadius, m_cornerRadius);
        painter->setClipPath(clipPath);
        painter->setRenderHint(QPainter::Antialiasing, true);
    }
    painter->setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter->drawImage(QRectF(0.0, 0.0, width(), height()), image, sourceRect);
    painter->restore();
}
