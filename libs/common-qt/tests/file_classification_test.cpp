#include <common-qt/file_classification.h>

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class FileClassificationTest final : public QObject {
  Q_OBJECT

private slots:
  void extensionListsAreCaseInsensitive();
  void ambiguousExtensionsUseFileContents();
};

void FileClassificationTest::extensionListsAreCaseInsensitive() {
  using CommonUi::FileClassification::isAudioExtension;
  using CommonUi::FileClassification::isVideoExtension;
  using CommonUi::FileClassification::sharesVideoAndTextExtension;

  QVERIFY(isVideoExtension(QStringLiteral("MP4")));
  QVERIFY(isVideoExtension(QStringLiteral("mTs")));
  QVERIFY(!isVideoExtension(QStringLiteral("tsx")));
  QVERIFY(isAudioExtension(QStringLiteral("WAVE")));
  QVERIFY(!isAudioExtension(QStringLiteral("mp4")));
  QVERIFY(sharesVideoAndTextExtension(QStringLiteral("TS")));
  QVERIFY(sharesVideoAndTextExtension(QStringLiteral("mts")));
  QVERIFY(!sharesVideoAndTextExtension(QStringLiteral("m2ts")));
}

void FileClassificationTest::ambiguousExtensionsUseFileContents() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());

  const QString sourcePath = directory.filePath(QStringLiteral("module.ts"));
  QFile source(sourcePath);
  QVERIFY(source.open(QIODevice::WriteOnly));
  QVERIFY(source.write("interface Point { x: number; }\n") > 0);
  source.close();
  QVERIFY(CommonUi::FileClassification::isTextFile(sourcePath));

  const QString emptyPath = directory.filePath(QStringLiteral("empty.mts"));
  QFile empty(emptyPath);
  QVERIFY(empty.open(QIODevice::WriteOnly));
  empty.close();
  QVERIFY(CommonUi::FileClassification::isTextFile(emptyPath));

  QByteArray transportStream(188 * 5, '\0');
  for (int packet = 0; packet < 5; ++packet) {
    transportStream[packet * 188] = '\x47';
  }
  const QString videoPath = directory.filePath(QStringLiteral("clip.mts"));
  QFile video(videoPath);
  QVERIFY(video.open(QIODevice::WriteOnly));
  QCOMPARE(video.write(transportStream),
           static_cast<qint64>(transportStream.size()));
  video.close();
  QVERIFY(!CommonUi::FileClassification::isTextFile(videoPath));

  QVERIFY(!CommonUi::FileClassification::isTextFile(
      directory.filePath(QStringLiteral("missing.ts"))));
}

QTEST_MAIN(FileClassificationTest)
#include "file_classification_test.moc"
