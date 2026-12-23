#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QObject>
#include <QHash>
#include <QVariantList>
#include <QString>
#include <QStringList>
#include <QtGlobal>
#include <QVariantList>
#include <QVariantMap>

class NativeMediaUtilities : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeMediaUtilities)
    Q_PROPERTY(int pendingRequestCount READ pendingRequestCount NOTIFY pendingRequestCountChanged)
    Q_PROPERTY(QVariantList bands READ equalizerBands CONSTANT)
    Q_PROPERTY(double silentGainDb READ silentGainDb CONSTANT)

public:
    explicit NativeMediaUtilities(QObject *parent = nullptr);
    ~NativeMediaUtilities() override;

    int pendingRequestCount() const;
    QVariantList equalizerBands() const;
    double silentGainDb() const;
    Q_INVOKABLE QString defaultEqualizerPresetAppId() const;
    Q_INVOKABLE QString equalizerPresetConfigPath(const QString &appId) const;
    Q_INVOKABLE QVariantList equalizerPresetsBuiltIn() const;
    Q_INVOKABLE QVariantList equalizerPresetsCustomFromFile(const QString &path) const;
    Q_INVOKABLE QVariantList equalizerPresetsAllFromFile(const QString &path) const;
    Q_INVOKABLE bool equalizerPresetsContainsInFile(const QString &name,
                                                    const QString &path) const;
    Q_INVOKABLE bool equalizerPresetsSaveToFile(const QVariantMap &preset,
                                                const QString &path) const;
    Q_INVOKABLE QString equalizerExportStatePath(const QString &appId) const;
    Q_INVOKABLE QString equalizerExportDir(const QString &appId,
                                           const QString &fallback) const;
    Q_INVOKABLE bool setEqualizerExportDir(const QString &dir,
                                           const QString &appId) const;

    Q_INVOKABLE QVariantMap flatEffects() const;
    Q_INVOKABLE QVariantList frequencies() const;
    Q_INVOKABLE QVariantList labels() const;
    Q_INVOKABLE double gainAt(const QVariantMap &effects, int index) const;
    Q_INVOKABLE double preamp(const QVariantMap &effects) const;
    Q_INVOKABLE int tempoPercent(const QVariantMap &effects) const;
    Q_INVOKABLE int pitchPercent(const QVariantMap &effects) const;
    Q_INVOKABLE bool equalizerIsFlat(const QVariantMap &effects) const;
    Q_INVOKABLE bool hasPitchOrTempo(const QVariantMap &effects) const;
    Q_INVOKABLE bool isDefault(const QVariantMap &effects) const;
    Q_INVOKABLE double pitchScale(const QVariantMap &effects) const;
    Q_INVOKABLE double tempoScale(const QVariantMap &effects) const;
    Q_INVOKABLE QString mpvAudioFilter(const QVariantMap &effects,
                                       bool lowCpuPitch = false) const;
    Q_INVOKABLE QString renderAudioFilter(const QVariantMap &effects) const;

    Q_INVOKABLE QVariantMap parseSeasonEpisode(const QString &fileNameOrPath) const;
    Q_INVOKABLE QString cleanTitle(const QString &rawName) const;
    Q_INVOKABLE QString showTitle(const QString &fileNameOrPath) const;
    Q_INVOKABLE bool isMediaFile(const QString &fileName) const;
    Q_INVOKABLE QVariantMap releaseEpisodeNumber(const QString &fileNameOrPath) const;
    Q_INVOKABLE QString findNextEpisodeFile(const QString &currentPath,
                                            const QStringList &candidates) const;
    Q_INVOKABLE QVariantMap resolveIncompleteDownload(const QString &path) const;

    Q_INVOKABLE QVariantList parseChaptersJson(const QString &json) const;
    Q_INVOKABLE bool isCreditsChapterTitle(const QString &title) const;
    Q_INVOKABLE bool isInsideCreditsChapter(const QVariantList &chapters,
                                            double positionSeconds) const;
    Q_INVOKABLE bool isInsideShortFinalChapter(const QVariantList &chapters,
                                               double positionSeconds) const;
    Q_INVOKABLE QString audioRangeFilter(const QString &operation, qint64 startMs,
                                         qint64 endMs) const;

    Q_INVOKABLE QVariantMap parseAudioFormatJson(const QString &json) const;
    Q_INVOKABLE QVariantList ffmpegCodecArgs(const QString &outputPath,
                                             const QVariantMap &options = {}) const;

    Q_INVOKABLE int probeChaptersAsync(const QString &filePath, int timeoutMs = 5000);
    Q_INVOKABLE int probeFileAsync(const QString &filePath, int timeoutMs = 5000);
    Q_INVOKABLE int ffmpegSupportsSoxrAsync(int timeoutMs = 3000);
    Q_INVOKABLE int ffmpegResampleFilterAsync(int targetSampleRate, int timeoutMs = 3000);
    Q_INVOKABLE int applyAudioEditAsync(const QString &inputFile, const QString &outputFile,
                                        const QString &operation, qint64 startMs, qint64 endMs,
                                        int timeoutMs = 600000);
    Q_INVOKABLE int renderAudioAsync(const QVariantMap &effects, const QString &inputFile,
                                     const QString &outputFile, int timeoutMs = 600000);
    Q_INVOKABLE int extractVideoThumbnailAsync(const QString &filePath, int seekSeconds = 5,
                                               int width = 96, int height = 54,
                                               int timeoutMs = 15000);
    Q_INVOKABLE bool cancelRequest(int requestId);

signals:
    void operationFinished(int requestId, const QString &operation, const QVariant &result,
                           const QString &error, bool cancelled);
    void pendingRequestCountChanged();

private:
    struct PendingRequest;

    int createRequest(const QString &operation, int timeoutMs, int defaultTimeoutMs,
                      int maximumTimeoutMs);
    void startProcess(int requestId, const QString &program, const QStringList &arguments,
                      int stage, int stageTimeoutMs);
    void processFinished(int requestId, int exitCode, bool normalExit);
    void processFailedToStart(int requestId, const QString &error);
    void processStageTimedOut(int requestId);
    void processOutputAvailable(int requestId, bool standardOutput);
    void continueAudioEdit(int requestId, const QVariantMap &formatInfo);
    void continueAudioRender(int requestId, const QVariantMap &formatInfo);
    void startThumbnailFfmpeg(int requestId);
    void finishRequest(int requestId, const QVariant &result = {},
                       const QString &error = {}, bool cancelled = false);

    int m_nextRequestId = 1;
    QHash<int, PendingRequest *> m_requests;
};
