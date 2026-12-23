#include "common-qt/audio_peaks.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

#include <algorithm>
#include <bit>
#include <cmath>

namespace CommonUi::AudioPeaks {

namespace {

constexpr quint32 kCacheMagic = 0x41504b32; // APK2
constexpr quint32 kCacheVersion = 1;
constexpr int kMaximumPeakCount = 8192;
constexpr qsizetype kMaximumPcmBytes = 512 * 1024 * 1024;
constexpr int kPcmSampleRate = 2000;

QString localPath(const QString &path) {
  if (path.startsWith(QLatin1String("file:"), Qt::CaseInsensitive)) {
    return QUrl(path).toLocalFile();
  }
  return path;
}

QString defaultCacheDirectory() {
  QString base = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
  if (base.isEmpty()) {
    base = QDir::home().filePath(QStringLiteral(".cache"));
  }
  return QDir(base).filePath(QStringLiteral("common-qt/waveforms"));
}

QByteArray cacheFileStem(const QString &filePath) {
  const QByteArray key = filePath.toUtf8() + QByteArray::number(kCacheVersion);
  return QCryptographicHash::hash(key, QCryptographicHash::Sha1).toHex();
}

QString cacheFilePath(const QString &filePath, int peakCount, const QString &cacheDirectory) {
  const QByteArray digest = cacheFileStem(filePath);
  const QString directory =
      cacheDirectory.isEmpty() ? defaultCacheDirectory() : cacheDirectory;
  return QDir(directory).filePath(QString::fromLatin1(digest) + QLatin1Char('-') +
                                  QString::number(peakCount) + QStringLiteral(".bin"));
}

QPair<QVector<float>, QVector<float>> loadCachedPeaks(const QString &path,
                                                     const QFileInfo &sourceInfo,
                                                     int peakCount) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  QDataStream input(&file);
  input.setVersion(QDataStream::Qt_6_4);
  input.setByteOrder(QDataStream::LittleEndian);
  input.setFloatingPointPrecision(QDataStream::SinglePrecision);

  quint32 magic = 0;
  quint32 version = 0;
  qint64 sourceSize = -1;
  qint64 modifiedMs = -1;
  quint32 cachedPeakCount = 0;
  input >> magic >> version >> sourceSize >> modifiedMs >> cachedPeakCount;
  const qint64 expectedSize =
      static_cast<qint64>(sizeof(quint32) * 3 + sizeof(qint64) * 2 +
                          sizeof(float) * static_cast<size_t>(peakCount) * 2);
  if (input.status() != QDataStream::Ok || magic != kCacheMagic || version != kCacheVersion ||
      sourceSize != sourceInfo.size() ||
      modifiedMs != sourceInfo.lastModified().toMSecsSinceEpoch() ||
      cachedPeakCount != static_cast<quint32>(peakCount) || file.size() != expectedSize) {
    return {};
  }

  QVector<float> peaks(peakCount);
  for (float &peak : peaks) {
    input >> peak;
    if (input.status() != QDataStream::Ok || !std::isfinite(peak) || peak < 0.0f ||
        peak > 1.0f) {
      return {};
    }
  }
  QVector<float> rms(peakCount);
  for (float &value : rms) {
    input >> value;
    if (input.status() != QDataStream::Ok || !std::isfinite(value) || value < 0.0f ||
        value > 1.0f) {
      return {};
    }
  }
  return {peaks, rms};
}

void saveCachedPeaks(const QString &path, const QFileInfo &sourceInfo,
                     const QVector<float> &peaks, const QVector<float> &rms) {
  const QFileInfo cacheInfo(path);
  if (!QDir().mkpath(cacheInfo.absolutePath())) {
    return;
  }

  QByteArray bytes;
  QDataStream output(&bytes, QIODevice::WriteOnly);
  output.setVersion(QDataStream::Qt_6_4);
  output.setByteOrder(QDataStream::LittleEndian);
  output.setFloatingPointPrecision(QDataStream::SinglePrecision);
  output << kCacheMagic << kCacheVersion << static_cast<qint64>(sourceInfo.size())
         << sourceInfo.lastModified().toMSecsSinceEpoch() << static_cast<quint32>(peaks.size());
  for (const float peak : peaks) {
    output << peak;
  }
  for (const float value : rms) {
    output << value;
  }
  if (output.status() != QDataStream::Ok) {
    return;
  }

  QSaveFile cache(path);
  if (!cache.open(QIODevice::WriteOnly)) {
    return;
  }
  if (cache.write(bytes) != bytes.size() ||
      !cache.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) ||
      !cache.commit()) {
    cache.cancelWriting();
  }
}

PeakData decodePeaks(const QString &filePath, int peakCount,
                     std::shared_ptr<const std::atomic_bool> cancelled) {
  if (cancelled && cancelled->load()) {
    return {{}, {}, {}, true};
  }
  const QFileInfo sourceInfo(filePath);
  if (!sourceInfo.exists() || !sourceInfo.isFile()) {
    return {{}, {}, QStringLiteral("Audio file does not exist or is not a regular file"), false};
  }

  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    return {{}, {}, QStringLiteral("ffmpeg was not found in PATH"), false};
  }

  QProcess process;
  process.setProcessChannelMode(QProcess::SeparateChannels);
  const QStringList arguments{QStringLiteral("-v"), QStringLiteral("error"),
                              QStringLiteral("-nostdin"), QStringLiteral("-i"), filePath,
                              QStringLiteral("-vn"), QStringLiteral("-ac"), QStringLiteral("1"),
                              QStringLiteral("-ar"), QString::number(kPcmSampleRate),
                              QStringLiteral("-f"), QStringLiteral("s16le"), QStringLiteral("-")};
  process.start(ffmpeg, arguments);
  if (!process.waitForStarted(2000)) {
    return {{}, {}, process.errorString(), false};
  }

  QByteArray pcm;
  QByteArray carry;
  QByteArray standardError;
  auto drainProcess = [&] {
    const QByteArray raw = carry + process.readAllStandardOutput();
    if ((raw.size() & 1) != 0) {
      carry = raw.right(1);
    } else {
      carry.clear();
    }
    const qsizetype completeBytes = raw.size() - carry.size();
    if (completeBytes > 0) {
      pcm.append(raw.constData(), completeBytes);
    }
    standardError += process.readAllStandardError();
    constexpr qsizetype maxErrorBytes = 4096;
    if (standardError.size() > maxErrorBytes) {
      standardError.remove(0, standardError.size() - maxErrorBytes);
    }
  };

  bool tooLarge = false;
  while (process.state() != QProcess::NotRunning || process.bytesAvailable() > 0) {
    if (cancelled && cancelled->load()) {
      process.kill();
      process.waitForFinished(250);
      return {{}, {}, {}, true};
    }
    process.waitForReadyRead(200);
    drainProcess();
    if (pcm.size() > kMaximumPcmBytes) {
      tooLarge = true;
      process.kill();
      process.waitForFinished(500);
      break;
    }
  }
  drainProcess();
  if (process.state() != QProcess::NotRunning) {
    process.waitForFinished(500);
    drainProcess();
  }
  if (tooLarge) {
    return {{}, {}, QStringLiteral("Audio stream exceeds the 512 MiB decode limit"), false};
  }
  if (cancelled && cancelled->load()) {
    return {{}, {}, {}, true};
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    const QString detail = QString::fromUtf8(standardError).trimmed();
    return {{}, {},
            detail.isEmpty() ? QStringLiteral("ffmpeg failed to decode the audio file") : detail,
            false};
  }

  const qsizetype sampleCount = pcm.size() / static_cast<qsizetype>(sizeof(qint16));
  if (sampleCount == 0) {
    const QString detail = QString::fromUtf8(standardError).trimmed();
    return {{}, {},
            detail.isEmpty() ? QStringLiteral("ffmpeg produced no audio samples") : detail, false};
  }

  QVector<double> energy(peakCount, 0.0);
  QVector<qsizetype> samplesPerPeak(peakCount, 0);
  for (qsizetype i = 0; i < sampleCount; ++i) {
    const qsizetype byteIndex = i * 2;
    const auto low = static_cast<unsigned char>(pcm.at(byteIndex));
    const auto high = static_cast<unsigned char>(pcm.at(byteIndex + 1));
    const quint16 bits = static_cast<quint16>(
        (static_cast<quint16>(high) << 8U) | static_cast<quint16>(low));
    const qint16 sample = std::bit_cast<qint16>(bits);
    const int bucket = static_cast<int>((i * peakCount) / sampleCount);
    const double value = static_cast<double>(sample) / 32768.0;
    energy[bucket] += value * value;
    ++samplesPerPeak[bucket];
  }

  QVector<float> peaks(peakCount, 0.04f);
  QVector<float> rmsValues(peakCount, 0.0f);
  for (int bucket = 0; bucket < peakCount; ++bucket) {
    if (samplesPerPeak[bucket] == 0) {
      continue;
    }
    const double rms = std::sqrt(energy[bucket] / static_cast<double>(samplesPerPeak[bucket]));
    rmsValues[bucket] = static_cast<float>(std::clamp(rms, 0.0, 1.0));
    peaks[bucket] = static_cast<float>(std::clamp(rms * 1.7, 0.04, 1.0));
  }
  return {peaks, rmsValues, {}, false};
}

} // namespace

PeakData compute(const QString &filePath, int peakCount,
                 std::shared_ptr<const std::atomic_bool> cancelled,
                 const QString &cacheDirectory) {
  const QString normalized = localPath(filePath);
  if (normalized.trimmed().isEmpty()) {
    return {{}, {}, QStringLiteral("Audio file does not exist or is not a regular file"), false};
  }
  const QString cleanPath = QFileInfo(normalized).absoluteFilePath();
  const int safePeakCount = std::clamp(peakCount, 1, kMaximumPeakCount);
  const QFileInfo sourceInfo(cleanPath);
  if (!sourceInfo.exists() || !sourceInfo.isFile()) {
    return {{}, {}, QStringLiteral("Audio file does not exist or is not a regular file"), false};
  }
  if (cancelled && cancelled->load()) {
    return {{}, {}, {}, true};
  }

  const QString cachePath = cacheFilePath(cleanPath, safePeakCount, cacheDirectory);
  const auto cached = loadCachedPeaks(cachePath, sourceInfo, safePeakCount);
  if (!cached.first.isEmpty()) {
    return {cached.first, cached.second, {}, false};
  }

  PeakData decoded = decodePeaks(cleanPath, safePeakCount, cancelled);
  if (decoded.ok() && !(cancelled && cancelled->load())) {
    saveCachedPeaks(cachePath, sourceInfo, decoded.peaks, decoded.rms);
  }
  return decoded;
}

void clearCache(const QString &filePath, const QString &cacheDirectory) {
  const QString normalized = localPath(filePath);
  if (normalized.trimmed().isEmpty()) {
    return;
  }
  const QString directory =
      cacheDirectory.isEmpty() ? defaultCacheDirectory() : cacheDirectory;
  const QString pattern =
      QString::fromLatin1(cacheFileStem(QFileInfo(normalized).absoluteFilePath())) +
      QStringLiteral("-*.bin");
  const QStringList cachedFiles = QDir(directory).entryList({pattern}, QDir::Files);
  for (const QString &fileName : cachedFiles) {
    QFile::remove(QDir(directory).filePath(fileName));
  }
}

} // namespace CommonUi::AudioPeaks
