#include "cliplistmodel.h"

#include <common-qt/design_tokens.h>

#include <QtTest>
#include <optional>

class ClipListModelTest : public QObject {
  Q_OBJECT

private slots:
  void filtersAllTokensCaseInsensitively();
  void displaysCleanBoundedText();
  void filtersLargeCollectionsWithoutPaging();
  void appendsNewHistoryWithoutResettingExistingRows();
  void detectsHexColors();
  void detectsSpotifyAndSoundCloudSongUrls();
  void handlesLargePayloadEntriesWithoutCrashing();
  void searchesCaseInsensitivelyDeepInsideLongText();
  void searchesFullTextWhenDecoded();
  void pinsAndFiltersPinnedItems();
  void pinPersistenceAcrossFiles();
  void removesEntriesWithoutShiftingRemainingRows();
  void removesFilteredAndPinnedEntriesConsistently();
  void itemsAreNotEditableByDefault();
  void filtersQuotedExactMatches();
  void filtersCaseSensitively();
  void filtersWithRegex();
  void excludesMatchesWithNotFilter();
  void filtersByEntryType();
  void exposesHighlightTermsThatMatchTheFilter();
};

static ClipEntry makeEntry(const QString &id, const QString &text) {
  return ClipEntry(id.toUtf8(), id, text, text.toCaseFolded(), false, QString(),
                   false, QColor(), QString());
}

void ClipListModelTest::filtersAllTokensCaseInsensitively() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("first", "Caf\xC3\xA9 notes for Qt"),
      makeEntry("second", "Notes about Qt"),
      makeEntry("third", "Caf\xC3\xA9 notes"),
  });

  const struct {
    QString filter;
    QStringList ids;
  } cases[] = {
      {QString::fromUtf8("CAF\xC3\x89 qt"), {QStringLiteral("first")}},
      {QStringLiteral("notes"),
       {QStringLiteral("first"), QStringLiteral("second"),
        QStringLiteral("third")}},
      {QStringLiteral("missing"), {}},
  };

  for (const auto &entry : cases) {
    model.setFilter(entry.filter);
    QStringList ids;
    for (int row = 0; row < model.rowCount(); ++row) {
      ids.append(model.entryAt(row)->entryId);
    }
    QCOMPARE(ids, entry.ids);
  }
}

void ClipListModelTest::displaysCleanBoundedText() {
  ClipListModel model(nullptr);
  model.setEntries({makeEntry("multiline", QStringLiteral("one\ntwo\tthree")),
                    makeEntry("tabbed", QStringLiteral("one\ttwo\tthree")),
                    makeEntry("long", QString(201, QLatin1Char('x')))});

  QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
           QStringLiteral("one"));
  QCOMPARE(model.data(model.index(1, 0), Qt::DisplayRole).toString(),
           QStringLiteral("one two three"));
  const QString longText =
      model.data(model.index(2, 0), Qt::DisplayRole).toString();
  QCOMPARE(longText.size(), 201);
  QVERIFY(longText.startsWith(QString(200, QLatin1Char('x'))));
  QVERIFY(longText.endsWith(QString::fromUtf8("…")));
  QVERIFY(!model.data(QModelIndex(), Qt::DisplayRole).isValid());
}

void ClipListModelTest::filtersLargeCollectionsWithoutPaging() {
  QList<ClipEntry> entries;
  entries.reserve(201);
  for (int index = 0; index < 201; ++index) {
    entries.append(makeEntry(QString::number(index),
                             index % 2 == 0 ? QStringLiteral("keep")
                                            : QStringLiteral("skip")));
  }

  ClipListModel model(nullptr);
  model.setEntries(std::move(entries));
  QCOMPARE(model.rowCount(), 201);
  QVERIFY(!model.entryAt(-1).has_value());
  QVERIFY(model.entryAt(200).has_value());
  QCOMPARE(model.entryAt(200)->entryId, QStringLiteral("200"));

  model.setFilter(QStringLiteral("keep"));
  QCOMPARE(model.rowCount(), 101);
}

void ClipListModelTest::appendsNewHistoryWithoutResettingExistingRows() {
  ClipListModel model(nullptr);
  model.setEntries({makeEntry("first", QStringLiteral("first clip"))});
  QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
  QSignalSpy insertedSpy(&model, &QAbstractItemModel::rowsInserted);

  model.appendEntries({makeEntry("second", QStringLiteral("second clip"))});
  model.appendEntries({makeEntry("third", QStringLiteral("third clip"))});

  QCOMPARE(resetSpy.count(), 0);
  QCOMPARE(insertedSpy.count(), 2);
  QCOMPARE(model.rowCount(), 3);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("first"));
  QCOMPARE(model.entryAt(2)->entryId, QStringLiteral("third"));
}

void ClipListModelTest::detectsHexColors() {
  const struct {
    QString text;
    bool isColor;
  } cases[] = {
      {QStringLiteral("#ff5733"), true},   {QStringLiteral("#315B70"), true},
      {QStringLiteral("#FFF"), true},      {QStringLiteral("#ff00aacc"), true},
      {QStringLiteral("0x12ab34"), true},  {QStringLiteral("not a color"), false},
      {QStringLiteral("254A5E"), false},   {QStringLiteral("254a5e"), false},
      {QStringLiteral("redhat-developer/yaml-language-server#927"), false},
      {QStringLiteral("PR #1425"), false},
  };

  for (const auto &entry : cases) {
    ClipListModel model(nullptr);
    model.setEntries({makeEntry("1", entry.text)});
    const QModelIndex index = model.index(0, 0);

    QCOMPARE(model.data(index, ClipListModel::IsColorRole).toBool(), entry.isColor);
    const QVariant decoration = model.data(index, Qt::DecorationRole);
    QCOMPARE(decoration.isNull(), !entry.isColor);
    if (entry.isColor) {
      QCOMPARE(decoration.value<QPixmap>().width(),
               CommonUi::DesignTokens::List::SwatchSize);
    }
  }
}

void ClipListModelTest::detectsSpotifyAndSoundCloudSongUrls() {
  const struct {
    QString text;
    bool isSong;
    QString url;
  } cases[] = {
      {QStringLiteral("https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT"), true,
       QStringLiteral("https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT")},
      {QStringLiteral("https://open.spotify.com/intl-es/track/"
                      "4cOdK2wGLETKBW3PvgPWqT?si=abc123"),
       true,
       QStringLiteral("https://open.spotify.com/intl-es/track/"
                      "4cOdK2wGLETKBW3PvgPWqT?si=abc123")},
      {QStringLiteral("https://soundcloud.com/artist/song-title"), true,
       QStringLiteral("https://soundcloud.com/artist/song-title")},
      {QStringLiteral("http://www.soundcloud.com/artist/song"), true,
       QStringLiteral("http://www.soundcloud.com/artist/song")},
      {QStringLiteral("https://open.spotify.com/album/abc"), false, QString()},
      {QStringLiteral("https://example.com/song"), false, QString()},
      {QStringLiteral("https://soundcloud.com/"), false, QString()},
      // A song URL never becomes a colour, even when a fragment looks hex.
      {QStringLiteral("https://soundcloud.com/artist/song#abcdef"), true,
       QStringLiteral("https://soundcloud.com/artist/song#abcdef")},
  };

  for (const auto &entry : cases) {
    ClipListModel model(nullptr);
    model.setEntries({makeEntry("1", entry.text)});
    const QModelIndex index = model.index(0, 0);

    QCOMPARE(model.data(index, ClipListModel::IsSongUrlRole).toBool(), entry.isSong);
    QCOMPARE(model.data(index, ClipListModel::SongUrlRole).toString(), entry.url);
    if (entry.isSong) {
      QCOMPARE(model.data(index, ClipListModel::IsColorRole).toBool(), false);
    }
  }
}

void ClipListModelTest::handlesLargePayloadEntriesWithoutCrashing() {
  ClipListModel model(nullptr);
  const QString hugePayload =
      QStringLiteral(">>>> file.txt\n") + QString(500000, QLatin1Char('z'));
  model.setEntries({makeEntry("large", hugePayload)});

  QCOMPARE(model.rowCount(), 1);
  const QVariant displayVal = model.data(model.index(0, 0), Qt::DisplayRole);
  QVERIFY(displayVal.isValid());
  const QString displayText = displayVal.toString();
  QCOMPARE(displayText, QStringLiteral(">>>> file.txt"));

  const std::optional<ClipEntry> entry = model.entryAt(0);
  QVERIFY(entry.has_value());
  QCOMPARE(entry->displayText.size(), hugePayload.size());
}

void ClipListModelTest::searchesCaseInsensitivelyDeepInsideLongText() {
  ClipListModel model(nullptr);

  QString firstLine = QStringLiteral("First line of a long document");
  QString deepPadding(550, QLatin1Char(' '));
  QString deepText = firstLine + QStringLiteral("\n") + deepPadding +
                     QStringLiteral("deep_target_token extra text");

  model.setEntries(
      {makeEntry("1", deepText),
       makeEntry("2", QStringLiteral("Short other text without token"))});

  model.setFilter(QStringLiteral("DEEP_TARGET_TOKEN"));
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("1"));

  QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
           firstLine);

  model.setFilter(QStringLiteral("nonexistent_token"));
  QCOMPARE(model.rowCount(), 0);
}

void ClipListModelTest::searchesFullTextWhenDecoded() {
  ClipListModel model(nullptr);

  model.setEntries({makeEntry("1", QStringLiteral("Truncated preview")),
                    makeEntry("2", QStringLiteral("Another preview"))});

  model.setFilter(QStringLiteral("unique_decoded_token"));
  QCOMPARE(model.rowCount(), 0);

  model.updateEntryFullText(
      QStringLiteral("1"),
      QStringLiteral(
          "Full decoded text containing unique_decoded_token inside"));

  model.setFilter(QStringLiteral("UNIQUE_DECODED_TOKEN"));
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("1"));
}

void ClipListModelTest::pinsAndFiltersPinnedItems() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("1", QStringLiteral("First normal clip")),
      makeEntry("2", QStringLiteral("Second normal clip")),
      makeEntry("3", QStringLiteral("Third normal clip")),
  });

  QCOMPARE(model.rowCount(), 3);
  QVERIFY(!model.data(model.index(0, 0), ClipListModel::IsPinnedRole).toBool());

  model.setEntryPinned("2", true);
  QVERIFY(!model.data(model.index(0, 0), ClipListModel::IsPinnedRole).toBool());
  QVERIFY(model.data(model.index(1, 0), ClipListModel::IsPinnedRole).toBool());

  model.setPinnedOnly(true);
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("2"));

  model.setFilter("nonexistent");
  QCOMPARE(model.rowCount(), 0);

  model.setFilter("second");
  QCOMPARE(model.rowCount(), 1);

  model.setFilter("");
  model.setEntryPinned("2", false);
  QCOMPARE(model.rowCount(), 0);

  model.setPinnedOnly(false);
  QCOMPARE(model.rowCount(), 3);
}

void ClipListModelTest::pinPersistenceAcrossFiles() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("1", QStringLiteral("Clip 1")),
  });

  ClipEntry pinEntry = makeEntry("pinned_offline", QStringLiteral("Pinned Offline Clip"));
  pinEntry.isPinned = true;
  model.setPinnedEntries({pinEntry});

  QCOMPARE(model.rowCount(), 1);
  model.setPinnedOnly(true);
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("pinned_offline"));
}

void ClipListModelTest::removesEntriesWithoutShiftingRemainingRows() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("0", QStringLiteral("zero")),
      makeEntry("1", QStringLiteral("one")),
      makeEntry("2", QStringLiteral("two")),
      makeEntry("3", QStringLiteral("three")),
  });

  QSignalSpy removedSpy(&model, &QAbstractItemModel::rowsRemoved);
  QVERIFY(model.removeEntryAt(1));
  QCOMPARE(removedSpy.count(), 1);
  QCOMPARE(model.rowCount(), 3);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("0"));
  QCOMPARE(model.entryAt(1)->entryId, QStringLiteral("2"));
  QCOMPARE(model.entryAt(2)->entryId, QStringLiteral("3"));
  QCOMPARE(model.data(model.index(1, 0), Qt::DisplayRole).toString(),
           QStringLiteral("two"));

  // Removing the new last row must not leave a stale row behind.
  QVERIFY(model.removeEntryAt(2));
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("0"));
  QCOMPARE(model.entryAt(1)->entryId, QStringLiteral("2"));

  // Out-of-range and unknown ids are no-ops, not off-by-one removals.
  QVERIFY(!model.removeEntryAt(2));
  QVERIFY(!model.removeEntryAt(-1));
  QVERIFY(!model.removeEntry(QStringLiteral("missing")));
  QCOMPARE(model.rowCount(), 2);
}

void ClipListModelTest::removesFilteredAndPinnedEntriesConsistently() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("0", QStringLiteral("keep zero")),
      makeEntry("1", QStringLiteral("skip one")),
      makeEntry("2", QStringLiteral("keep two")),
      makeEntry("3", QStringLiteral("skip three")),
  });

  model.setFilter(QStringLiteral("keep"));
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("0"));
  QCOMPARE(model.entryAt(1)->entryId, QStringLiteral("2"));

  QVERIFY(model.removeEntryAt(0));
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("2"));

  QVERIFY(model.removeEntryAt(0));
  QCOMPARE(model.rowCount(), 0);
  model.setFilter(QString());
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("1"));
  QCOMPARE(model.entryAt(1)->entryId, QStringLiteral("3"));

  model.setEntryPinned(QStringLiteral("1"), true);
  QVERIFY(model.isEntryPinned(QStringLiteral("1")));
  QVERIFY(model.removeEntryAt(0));
  QCOMPARE(model.rowCount(), 1);
  QVERIFY(!model.isEntryPinned(QStringLiteral("1")));
  model.setPinnedOnly(true);
  QCOMPARE(model.rowCount(), 0);
  model.setPinnedOnly(false);
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("3"));

  model.setEntryPinned(QStringLiteral("3"), true);
  model.setPinnedOnly(true);
  QCOMPARE(model.rowCount(), 1);
  QVERIFY(model.removeEntryAt(0));
  QCOMPARE(model.rowCount(), 0);
  model.setPinnedOnly(false);
  QCOMPARE(model.rowCount(), 0);
}

void ClipListModelTest::itemsAreNotEditableByDefault() {
  ClipListModel model(nullptr);
  model.setEntries({makeEntry("1", QStringLiteral("Clip 1"))});
  QVERIFY(!(model.flags(model.index(0, 0)) & Qt::ItemIsEditable));
}

void ClipListModelTest::filtersQuotedExactMatches() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("exact", QStringLiteral("hello my text world")),
      makeEntry("split", QStringLiteral("my other text")),
      makeEntry("reversed", QStringLiteral("text my")),
  });

  model.setFilter(QStringLiteral("\"my text\""));
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("exact"));

  model.setFilter(QStringLiteral("my text"));
  QCOMPARE(model.rowCount(), 3);
}

void ClipListModelTest::filtersCaseSensitively() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("upper", QStringLiteral("MyMedia Clip")),
      makeEntry("lower", QStringLiteral("mymedia clip")),
      makeEntry("decoded", QStringLiteral("preview only")),
  });
  model.updateEntryFullText(QStringLiteral("decoded"), QStringLiteral("Full MyMedia Text"));

  model.setFilter(QStringLiteral("MyMedia"));
  QCOMPARE(model.rowCount(), 3);

  model.setCaseSensitive(true);
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("upper"));
  QCOMPARE(model.entryAt(1)->entryId, QStringLiteral("decoded"));

  model.setCaseSensitive(false);
  QCOMPARE(model.rowCount(), 3);
}

void ClipListModelTest::filtersWithRegex() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("1", QStringLiteral("mymedia is does")),
      makeEntry("2", QStringLiteral("mymedia alone")),
  });

  model.setRegexEnabled(true);
  model.setFilter(QStringLiteral("mymedia.*does"));
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("1"));

  model.setFilter(QStringLiteral("[unclosed"));
  QCOMPARE(model.rowCount(), 0);
}

void ClipListModelTest::excludesMatchesWithNotFilter() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("1", QStringLiteral("alpha beta")),
      makeEntry("2", QStringLiteral("alpha gamma")),
      makeEntry("3", QStringLiteral("gamma only")),
  });

  model.setFilter(QStringLiteral("alpha not:beta"));
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("2"));

  model.setFilter(QStringLiteral("not:\"alpha gamma\""));
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("1"));
  QCOMPARE(model.entryAt(1)->entryId, QStringLiteral("3"));

  model.setFilter(QStringLiteral("not:"));
  QCOMPARE(model.rowCount(), 3);
}

void ClipListModelTest::exposesHighlightTermsThatMatchTheFilter() {
  ClipListModel model(nullptr);
  model.setFilter(QStringLiteral("not:secret \"two words\" type:text Kono"));

  // Negated terms and type filters paint nothing; quoted phrases stay whole.
  const CommonUi::SearchHighlightSet plain = model.highlightSet();
  QCOMPARE(plain.terms.size(), 2);
  QCOMPARE(plain.terms.at(0).text, QStringLiteral("two words"));
  QCOMPARE(plain.terms.at(1).text, QStringLiteral("Kono"));
  QVERIFY(!plain.terms.at(1).caseSensitive);
  QVERIFY(!plain.terms.at(1).usesRegex());

  model.setCaseSensitive(true);
  QVERIFY(model.highlightSet().terms.at(1).caseSensitive);

  model.setRegexEnabled(true);
  model.setFilter(QStringLiteral("ko.*"));
  QVERIFY(model.highlightSet().terms.at(0).usesRegex());
}

void ClipListModelTest::filtersByEntryType() {
  ClipListModel model(nullptr);
  model.setEntries({
      makeEntry("text", QStringLiteral("plain note")),
      ClipEntry("2\t[[ binary data png ]]", QStringLiteral("image"),
                QStringLiteral("[Image: png]"), QStringLiteral("[image: png]"), true,
                QStringLiteral("png")),
      makeEntry("spotify", QStringLiteral("https://open.spotify.com/track/4cOdK2wGLETKBW3PvgPWqT")),
      makeEntry("soundcloud", QStringLiteral("https://soundcloud.com/artist/song-title")),
  });

  model.setFilter(QStringLiteral("type:image"));
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("image"));

  model.setFilter(QStringLiteral("type:song"));
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.entryAt(0)->entryId, QStringLiteral("spotify"));
  QCOMPARE(model.entryAt(1)->entryId, QStringLiteral("soundcloud"));

  model.setFilter(QStringLiteral("type:text"));
  QCOMPARE(model.rowCount(), 3);

  model.setFilter(QStringLiteral("type:unknown"));
  QCOMPARE(model.rowCount(), 0);
}

QTEST_MAIN(ClipListModelTest)
#include "cliplistmodel_test.moc"

