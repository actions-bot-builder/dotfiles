#include <common-qt/text_file_codec.h>

#include <QtTest>

namespace {

const char kUtf8Bom[] = "\xEF\xBB\xBF";

QByteArray latin1Cafe() {
  return QByteArray("caf") + QByteArray(1, static_cast<char>(0xE9)) + "\n";
}

} // namespace

class TextFileCodecTest : public QObject {
  Q_OBJECT

private slots:
  void roundTripsUtf8BomAndCrlf();
  void roundTripsNonUtf8BytesWithoutReplacingThem();
  void keepsEachLineEndingOfAMixedFile();
  void roundTripsUtf16WithBom();
  void rejectsBinaryContent();
  void upgradesToUtf8OnlyWhenLatin1CannotHoldTheBuffer();
  void displayTextDecodesLatin1();
  void validatesUtf8();
  void rejectsInvalidUtf8BehindABom();
  void rejectsInvalidUtf16();
  void rejectsUtf32();
  void keepsEndingsInsideTheBufferWhenTheLastLineIsEdited();
};

void TextFileCodecTest::roundTripsUtf8BomAndCrlf() {
  const QByteArray bytes = QByteArray(kUtf8Bom) + "one\r\ntwo\r\n";

  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY2(CommonUi::TextFileCodec::decode(bytes, &codec, &error), qPrintable(error));
  QCOMPARE(codec.text(), QStringLiteral("one\ntwo\n"));
  QCOMPARE(codec.encodingName(), QStringLiteral("UTF-8"));
  QVERIFY(codec.isUtf8());
  QVERIFY(codec.hasBom());
  QVERIFY(!codec.hasMixedLineEndings());
  QCOMPARE(codec.defaultLineEnding(), QStringLiteral("\r\n"));
  QCOMPARE(codec.encode(codec.text()), bytes);

  // Edited text keeps the byte order mark and the CRLF endings.
  QCOMPARE(codec.encode(QStringLiteral("one\ntwo\nthree\n")),
           QByteArray(kUtf8Bom) + "one\r\ntwo\r\nthree\r\n");
}

void TextFileCodecTest::roundTripsNonUtf8BytesWithoutReplacingThem() {
  const QByteArray bytes = latin1Cafe();
  QVERIFY(!CommonUi::TextFileCodec::isValidUtf8(bytes));

  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY2(CommonUi::TextFileCodec::decode(bytes, &codec, &error), qPrintable(error));
  QCOMPARE(codec.text(), QStringLiteral("caf\u00E9\n"));
  QCOMPARE(codec.encodingName(), QStringLiteral("ISO-8859-1"));
  QVERIFY(!codec.isUtf8());
  QVERIFY(!codec.hasBom());

  // Untouched text round-trips byte for byte; no U+FFFD is written.
  QCOMPARE(codec.encode(codec.text()), bytes);
  const QByteArray edited = codec.encode(QStringLiteral("caf\u00E9 deux\n"));
  QCOMPARE(edited, QByteArray("caf") + QByteArray(1, static_cast<char>(0xE9)) + " deux\n");
  QVERIFY(!edited.contains("\xEF\xBF\xBD"));
}

void TextFileCodecTest::keepsEachLineEndingOfAMixedFile() {
  const QByteArray bytes = "one\r\ntwo\nthree\r\n";
  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY2(CommonUi::TextFileCodec::decode(bytes, &codec, &error), qPrintable(error));
  QVERIFY(codec.hasMixedLineEndings());
  QCOMPARE(codec.text(), QStringLiteral("one\ntwo\nthree\n"));
  QCOMPARE(codec.encode(codec.text()), bytes);

  // Editing one line leaves every other line's ending alone.
  QCOMPARE(codec.encode(QStringLiteral("one\nTWO\nthree\n")), QByteArray("one\r\nTWO\nthree\r\n"));

  // A new line gets the file's own ending rather than a global rewrite of the
  // lines around it.
  QCOMPARE(codec.encode(QStringLiteral("one\ntwo\nthree\nfour\n")),
           QByteArray("one\r\ntwo\nthree\r\nfour\r\n"));

  // Deleting a line keeps the surviving lines' endings.
  QCOMPARE(codec.encode(QStringLiteral("two\nthree\n")), QByteArray("two\nthree\r\n"));
}

void TextFileCodecTest::roundTripsUtf16WithBom() {
  QByteArray bytes("\xFF\xFE", 2);
  bytes.append('h');
  bytes.append('\0');
  bytes.append('i');
  bytes.append('\0');
  bytes.append('\n');
  bytes.append('\0');

  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY2(CommonUi::TextFileCodec::decode(bytes, &codec, &error), qPrintable(error));
  QCOMPARE(codec.text(), QStringLiteral("hi\n"));
  QCOMPARE(codec.encodingName(), QStringLiteral("UTF-16LE"));
  QVERIFY(codec.hasBom());
  QCOMPARE(codec.encode(codec.text()), bytes);
}

void TextFileCodecTest::rejectsBinaryContent() {
  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY(!CommonUi::TextFileCodec::decode(QByteArray("a\0b", 3), &codec, &error));
  QVERIFY(!error.isEmpty());
}

void TextFileCodecTest::upgradesToUtf8OnlyWhenLatin1CannotHoldTheBuffer() {
  CommonUi::TextFileCodec codec;
  QVERIFY(CommonUi::TextFileCodec::decode(latin1Cafe(), &codec));
  QVERIFY(!codec.changesEncoding(codec.text()));
  QCOMPARE(codec.encodedEncodingName(codec.text()), QStringLiteral("ISO-8859-1"));

  const QString withCjk = QStringLiteral("caf\u00E9 \u4E2D\u6587\n");
  QVERIFY(codec.changesEncoding(withCjk));
  QCOMPARE(codec.encodedEncodingName(withCjk), QStringLiteral("UTF-8"));
  // The typed character survives; it is not replaced with '?'.
  QCOMPARE(codec.encode(withCjk), withCjk.toUtf8());
}

void TextFileCodecTest::displayTextDecodesLatin1() {
  const QString text = CommonUi::TextFileCodec::displayText(latin1Cafe());
  QCOMPARE(text, QStringLiteral("caf\u00E9\n"));
  QVERIFY(!text.contains(QChar(0xFFFD)));
}

void TextFileCodecTest::validatesUtf8() {
  QVERIFY(CommonUi::TextFileCodec::isValidUtf8(QByteArray("plain\n")));
  QVERIFY(CommonUi::TextFileCodec::isValidUtf8(QStringLiteral("caf\u00E9\n").toUtf8()));
  QVERIFY(CommonUi::TextFileCodec::isValidUtf8(QStringLiteral("\u4E2D\u6587").toUtf8()));
  QVERIFY(!CommonUi::TextFileCodec::isValidUtf8(latin1Cafe()));
  // Truncated sequence, overlong form and a lone continuation byte.
  QVERIFY(!CommonUi::TextFileCodec::isValidUtf8(QStringLiteral("\u00E9").toUtf8().left(1)));
  QVERIFY(!CommonUi::TextFileCodec::isValidUtf8(QByteArray("\xC0\xAF", 2)));
  QVERIFY(!CommonUi::TextFileCodec::isValidUtf8(QByteArray("\x80", 1)));
}

void TextFileCodecTest::rejectsInvalidUtf8BehindABom() {
  // A byte order mark is not a promise that the rest decodes: decoding these
  // bytes would turn 0xE9 into U+FFFD and a save would write U+FFFD back.
  const QByteArray bytes =
      QByteArray(kUtf8Bom) + "caf" + QByteArray(1, static_cast<char>(0xE9)) + "\n";
  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY(!CommonUi::TextFileCodec::decode(bytes, &codec, &error));
  QVERIFY(error.contains(QStringLiteral("UTF-8")));
  QCOMPARE(CommonUi::TextFileCodec::displayText(bytes), QString::fromUtf8(bytes));
}

void TextFileCodecTest::rejectsInvalidUtf16() {
  // A lone high surrogate cannot be encoded as UTF-8; Qt would write U+FFFD.
  QByteArray bytes("\xFF\xFE", 2);
  bytes.append('\x00');
  bytes.append('\xD8'); // U+D800, a high surrogate with no pair
  bytes.append('a');
  bytes.append('\x00');

  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY(!CommonUi::TextFileCodec::decode(bytes, &codec, &error));
  QVERIFY(error.contains(QStringLiteral("UTF-16")));
}

void TextFileCodecTest::rejectsUtf32() {
  // UTF-32LE starts with the UTF-16LE byte order mark.
  QByteArray bytes("\xFF\xFE\x00\x00", 4);
  bytes.append("a\x00\x00\x00", 4);
  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY(!CommonUi::TextFileCodec::decode(bytes, &codec, &error));
  QVERIFY(error.contains(QStringLiteral("UTF-32")));
}

void TextFileCodecTest::keepsEndingsInsideTheBufferWhenTheLastLineIsEdited() {
  // Editing the last line and removing the trailing newline leaves fewer lines
  // than the file had; the per-line ending lookup must not index past the end of
  // the buffer's ending list.
  CommonUi::TextFileCodec codec;
  QString error;
  QVERIFY2(CommonUi::TextFileCodec::decode("a\r\nb\nc\r\n", &codec, &error), qPrintable(error));
  QCOMPARE(codec.endingCount(), 3);
  QCOMPARE(codec.encode(codec.text()), QByteArray("a\r\nb\nc\r\n"));

  const QByteArray edited = codec.encode(QStringLiteral("a\nb\nd"));
  QCOMPARE(edited, QByteArray("a\r\nb\nd"));
}

QTEST_MAIN(TextFileCodecTest)
#include "text_file_codec_test.moc"
