#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QVariantMap>

namespace CommonUi {
class AsyncVideoFrameExtractor;
}

/// QML bridge over CommonUi::AsyncVideoFrameExtractor, the same implementation
/// NativeAssetCache uses for its video-thumbnail fallback. Requests supersede
/// each other, and a seek that yields no frame retries earlier in the file.
/// Frames cross the QML boundary as a base64 PNG map because QML cannot hold a
/// QImage.
class NativeVideoFrameExtractor : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeVideoFrameExtractor)

public:
    explicit NativeVideoFrameExtractor(QObject *parent = nullptr);
    ~NativeVideoFrameExtractor() override;

    Q_INVOKABLE void extractFrame(const QString &filePath, double positionSeconds,
                                  int maxWidth = 480);
    Q_INVOKABLE void cancel();

signals:
    /// `frame` is `{ ok, dataUrl, width, height }` or `{ ok: false, error }`.
    /// `positionSeconds` echoes the requested position, not the seek that
    /// finally produced the frame.
    void frameReady(const QString &filePath, double positionSeconds, const QVariantMap &frame);

private:
    CommonUi::AsyncVideoFrameExtractor *m_extractor = nullptr;
};
