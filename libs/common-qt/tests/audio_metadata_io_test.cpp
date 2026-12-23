#include <common-qt/audio_metadata_io.h>
#include <common-qt/process_runner.h>

#include <QBuffer>
#include <QCryptographicHash>
#include <QFile>
#include <QImage>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QByteArray makePngBytes(const QColor &color, int width, int height) {
  QImage img(width, height, QImage::Format_RGB32);
  img.fill(color);
  QByteArray bytes;
  QBuffer buf(&bytes);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "PNG");
  return bytes;
}

QByteArray makeJpgBytes(const QColor &color, int width, int height) {
  QImage img(width, height, QImage::Format_RGB32);
  img.fill(color);
  QByteArray bytes;
  QBuffer buf(&bytes);
  buf.open(QIODevice::WriteOnly);
  img.save(&buf, "JPEG");
  return bytes;
}

bool createSilentFlac(const QString &path) {
  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    return false;
  }
  const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
      ffmpeg,
      {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
       QStringLiteral("anullsrc=r=44100:cl=stereo"), QStringLiteral("-t"), QStringLiteral("0.1"),
       QStringLiteral("-c:a"), QStringLiteral("flac"), path},
      10000);
  return res.succeeded();
}

} // namespace

class AudioMetadataIoTest : public QObject {
  Q_OBJECT

private slots:
  void preservesMultivaluedCustomUnicodeAndMultiPicturesInFlac();
  void preservesBackCoverWhenReplacingOrRemovingFrontCover();
  void reportsWriteFailureAndUnsupportedCrossFormatFields();
  void writeStrippedAndVerifySkipsEmptyAndStripsInvalidatedTags();
};

void AudioMetadataIoTest::preservesMultivaluedCustomUnicodeAndMultiPicturesInFlac() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg required for FLAC fixture creation");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString flacPath = dir.filePath(QStringLiteral("sample.flac"));
  QVERIFY(createSilentFlac(flacPath));

  CommonUi::AudioMetadata meta;
  meta.setTitle(QStringLiteral("東京夜景 — Live"));
  meta.setValues(QStringLiteral("ARTIST"),
                 {QStringLiteral("First Artist"), QStringLiteral("Second Artist")});
  meta.setAlbum(QStringLiteral("Album Name"));
  meta.setDate(QStringLiteral("2023-11-04"));
  meta.setTrackNumber(3);
  meta.setValues(QStringLiteral("MUSICBRAINZ_TRACKID"), {QStringLiteral("mbid-1234")});
  meta.setValues(QStringLiteral("CUSTOM_MOOD"),
                 {QStringLiteral("Ambient"), QStringLiteral("Nocturnal")});
  meta.setValues(QStringLiteral("CUSTOM_RAW"),
                 {QStringLiteral("  preserve spacing  ")});

  CommonUi::EmbeddedPicture front;
  front.data = makePngBytes(Qt::red, 24, 24);
  front.mimeType = QStringLiteral("image/png");
  front.description = QStringLiteral("Front Sleeve");
  front.type = CommonUi::EmbeddedPicture::kTypeFrontCover;
  front.width = 24;
  front.height = 24;
  front.colorDepth = 24;

  CommonUi::EmbeddedPicture back;
  back.data = makeJpgBytes(Qt::green, 32, 20);
  back.mimeType = QStringLiteral("image/jpeg");
  back.description = QStringLiteral("Back Booklet");
  back.type = CommonUi::EmbeddedPicture::kTypeBackCover;
  back.width = 32;
  back.height = 20;
  back.colorDepth = 24;

  meta.pictures = {front, back};

  const CommonUi::AudioMetadataWriteResult writeRes =
      CommonUi::AudioMetadataIo::write(flacPath, meta, /*atomic=*/true, /*preserveMtime=*/false);
  QVERIFY2(writeRes.ok, qPrintable(writeRes.error));
  QVERIFY(writeRes.unsupportedFields.isEmpty());

  const CommonUi::AudioMetadataVerification ver =
      CommonUi::AudioMetadataIo::verify(flacPath, meta);
  QVERIFY2(ver.ok, qPrintable(ver.mismatches.join(QStringLiteral("; "))));

  bool readOk = false;
  const CommonUi::AudioMetadata readBack = CommonUi::AudioMetadataIo::read(flacPath, &readOk);
  QVERIFY(readOk);
  QCOMPARE(readBack.title(), meta.title());
  QCOMPARE(readBack.artists(), meta.artists());
  QCOMPARE(readBack.date(), QStringLiteral("2023-11-04"));
  QCOMPARE(readBack.value(QStringLiteral("MUSICBRAINZ_TRACKID")), QStringLiteral("mbid-1234"));
  QCOMPARE(readBack.values(QStringLiteral("CUSTOM_MOOD")),
           QStringList({QStringLiteral("Ambient"), QStringLiteral("Nocturnal")}));
  QCOMPARE(readBack.values(QStringLiteral("CUSTOM_RAW")),
           QStringList({QStringLiteral("  preserve spacing  ")}));
  QCOMPARE(readBack.pictures.size(), 2);
  QCOMPARE(QCryptographicHash::hash(readBack.pictures.at(0).data, QCryptographicHash::Sha256),
           QCryptographicHash::hash(front.data, QCryptographicHash::Sha256));
  QCOMPARE(QCryptographicHash::hash(readBack.pictures.at(1).data, QCryptographicHash::Sha256),
           QCryptographicHash::hash(back.data, QCryptographicHash::Sha256));
  QCOMPARE(readBack.pictures.at(0).type, CommonUi::EmbeddedPicture::kTypeFrontCover);
  QCOMPARE(readBack.pictures.at(1).type, CommonUi::EmbeddedPicture::kTypeBackCover);
  QCOMPARE(readBack.pictures.at(0).description, QStringLiteral("Front Sleeve"));
  QCOMPARE(readBack.pictures.at(1).description, QStringLiteral("Back Booklet"));
  QCOMPARE(readBack.pictures.at(1).width, 32);
  QCOMPARE(readBack.pictures.at(1).height, 20);

  QFile existing(flacPath);
  QVERIFY(existing.open(QIODevice::ReadOnly));
  const QByteArray originalBytes = existing.readAll();
  existing.close();
  CommonUi::AudioMetadata withEmptyValue = meta;
  withEmptyValue.setValues(QStringLiteral("CUSTOM_EMPTY"), {QString(), QStringLiteral("value")});
  const CommonUi::AudioMetadataWriteResult emptyWrite =
      CommonUi::AudioMetadataIo::write(flacPath, withEmptyValue, true, false);
  QVERIFY(!emptyWrite.ok);
  QVERIFY(emptyWrite.unsupportedFields.contains(QStringLiteral("CUSTOM_EMPTY")));
  QVERIFY(existing.open(QIODevice::ReadOnly));
  QCOMPARE(existing.readAll(), originalBytes);
}

void AudioMetadataIoTest::preservesBackCoverWhenReplacingOrRemovingFrontCover() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg required for FLAC fixture creation");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString flacPath = dir.filePath(QStringLiteral("covers.flac"));
  QVERIFY(createSilentFlac(flacPath));

  const QByteArray front1 = makePngBytes(Qt::red, 16, 16);
  const QByteArray back1 = makePngBytes(Qt::blue, 18, 18);
  const QByteArray front2 = makeJpgBytes(Qt::yellow, 20, 20);

  CommonUi::AudioMetadata meta;
  meta.setTitle(QStringLiteral("Preserved Title"));
  meta.setValues(QStringLiteral("CUSTOM_KEEP"), {QStringLiteral("Untouched")});
  meta.pictures = {
      CommonUi::EmbeddedPicture::frontCover(front1, QStringLiteral("image/png"),
                                            QStringLiteral("OrigFront")),
      CommonUi::EmbeddedPicture{back1, QStringLiteral("image/png"), QStringLiteral("Back"),
                                CommonUi::EmbeddedPicture::kTypeBackCover, 18, 18, 24, 0},
  };
  QVERIFY(CommonUi::AudioMetadataIo::write(flacPath, meta, true, false).ok);

  QString err;
  QVERIFY2(CommonUi::AudioMetadataIo::replaceFrontCover(
               flacPath, front2, QStringLiteral("image/jpeg"), QStringLiteral("NewFront"), false,
               &err),
           qPrintable(err));

  bool ok = false;
  CommonUi::AudioMetadata afterReplace = CommonUi::AudioMetadataIo::read(flacPath, &ok);
  QVERIFY(ok);
  QCOMPARE(afterReplace.value(QStringLiteral("CUSTOM_KEEP")), QStringLiteral("Untouched"));
  QCOMPARE(afterReplace.pictures.size(), 2);
  QCOMPARE(afterReplace.pictures.at(0).data, front2);
  QCOMPARE(afterReplace.pictures.at(1).data, back1);
  QCOMPARE(afterReplace.pictures.at(1).type, CommonUi::EmbeddedPicture::kTypeBackCover);

  QVERIFY(CommonUi::AudioMetadataIo::removeFrontCover(flacPath, false, &err));
  CommonUi::AudioMetadata afterRemoveFront = CommonUi::AudioMetadataIo::read(flacPath, &ok);
  QVERIFY(ok);
  QCOMPARE(afterRemoveFront.pictures.size(), 1);
  QCOMPARE(afterRemoveFront.pictures.at(0).data, back1);
  QCOMPARE(afterRemoveFront.pictures.at(0).type, CommonUi::EmbeddedPicture::kTypeBackCover);

  QVERIFY(CommonUi::AudioMetadataIo::removeAllPictures(flacPath, false, &err));
  QVERIFY(CommonUi::AudioMetadataIo::readPictures(flacPath, &ok).isEmpty());
}

void AudioMetadataIoTest::reportsWriteFailureAndUnsupportedCrossFormatFields() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  CommonUi::AudioMetadata meta;
  meta.setTitle(QStringLiteral("Song"));
  const CommonUi::AudioMetadataWriteResult missing =
      CommonUi::AudioMetadataIo::write(dir.filePath(QStringLiteral("missing.flac")), meta);
  QVERIFY(!missing.ok);
  QVERIFY(!missing.error.isEmpty());

  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg required for MP4 cross-format fixture");
  }
  const QString m4aPath = dir.filePath(QStringLiteral("track.m4a"));
  const CommonUi::ProcessResult res = CommonUi::ProcessRunner::runSync(
      QStandardPaths::findExecutable(QStringLiteral("ffmpeg")),
      {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"), QStringLiteral("-i"),
       QStringLiteral("anullsrc=r=44100:cl=stereo"), QStringLiteral("-t"), QStringLiteral("0.1"),
       QStringLiteral("-c:a"), QStringLiteral("aac"), m4aPath},
      10000);
  QVERIFY(res.succeeded());

  CommonUi::EmbeddedPicture back;
  back.data = makePngBytes(Qt::cyan, 16, 16);
  back.mimeType = QStringLiteral("image/png");
  back.description = QStringLiteral("Booklet Note");
  back.type = CommonUi::EmbeddedPicture::kTypeBackCover;
  meta.pictures = {back};

  QFile originalM4a(m4aPath);
  QVERIFY(originalM4a.open(QIODevice::ReadOnly));
  const QByteArray originalBytes = originalM4a.readAll();
  originalM4a.close();
  const CommonUi::AudioMetadataWriteResult atomicWrite =
      CommonUi::AudioMetadataIo::write(m4aPath, meta, true, false);
  QVERIFY(!atomicWrite.ok);
  QVERIFY(atomicWrite.unsupportedFields.contains(QStringLiteral("PICTURE_TYPE")));
  QVERIFY(atomicWrite.unsupportedFields.contains(QStringLiteral("PICTURE_DESCRIPTION")));
  QFile unchangedM4a(m4aPath);
  QVERIFY(unchangedM4a.open(QIODevice::ReadOnly));
  QCOMPARE(unchangedM4a.readAll(), originalBytes);
  unchangedM4a.close();

  const CommonUi::AudioMetadataWriteResult m4aWrite =
      CommonUi::AudioMetadataIo::write(m4aPath, meta, false, false);
  QVERIFY2(m4aWrite.ok, qPrintable(m4aWrite.error));
  QVERIFY(m4aWrite.unsupportedFields.contains(QStringLiteral("PICTURE_TYPE")));
  QVERIFY(m4aWrite.unsupportedFields.contains(QStringLiteral("PICTURE_DESCRIPTION")));

  const CommonUi::AudioMetadataWriteVerification m4aCheck =
      CommonUi::AudioMetadataIo::writeStrippedAndVerify(m4aPath, meta);
  QVERIFY(m4aCheck.ok());
  QVERIFY(!m4aCheck.allMetadataWritten());
  QVERIFY(m4aCheck.write.unsupportedFields.contains(QStringLiteral("PICTURE_TYPE")));
  QVERIFY(!m4aCheck.verification.warnings.isEmpty());
}

void AudioMetadataIoTest::writeStrippedAndVerifySkipsEmptyAndStripsInvalidatedTags() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg required for FLAC fixture creation");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString flacPath = dir.filePath(QStringLiteral("staged.flac"));
  QVERIFY(createSilentFlac(flacPath));

  CommonUi::AudioMetadata meta;
  meta.setTitle(QStringLiteral("Edited Song"));
  meta.setValues(QStringLiteral("REPLAYGAIN_TRACK_GAIN"), {QStringLiteral("-4.0 dB")});
  meta.setValues(QStringLiteral("CUSTOM_KEEP"), {QStringLiteral("Value")});
  const CommonUi::AudioMetadataWriteVerification written =
      CommonUi::AudioMetadataIo::writeStrippedAndVerify(flacPath, meta);
  QVERIFY2(written.ok(), qPrintable(written.write.error));
  QVERIFY(written.allMetadataWritten());

  bool readOk = false;
  const CommonUi::AudioMetadata readBack = CommonUi::AudioMetadataIo::read(flacPath, &readOk);
  QVERIFY(readOk);
  QCOMPARE(readBack.title(), QStringLiteral("Edited Song"));
  QCOMPARE(readBack.value(QStringLiteral("CUSTOM_KEEP")), QStringLiteral("Value"));
  QVERIFY(!readBack.properties.contains(QStringLiteral("REPLAYGAIN_TRACK_GAIN")));

  QFile staged(flacPath);
  QVERIFY(staged.open(QIODevice::ReadOnly));
  const QByteArray bytesBeforeEmptyWrite = staged.readAll();
  staged.close();

  CommonUi::AudioMetadata onlyInvalidated;
  onlyInvalidated.setValues(QStringLiteral("REPLAYGAIN_TRACK_GAIN"),
                            {QStringLiteral("-1.0 dB")});
  const CommonUi::AudioMetadataWriteVerification skipped =
      CommonUi::AudioMetadataIo::writeStrippedAndVerify(flacPath, onlyInvalidated);
  QVERIFY(skipped.ok());
  QVERIFY(skipped.allMetadataWritten());
  QVERIFY(staged.open(QIODevice::ReadOnly));
  QCOMPARE(staged.readAll(), bytesBeforeEmptyWrite);
}

QTEST_MAIN(AudioMetadataIoTest)
#include "audio_metadata_io_test.moc"
