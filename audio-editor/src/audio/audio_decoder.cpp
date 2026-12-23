#include "audio_decoder.h"

#include <common-qt/audio_format_info.h>

#include <QFileInfo>
#include <QFutureWatcher>
#include <QProcess>
#include <QStandardPaths>
#include <QtConcurrent>

#include <algorithm>
#include <cstring>
#include <vector>

namespace {

constexpr qsizetype kMaxDecodeErrorBytes = 64 * 1024;

void appendDecodeError(QProcess &process, QString *error) {
  const QByteArray bytes = process.readAllStandardError();
  if (!error || bytes.isEmpty() || error->size() >= kMaxDecodeErrorBytes) {
    return;
  }
  const qsizetype remaining = kMaxDecodeErrorBytes - error->size();
  error->append(QString::fromUtf8(bytes.constData(), std::min(bytes.size(), remaining)));
}

void appendPcmChunk(QProcess &process, QByteArray *partialSample, std::vector<float> *pcm) {
  QByteArray bytes = process.readAllStandardOutput();
  if (bytes.isEmpty()) {
    return;
  }
  if (!partialSample->isEmpty()) {
    bytes.prepend(*partialSample);
    partialSample->clear();
  }
  const qsizetype alignedBytes = bytes.size() - bytes.size() % static_cast<qsizetype>(sizeof(float));
  const qsizetype newSamples = alignedBytes / static_cast<qsizetype>(sizeof(float));
  if (newSamples > 0) {
    const size_t oldSize = pcm->size();
    pcm->resize(oldSize + static_cast<size_t>(newSamples));
    std::memcpy(pcm->data() + oldSize, bytes.constData(), static_cast<size_t>(alignedBytes));
  }
  if (alignedBytes < bytes.size()) {
    *partialSample = bytes.mid(alignedBytes);
  }
}

} // namespace

namespace AudioDecoder {

QString fileDialogFilter() {
  return CommonUi::AudioFormat::fileDialogFilter();
}

DecodeResult decodeFileSync(const QString &filePath, int targetSampleRate) {
  DecodeResult result;
  if (filePath.trimmed().isEmpty() || !QFileInfo::exists(filePath)) {
    result.error = QStringLiteral("File does not exist: %1").arg(filePath);
    return result;
  }

  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    result.error = QStringLiteral("ffmpeg was not found in PATH.");
    return result;
  }

  // Keep the original stream facts separately from the project-rate PCM. In
  // particular, the format probe is small; decoded audio is streamed below so
  // it never exists as both a full QByteArray and a full std::vector<float>.
  const CommonUi::AudioFormatInfo originalFormat = CommonUi::AudioFormat::probeFile(filePath);
  const int requestedRate = targetSampleRate > 0
                                ? targetSampleRate
                                : (originalFormat.sampleRate > 0 ? originalFormat.sampleRate : 48000);
  const int rate = std::clamp(requestedRate, 8000, 192000);
  const QStringList args = {
      QStringLiteral("-nostdin"),
      QStringLiteral("-v"),
      QStringLiteral("error"),
      QStringLiteral("-i"),
      filePath,
      QStringLiteral("-vn"),
      QStringLiteral("-f"),
      QStringLiteral("f32le"),
      QStringLiteral("-acodec"),
      QStringLiteral("pcm_f32le"),
      QStringLiteral("-ac"),
      QStringLiteral("2"),
      QStringLiteral("-ar"),
      QString::number(rate),
      QStringLiteral("pipe:1"),
  };

  // Decodes can be long, so there is no arbitrary timeout. Drain stdout in
  // bounded chunks into the final PCM buffer instead of letting ProcessRunner
  // collect the complete output before copying it into that buffer.
  QProcess process;
  process.start(ffmpeg, args);
  if (!process.waitForStarted(3000)) {
    result.error = process.errorString().isEmpty()
                       ? QStringLiteral("Could not start ffmpeg")
                       : process.errorString();
    return result;
  }

  std::vector<float> pcm;
  if (originalFormat.totalSamples > 0 && originalFormat.sampleRate > 0) {
    const double scaledFrames = static_cast<double>(originalFormat.totalSamples) * rate /
                                originalFormat.sampleRate;
    if (scaledFrames > 0.0 && scaledFrames < static_cast<double>(pcm.max_size() / 2)) {
      pcm.reserve(static_cast<size_t>(scaledFrames) * AudioSource::kChannels);
    }
  }
  QByteArray partialSample;
  QString standardError;
  while (process.state() != QProcess::NotRunning) {
    process.waitForReadyRead(100);
    appendPcmChunk(process, &partialSample, &pcm);
    appendDecodeError(process, &standardError);
  }
  appendPcmChunk(process, &partialSample, &pcm);
  appendDecodeError(process, &standardError);

  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    result.error = standardError.trimmed().isEmpty()
                       ? (process.errorString().isEmpty() ? QStringLiteral("ffmpeg decode failed")
                                                         : process.errorString())
                       : standardError.trimmed();
    return result;
  }

  if (pcm.size() % AudioSource::kChannels != 0) {
    pcm.pop_back();
  }
  if (pcm.empty()) {
    result.error = QStringLiteral("No audio samples decoded from %1").arg(filePath);
    return result;
  }

  TrackMetadata metadata = TagMetadata::read(filePath);
  const QString metadataTitle = metadata.title();
  const QString title = metadataTitle.isEmpty()
                            ? QFileInfo(filePath).completeBaseName()
                            : metadataTitle;

  result.source = AudioSource::fromInterleaved(
      filePath, title, rate, std::move(pcm), std::move(metadata), originalFormat);
  result.ok = true;
  return result;
}

void decodeFileAsync(QObject *context, const QString &filePath, int targetSampleRate,
                     std::function<void(DecodeResult)> done) {
  if (!context) {
    return;
  }
  auto *watcher = new QFutureWatcher<DecodeResult>(context);
  QObject::connect(watcher, &QFutureWatcher<DecodeResult>::finished, context,
                   [watcher, done = std::move(done)]() {
                     DecodeResult res = watcher->result();
                     watcher->deleteLater();
                     if (done) {
                       done(std::move(res));
                     }
                   });
  watcher->setFuture(QtConcurrent::run(
      [filePath, targetSampleRate]() { return decodeFileSync(filePath, targetSampleRate); }));
}

} // namespace AudioDecoder
