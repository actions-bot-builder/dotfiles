#include <common-qt/audio_format_info.h>
#include <common-qt/audio_metadata.h>
#include <common-qt/file_mtime_guard.h>

#include <QFile>
#include <QImage>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <cstring>

class AudioFormatTest : public QObject {
  Q_OBJECT

private slots:
  void parsesFfprobeFlacAndFloatStreams();
  void buildsExplicitCodecArgsForFlacAndWav();
  void metadataModelPreservesMultivaluesDatesAndPictures();
  void atomicRewritePreservesMtimeAndRollsBackOnFailure();
};

void AudioFormatTest::parsesFfprobeFlacAndFloatStreams() {
  const QByteArray flac24Json = R"({
    "streams": [{
      "codec_type": "audio",
      "codec_name": "flac",
      "sample_fmt": "s32",
      "sample_rate": "96000",
      "channels": 6,
      "channel_layout": "5.1",
      "bits_per_sample": 0,
      "bits_per_raw_sample": "24",
      "duration_ts": 288000,
      "time_base": "1/96000"
    }]
  })";
  const CommonUi::AudioFormatInfo flac24 = CommonUi::AudioFormat::parseFfprobeJson(flac24Json);
  QVERIFY(flac24.isValid());
  QVERIFY(flac24.isLossless());
  QVERIFY(!flac24.isFloat);
  QCOMPARE(flac24.codec, QStringLiteral("flac"));
  QCOMPARE(flac24.sampleRate, 96000);
  QCOMPARE(flac24.channels, 6);
  QCOMPARE(flac24.channelLayout, QStringLiteral("5.1"));
  QCOMPARE(flac24.bitsPerSample, 24);
  QCOMPARE(flac24.totalSamples, qint64(288000));

  const QByteArray floatWavJson = R"({
    "streams": [{
      "codec_type": "audio",
      "codec_name": "pcm_f32le",
      "sample_fmt": "flt",
      "sample_rate": "44100",
      "channels": 1,
      "duration": "2.0"
    }]
  })";
  const CommonUi::AudioFormatInfo fwav = CommonUi::AudioFormat::parseFfprobeJson(floatWavJson);
  QVERIFY(fwav.isValid());
  QVERIFY(fwav.isLossless());
  QVERIFY(fwav.isFloat);
  QCOMPARE(fwav.bitsPerSample, 32);
  QCOMPARE(fwav.channelLayout, QStringLiteral("mono"));
  QCOMPARE(fwav.totalSamples, qint64(88200));

  const QByteArray compressedJson = R"({
    "streams": [{
      "codec_type": "audio",
      "codec_name": "mp3",
      "sample_fmt": "fltp",
      "sample_rate": "44100",
      "channels": 2,
      "duration_ts": 1411200,
      "time_base": "1/14112000"
    }]
  })";
  const CommonUi::AudioFormatInfo compressed =
      CommonUi::AudioFormat::parseFfprobeJson(compressedJson);
  QCOMPARE(compressed.totalSamples, qint64(4410));
}

void AudioFormatTest::buildsExplicitCodecArgsForFlacAndWav() {
  CommonUi::AudioEncodeOptions opts24;
  opts24.bitsPerSample = 24;
  opts24.flacCompressionLevel = 8;
  const QStringList flac24 =
      CommonUi::AudioFormat::ffmpegCodecArgs(QStringLiteral("/tmp/out.flac"), opts24);
  QVERIFY(flac24.contains(QStringLiteral("flac")));
  QVERIFY(flac24.contains(QStringLiteral("s32")));
  QVERIFY(flac24.contains(QStringLiteral("24")));
  QVERIFY(flac24.contains(QStringLiteral("8")));

  CommonUi::AudioEncodeOptions opts16;
  opts16.bitsPerSample = 16;
  opts16.flacCompressionLevel = 0;
  const QStringList flac16 =
      CommonUi::AudioFormat::ffmpegCodecArgs(QStringLiteral("/tmp/out.flac"), opts16);
  QVERIFY(flac16.contains(QStringLiteral("s16")));
  QVERIFY(flac16.contains(QStringLiteral("16")));
  QVERIFY(flac16.contains(QStringLiteral("0")));

  CommonUi::AudioEncodeOptions optsFloat;
  optsFloat.floatOutput = true;
  const QStringList wavFloat =
      CommonUi::AudioFormat::ffmpegCodecArgs(QStringLiteral("/tmp/out.wav"), optsFloat);
  QVERIFY(wavFloat.contains(QStringLiteral("pcm_f32le")));
}

void AudioFormatTest::metadataModelPreservesMultivaluesDatesAndPictures() {
  CommonUi::AudioMetadata meta;
  meta.setValues(QStringLiteral("ARTIST"),
                 {QStringLiteral("Artist One"), QStringLiteral("Artist Two")});
  meta.setDate(QStringLiteral("2024-05-12"));
  meta.setYear(2024);
  QCOMPARE(meta.date(), QStringLiteral("2024-05-12"));
  QCOMPARE(meta.artists(),
           QStringList({QStringLiteral("Artist One"), QStringLiteral("Artist Two")}));

  meta.setValues(QStringLiteral("REPLAYGAIN_TRACK_GAIN"), {QStringLiteral("-4.2 dB")});
  meta.setValues(QStringLiteral("REPLAYGAIN_ALBUM_GAIN"), {QStringLiteral("-3.1 dB")});
  meta.setValues(QStringLiteral("CUSTOM_TAG"), {QStringLiteral("KeepMe")});
  meta.stripInvalidatedAudioTags(/*keepAlbumReplayGain=*/true);
  QVERIFY(meta.values(QStringLiteral("REPLAYGAIN_TRACK_GAIN")).isEmpty());
  QCOMPARE(meta.value(QStringLiteral("REPLAYGAIN_ALBUM_GAIN")), QStringLiteral("-3.1 dB"));
  QCOMPARE(meta.value(QStringLiteral("CUSTOM_TAG")), QStringLiteral("KeepMe"));

  QImage img1(16, 16, QImage::Format_RGB32);
  img1.fill(Qt::red);
  QByteArray png1;
  {
    QBuffer buf(&png1);
    buf.open(QIODevice::WriteOnly);
    QVERIFY(img1.save(&buf, "PNG"));
  }
  QImage img2(20, 20, QImage::Format_RGB32);
  img2.fill(Qt::blue);
  QByteArray png2;
  {
    QBuffer buf(&png2);
    buf.open(QIODevice::WriteOnly);
    QVERIFY(img2.save(&buf, "PNG"));
  }

  CommonUi::EmbeddedPicture front =
      CommonUi::EmbeddedPicture::frontCover(png1, QStringLiteral("image/png"), QStringLiteral("F"));
  CommonUi::EmbeddedPicture back;
  back.data = png2;
  back.mimeType = QStringLiteral("image/png");
  back.description = QStringLiteral("Back sleeve");
  back.type = CommonUi::EmbeddedPicture::kTypeBackCover;
  meta.pictures = {front, back};

  QImage img3(12, 12, QImage::Format_RGB32);
  img3.fill(Qt::green);
  QByteArray png3;
  {
    QBuffer buf(&png3);
    buf.open(QIODevice::WriteOnly);
    QVERIFY(img3.save(&buf, "PNG"));
  }
  meta.replaceFrontCover(
      CommonUi::EmbeddedPicture::frontCover(png3, QStringLiteral("image/png"), QStringLiteral("New")));
  QCOMPARE(meta.pictures.size(), 2);
  QCOMPARE(meta.pictures.at(0).data, png3);
  QCOMPARE(meta.pictures.at(1).data, png2);
  QCOMPARE(meta.pictures.at(1).type, CommonUi::EmbeddedPicture::kTypeBackCover);

  meta.removeFrontCover();
  QCOMPARE(meta.pictures.size(), 1);
  QCOMPARE(meta.pictures.at(0).data, png2);

  meta.pictures[0].type = CommonUi::EmbeddedPicture::kTypeOther;
  meta.removeFrontCover();
  QCOMPARE(meta.pictures.size(), 1);
  QCOMPARE(meta.pictures.first().data, png2);
}

void AudioFormatTest::atomicRewritePreservesMtimeAndRollsBackOnFailure() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("file.bin"));
  {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    QCOMPARE(f.write("ORIGINAL"), qint64(8));
  }
  const QDateTime oldTime = QDateTime::fromSecsSinceEpoch(1577836800);
  QVERIFY(CommonUi::PathUtils::setFileModificationTime(path, oldTime));

  QString error;
  QVERIFY(!CommonUi::AudioMetadataUtils::atomicRewriteFile(
      path,
      [](const QString &tempPath, QString *err) {
        QFile t(tempPath);
        if (t.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
          t.write("CORRUPT");
        }
        if (err) {
          *err = QStringLiteral("simulated failure");
        }
        return false;
      },
      true, &error));
  QVERIFY(!error.isEmpty());
  {
    QFile f(path);
    QVERIFY(f.open(QIODevice::ReadOnly));
    QCOMPARE(f.readAll(), QByteArray("ORIGINAL"));
  }

  QVERIFY(CommonUi::AudioMetadataUtils::atomicRewriteFile(
      path,
      [](const QString &tempPath, QString *) {
        QFile t(tempPath);
        return t.open(QIODevice::WriteOnly | QIODevice::Truncate) && t.write("UPDATED") == 7;
      },
      true, &error));
  QFileInfo fi(path);
  fi.refresh();
  QVERIFY(qAbs(fi.lastModified().toSecsSinceEpoch() - oldTime.toSecsSinceEpoch()) <= 1);
}

QTEST_MAIN(AudioFormatTest)
#include "audio_format_test.moc"
