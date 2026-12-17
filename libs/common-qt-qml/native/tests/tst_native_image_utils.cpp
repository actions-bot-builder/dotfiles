#include "NativeImageUtils.h"

#include <QBuffer>
#include <QColor>
#include <QImage>
#include <QImageWriter>
#include <QTemporaryDir>
#include <QTest>

class NativeImageUtilsTest : public QObject {
    Q_OBJECT

private slots:
    void centerCropSquareKeepsTheMiddleSquare();
    void fitToSizeAppliesTheDevicePixelRatio();
    void readScaledToFitDecodesAtTheTargetSize();
    void roundedArtworkClipsCornersAndAppliesGrayscale();
    void roundedArtworkUsesTheFallbackFillAndBorder();
    void invalidInputReportsAnError();

private:
    static QString encode(const QImage &image);
    static QImage decode(const QVariantMap &result);
};

QString NativeImageUtilsTest::encode(const QImage &image) {
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly)) {
        return {};
    }
    QImageWriter writer(&buffer, "PNG");
    if (!writer.write(image)) {
        return {};
    }
    return QStringLiteral("data:image/png;base64,%1")
        .arg(QString::fromLatin1(png.toBase64()));
}

QImage NativeImageUtilsTest::decode(const QVariantMap &result) {
    const QString dataUrl = result.value(QStringLiteral("dataUrl")).toString();
    const int marker = dataUrl.indexOf(QStringLiteral(";base64,"));
    if (marker < 0) {
        return {};
    }
    return QImage::fromData(QByteArray::fromBase64(dataUrl.mid(marker + 8).toLatin1()));
}

void NativeImageUtilsTest::centerCropSquareKeepsTheMiddleSquare() {
    QImage source(200, 100, QImage::Format_RGB32);
    source.fill(Qt::red);
    for (int y = 0; y < source.height(); ++y) {
        for (int x = 100; x < source.width(); ++x) {
            source.setPixelColor(x, y, Qt::blue);
        }
    }

    NativeImageUtils utils;
    const QVariantMap result = utils.centerCropSquare(encode(source), 100);
    QCOMPARE(result.value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(result.value(QStringLiteral("width")).toInt(), 100);
    QCOMPARE(result.value(QStringLiteral("height")).toInt(), 100);

    // The crop starts at x=50, so its left half is red and its right half blue.
    const QImage cropped = decode(result);
    QCOMPARE(cropped.pixelColor(0, 50), QColor(Qt::red));
    QCOMPARE(cropped.pixelColor(99, 50), QColor(Qt::blue));
}

void NativeImageUtilsTest::fitToSizeAppliesTheDevicePixelRatio() {
    QImage source(200, 100, QImage::Format_RGB32);
    source.fill(Qt::green);

    NativeImageUtils utils;
    const QVariantMap result =
        utils.fitToSize(encode(source), 100, 100, Qt::KeepAspectRatio, 2.0);
    QCOMPARE(result.value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(result.value(QStringLiteral("width")).toInt(), 200);
    QCOMPARE(result.value(QStringLiteral("height")).toInt(), 100);
    QCOMPARE(result.value(QStringLiteral("devicePixelRatio")).toDouble(), 2.0);
}

void NativeImageUtilsTest::readScaledToFitDecodesAtTheTargetSize() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("photo.png"));
    QImage source(400, 200, QImage::Format_RGB32);
    source.fill(Qt::darkCyan);
    QVERIFY(source.save(path, "PNG"));

    NativeImageUtils utils;
    const QVariantMap result = utils.readScaledToFit(path, 100, 100, 1.0);
    QCOMPARE(result.value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(result.value(QStringLiteral("width")).toInt(), 100);
    QCOMPARE(result.value(QStringLiteral("height")).toInt(), 50);
}

void NativeImageUtilsTest::roundedArtworkClipsCornersAndAppliesGrayscale() {
    QImage source(100, 100, QImage::Format_RGB32);
    source.fill(QColor(200, 40, 40));

    NativeImageUtils utils;
    const QVariantMap result =
        utils.drawRoundedImage(encode(source), 100, 100, 20.0, true);
    QCOMPARE(result.value(QStringLiteral("ok")).toBool(), true);

    const QImage canvas = decode(result);
    QCOMPARE(canvas.size(), QSize(100, 100));
    QCOMPARE(canvas.pixelColor(0, 0).alpha(), 0);
    const QColor center = canvas.pixelColor(50, 50);
    QVERIFY(center.alpha() > 200);
    QCOMPARE(center.red(), center.green());
    QCOMPARE(center.green(), center.blue());
}

void NativeImageUtilsTest::roundedArtworkUsesTheFallbackFillAndBorder() {
    NativeImageUtils utils;

    const QImage filled =
        decode(utils.drawRoundedImage(QString(), 100, 100, 20.0, false,
                                      QStringLiteral("#00ff00")));
    QCOMPARE(filled.pixelColor(0, 0).alpha(), 0);
    QCOMPARE(filled.pixelColor(50, 50), QColor(0, 255, 0));

    const QImage bordered =
        decode(utils.drawRoundedImage(QString(), 100, 100, 20.0, false,
                                      QStringLiteral("#00ff00"),
                                      QStringLiteral("#0000ff"), 4.0));
    const QColor topEdge = bordered.pixelColor(50, 1);
    QVERIFY(topEdge.blue() > 200);
    QVERIFY(topEdge.red() < 60);
    QCOMPARE(bordered.pixelColor(50, 50), QColor(0, 255, 0));
}

void NativeImageUtilsTest::invalidInputReportsAnError() {
    NativeImageUtils utils;
    QCOMPARE(utils.centerCropSquare(QStringLiteral("not-an-image"), 10)
                 .value(QStringLiteral("ok"))
                 .toBool(),
             false);
    QCOMPARE(utils.centerCropSquare(encode(QImage(10, 10, QImage::Format_RGB32)), 0)
                 .value(QStringLiteral("ok"))
                 .toBool(),
             false);
    QCOMPARE(utils.fitToSize(encode(QImage(10, 10, QImage::Format_RGB32)), 0, 10,
                             Qt::KeepAspectRatio)
                 .value(QStringLiteral("ok"))
                 .toBool(),
             false);
    QCOMPARE(utils.readScaledToFit(QStringLiteral("/nonexistent/photo.png"), 10, 10)
                 .value(QStringLiteral("ok"))
                 .toBool(),
             false);
    QCOMPARE(utils.drawRoundedImage(QStringLiteral("not-an-image"), 10, 10, 2.0)
                 .value(QStringLiteral("ok"))
                 .toBool(),
             false);
}

// fitToSize() goes through QPixmap, which needs a QGuiApplication.
QTEST_MAIN(NativeImageUtilsTest)

#include "tst_native_image_utils.moc"
