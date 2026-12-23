#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QHash>
#include <QThreadPool>
#include <QVariantList>
#include <QVector>

#include <atomic>
#include <memory>

class NativeWaveform final : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeWaveform)
    QML_SINGLETON

public:
    explicit NativeWaveform(QObject *parent = nullptr);
    ~NativeWaveform() override;

    Q_INVOKABLE QString requestPeaks(const QString &filePath, int peakCount = 340);
    Q_INVOKABLE void cancel(const QString &requestId);
    Q_INVOKABLE void clearCache(const QString &filePath);

    // Test seam. This is intentionally not invokable from QML.
    void setCacheDirectoryForTesting(const QString &directory);

signals:
    void peaksReady(const QString &requestId, const QString &filePath,
                    const QVariantList &peaks, const QVariantList &rms, const QString &error);

private:
    void finishRequest(const QString &requestId, const QString &filePath,
                       const std::shared_ptr<std::atomic_bool> &cancelled,
                       const QVector<float> &peaks, const QVector<float> &rms,
                       const QString &error);
    QString cacheDirectory() const;

    QThreadPool m_pool;
    QHash<QString, std::shared_ptr<std::atomic_bool>> m_cancellations;
    QString m_testCacheDirectory;
};
