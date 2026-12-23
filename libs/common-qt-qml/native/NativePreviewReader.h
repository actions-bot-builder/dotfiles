#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <common-qt/async_video_frame_extractor.h>

#include <QObject>
#include <QVariantMap>

class NativePreviewReader : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativePreviewReader)

public:
    explicit NativePreviewReader(QObject *parent = nullptr);

    /// Reads at most maxBytes from a local file for FilePreviewPane's text provider.
    Q_INVOKABLE QVariantMap readTextFile(const QString &filePath, int maxBytes) const;

    /// Starts a frame request. A newer request supersedes this one; use the returned ID to cancel it.
    Q_INVOKABLE QString requestVideoFrame(const QString &filePath, double positionSeconds,
                                          int maxDimension);
    Q_INVOKABLE void cancelVideoFrame(const QString &requestId);

signals:
    /// `result.imageSource` is a data URL suitable for QML Image.source; failures contain `error`.
    void videoFrameReady(const QString &requestId, const QString &filePath,
                         double positionSeconds, const QVariantMap &result);

private:
    void onFrameReady(const QString &filePath, double positionSeconds, const QImage &image);

    CommonUi::AsyncVideoFrameExtractor m_extractor;
    QString m_activeRequestId;
    QString m_activeFilePath;
    QString m_activeOriginalFilePath;
};
