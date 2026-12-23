#include "NativeWaveform.h"

#include <common-qt/audio_peaks.h>

#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QRunnable>
#include <QUrl>
#include <QUuid>

#include <algorithm>
#include <atomic>

namespace {
QString localPath(const QString &path) {
    if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
        return QUrl(path).toLocalFile();
    }
    return path;
}

struct DecodeResult {
    QVector<float> peaks;
    QVector<float> rms;
    QString error;
    bool cancelled = false;
};

DecodeResult decodePeaks(const QString &filePath, int peakCount,
                         const QString &cacheDirectory,
                         std::shared_ptr<std::atomic_bool> cancelled) {
    const CommonUi::AudioPeaks::PeakData data =
        CommonUi::AudioPeaks::compute(filePath, peakCount, cancelled, cacheDirectory);
    return {data.peaks, data.rms, data.error, data.cancelled};
}
} // namespace

NativeWaveform::NativeWaveform(QObject *parent) : QObject(parent) {
    m_pool.setMaxThreadCount(2);
}

NativeWaveform::~NativeWaveform() {
    for (const auto &cancelled : m_cancellations) {
        cancelled->store(true);
    }
    m_pool.waitForDone(3000);
}

QString NativeWaveform::requestPeaks(const QString &filePath, int peakCount) {
    const QString requestId = QUuid::createUuid().toString(QUuid::WithoutBraces);
    const int safePeakCount = std::clamp(peakCount, 1, 8192);
    const QString normalizedPath = localPath(filePath);
    const QString cleanPath = normalizedPath.isEmpty() ? QString() : QFileInfo(normalizedPath).absoluteFilePath();
    const auto cancelled = std::make_shared<std::atomic_bool>(false);
    m_cancellations.insert(requestId, cancelled);
    const QString cacheDir = cacheDirectory();
    QPointer<NativeWaveform> self(this);
    m_pool.start(QRunnable::create([self, requestId, filePath, cleanPath, safePeakCount, cacheDir, cancelled] {
        const DecodeResult result = decodePeaks(cleanPath, safePeakCount, cacheDir, cancelled);
        if (result.cancelled || !self) {
            return;
        }
        QMetaObject::invokeMethod(self.data(), [self, requestId, filePath, cancelled, result] {
            if (self) {
                self->finishRequest(requestId, filePath, cancelled, result.peaks, result.rms, result.error);
            }
        }, Qt::QueuedConnection);
    }));
    return requestId;
}

void NativeWaveform::cancel(const QString &requestId) {
    const auto it = m_cancellations.find(requestId);
    if (it == m_cancellations.end()) {
        return;
    }
    it.value()->store(true);
    m_cancellations.erase(it);
}

void NativeWaveform::clearCache(const QString &filePath) {
    const QString normalizedPath = localPath(filePath);
    const QString cleanPath = normalizedPath.isEmpty() ? QString() : QFileInfo(normalizedPath).absoluteFilePath();
    CommonUi::AudioPeaks::clearCache(cleanPath, cacheDirectory());
}

void NativeWaveform::setCacheDirectoryForTesting(const QString &directory) {
    m_testCacheDirectory = directory;
}

void NativeWaveform::finishRequest(const QString &requestId, const QString &filePath,
                                   const std::shared_ptr<std::atomic_bool> &cancelled,
                                   const QVector<float> &peaks, const QVector<float> &rms,
                                   const QString &error) {
    const auto it = m_cancellations.find(requestId);
    if (it == m_cancellations.end() || it.value() != cancelled || cancelled->load()) {
        return;
    }
    m_cancellations.erase(it);
    QVariantList values;
    QVariantList rmsValues;
    values.reserve(peaks.size());
    rmsValues.reserve(rms.size());
    for (const float peak : peaks) {
        values.append(peak);
    }
    for (const float value : rms) {
        rmsValues.append(value);
    }
    emit peaksReady(requestId, filePath, values, rmsValues, error);
}

QString NativeWaveform::cacheDirectory() const {
    // Empty means the shared decoder's default ($XDG_CACHE_HOME/common-qt/waveforms),
    // the same cache the C++ WaveformBar uses.
    return m_testCacheDirectory;
}
