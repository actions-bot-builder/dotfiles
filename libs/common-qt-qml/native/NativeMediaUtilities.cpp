#include "NativeMediaUtilities.h"

#include <common-qt/audio_effects.h>
#include <common-qt/audio_format_info.h>
#include <common-qt/equalizer_presets.h>
#include <common-qt/media_cli_utils.h>
#include <common-qt/media_filename_parser.h>

#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTimer>
#include <QVariant>

#include <cstdio>
#include <filesystem>
#include <optional>
#include <system_error>
#include <utility>

namespace {

bool renameFile(const QString &source, const QString &destination) {
    std::error_code error;
    std::filesystem::rename(source.toStdString(), destination.toStdString(), error);
    return !error;
}

QVariantMap chapterToMap(const CommonUi::MediaChapter &chapter) {
    return {{QStringLiteral("startSeconds"), chapter.startSeconds},
            {QStringLiteral("endSeconds"), chapter.endSeconds},
            {QStringLiteral("title"), chapter.title}};
}

QList<CommonUi::MediaChapter> chaptersFromVariantList(const QVariantList &values) {
    QList<CommonUi::MediaChapter> chapters;
    chapters.reserve(values.size());
    for (const QVariant &value : values) {
        if (!value.canConvert<QVariantMap>()) {
            continue;
        }
        const QVariantMap map = value.toMap();
        CommonUi::MediaChapter chapter;
        chapter.startSeconds = map.value(QStringLiteral("startSeconds")).toDouble();
        chapter.endSeconds = map.value(QStringLiteral("endSeconds")).toDouble();
        chapter.title = map.value(QStringLiteral("title")).toString();
        chapters.append(chapter);
    }
    return chapters;
}

QVariantMap audioFormatToMap(const CommonUi::AudioFormatInfo &info) {
    return {{QStringLiteral("codec"), info.codec},
            {QStringLiteral("channelLayout"), info.channelLayout},
            {QStringLiteral("sampleFormat"), info.sampleFormat},
            {QStringLiteral("sampleRate"), info.sampleRate},
            {QStringLiteral("bitsPerSample"), info.bitsPerSample},
            {QStringLiteral("channels"), info.channels},
            {QStringLiteral("totalSamples"), QVariant::fromValue<qlonglong>(info.totalSamples)},
            {QStringLiteral("isFloat"), info.isFloat},
            {QStringLiteral("isValid"), info.isValid()},
            {QStringLiteral("isLossless"), info.isLossless()},
            {QStringLiteral("summaryText"), info.summaryText()}};
}

CommonUi::AudioEncodeOptions audioEncodeOptionsFromMap(const QVariantMap &values) {
    CommonUi::AudioEncodeOptions options;
    options.sampleRate = values.value(QStringLiteral("sampleRate")).toInt();
    options.channels = values.value(QStringLiteral("channels")).toInt();
    options.bitsPerSample = values.value(QStringLiteral("bitsPerSample")).toInt();
    options.flacCompressionLevel =
        values.value(QStringLiteral("flacCompressionLevel"), 5).toInt();
    options.floatOutput = values.value(QStringLiteral("floatOutput")).toBool();
    options.bitrateKbps = values.value(QStringLiteral("bitrateKbps")).toInt();
    return options;
}

CommonUi::AudioEffects audioEffectsFromMap(const QVariantMap &values) {
    CommonUi::AudioEffects effects = CommonUi::AudioEffects::flat();
    if (values.contains(QStringLiteral("gains"))) {
        effects.gains.clear();
        const QVariantList gains = values.value(QStringLiteral("gains")).toList();
        effects.gains.reserve(gains.size());
        for (const QVariant &gain : gains) effects.gains.append(gain.toDouble());
    }
    if (values.contains(QStringLiteral("preampDb")))
        effects.preampDb = values.value(QStringLiteral("preampDb")).toDouble();
    if (values.contains(QStringLiteral("tempoPercent")))
        effects.tempoPercent = values.value(QStringLiteral("tempoPercent")).toInt();
    if (values.contains(QStringLiteral("pitchPercent")))
        effects.pitchPercent = values.value(QStringLiteral("pitchPercent")).toInt();
    return effects;
}

QVariantMap effectsToMap(const CommonUi::AudioEffects &effects) {
    QVariantList gains;
    gains.reserve(effects.gains.size());
    for (double gain : effects.gains) gains.append(gain);
    return {{QStringLiteral("gains"), gains},
            {QStringLiteral("preampDb"), effects.preampDb},
            {QStringLiteral("tempoPercent"), effects.tempoPercent},
            {QStringLiteral("pitchPercent"), effects.pitchPercent}};
}

QVariantMap presetToMap(const CommonUi::EqualizerPreset &preset) {
    QVariantList gains;
    gains.reserve(preset.gains.size());
    for (double gain : preset.gains) gains.append(gain);
    return {{QStringLiteral("name"), preset.name},
            {QStringLiteral("preampDb"), preset.preampDb},
            {QStringLiteral("gains"), gains}};
}

QVariantList presetsToList(const QList<CommonUi::EqualizerPreset> &presets) {
    QVariantList result;
    result.reserve(presets.size());
    for (const CommonUi::EqualizerPreset &preset : presets) result.append(presetToMap(preset));
    return result;
}

bool variantNumber(const QVariant &value, double *result) {
    switch (value.metaType().id()) {
    case QMetaType::Double:
    case QMetaType::Float:
    case QMetaType::Int:
    case QMetaType::UInt:
    case QMetaType::LongLong:
    case QMetaType::ULongLong:
        *result = value.toDouble();
        return true;
    default:
        return false;
    }
}

enum class ProcessStage {
    None,
    ProbeChapters,
    ProbeAudioFormat,
    SoxrProbe,
    ResampleSoxrProbe,
    AudioEditProbe,
    AudioEditEncode,
    AudioRenderProbe,
    AudioRenderEncode,
    Thumbnailer,
    ThumbnailFfmpeg,
};

constexpr qsizetype kMaximumStandardOutputBytes = 32 * 1024 * 1024;
constexpr qsizetype kMaximumStandardErrorBytes = 4 * 1024 * 1024;

int boundedTimeout(int requested, int defaultTimeout, int maximumTimeout) {
    if (requested <= 0) {
        return defaultTimeout;
    }
    return qMin(requested, maximumTimeout);
}

QVariantMap pngToMap(const QByteArray &png) {
    if (png.isEmpty() || png.size() > kMaximumStandardOutputBytes) {
        return {};
    }
    QBuffer buffer;
    buffer.setData(png);
    if (!buffer.open(QIODevice::ReadOnly)) {
        return {};
    }
    QImageReader reader(&buffer, "PNG");
    if (!reader.canRead()) {
        return {};
    }
    const QSize size = reader.size();
    return {{QStringLiteral("dataUrl"),
             QStringLiteral("data:image/png;base64,%1")
                 .arg(QString::fromLatin1(png.toBase64()))},
            {QStringLiteral("width"), size.width()},
            {QStringLiteral("height"), size.height()}};
}

QString processFailureMessage(const QByteArray &standardError, const QString &fallback) {
    const QString message = QString::fromUtf8(standardError).trimmed();
    return message.isEmpty() ? fallback : message;
}

} // namespace

struct NativeMediaUtilities::PendingRequest {
    int id = 0;
    QString operation;
    QString inputFile;
    QString outputFile;
    QString audioTempPath;
    QString editOperation;
    QVariantMap audioEffects;
    QString thumbnailTempPath;
    qint64 startMs = 0;
    qint64 endMs = 0;
    int timeoutMs = 0;
    int seekSeconds = 0;
    QSize thumbnailSize;
    ProcessStage stage = ProcessStage::None;
    bool stageTimedOut = false;
    QByteArray standardOutput;
    QByteArray standardError;
    QProcess *process = nullptr;
    QTimer *totalTimer = nullptr;
    QTimer *stageTimer = nullptr;
    QTemporaryFile *audioTempFile = nullptr;
    QTemporaryFile *thumbnailTempFile = nullptr;
};

NativeMediaUtilities::NativeMediaUtilities(QObject *parent) : QObject(parent) {}

NativeMediaUtilities::~NativeMediaUtilities() {
    for (PendingRequest *request : std::as_const(m_requests)) {
        request->totalTimer->stop();
        request->stageTimer->stop();
        if (request->process->state() != QProcess::NotRunning) {
            request->process->disconnect(this);
            request->process->setParent(nullptr);
            QObject::connect(request->process,
                             QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                             request->process, &QObject::deleteLater);
            request->process->kill();
        } else {
            request->process->deleteLater();
        }
        delete request;
    }
    m_requests.clear();
}

int NativeMediaUtilities::pendingRequestCount() const {
    return m_requests.size();
}

QVariantList NativeMediaUtilities::equalizerBands() const {
    QVariantList result;
    for (const CommonUi::EqualizerBand &band : CommonUi::equalizerBands()) {
        result.append(QVariantMap{{QStringLiteral("frequencyHz"), band.frequencyHz},
                                  {QStringLiteral("label"), QString::fromLatin1(band.label)}});
    }
    return result;
}

double NativeMediaUtilities::silentGainDb() const { return 0.01; }

QString NativeMediaUtilities::defaultEqualizerPresetAppId() const {
    return CommonUi::EqualizerPresets::defaultAppId();
}

QString NativeMediaUtilities::equalizerPresetConfigPath(const QString &appId) const {
    return CommonUi::EqualizerPresets::configPath(
        appId.isEmpty() ? CommonUi::EqualizerPresets::defaultAppId() : appId);
}

QVariantList NativeMediaUtilities::equalizerPresetsBuiltIn() const {
    return presetsToList(CommonUi::EqualizerPresets::builtIn());
}

QVariantList NativeMediaUtilities::equalizerPresetsCustomFromFile(const QString &path) const {
    return presetsToList(CommonUi::EqualizerPresets::customFromFile(path));
}

QVariantList NativeMediaUtilities::equalizerPresetsAllFromFile(const QString &path) const {
    return presetsToList(CommonUi::EqualizerPresets::allFromFile(path));
}

bool NativeMediaUtilities::equalizerPresetsContainsInFile(const QString &name,
                                                          const QString &path) const {
    return CommonUi::EqualizerPresets::containsInFile(name, path);
}

bool NativeMediaUtilities::equalizerPresetsSaveToFile(const QVariantMap &values,
                                                      const QString &path) const {
    CommonUi::EqualizerPreset preset;
    preset.name = values.value(QStringLiteral("name")).toString();
    double preamp = 0;
    if (values.contains(QStringLiteral("preampDb")) &&
        !variantNumber(values.value(QStringLiteral("preampDb")), &preamp)) {
        return false;
    }
    preset.preampDb = preamp;
    const QVariantList gains = values.value(QStringLiteral("gains")).toList();
    for (const QVariant &gain : gains) {
        double numeric = 0;
        if (!variantNumber(gain, &numeric)) return false;
        preset.gains.append(numeric);
    }
    return CommonUi::EqualizerPresets::saveToFile(preset, path);
}

QString NativeMediaUtilities::equalizerExportStatePath(const QString &appId) const {
    return CommonUi::EqualizerPresets::exportStatePath(
        appId.isEmpty() ? CommonUi::EqualizerPresets::defaultAppId() : appId);
}

QString NativeMediaUtilities::equalizerExportDir(const QString &appId,
                                                 const QString &fallback) const {
    return CommonUi::EqualizerPresets::exportDir(
        appId.isEmpty() ? CommonUi::EqualizerPresets::defaultAppId() : appId, fallback);
}

bool NativeMediaUtilities::setEqualizerExportDir(const QString &dir,
                                                 const QString &appId) const {
    return CommonUi::EqualizerPresets::setExportDir(
        dir, appId.isEmpty() ? CommonUi::EqualizerPresets::defaultAppId() : appId);
}

QVariantMap NativeMediaUtilities::flatEffects() const {
    return effectsToMap(CommonUi::AudioEffects::flat());
}

QVariantList NativeMediaUtilities::frequencies() const {
    QVariantList result;
    for (const CommonUi::EqualizerBand &band : CommonUi::equalizerBands())
        result.append(band.frequencyHz);
    return result;
}

QVariantList NativeMediaUtilities::labels() const {
    QVariantList result;
    for (const CommonUi::EqualizerBand &band : CommonUi::equalizerBands())
        result.append(QString::fromLatin1(band.label));
    return result;
}

double NativeMediaUtilities::gainAt(const QVariantMap &values, int index) const {
    const QVariantList gains = values.value(QStringLiteral("gains")).toList();
    return index >= 0 && index < gains.size() ? gains.at(index).toDouble() : 0.0;
}

double NativeMediaUtilities::preamp(const QVariantMap &values) const {
    return values.value(QStringLiteral("preampDb")).toDouble();
}

int NativeMediaUtilities::tempoPercent(const QVariantMap &values) const {
    return values.value(QStringLiteral("tempoPercent"), 100).toInt();
}

int NativeMediaUtilities::pitchPercent(const QVariantMap &values) const {
    return values.value(QStringLiteral("pitchPercent")).toInt();
}

bool NativeMediaUtilities::equalizerIsFlat(const QVariantMap &values) const {
    return audioEffectsFromMap(values).equalizerIsFlat();
}

bool NativeMediaUtilities::hasPitchOrTempo(const QVariantMap &values) const {
    return audioEffectsFromMap(values).hasPitchOrTempo();
}

bool NativeMediaUtilities::isDefault(const QVariantMap &values) const {
    return audioEffectsFromMap(values).isDefault();
}

double NativeMediaUtilities::pitchScale(const QVariantMap &values) const {
    return audioEffectsFromMap(values).pitchScale();
}

double NativeMediaUtilities::tempoScale(const QVariantMap &values) const {
    return audioEffectsFromMap(values).tempoScale();
}

QString NativeMediaUtilities::mpvAudioFilter(const QVariantMap &values,
                                             bool lowCpuPitch) const {
    return CommonUi::mpvAudioFilter(audioEffectsFromMap(values), lowCpuPitch);
}

QString NativeMediaUtilities::renderAudioFilter(const QVariantMap &values) const {
    return CommonUi::renderAudioFilter(audioEffectsFromMap(values));
}

QVariantMap NativeMediaUtilities::parseSeasonEpisode(const QString &fileNameOrPath) const {
    const CommonUi::SeasonEpisode result =
        CommonUi::MediaFilenameParser::parseSeasonEpisode(fileNameOrPath);
    return {{QStringLiteral("season"), result.season},
            {QStringLiteral("episode"), result.episode},
            {QStringLiteral("isValid"), result.isValid()},
            {QStringLiteral("code"), result.code()}};
}

QString NativeMediaUtilities::cleanTitle(const QString &rawName) const {
    return CommonUi::MediaFilenameParser::cleanTitle(rawName);
}

QString NativeMediaUtilities::showTitle(const QString &fileNameOrPath) const {
    return CommonUi::MediaFilenameParser::showTitle(fileNameOrPath);
}

bool NativeMediaUtilities::isMediaFile(const QString &fileName) const {
    return CommonUi::MediaFilenameParser::isMediaFile(fileName);
}

QVariantMap NativeMediaUtilities::releaseEpisodeNumber(const QString &fileNameOrPath) const {
    const std::optional<int> episode =
        CommonUi::MediaFilenameParser::releaseEpisodeNumber(fileNameOrPath);
    return {{QStringLiteral("found"), episode.has_value()},
            {QStringLiteral("episode"), episode.has_value() ? *episode : 0}};
}

QString NativeMediaUtilities::findNextEpisodeFile(const QString &currentPath,
                                                  const QStringList &candidates) const {
    return CommonUi::MediaFilenameParser::findNextEpisodeFile(currentPath, candidates);
}

QVariantMap NativeMediaUtilities::resolveIncompleteDownload(const QString &path) const {
    QString resolvedPath = path;
    const bool changed = CommonUi::MediaFilenameParser::resolveIncompleteDownload(resolvedPath);
    return {{QStringLiteral("changed"), changed}, {QStringLiteral("path"), resolvedPath}};
}

QVariantList NativeMediaUtilities::parseChaptersJson(const QString &json) const {
    const QList<CommonUi::MediaChapter> chapters =
        CommonUi::MediaCli::parseChaptersJson(json.toUtf8());
    QVariantList result;
    result.reserve(chapters.size());
    for (const CommonUi::MediaChapter &chapter : chapters) {
        result.append(chapterToMap(chapter));
    }
    return result;
}

bool NativeMediaUtilities::isCreditsChapterTitle(const QString &title) const {
    return CommonUi::MediaCli::isCreditsChapterTitle(title);
}

bool NativeMediaUtilities::isInsideCreditsChapter(const QVariantList &chapters,
                                                  double positionSeconds) const {
    return CommonUi::MediaCli::isInsideCreditsChapter(chaptersFromVariantList(chapters),
                                                       positionSeconds);
}

bool NativeMediaUtilities::isInsideShortFinalChapter(const QVariantList &chapters,
                                                     double positionSeconds) const {
    return CommonUi::MediaCli::isInsideShortFinalChapter(chaptersFromVariantList(chapters),
                                                          positionSeconds);
}

QString NativeMediaUtilities::audioRangeFilter(const QString &operation, qint64 startMs,
                                               qint64 endMs) const {
    return CommonUi::MediaCli::audioRangeFilter(operation, startMs, endMs);
}

QVariantMap NativeMediaUtilities::parseAudioFormatJson(const QString &json) const {
    const CommonUi::AudioFormatInfo info = CommonUi::AudioFormat::parseFfprobeJson(json.toUtf8());
    return audioFormatToMap(info);
}

QVariantList NativeMediaUtilities::ffmpegCodecArgs(const QString &outputPath,
                                                   const QVariantMap &options) const {
    const QStringList args = CommonUi::AudioFormat::ffmpegCodecArgs(
        outputPath, audioEncodeOptionsFromMap(options));
    QVariantList result;
    result.reserve(args.size());
    for (const QString &argument : args) {
        result.append(argument);
    }
    return result;
}

int NativeMediaUtilities::createRequest(const QString &operation, int timeoutMs,
                                       int defaultTimeoutMs, int maximumTimeoutMs) {
    int requestId = m_nextRequestId++;
    if (requestId <= 0) {
        m_nextRequestId = 2;
        requestId = 1;
    }
    while (m_requests.contains(requestId)) {
        requestId = m_nextRequestId++;
    }

    auto *request = new PendingRequest;
    request->id = requestId;
    request->operation = operation;
    request->timeoutMs = boundedTimeout(timeoutMs, defaultTimeoutMs, maximumTimeoutMs);
    request->process = new QProcess(this);
    request->totalTimer = new QTimer(this);
    request->totalTimer->setSingleShot(true);
    request->stageTimer = new QTimer(this);
    request->stageTimer->setSingleShot(true);

    connect(request->process, &QProcess::readyReadStandardOutput, this,
            [this, requestId]() { processOutputAvailable(requestId, true); });
    connect(request->process, &QProcess::readyReadStandardError, this,
            [this, requestId]() { processOutputAvailable(requestId, false); });
    connect(request->process, &QProcess::errorOccurred, this,
            [this, requestId](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    const auto found = m_requests.constFind(requestId);
                    if (found != m_requests.cend()) {
                        processFailedToStart(requestId, (*found)->process->errorString());
                    }
                }
            });
    connect(request->process,
            QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, requestId](int exitCode, QProcess::ExitStatus status) {
                processFinished(requestId, exitCode, status == QProcess::NormalExit);
            });
    connect(request->totalTimer, &QTimer::timeout, this, [this, requestId]() {
        finishRequest(requestId, {}, QStringLiteral("Operation timed out"));
    });
    connect(request->stageTimer, &QTimer::timeout, this,
            [this, requestId]() { processStageTimedOut(requestId); });

    m_requests.insert(requestId, request);
    request->totalTimer->start(request->timeoutMs);
    emit pendingRequestCountChanged();
    return requestId;
}

void NativeMediaUtilities::startProcess(int requestId, const QString &program,
                                       const QStringList &arguments, int stage,
                                       int stageTimeoutMs) {
    const auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    request->stage = static_cast<ProcessStage>(stage);
    request->stageTimedOut = false;
    request->standardOutput.clear();
    request->standardError.clear();
    const QString executable = QStandardPaths::findExecutable(program);
    if (executable.isEmpty()) {
        QTimer::singleShot(0, this, [this, requestId, program]() {
            processFailedToStart(requestId,
                                 QStringLiteral("Executable not found: %1").arg(program));
        });
        return;
    }

    request->stageTimer->start(qMax(1, stageTimeoutMs));
    request->process->start(executable, arguments);
}

void NativeMediaUtilities::processOutputAvailable(int requestId, bool standardOutput) {
    const auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    const QByteArray output = standardOutput ? request->process->readAllStandardOutput()
                                             : request->process->readAllStandardError();
    QByteArray &buffer = standardOutput ? request->standardOutput : request->standardError;
    const qsizetype maximum = standardOutput ? kMaximumStandardOutputBytes
                                             : kMaximumStandardErrorBytes;
    if (buffer.size() + output.size() > maximum) {
        finishRequest(requestId, {}, QStringLiteral("Process output exceeded the size limit"));
        return;
    }
    buffer.append(output);
}

void NativeMediaUtilities::processFailedToStart(int requestId, const QString &error) {
    const auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    request->stageTimer->stop();
    switch (request->stage) {
    case ProcessStage::AudioEditProbe:
        continueAudioEdit(requestId, {});
        return;
    case ProcessStage::AudioRenderProbe:
        continueAudioRender(requestId, {});
        return;
    case ProcessStage::Thumbnailer:
        startThumbnailFfmpeg(requestId);
        return;
    case ProcessStage::SoxrProbe:
        finishRequest(requestId, false);
        return;
    case ProcessStage::ResampleSoxrProbe: {
        const int rate = qBound(8000, request->seekSeconds, 192000);
        finishRequest(requestId,
                      QVariantMap{{QStringLiteral("filter"),
                                   QStringLiteral("aresample=%1").arg(rate)},
                                  {QStringLiteral("soxrAvailable"), false}});
        return;
    }
    case ProcessStage::ThumbnailFfmpeg:
        finishRequest(requestId, QVariantMap{});
        return;
    default:
        finishRequest(requestId, {}, error.isEmpty()
                                        ? QStringLiteral("Could not start the media process")
                                        : error);
        return;
    }
}

void NativeMediaUtilities::processStageTimedOut(int requestId) {
    const auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    request->stageTimedOut = true;
    if (request->process->state() != QProcess::NotRunning) {
        request->process->kill();
    } else {
        processFinished(requestId, -1, false);
    }
}

void NativeMediaUtilities::processFinished(int requestId, int exitCode, bool normalExit) {
    auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    processOutputAvailable(requestId, true);
    if (!m_requests.contains(requestId)) {
        return;
    }
    processOutputAvailable(requestId, false);
    found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    request = found.value();
    request->stageTimer->stop();

    if (request->stageTimedOut) {
        switch (request->stage) {
        case ProcessStage::AudioEditProbe:
            continueAudioEdit(requestId, {});
            return;
        case ProcessStage::AudioRenderProbe:
            continueAudioRender(requestId, {});
            return;
        case ProcessStage::Thumbnailer:
            startThumbnailFfmpeg(requestId);
            return;
        case ProcessStage::SoxrProbe:
            finishRequest(requestId, false);
            return;
        case ProcessStage::ResampleSoxrProbe: {
            const int rate = qBound(8000, request->seekSeconds, 192000);
            finishRequest(requestId,
                          QVariantMap{{QStringLiteral("filter"),
                                       QStringLiteral("aresample=%1").arg(rate)},
                                      {QStringLiteral("soxrAvailable"), false}});
            return;
        }
        case ProcessStage::ThumbnailFfmpeg:
            finishRequest(requestId, QVariantMap{});
            return;
        default:
            finishRequest(requestId, {}, QStringLiteral("Media process timed out"));
            return;
        }
    }

    const bool succeeded = normalExit && exitCode == 0;
    switch (request->stage) {
    case ProcessStage::ProbeChapters: {
        if (!succeeded) {
            finishRequest(requestId, {}, processFailureMessage(
                                             request->standardError,
                                             QStringLiteral("ffprobe could not read chapters")));
            return;
        }
        const QList<CommonUi::MediaChapter> chapters =
            CommonUi::MediaCli::parseChaptersJson(request->standardOutput);
        QVariantList result;
        result.reserve(chapters.size());
        for (const CommonUi::MediaChapter &chapter : chapters) {
            result.append(chapterToMap(chapter));
        }
        finishRequest(requestId, result);
        return;
    }
    case ProcessStage::ProbeAudioFormat:
        if (!succeeded) {
            finishRequest(requestId, {}, processFailureMessage(
                                             request->standardError,
                                             QStringLiteral("ffprobe could not read audio format")));
            return;
        }
        finishRequest(requestId, audioFormatToMap(
                                     CommonUi::AudioFormat::parseFfprobeJson(
                                         request->standardOutput)));
        return;
    case ProcessStage::SoxrProbe: {
        const bool available = succeeded && request->standardOutput.contains("soxr");
        finishRequest(requestId, available);
        return;
    }
    case ProcessStage::ResampleSoxrProbe: {
        const bool available = succeeded && request->standardOutput.contains("soxr");
        const int rate = qBound(8000, request->seekSeconds, 192000);
        const QString filter = available
            ? QStringLiteral("aresample=%1:resampler=soxr:precision=28").arg(rate)
            : QStringLiteral("aresample=%1").arg(rate);
        finishRequest(requestId,
                      QVariantMap{{QStringLiteral("filter"), filter},
                                  {QStringLiteral("soxrAvailable"), available}});
        return;
    }
    case ProcessStage::AudioEditProbe: {
        const QVariantMap info = succeeded
            ? audioFormatToMap(CommonUi::AudioFormat::parseFfprobeJson(request->standardOutput))
            : QVariantMap{};
        continueAudioEdit(requestId, info);
        return;
    }
    case ProcessStage::AudioRenderProbe: {
        const QVariantMap info = succeeded
            ? audioFormatToMap(CommonUi::AudioFormat::parseFfprobeJson(request->standardOutput))
            : QVariantMap{};
        continueAudioRender(requestId, info);
        return;
    }
    case ProcessStage::AudioRenderEncode:
        if (succeeded && QFileInfo(request->audioTempPath).isFile() &&
            QFileInfo(request->audioTempPath).size() > 0 &&
            renameFile(request->audioTempPath, request->outputFile)) {
            finishRequest(requestId, true);
        } else {
            finishRequest(requestId, false, processFailureMessage(
                                             request->standardError,
                                             QStringLiteral("ffmpeg audio render failed")));
        }
        return;
    case ProcessStage::AudioEditEncode:
        if (succeeded && QFileInfo(request->audioTempPath).isFile() &&
            renameFile(request->audioTempPath, request->outputFile)) {
            finishRequest(requestId, true);
        } else {
            finishRequest(requestId, false, processFailureMessage(
                                             request->standardError,
                                             QStringLiteral("ffmpeg audio edit failed")));
        }
        return;
    case ProcessStage::Thumbnailer: {
        QFile thumbnailFile(request->thumbnailTempPath);
        QVariantMap image;
        if (succeeded && thumbnailFile.size() <= kMaximumStandardOutputBytes &&
            thumbnailFile.open(QIODevice::ReadOnly)) {
            image = pngToMap(thumbnailFile.readAll());
        }
        if (!image.isEmpty()) {
            finishRequest(requestId, image);
        } else {
            startThumbnailFfmpeg(requestId);
        }
        return;
    }
    case ProcessStage::ThumbnailFfmpeg: {
        finishRequest(requestId, succeeded ? pngToMap(request->standardOutput) : QVariantMap{});
        return;
    }
    default:
        finishRequest(requestId, {}, QStringLiteral("Unknown media process stage"));
        return;
    }
}

void NativeMediaUtilities::continueAudioEdit(int requestId, const QVariantMap &formatInfo) {
    const auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    const bool wavOutput = QFileInfo(request->outputFile).suffix().compare(
                               QLatin1String("wav"), Qt::CaseInsensitive) == 0;
    const QString chain = CommonUi::MediaCli::audioRangeFilter(
        request->editOperation, request->startMs, request->endMs);
    if (chain.isEmpty()) {
        finishRequest(requestId, {}, QStringLiteral("Unsupported audio edit operation"));
        return;
    }

    QStringList arguments = {QStringLiteral("-y"), QStringLiteral("-i"), request->inputFile,
                             QStringLiteral("-filter_complex"),
                             QStringLiteral("[0:a]%1[aout]").arg(chain),
                             QStringLiteral("-map"), QStringLiteral("[aout]"),
                             QStringLiteral("-map_metadata"), QStringLiteral("0")};
    if (!wavOutput) {
        arguments << QStringLiteral("-map") << QStringLiteral("0:v?")
                  << QStringLiteral("-c:v") << QStringLiteral("copy");
    }

    CommonUi::AudioEncodeOptions options;
    if (wavOutput) {
        options.floatOutput = true;
    } else if (formatInfo.value(QStringLiteral("isValid")).toBool() &&
               !formatInfo.value(QStringLiteral("isFloat")).toBool() &&
               formatInfo.value(QStringLiteral("bitsPerSample")).toInt() > 0) {
        options.bitsPerSample = formatInfo.value(QStringLiteral("bitsPerSample")).toInt();
    }
    const QStringList codecArgs = CommonUi::AudioFormat::ffmpegCodecArgs(
        request->outputFile, options);
    arguments << codecArgs << request->audioTempPath;
    startProcess(requestId, QStringLiteral("ffmpeg"), arguments,
                 static_cast<int>(ProcessStage::AudioEditEncode), request->timeoutMs);
}

void NativeMediaUtilities::continueAudioRender(int requestId, const QVariantMap &formatInfo) {
    const auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    const CommonUi::AudioEffects effects = audioEffectsFromMap(request->audioEffects);

    CommonUi::AudioEncodeOptions options;
    if (formatInfo.value(QStringLiteral("isValid")).toBool() &&
        !formatInfo.value(QStringLiteral("isFloat")).toBool() &&
        formatInfo.value(QStringLiteral("bitsPerSample")).toInt() > 0) {
        options.bitsPerSample = formatInfo.value(QStringLiteral("bitsPerSample")).toInt();
    }
    QStringList arguments = {QStringLiteral("-y"), QStringLiteral("-i"), request->inputFile,
                             QStringLiteral("-filter_complex"),
                             CommonUi::renderAudioFilter(effects),
                             QStringLiteral("-map"), QStringLiteral("[aout]"),
                             QStringLiteral("-map"), QStringLiteral("0:v?"),
                             QStringLiteral("-c:v"), QStringLiteral("copy"),
                             QStringLiteral("-map_metadata"), QStringLiteral("0")};
    arguments << CommonUi::AudioFormat::ffmpegCodecArgs(request->outputFile, options)
              << request->audioTempPath;
    startProcess(requestId, QStringLiteral("ffmpeg"), arguments,
                 static_cast<int>(ProcessStage::AudioRenderEncode), request->timeoutMs);
}

void NativeMediaUtilities::startThumbnailFfmpeg(int requestId) {
    const auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    const QString width = QString::number(request->thumbnailSize.width());
    const QString height = QString::number(request->thumbnailSize.height());
    startProcess(requestId, QStringLiteral("ffmpeg"),
                 {QStringLiteral("-ss"), QString::number(qMax(0, request->seekSeconds)),
                  QStringLiteral("-i"), request->inputFile, QStringLiteral("-vframes"),
                  QStringLiteral("1"), QStringLiteral("-vf"),
                  QStringLiteral("scale=%1:%2:force_original_aspect_ratio=decrease")
                      .arg(width, height),
                  QStringLiteral("-f"), QStringLiteral("image2pipe"),
                  QStringLiteral("-vcodec"), QStringLiteral("png"), QStringLiteral("-")},
                 static_cast<int>(ProcessStage::ThumbnailFfmpeg), 5000);
}

void NativeMediaUtilities::finishRequest(int requestId, const QVariant &result,
                                         const QString &error, bool cancelled) {
    auto found = m_requests.find(requestId);
    if (found == m_requests.end()) {
        return;
    }
    PendingRequest *request = found.value();
    m_requests.erase(found);
    request->totalTimer->stop();
    request->stageTimer->stop();
    if (request->process->state() != QProcess::NotRunning) {
        request->process->disconnect(this);
        request->process->setParent(nullptr);
        QObject::connect(request->process,
                         QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
                         request->process, &QObject::deleteLater);
        request->process->kill();
    } else {
        request->process->deleteLater();
    }
    request->totalTimer->deleteLater();
    request->stageTimer->deleteLater();
    if (request->thumbnailTempFile) {
        request->thumbnailTempFile->deleteLater();
    }
    if (request->audioTempFile) {
        request->audioTempFile->deleteLater();
    }
    const QString operation = request->operation;
    QVariant completedResult = result;
    if (!completedResult.isValid()) {
        if (operation == QLatin1String("probeChapters")) {
            completedResult = QVariantList{};
        } else if (operation == QLatin1String("probeFile")) {
            completedResult = audioFormatToMap({});
        } else if (operation == QLatin1String("ffmpegSupportsSoxr")) {
            completedResult = false;
        } else if (operation == QLatin1String("ffmpegResampleFilter")) {
            const int rate = qBound(8000, request->seekSeconds, 192000);
            completedResult = QVariantMap{
                {QStringLiteral("filter"), QStringLiteral("aresample=%1").arg(rate)},
                {QStringLiteral("soxrAvailable"), false}};
        } else if (operation == QLatin1String("applyAudioEdit")) {
            completedResult = false;
        } else if (operation == QLatin1String("renderAudio")) {
            completedResult = false;
        } else if (operation == QLatin1String("extractVideoThumbnail")) {
            completedResult = QVariantMap{};
        }
    }
    delete request;
    emit pendingRequestCountChanged();
    emit operationFinished(requestId, operation, completedResult, error, cancelled);
}

bool NativeMediaUtilities::cancelRequest(int requestId) {
    if (!m_requests.contains(requestId)) {
        return false;
    }
    finishRequest(requestId, {}, {}, true);
    return true;
}

int NativeMediaUtilities::probeChaptersAsync(const QString &filePath, int timeoutMs) {
    const int requestId = createRequest(QStringLiteral("probeChapters"), timeoutMs, 5000, 30000);
    if (filePath.trimmed().isEmpty() || !QFileInfo(filePath).isFile()) {
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, {}, QStringLiteral("Media file does not exist"));
        });
        return requestId;
    }
    startProcess(requestId, QStringLiteral("ffprobe"),
                 {QStringLiteral("-v"), QStringLiteral("error"),
                  QStringLiteral("-print_format"), QStringLiteral("json"),
                  QStringLiteral("-show_chapters"), filePath},
                 static_cast<int>(ProcessStage::ProbeChapters),
                 qMin(timeoutMs > 0 ? timeoutMs : 5000, 30000));
    return requestId;
}

int NativeMediaUtilities::probeFileAsync(const QString &filePath, int timeoutMs) {
    const int requestId = createRequest(QStringLiteral("probeFile"), timeoutMs, 5000, 30000);
    if (filePath.trimmed().isEmpty() || !QFileInfo(filePath).isFile()) {
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, {}, QStringLiteral("Media file does not exist"));
        });
        return requestId;
    }
    startProcess(requestId, QStringLiteral("ffprobe"),
                 {QStringLiteral("-v"), QStringLiteral("error"),
                  QStringLiteral("-select_streams"), QStringLiteral("a:0"),
                  QStringLiteral("-show_entries"),
                  QStringLiteral("stream=codec_type,codec_name,sample_rate,channels,channel_layout,"
                                 "bits_per_raw_sample,bits_per_sample,sample_fmt,duration_ts,duration,time_base"),
                  QStringLiteral("-show_entries"), QStringLiteral("format=duration"),
                  QStringLiteral("-print_format"), QStringLiteral("json"), filePath},
                 static_cast<int>(ProcessStage::ProbeAudioFormat),
                 qMin(timeoutMs > 0 ? timeoutMs : 5000, 30000));
    return requestId;
}

int NativeMediaUtilities::ffmpegSupportsSoxrAsync(int timeoutMs) {
    const int requestId = createRequest(QStringLiteral("ffmpegSupportsSoxr"), timeoutMs,
                                        3000, 30000);
    startProcess(requestId, QStringLiteral("ffmpeg"),
                 {QStringLiteral("-hide_banner"), QStringLiteral("-h"),
                  QStringLiteral("filter=aresample")},
                 static_cast<int>(ProcessStage::SoxrProbe),
                 qMin(timeoutMs > 0 ? timeoutMs : 3000, 30000));
    return requestId;
}

int NativeMediaUtilities::ffmpegResampleFilterAsync(int targetSampleRate, int timeoutMs) {
    const int requestId = createRequest(QStringLiteral("ffmpegResampleFilter"), timeoutMs,
                                        3000, 30000);
    const auto found = m_requests.find(requestId);
    if (found != m_requests.end()) {
        found.value()->seekSeconds = qBound(8000, targetSampleRate, 192000);
    }
    startProcess(requestId, QStringLiteral("ffmpeg"),
                 {QStringLiteral("-hide_banner"), QStringLiteral("-h"),
                  QStringLiteral("filter=aresample")},
                 static_cast<int>(ProcessStage::ResampleSoxrProbe),
                 qMin(timeoutMs > 0 ? timeoutMs : 3000, 30000));
    return requestId;
}

int NativeMediaUtilities::applyAudioEditAsync(const QString &inputFile,
                                              const QString &outputFile,
                                              const QString &operation, qint64 startMs,
                                              qint64 endMs, int timeoutMs) {
    const int requestId = createRequest(QStringLiteral("applyAudioEdit"), timeoutMs,
                                        600000, 3600000);
    PendingRequest *request = m_requests.value(requestId);
    request->inputFile = inputFile;
    request->outputFile = outputFile;
    request->editOperation = operation;
    request->startMs = startMs;
    request->endMs = endMs;
    if (inputFile.isEmpty() || outputFile.isEmpty() || !QFileInfo(inputFile).isFile()) {
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, false, QStringLiteral("Input or output path is invalid"));
        });
        return requestId;
    }
    if (CommonUi::MediaCli::audioRangeFilter(operation, startMs, endMs).isEmpty()) {
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, false,
                          QStringLiteral("Unsupported audio edit operation"));
        });
        return requestId;
    }

    const QFileInfo outputInfo(outputFile);
    QString temporaryPattern = outputInfo.absolutePath() +
                               QStringLiteral("/.commonui-audio-edit-XXXXXX");
    if (!outputInfo.suffix().isEmpty()) {
        temporaryPattern += QLatin1Char('.') + outputInfo.suffix();
    }
    auto *temporary = new QTemporaryFile(temporaryPattern, this);
    if (!temporary->open()) {
        delete temporary;
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, false,
                          QStringLiteral("Could not create temporary output file"));
        });
        return requestId;
    }
    request->audioTempPath = temporary->fileName();
    request->audioTempFile = temporary;
    temporary->close();

    if (QFileInfo(outputFile).suffix().compare(QLatin1String("wav"), Qt::CaseInsensitive) == 0) {
        continueAudioEdit(requestId, {});
        return requestId;
    }
    startProcess(requestId, QStringLiteral("ffprobe"),
                 {QStringLiteral("-v"), QStringLiteral("error"),
                  QStringLiteral("-select_streams"), QStringLiteral("a:0"),
                  QStringLiteral("-show_entries"),
                  QStringLiteral("stream=codec_type,codec_name,sample_rate,channels,channel_layout,"
                                 "bits_per_raw_sample,bits_per_sample,sample_fmt,duration_ts,duration,time_base"),
                  QStringLiteral("-show_entries"), QStringLiteral("format=duration"),
                  QStringLiteral("-print_format"), QStringLiteral("json"), inputFile},
                 static_cast<int>(ProcessStage::AudioEditProbe), 5000);
    return requestId;
}

int NativeMediaUtilities::renderAudioAsync(const QVariantMap &effects,
                                           const QString &inputFile,
                                           const QString &outputFile, int timeoutMs) {
    const int requestId = createRequest(QStringLiteral("renderAudio"), timeoutMs,
                                        600000, 3600000);
    PendingRequest *request = m_requests.value(requestId);
    request->inputFile = inputFile;
    request->outputFile = outputFile;
    request->audioEffects = effects;
    if (inputFile.isEmpty() || outputFile.isEmpty() || !QFileInfo(inputFile).isFile() ||
        QFileInfo(inputFile) == QFileInfo(outputFile)) {
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, false, QStringLiteral("Input or output path is invalid"));
        });
        return requestId;
    }

    const QFileInfo outputInfo(outputFile);
    QString temporaryPattern = outputInfo.absolutePath() +
                               QStringLiteral("/.commonui-audio-render-XXXXXX");
    if (!outputInfo.suffix().isEmpty()) {
        temporaryPattern += QLatin1Char('.') + outputInfo.suffix();
    }
    auto *temporary = new QTemporaryFile(temporaryPattern, this);
    if (!temporary->open()) {
        delete temporary;
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, false,
                          QStringLiteral("Could not create temporary output file"));
        });
        return requestId;
    }
    request->audioTempPath = temporary->fileName();
    request->audioTempFile = temporary;
    temporary->close();

    startProcess(requestId, QStringLiteral("ffprobe"),
                 {QStringLiteral("-v"), QStringLiteral("error"),
                  QStringLiteral("-select_streams"), QStringLiteral("a:0"),
                  QStringLiteral("-show_entries"),
                  QStringLiteral("stream=codec_type,codec_name,sample_rate,channels,channel_layout,"
                                 "bits_per_raw_sample,bits_per_sample,sample_fmt,duration_ts,duration,time_base"),
                  QStringLiteral("-show_entries"), QStringLiteral("format=duration"),
                  QStringLiteral("-print_format"), QStringLiteral("json"), inputFile},
                 static_cast<int>(ProcessStage::AudioRenderProbe), 5000);
    return requestId;
}

int NativeMediaUtilities::extractVideoThumbnailAsync(const QString &filePath,
                                                     int seekSeconds, int width, int height,
                                                     int timeoutMs) {
    const int requestId = createRequest(QStringLiteral("extractVideoThumbnail"), timeoutMs,
                                        15000, 300000);
    PendingRequest *request = m_requests.value(requestId);
    request->inputFile = filePath;
    request->seekSeconds = seekSeconds;
    request->thumbnailSize = QSize(qBound(1, width, 4096), qBound(1, height, 4096));
    if (filePath.trimmed().isEmpty() || !QFileInfo(filePath).isFile()) {
        QTimer::singleShot(0, this, [this, requestId]() {
            finishRequest(requestId, QVariantMap{});
        });
        return requestId;
    }

    const QString thumbnailer = QStandardPaths::findExecutable(
        QStringLiteral("ffmpegthumbnailer"));
    if (!thumbnailer.isEmpty()) {
        auto *temporary = new QTemporaryFile(
            QDir::tempPath() + QStringLiteral("/common-qt-thumb-XXXXXX.jpg"), this);
        if (temporary->open()) {
            request->thumbnailTempPath = temporary->fileName();
            request->thumbnailTempFile = temporary;
            temporary->close();
            startProcess(requestId, thumbnailer,
                         {QStringLiteral("-i"), filePath, QStringLiteral("-o"),
                          request->thumbnailTempPath, QStringLiteral("-s"),
                          QString::number(request->thumbnailSize.width()),
                          QStringLiteral("-q"), QStringLiteral("3")},
                         static_cast<int>(ProcessStage::Thumbnailer), 3000);
            return requestId;
        }
        delete temporary;
    }
    startThumbnailFfmpeg(requestId);
    return requestId;
}
