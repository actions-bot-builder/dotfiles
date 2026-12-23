#include "../NativeAudioMetadata.h"

#include <QBuffer>
#include <QFile>
#include <QImage>
#include <QJSEngine>
#include <QProcess>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QByteArray pngBytes(const QColor &color, int width, int height) {
    QImage image(width, height, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
        return {};
    }
    return bytes;
}

bool createSilentFlac(const QString &path) {
    const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (ffmpeg.isEmpty()) {
        return false;
    }

    QProcess process;
    process.start(ffmpeg, {QStringLiteral("-y"), QStringLiteral("-f"),
                           QStringLiteral("lavfi"), QStringLiteral("-i"),
                           QStringLiteral("anullsrc=r=44100:cl=stereo"),
                           QStringLiteral("-t"), QStringLiteral("0.15"),
                           QStringLiteral("-c:a"), QStringLiteral("flac"), path});
    return process.waitForStarted(3000) && process.waitForFinished(10000) &&
           process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
}

bool writeBytes(const QString &path, const QByteArray &bytes) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(bytes) == bytes.size();
}

QByteArray readBytes(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return file.readAll();
}

QVariantMap pictureMap(const QByteArray &data, const QString &description, int type) {
    return {{QStringLiteral("dataBase64"), QString::fromLatin1(data.toBase64())},
            {QStringLiteral("mimeType"), QStringLiteral("image/png")},
            {QStringLiteral("description"), description},
            {QStringLiteral("type"), type}};
}

QVariantMap metadataMap(const QByteArray &front, const QByteArray &back) {
    return {{QStringLiteral("properties"),
             QVariantMap{{QStringLiteral("TITLE"), QStringLiteral("東京夜景 — Live")},
                         {QStringLiteral("ARTIST"),
                          QStringList{QStringLiteral("Artist One"), QStringLiteral("Artist Two")}},
                         {QStringLiteral("ALBUM"), QStringLiteral("Night Train")},
                         {QStringLiteral("DATE"), QStringLiteral("2024-05-12")},
                         {QStringLiteral("CUSTOM_MOOD"),
                          QStringList{QStringLiteral("Ambient"), QStringLiteral("Nocturnal")}}}},
            {QStringLiteral("pictures"),
             QVariantList{pictureMap(front, QStringLiteral("Front Sleeve"),
                                     CommonUi::EmbeddedPicture::kTypeFrontCover),
                          pictureMap(back, QStringLiteral("Back Booklet"),
                                     CommonUi::EmbeddedPicture::kTypeBackCover)}},
            {QStringLiteral("sourceContainer"), QStringLiteral("FLAC")}};
}

QVariantMap signalResult(const QSignalSpy &spy, int index, int requestId,
                         const QString &operation) {
    const QList<QVariant> arguments = spy.at(index);
    if (arguments.at(0).toInt() != requestId || arguments.at(1).toString() != operation) {
        return {};
    }
    return arguments.at(2).toMap();
}

class TestFileWriter : public QObject {
    Q_OBJECT

public:
    Q_INVOKABLE bool writeBase64(const QString &path, const QString &data) const {
        return writeBytes(path, QByteArray::fromBase64(data.toLatin1()));
    }
};

} // namespace

class NativeAudioMetadataTest : public QObject {
    Q_OBJECT

private slots:
    void mapsTheMetadataAndPictureValueContracts();
    void imageHelpersDetectDimensionsAndReturnQmlSafeThumbnails();
    void asyncFileOperationsPreserveTagsArtworkAndAtomicWrites();
    void asyncFileOperationsReportMissingFilesAndUnsupportedFields();
    void atomicRewriteCallbackRollsBackRejectedMutations();
};

void NativeAudioMetadataTest::mapsTheMetadataAndPictureValueContracts() {
    NativeAudioMetadata metadata;
    const QByteArray front = pngBytes(Qt::red, 20, 20);
    const QByteArray back = pngBytes(Qt::blue, 28, 16);
    metadata.setMetadata(metadataMap(front, back));

    QCOMPARE(metadata.title(), QStringLiteral("東京夜景 — Live"));
    QCOMPARE(metadata.artists(), QStringList({QStringLiteral("Artist One"),
                                               QStringLiteral("Artist Two")}));
    QCOMPARE(metadata.value(QStringLiteral("custom_mood")), QStringLiteral("Ambient"));
    QCOMPARE(metadata.album(), QStringLiteral("Night Train"));
    // A supplied map keeps its container verbatim; only a file read lowercases it.
    QCOMPARE(metadata.sourceContainer(), QStringLiteral("FLAC"));
    QVERIFY(!metadata.isEmpty());

    metadata.setYear(2025);
    QCOMPARE(metadata.year(), 2025);
    QCOMPARE(metadata.date(), QStringLiteral("2025"));
    metadata.setGenre(QStringLiteral("Ambient"));
    QCOMPARE(metadata.genre(), QStringLiteral("Ambient"));
    metadata.setTrackNumber(7);
    QCOMPARE(metadata.trackNumber(), 7);
    metadata.setComment(QStringLiteral("Test comment"));
    QCOMPARE(metadata.comment(), QStringLiteral("Test comment"));
    metadata.setArtist(QStringLiteral("Solo"));
    QCOMPARE(metadata.artists(), QStringList({QStringLiteral("Solo")}));
    metadata.setValues(QStringLiteral("CUSTOM_LIST"),
                       {QStringLiteral("one"), QStringLiteral("two")});
    QCOMPARE(metadata.values(QStringLiteral("custom_list")),
             QStringList({QStringLiteral("one"), QStringLiteral("two")}));

    const QVariantMap cover = metadata.frontCover();
    QVERIFY(cover.value(QStringLiteral("found")).toBool());
    QCOMPARE(cover.value(QStringLiteral("description")).toString(),
             QStringLiteral("Front Sleeve"));
    QCOMPARE(QByteArray::fromBase64(cover.value(QStringLiteral("dataBase64")).toString().toLatin1()),
             front);

    metadata.replaceFrontCover(pictureMap(back, QStringLiteral("Replacement"),
                                          CommonUi::EmbeddedPicture::kTypeFrontCover));
    QVariantList pictures = metadata.metadata().value(QStringLiteral("pictures")).toList();
    QCOMPARE(pictures.size(), 2);
    QCOMPARE(pictures.at(0).toMap().value(QStringLiteral("description")).toString(),
             QStringLiteral("Replacement"));
    QCOMPARE(pictures.at(1).toMap().value(QStringLiteral("description")).toString(),
             QStringLiteral("Back Booklet"));

    metadata.removeFrontCover();
    pictures = metadata.metadata().value(QStringLiteral("pictures")).toList();
    QCOMPARE(pictures.size(), 1);
    QCOMPARE(pictures.first().toMap().value(QStringLiteral("type")).toInt(),
             CommonUi::EmbeddedPicture::kTypeBackCover);

    metadata.setValue(QStringLiteral("REPLAYGAIN_TRACK_GAIN"), QStringLiteral("-4.1 dB"));
    metadata.setValue(QStringLiteral("REPLAYGAIN_ALBUM_GAIN"), QStringLiteral("-3.1 dB"));
    metadata.setValue(QStringLiteral("CUSTOM_TAG"), QStringLiteral("keep"));
    metadata.stripInvalidatedAudioTags(true);
    QVERIFY(metadata.values(QStringLiteral("REPLAYGAIN_TRACK_GAIN")).isEmpty());
    QCOMPARE(metadata.value(QStringLiteral("REPLAYGAIN_ALBUM_GAIN")), QStringLiteral("-3.1 dB"));
    QCOMPARE(metadata.value(QStringLiteral("CUSTOM_TAG")), QStringLiteral("keep"));

    metadata.removeAllPictures();
    QVERIFY(metadata.metadata().value(QStringLiteral("pictures")).toList().isEmpty());
    metadata.removeKey(QStringLiteral("TITLE"));
    QVERIFY(metadata.title().isEmpty());
}

void NativeAudioMetadataTest::imageHelpersDetectDimensionsAndReturnQmlSafeThumbnails() {
    NativeAudioMetadata metadata;
    const QByteArray image = pngBytes(Qt::green, 40, 20);
    const QString encoded = QString::fromLatin1(image.toBase64());

    QCOMPARE(metadata.detectImageMimeType(encoded), QStringLiteral("image/png"));
    QVERIFY(metadata.detectImageMimeType(QStringLiteral("bm90IGFuIGltYWdl")).isEmpty());

    const QVariantMap dimensions = metadata.populateImageDimensions(
        {{QStringLiteral("dataBase64"), encoded},
         {QStringLiteral("description"), QStringLiteral("Dimensions")}});
    QCOMPARE(dimensions.value(QStringLiteral("width")).toInt(), 40);
    QCOMPARE(dimensions.value(QStringLiteral("height")).toInt(), 20);
    QCOMPARE(dimensions.value(QStringLiteral("description")).toString(),
             QStringLiteral("Dimensions"));

    const QVariantMap thumbnail = metadata.thumbnailFromBytes(encoded, 12);
    QVERIFY(thumbnail.value(QStringLiteral("ok")).toBool());
    QCOMPARE(thumbnail.value(QStringLiteral("mimeType")).toString(), QStringLiteral("image/png"));
    const QByteArray thumbnailBytes = QByteArray::fromBase64(
        thumbnail.value(QStringLiteral("dataBase64")).toString().toLatin1());
    const QImage decoded = QImage::fromData(thumbnailBytes);
    QCOMPARE(decoded.size(), QSize(12, 12));

    const QVariantMap pictureThumbnail = metadata.thumbnailFromPicture(
        {{QStringLiteral("dataBase64"), encoded}}, 12);
    QVERIFY(pictureThumbnail.value(QStringLiteral("ok")).toBool());
    QCOMPARE(QImage::fromData(QByteArray::fromBase64(
                 pictureThumbnail.value(QStringLiteral("dataBase64")).toString().toLatin1())).size(),
             QSize(12, 12));

    const QVariantMap invalid = metadata.thumbnailFromBytes(QStringLiteral("not-base64"), 12);
    QVERIFY(!invalid.value(QStringLiteral("ok")).toBool());
    QVERIFY(!invalid.value(QStringLiteral("error")).toString().isEmpty());
}

void NativeAudioMetadataTest::asyncFileOperationsPreserveTagsArtworkAndAtomicWrites() {
    if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
        QSKIP("ffmpeg is required to create the temporary FLAC fixture");
    }
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString filePath = directory.filePath(QStringLiteral("metadata.flac"));
    QVERIFY(createSilentFlac(filePath));

    const QByteArray front = pngBytes(Qt::red, 20, 20);
    const QByteArray back = pngBytes(Qt::blue, 28, 16);
    const QVariantMap expected = metadataMap(front, back);
    NativeAudioMetadata metadata;
    QSignalSpy finished(&metadata, &NativeAudioMetadata::operationFinished);
    QVERIFY(finished.isValid());

    const int writeId = metadata.writeMetadataAsync(filePath, expected, true, false);
    QVERIFY(writeId > 0);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 10000);
    QVariantMap result = signalResult(finished, 0, writeId, QStringLiteral("write"));
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
    QVERIFY(result.value(QStringLiteral("allMetadataWritten")).toBool());
    QCOMPARE(metadata.pendingRequestCount(), 0);

    QFile original(filePath);
    QVERIFY(original.open(QIODevice::ReadOnly));
    const QByteArray beforeFailure = original.readAll();
    original.close();

    QVariantMap unsupported = expected;
    QVariantMap properties = unsupported.value(QStringLiteral("properties")).toMap();
    properties.insert(QStringLiteral("CUSTOM_EMPTY"),
                      QStringList{QString(), QStringLiteral("value")});
    unsupported.insert(QStringLiteral("properties"), properties);
    const int rejectedWriteId = metadata.writeMetadataAsync(filePath, unsupported, true, false);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 10000);
    result = signalResult(finished, 1, rejectedWriteId, QStringLiteral("write"));
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QVERIFY(result.value(QStringLiteral("unsupportedFields")).toStringList().contains(
        QStringLiteral("CUSTOM_EMPTY")));
    QCOMPARE(readBytes(filePath), beforeFailure);

    const int readId = metadata.readFileAsync(filePath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 3, 10000);
    result = signalResult(finished, 2, readId, QStringLiteral("read"));
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
    QCOMPARE(result.value(QStringLiteral("metadata")).toMap().value(QStringLiteral("properties"))
                 .toMap().value(QStringLiteral("TITLE")).toString(),
             QStringLiteral("東京夜景 — Live"));
    QCOMPARE(metadata.title(), QStringLiteral("東京夜景 — Live"));
    QCOMPARE(metadata.artists(), QStringList({QStringLiteral("Artist One"),
                                               QStringLiteral("Artist Two")}));
    QCOMPARE(metadata.sourceContainer(), QStringLiteral("flac"));

    const int verifyId = metadata.verifyFileAsync(filePath, expected);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 4, 10000);
    result = signalResult(finished, 3, verifyId, QStringLiteral("verify"));
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("mismatches")).toStringList().join("; ")));

    const int picturesId = metadata.readPicturesAsync(filePath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 5, 10000);
    result = signalResult(finished, 4, picturesId, QStringLiteral("readPictures"));
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    QVariantList pictures = result.value(QStringLiteral("pictures")).toList();
    QCOMPARE(pictures.size(), 2);
    QCOMPARE(QByteArray::fromBase64(pictures.at(0).toMap()
                                        .value(QStringLiteral("dataBase64")).toString().toLatin1()),
             front);
    QCOMPARE(pictures.at(1).toMap().value(QStringLiteral("type")).toInt(),
             CommonUi::EmbeddedPicture::kTypeBackCover);

    const int durationId = metadata.readAudioDurationAsync(filePath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 6, 10000);
    result = signalResult(finished, 5, durationId, QStringLiteral("readAudioDuration"));
    QVERIFY(result.value(QStringLiteral("ok")).toBool());
    QVERIFY(result.value(QStringLiteral("durationMs")).toLongLong() > 0);

    const QByteArray replacement = pngBytes(Qt::yellow, 22, 18);
    const int replaceId = metadata.replaceFrontCoverFileAsync(
        filePath, QString::fromLatin1(replacement.toBase64()), QStringLiteral("image/png"),
        QStringLiteral("New Front"), false);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 7, 10000);
    result = signalResult(finished, 6, replaceId, QStringLiteral("replaceFrontCover"));
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));

    const int removeFrontId = metadata.removeFrontCoverFileAsync(filePath, false);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 8, 10000);
    result = signalResult(finished, 7, removeFrontId, QStringLiteral("removeFrontCover"));
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));

    pictures = {pictureMap(front, QStringLiteral("Restored Front"),
                           CommonUi::EmbeddedPicture::kTypeFrontCover),
                pictureMap(back, QStringLiteral("Retained Back"),
                           CommonUi::EmbeddedPicture::kTypeBackCover)};
    const int replacePicturesId = metadata.replacePicturesFileAsync(filePath, pictures, false);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 9, 10000);
    result = signalResult(finished, 8, replacePicturesId, QStringLiteral("replacePictures"));
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));

    const int removeAllId = metadata.removeAllPicturesFileAsync(filePath, false);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 10, 10000);
    result = signalResult(finished, 9, removeAllId, QStringLiteral("removeAllPictures"));
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
}

void NativeAudioMetadataTest::asyncFileOperationsReportMissingFilesAndUnsupportedFields() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeAudioMetadata metadata;
    QSignalSpy finished(&metadata, &NativeAudioMetadata::operationFinished);
    QVERIFY(finished.isValid());

    const QString missing = directory.filePath(QStringLiteral("missing.flac"));
    const int readId = metadata.readFileAsync(missing);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    QVariantMap result = signalResult(finished, 0, readId, QStringLiteral("read"));
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());

    const int writeId = metadata.writeMetadataAsync(missing, {}, true, false);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 2, 5000);
    result = signalResult(finished, 1, writeId, QStringLiteral("write"));
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QVERIFY(!result.value(QStringLiteral("error")).toString().isEmpty());

    const int durationId = metadata.readAudioDurationAsync(missing);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 3, 5000);
    result = signalResult(finished, 2, durationId, QStringLiteral("readAudioDuration"));
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QCOMPARE(result.value(QStringLiteral("durationMs")).toLongLong(), qint64(0));
}

void NativeAudioMetadataTest::atomicRewriteCallbackRollsBackRejectedMutations() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("document.bin"));
    const QByteArray original("preserve-me");
    QVERIFY(writeBytes(path, original));

    NativeAudioMetadata metadata;
    QJSEngine engine;
    QJSValue rejected = engine.evaluate(
        QStringLiteral("(function(path) { return { ok: false, error: 'keep original' }; })"));
    QVERIFY(rejected.isCallable());
    QVariantMap result = metadata.atomicRewriteFile(path, rejected, false);
    QVERIFY(!result.value(QStringLiteral("ok")).toBool());
    QCOMPARE(result.value(QStringLiteral("error")).toString(), QStringLiteral("keep original"));
    QCOMPARE(readBytes(path), original);

    QJSValue accepted = engine.evaluate(QStringLiteral("(function(path) { return true; })"));
    QVERIFY(accepted.isCallable());
    result = metadata.atomicRewriteFile(path, accepted, false);
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
    QCOMPARE(readBytes(path), original);

    TestFileWriter writer;
    engine.globalObject().setProperty(QStringLiteral("writer"), engine.newQObject(&writer));
    const QByteArray replacement("committed-from-callback");
    const QString encoded = QString::fromLatin1(replacement.toBase64());
    QJSValue writeAndAccept = engine.evaluate(
        QStringLiteral("(function(path) { return writer.writeBase64(path, '%1'); })").arg(encoded));
    QVERIFY(writeAndAccept.isCallable());
    result = metadata.atomicRewriteFile(path, writeAndAccept, false);
    QVERIFY2(result.value(QStringLiteral("ok")).toBool(),
             qPrintable(result.value(QStringLiteral("error")).toString()));
    QCOMPARE(readBytes(path), replacement);
}

QTEST_GUILESS_MAIN(NativeAudioMetadataTest)
#include "tst_native_audio_metadata.moc"
