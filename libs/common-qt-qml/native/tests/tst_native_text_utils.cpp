#include "../NativeTextUtils.h"

#include <QtTest>

class NativeTextUtilsTest : public QObject {
    Q_OBJECT

private slots:
    void caseFoldMatchesQStringSemantics();
    void searchTokensMatchCommonQtSemantics();
    void stripHtmlUsesTextDocumentSemantics();
    void plainTextIsOnlyTrimmed();
};

void NativeTextUtilsTest::caseFoldMatchesQStringSemantics() {
    NativeTextUtils text;

    QCOMPARE(text.caseFold(QString::fromUtf8("Straße ﬃ ẞ ΟΣ ς ſ")),
             QString::fromUtf8("straße ﬃ ß οσ σ s"));
}

void NativeTextUtilsTest::searchTokensMatchCommonQtSemantics() {
    NativeTextUtils text;

    QCOMPARE(text.searchTokens(QStringLiteral("  A\tB\nC  ")),
             QStringList({QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")}));
    QCOMPARE(text.searchTokens(QStringLiteral("author:\"Led Zeppelin\" album:IV")),
             QStringList({QStringLiteral("author:led zeppelin"), QStringLiteral("album:iv")}));
    QCOMPARE(text.searchTokens(QStringLiteral("\"a \\\"b\\\" c\" back\\\\slash")),
             QStringList({QStringLiteral("a \"b\" c"), QStringLiteral("back\\\\slash")}));
    QCOMPARE(text.searchTokens(QStringLiteral("\"open phrase ")),
             QStringList({QStringLiteral("open phrase ")}));
    QCOMPARE(text.searchTokens(QStringLiteral("\"\" plain")),
             QStringList({QStringLiteral("plain")}));
    QCOMPARE(text.searchTokens(QStringLiteral("C:\\path\"tail\\")),
             QStringList({QStringLiteral("c:\\pathtail\\")}));
    QCOMPARE(text.searchTokens(QString::fromUtf8("\u00a0one\u2009two")),
             QStringList({QStringLiteral("one"), QStringLiteral("two")}));
    QCOMPARE(text.searchTokens(QString::fromUtf8("one\uFEFFtwo")),
             QStringList({QString::fromUtf8("one\uFEFFtwo")}));
    QCOMPARE(text.searchTokens(QString::fromUtf8("Straße ΟΣ ﬃ ẞ")),
             QStringList({QString::fromUtf8("straße"), QString::fromUtf8("οσ"),
                          QString::fromUtf8("ﬃ"), QString::fromUtf8("ß")}));
}

void NativeTextUtilsTest::stripHtmlUsesTextDocumentSemantics() {
    NativeTextUtils text;

    QCOMPARE(text.stripHtml(QStringLiteral("<p>First &amp; second</p><p>Third</p>")),
             QStringLiteral("First & second\nThird"));
    QCOMPARE(text.stripHtml(QStringLiteral("<ul><li>one</li><li>two</li></ul>")),
             QStringLiteral("one\ntwo"));
    QCOMPARE(text.stripHtml(QStringLiteral("<p>Caf&eacute;</p>")), QStringLiteral("Café"));
}

void NativeTextUtilsTest::plainTextIsOnlyTrimmed() {
    NativeTextUtils text;

    QCOMPARE(text.stripHtml(QStringLiteral("  text without markup  ")),
             QStringLiteral("text without markup"));
}

QTEST_MAIN(NativeTextUtilsTest)
#include "tst_native_text_utils.moc"
