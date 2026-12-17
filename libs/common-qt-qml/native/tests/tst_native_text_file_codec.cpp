#include "../NativeTextFileCodec.h"

#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QByteArray latin1Cafe() {
    return QByteArray("caf") + QByteArray(1, static_cast<char>(0xE9)) + "\n";
}

QByteArray utf16LeText() {
    return QByteArray("\xFF\xFE", 2) + QByteArray("h\0i\0\n\0", 6);
}

QByteArray utf16BeText() {
    return QByteArray("\xFE\xFF", 2) + QByteArray("\0h\0i\0\n", 6);
}

} // namespace

class NativeTextFileCodecTest : public QObject {
    Q_OBJECT

private slots:
    void decodesUtf8BomAndPreservesCrlf();
    void decodesUtf16BomInBothByteOrders();
    void preservesMixedLineEndingsAfterAnEdit();
    void upgradesLatin1ToUtf8OnlyWhenNeeded();
    void rejectsMalformedAndBinaryDataWithoutDiscardingTheCurrentText();
    void loadsAndAtomicallySavesFiles();
};

void NativeTextFileCodecTest::decodesUtf8BomAndPreservesCrlf() {
    const QByteArray bytes = QByteArray("\xEF\xBB\xBF") + "one\r\ntwo\r\n";
    NativeTextFileCodec codec;

    QVERIFY(codec.decode(bytes));
    QVERIFY(codec.isValid());
    QCOMPARE(codec.text(), QStringLiteral("one\ntwo\n"));
    QCOMPARE(codec.lines(), QStringList({QStringLiteral("one"), QStringLiteral("two"), QString()}));
    QCOMPARE(codec.encodingName(), QStringLiteral("UTF-8"));
    QVERIFY(codec.isUtf8());
    QVERIFY(codec.hasBom());
    QVERIFY(!codec.hasMixedLineEndings());
    QCOMPARE(codec.defaultLineEnding(), QStringLiteral("\r\n"));
    QCOMPARE(codec.endingCount(), 2);
    QCOMPARE(codec.encode(codec.text()), bytes);

    codec.setText(QStringLiteral("one\ntwo\nthree\n"));
    QCOMPARE(codec.encode(codec.text()), QByteArray("\xEF\xBB\xBF") + "one\r\ntwo\r\nthree\r\n");
}

void NativeTextFileCodecTest::decodesUtf16BomInBothByteOrders() {
    const struct {
        QByteArray bytes;
        QString encoding;
    } cases[] = {{utf16LeText(), QStringLiteral("UTF-16LE")},
                 {utf16BeText(), QStringLiteral("UTF-16BE")}};

    for (const auto &testCase : cases) {
        NativeTextFileCodec codec;
        QVERIFY2(codec.decode(testCase.bytes), qPrintable(codec.errorMessage()));
        QCOMPARE(codec.text(), QStringLiteral("hi\n"));
        QCOMPARE(codec.encodingName(), testCase.encoding);
        QVERIFY(codec.hasBom());
        QCOMPARE(codec.encode(codec.text()), testCase.bytes);
    }
}

void NativeTextFileCodecTest::preservesMixedLineEndingsAfterAnEdit() {
    const QByteArray original = "one\r\ntwo\nthree\r\n";
    NativeTextFileCodec codec;

    QVERIFY(codec.decode(original));
    QVERIFY(codec.hasMixedLineEndings());
    QCOMPARE(codec.defaultLineEnding(), QStringLiteral("\r\n"));
    codec.setText(QStringLiteral("one\nTWO\nthree\nfour\n"));
    QCOMPARE(codec.encode(codec.text()), QByteArray("one\r\nTWO\nthree\r\nfour\r\n"));
}

void NativeTextFileCodecTest::upgradesLatin1ToUtf8OnlyWhenNeeded() {
    NativeTextFileCodec codec;
    QVERIFY(codec.decode(latin1Cafe()));
    QCOMPARE(codec.encodingName(), QStringLiteral("ISO-8859-1"));
    QVERIFY(!codec.changesEncoding());
    QCOMPARE(codec.encodedEncodingName(), QStringLiteral("ISO-8859-1"));
    QCOMPARE(codec.encode(codec.text()), latin1Cafe());

    codec.setText(QStringLiteral("caf\u00E9 \u4E2D\u6587\n"));
    QVERIFY(codec.changesEncoding());
    QCOMPARE(codec.encodedEncodingName(), QStringLiteral("UTF-8"));
    QCOMPARE(codec.encode(codec.text()), codec.text().toUtf8());
}

void NativeTextFileCodecTest::rejectsMalformedAndBinaryDataWithoutDiscardingTheCurrentText() {
    NativeTextFileCodec codec;
    QVERIFY(codec.decode(QByteArrayLiteral("kept text")));

    const QList<QByteArray> invalid = {
        QByteArray("a\0b", 3),
        QByteArray("\xEF\xBB\xBF") + QByteArray("caf") + QByteArray(1, static_cast<char>(0xE9)),
        QByteArray("\xFF\xFE", 2) + QByteArray("\x00\xD8", 2),
        QByteArray("\xFF\xFE\x00\x00", 4) + QByteArray("a\x00\x00\x00", 4),
    };

    for (const QByteArray &bytes : invalid) {
        QVERIFY(!codec.decode(bytes));
        QVERIFY(!codec.errorMessage().isEmpty());
        QCOMPARE(codec.text(), QStringLiteral("kept text"));
        QVERIFY(codec.isValid());
    }

    QVERIFY(!codec.isValidUtf8(QByteArray("\xC0\xAF", 2)));
    QVERIFY(codec.isValidUtf8(QStringLiteral("caf\u00E9").toUtf8()));
    QCOMPARE(codec.displayText(latin1Cafe()), QStringLiteral("caf\u00E9\n"));
}

void NativeTextFileCodecTest::loadsAndAtomicallySavesFiles() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("notes.txt"));
    const QByteArray original = QByteArray("\xEF\xBB\xBF") + "before\r\n";
    {
        QFile source(path);
        QVERIFY(source.open(QIODevice::WriteOnly));
        QCOMPARE(source.write(original), original.size());
    }

    NativeTextFileCodec codec;
    QVERIFY2(codec.loadFile(path), qPrintable(codec.errorMessage()));
    QCOMPARE(codec.filePath(), QFileInfo(path).absoluteFilePath());
    QCOMPARE(codec.text(), QStringLiteral("before\n"));
    codec.setText(QStringLiteral("after\n"));
    QVERIFY2(codec.saveFile(path), qPrintable(codec.errorMessage()));

    QFile saved(path);
    QVERIFY(saved.open(QIODevice::ReadOnly));
    QCOMPARE(saved.readAll(), QByteArray("\xEF\xBB\xBF") + "after\r\n");
    QCOMPARE(codec.text(), QStringLiteral("after\n"));
    QCOMPARE(codec.filePath(), QFileInfo(path).absoluteFilePath());
    QVERIFY(codec.errorMessage().isEmpty());

    QVERIFY(!codec.saveFile(directory.filePath(QStringLiteral("missing/notes.txt"))));
    QVERIFY(!codec.errorMessage().isEmpty());
    QVERIFY(saved.seek(0));
    QCOMPARE(saved.readAll(), QByteArray("\xEF\xBB\xBF") + "after\r\n");
}

QTEST_GUILESS_MAIN(NativeTextFileCodecTest)
#include "tst_native_text_file_codec.moc"
