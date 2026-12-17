#include <common-qt/audio_peaks.h>

#include <QDataStream>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <cmath>
#include <memory>

namespace {

// Minimal 16-bit mono PCM WAV so the test does not need a bundled fixture.
QByteArray wavBytes(int sampleRate, int frames, double amplitude) {
  const int dataBytes = frames * static_cast<int>(sizeof(qint16));
  QByteArray out;
  QDataStream stream(&out, QIODevice::WriteOnly);
  stream.setByteOrder(QDataStream::LittleEndian);
  stream.writeRawData("RIFF", 4);
  stream << static_cast<quint32>(36 + dataBytes);
  stream.writeRawData("WAVEfmt ", 8);
  stream << static_cast<quint32>(16) << static_cast<quint16>(1)
         << static_cast<quint16>(1) << static_cast<quint32>(sampleRate)
         << static_cast<quint32>(sampleRate * 2) << static_cast<quint16>(2)
         << static_cast<quint16>(16);
  stream.writeRawData("data", 4);
  stream << static_cast<quint32>(dataBytes);
  for (int i = 0; i < frames; ++i) {
    const double phase = 2.0 * M_PI * 440.0 * i / sampleRate;
    const qint16 sample =
        static_cast<qint16>(std::lround(std::sin(phase) * amplitude * 32767.0));
    stream << sample;
  }
  return out;
}

QString writeWav(const QString &directory, const QString &name, double amplitude) {
  const QString path = QDir(directory).filePath(name);
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    return {};
  }
  const QByteArray bytes = wavBytes(8000, 8000, amplitude);
  if (file.write(bytes) != bytes.size()) {
    return {};
  }
  return path;
}

} // namespace

class AudioPeaksTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase() {
    QVERIFY(m_dir.isValid());
    if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
      QSKIP("ffmpeg is not installed");
    }
  }

  void missingFileReportsAnError() {
    const CommonUi::AudioPeaks::PeakData data =
        CommonUi::AudioPeaks::compute(m_dir.filePath(QStringLiteral("missing.wav")), 64,
                                      {}, m_dir.filePath(QStringLiteral("cache")));
    QVERIFY(!data.ok());
    QVERIFY(!data.error.isEmpty());
    QVERIFY(data.peaks.isEmpty());
  }

  void decodesAndCachesPeaksAndRms() {
    const QString wav = writeWav(m_dir.path(), QStringLiteral("tone.wav"), 0.5);
    QVERIFY(!wav.isEmpty());
    const QString cache = m_dir.filePath(QStringLiteral("cache"));

    const CommonUi::AudioPeaks::PeakData first =
        CommonUi::AudioPeaks::compute(wav, 64, {}, cache);
    QVERIFY2(first.ok(), qPrintable(first.error));
    QCOMPARE(first.peaks.size(), 64);
    QCOMPARE(first.rms.size(), 64);
    for (const float peak : first.peaks) {
      QVERIFY(peak >= 0.04f && peak <= 1.0f);
    }
    for (const float rms : first.rms) {
      QVERIFY(rms >= 0.0f && rms <= 1.0f);
    }
    // A 440 Hz tone at half scale fills the buckets with real energy.
    QVERIFY(*std::max_element(first.peaks.constBegin(), first.peaks.constEnd()) > 0.2f);

    const QStringList cachedFiles = QDir(cache).entryList(QDir::Files);
    QCOMPARE(cachedFiles.size(), 1);

    // The second call comes from the cache and produces identical columns.
    const CommonUi::AudioPeaks::PeakData second =
        CommonUi::AudioPeaks::compute(wav, 64, {}, cache);
    QCOMPARE(second.peaks, first.peaks);
    QCOMPARE(second.rms, first.rms);

    CommonUi::AudioPeaks::clearCache(wav, cache);
    QCOMPARE(QDir(cache).entryList(QDir::Files).size(), 0);
  }

  void corruptedCacheIsIgnoredAndRebuilt() {
    const QString wav = writeWav(m_dir.path(), QStringLiteral("corrupt.wav"), 0.25);
    QVERIFY(!wav.isEmpty());
    const QString cache = m_dir.filePath(QStringLiteral("cache"));
    QVERIFY(CommonUi::AudioPeaks::compute(wav, 32, {}, cache).ok());

    const QStringList files = QDir(cache).entryList(QDir::Files);
    QCOMPARE(files.size(), 1);
    QFile cached(QDir(cache).filePath(files.first()));
    QVERIFY(cached.open(QIODevice::WriteOnly | QIODevice::Truncate));
    cached.write("not a peak cache");
    cached.close();

    const CommonUi::AudioPeaks::PeakData data =
        CommonUi::AudioPeaks::compute(wav, 32, {}, cache);
    QVERIFY2(data.ok(), qPrintable(data.error));
    QCOMPARE(data.peaks.size(), 32);
  }

  void cancellationReturnsNoColumns() {
    const QString wav = writeWav(m_dir.path(), QStringLiteral("cancel.wav"), 0.5);
    QVERIFY(!wav.isEmpty());
    const auto cancelled = std::make_shared<std::atomic_bool>(true);
    const CommonUi::AudioPeaks::PeakData data =
        CommonUi::AudioPeaks::compute(wav, 32, cancelled,
                                      m_dir.filePath(QStringLiteral("cache")));
    QVERIFY(data.cancelled);
    QVERIFY(data.peaks.isEmpty());
    QVERIFY(data.error.isEmpty());
  }

  void peakCountIsClamped() {
    const QString wav = writeWav(m_dir.path(), QStringLiteral("clamp.wav"), 0.5);
    QVERIFY(!wav.isEmpty());
    const CommonUi::AudioPeaks::PeakData data =
        CommonUi::AudioPeaks::compute(wav, 0, {}, m_dir.filePath(QStringLiteral("cache")));
    QVERIFY2(data.ok(), qPrintable(data.error));
    QCOMPARE(data.peaks.size(), 1);
  }

private:
  QTemporaryDir m_dir;
};

QTEST_MAIN(AudioPeaksTest)

#include "tst_audio_peaks.moc"
