#include <common-qt/audio_peaks.h>

#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QString writeWaveFile(const QTemporaryDir &directory) {
  constexpr quint32 sampleCount = 4000;
  constexpr quint32 dataBytes = sampleCount * sizeof(qint16);
  QByteArray wave(44, '\0');
  const auto put16 = [&wave](int offset, quint16 value) {
    wave[offset] = static_cast<char>(value & 0xff);
    wave[offset + 1] = static_cast<char>((value >> 8) & 0xff);
  };
  const auto put32 = [&wave](int offset, quint32 value) {
    wave[offset] = static_cast<char>(value & 0xff);
    wave[offset + 1] = static_cast<char>((value >> 8) & 0xff);
    wave[offset + 2] = static_cast<char>((value >> 16) & 0xff);
    wave[offset + 3] = static_cast<char>((value >> 24) & 0xff);
  };
  wave.replace(0, 4, "RIFF");
  put32(4, 36 + dataBytes);
  wave.replace(8, 4, "WAVE");
  wave.replace(12, 4, "fmt ");
  put32(16, 16);
  put16(20, 1);
  put16(22, 1);
  put32(24, 8000);
  put32(28, 16000);
  put16(32, 2);
  put16(34, 16);
  wave.replace(36, 4, "data");
  put32(40, dataBytes);
  wave.reserve(44 + dataBytes);
  for (quint32 sample = 0; sample < sampleCount; ++sample) {
    const qint16 value = (sample / 32) % 2 == 0 ? 12000 : -12000;
    wave.append(static_cast<char>(value & 0xff));
    wave.append(static_cast<char>((static_cast<quint16>(value) >> 8) & 0xff));
  }

  const QString path = directory.filePath(QStringLiteral("peaks.wav"));
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(wave) != wave.size()) {
    return {};
  }
  return path;
}

} // namespace

class AudioPeaksTest : public QObject {
  Q_OBJECT

private slots:
  void cacheSeparatesResolutionsAndClearsAllOfThem();
};

void AudioPeaksTest::cacheSeparatesResolutionsAndClearsAllOfThem() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required to decode the WAV fixture");
  }
  QTemporaryDir sourceDirectory;
  QTemporaryDir cacheDirectory;
  QVERIFY(sourceDirectory.isValid());
  QVERIFY(cacheDirectory.isValid());
  const QString path = writeWaveFile(sourceDirectory);
  QVERIFY(!path.isEmpty());

  const auto small = CommonUi::AudioPeaks::compute(path, 32, {}, cacheDirectory.path());
  const auto large = CommonUi::AudioPeaks::compute(path, 128, {}, cacheDirectory.path());
  QVERIFY2(small.ok(), qPrintable(small.error));
  QVERIFY2(large.ok(), qPrintable(large.error));
  QCOMPARE(small.peaks.size(), 32);
  QCOMPARE(large.peaks.size(), 128);
  QCOMPARE(QDir(cacheDirectory.path()).entryList({QStringLiteral("*.bin")}, QDir::Files).size(),
           2);

  const QStringList cachedFiles =
      QDir(cacheDirectory.path()).entryList({QStringLiteral("*.bin")}, QDir::Files);
  QFile corrupt(QDir(cacheDirectory.path()).filePath(cachedFiles.first()));
  QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(corrupt.write("invalid"), qint64(7));
  corrupt.close();
  QVERIFY(CommonUi::AudioPeaks::compute(path, 32, {}, cacheDirectory.path()).ok());

  CommonUi::AudioPeaks::clearCache(path, cacheDirectory.path());
  QVERIFY(QDir(cacheDirectory.path()).entryList({QStringLiteral("*.bin")}, QDir::Files).isEmpty());
}

QTEST_GUILESS_MAIN(AudioPeaksTest)
#include "audio_peaks_test.moc"
