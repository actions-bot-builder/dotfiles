#include "models/play_history.h"
#include "ui/play_history_popover.h"

#include <QListWidget>
#include <QtTest>

namespace {

TrackItem track(const QString &path, const QString &title = QString()) {
  TrackItem item;
  item.filePath = path;
  item.title = title;
  return item;
}

} // namespace

class PlayHistoryTest : public QObject {
  Q_OBJECT

private slots:
  void testNewestFirstAndCap();
  void testReplayMovesToFront();
  void testEmptyPathIgnored();
  void testClear();
  void testPopoverShowsArtistThenTitle();
};

void PlayHistoryTest::testNewestFirstAndCap() {
  PlayHistory history;
  for (int i = 0; i < PlayHistory::kLimit + 5; ++i) {
    history.record(track(QStringLiteral("/music/%1.mp3").arg(i)),
                   QStringLiteral("Playlist %1").arg(i));
  }

  QCOMPARE(history.size(), PlayHistory::kLimit);
  QCOMPARE(history.entries().first().track.filePath, QStringLiteral("/music/24.mp3"));
  QCOMPARE(history.entries().first().playlistName, QStringLiteral("Playlist 24"));
  QCOMPARE(history.entries().last().track.filePath, QStringLiteral("/music/5.mp3"));
  QCOMPARE(history.entries().last().playlistName, QStringLiteral("Playlist 5"));
  QVERIFY(history.at(PlayHistory::kLimit) == nullptr);
  QVERIFY(history.at(-1) == nullptr);
}

void PlayHistoryTest::testReplayMovesToFront() {
  PlayHistory history;
  history.record(track(QStringLiteral("/music/a.mp3"), QStringLiteral("A")),
                 QStringLiteral("First"));
  history.record(track(QStringLiteral("/music/b.mp3"), QStringLiteral("B")),
                 QStringLiteral("Second"));
  history.record(track(QStringLiteral("/music/a.mp3"), QStringLiteral("A")),
                 QStringLiteral("Other"));

  QCOMPARE(history.size(), 2);
  QCOMPARE(history.entries().first().track.filePath, QStringLiteral("/music/a.mp3"));
  QCOMPARE(history.entries().first().playlistName, QStringLiteral("Other"));
  QCOMPARE(history.entries().last().track.filePath, QStringLiteral("/music/b.mp3"));
}

void PlayHistoryTest::testEmptyPathIgnored() {
  PlayHistory history;
  history.record(track(QString()), QStringLiteral("Nowhere"));
  QVERIFY(history.isEmpty());
}

void PlayHistoryTest::testClear() {
  PlayHistory history;
  history.record(track(QStringLiteral("/music/a.mp3")), QString());
  QVERIFY(!history.isEmpty());

  history.clear();
  QVERIFY(history.isEmpty());
  QCOMPARE(history.size(), 0);
}

void PlayHistoryTest::testPopoverShowsArtistThenTitle() {
  TrackItem withArtist;
  withArtist.filePath = QStringLiteral("/music/a.mp3");
  withArtist.artist = QStringLiteral("Artist");
  withArtist.title = QStringLiteral("Title");
  TrackItem titleOnly;
  titleOnly.filePath = QStringLiteral("/music/b.mp3");
  titleOnly.title = QStringLiteral("Only Title");

  PlayHistoryPopover popover(
      {PlayHistoryEntry{withArtist, QStringLiteral("Playlist")},
       PlayHistoryEntry{titleOnly, QString()}});
  auto *list = popover.findChild<QListWidget *>();
  QVERIFY(list);
  QCOMPARE(list->count(), 2);
  QCOMPARE(list->item(0)->text(), QStringLiteral("Artist - Title"));
  QCOMPARE(list->item(1)->text(), QStringLiteral("Only Title"));

  PlayHistoryPopover empty({});
  auto *emptyList = empty.findChild<QListWidget *>();
  QVERIFY(emptyList);
  QCOMPARE(emptyList->count(), 1);
  QVERIFY(!(emptyList->item(0)->flags() & Qt::ItemIsEnabled));
}

QTEST_MAIN(PlayHistoryTest)
#include "play_history_test.moc"
