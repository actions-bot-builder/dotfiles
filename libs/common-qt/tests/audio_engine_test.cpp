#include <common-qt/audio_engine.h>

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace {

QString writeWaveFile(const QTemporaryDir &directory) {
  constexpr quint32 dataBytes = 16000;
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
  wave.append(QByteArray(static_cast<qsizetype>(dataBytes), '\0'));

  const QString path = directory.filePath(QStringLiteral("active.wav"));
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(wave) != wave.size()) {
    return {};
  }
  return path;
}

} // namespace

class AudioEngineTest : public QObject {
  Q_OBJECT

private slots:
  void destroysEnginesWhileMpvIsLoading();
};

void AudioEngineTest::destroysEnginesWhileMpvIsLoading() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString path = writeWaveFile(directory);
  QVERIFY(!path.isEmpty());

  for (int iteration = 0; iteration < 8; ++iteration) {
    auto engine = std::make_unique<CommonUi::AudioEngine>();
    QVERIFY(engine->loadFile(path, CommonUi::StartMode::Play));
    engine.reset();
    QCoreApplication::processEvents();
  }
}

QTEST_GUILESS_MAIN(AudioEngineTest)
#include "audio_engine_test.moc"
