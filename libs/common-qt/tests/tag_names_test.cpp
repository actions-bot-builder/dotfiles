#include <common-qt/tag_names.h>

#include <QtTest>

/// Public tag normalization and stable alphabetical sorting behavior.
class TagNamesTest : public QObject {
  Q_OBJECT

private slots:
  void normalizeTrimsUppercasesAndKeepsFirstOccurrences();
  void sortIsCaseInsensitiveAndStable();
};

void TagNamesTest::normalizeTrimsUppercasesAndKeepsFirstOccurrences() {
  QCOMPARE(CommonUi::normalizeTags({" anime ", "ANIME", "", "  ", "Comédie"}),
           QStringList({"ANIME", "COMÉDIE"}));
}

void TagNamesTest::sortIsCaseInsensitiveAndStable() {
  QCOMPARE(CommonUi::sortTagList({"beta", "Alpha", "ALPHA", "gamma"}),
           QStringList({"Alpha", "ALPHA", "beta", "gamma"}));
}

QTEST_MAIN(TagNamesTest)
#include "tag_names_test.moc"
