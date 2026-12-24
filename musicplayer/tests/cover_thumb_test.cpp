#include "metadata/tag_reader.h"
#include "ui/cover_thumbs.h"
#include "ui/cover_art.h"
#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QtTest>
#include <atomic>
#include <thread>

namespace {

/// Four silent MPEG-1 Layer III frames - 417 bytes each - which is the smallest
/// file TagLib accepts as an MP3 and so the smallest box a cover can live in.
QByteArray mp3Frames() {
  QByteArray frames;
  for (int frame = 0; frame < 4; ++frame) {
    frames += QByteArray::fromHex("fffb90c0") + QByteArray(413, '\0');
  }
  return frames;
}

/// One song in the fixture, with `cover` embedded in its tag the way the app does
/// it. Empty when either step failed, which the callers treat as "a song with no
/// art" and assert on: a fixture that silently writes nothing would test nothing.
QString makeSong(const QDir &dir, const QString &name, const QColor &cover) {
  const QString song = dir.filePath(name + QStringLiteral(".mp3"));
  QFile file(song);
  if (!file.open(QIODevice::WriteOnly) || file.write(mp3Frames()) < 0) {
    return {};
  }
  file.close();

  if (!cover.isValid()) {
    return song;
  }

  QImage art(200, 260, QImage::Format_RGB32);
  art.fill(cover);
  const QString imagePath = dir.filePath(name + QStringLiteral(".jpg"));
  return art.save(imagePath) && TagReader::writeAlbumArt(song, imagePath) ? song
                                                                          : QString();
}

/// The key a view files a song under: the resolved path when there is one.
QString keyFor(const QString &path) {
  const QString canonical = QFileInfo(path).canonicalFilePath();
  return canonical.isEmpty() ? path : canonical;
}

/// A song the view has on screen, in the cell of the row it is given.
CoverThumbs::Row rowFor(const QString &song, int row, bool onScreen = true) {
  return {keyFor(song), song,
          QRect(0, row * 20, CoverThumbs::kThumbLogicalSize, CoverThumbs::kThumbLogicalSize),
          onScreen};
}

/// A small JPEG standing in for a downloaded artist avatar.
QString makeAvatar(const QDir &dir, const QString &name, const QColor &color) {
  QImage image(48, 48, QImage::Format_RGB32);
  image.fill(color);
  const QString path = dir.filePath(name + QStringLiteral(".jpg"));
  return image.save(path, "JPEG", 90) ? path : QString();
}

/// What the table does around a paint: hands over the rows on screen, then draws
/// them. The rows it hands over are the rows it can see, not the rows the paint
/// event happened to touch.
void paintRows(CoverThumbs::Store &store, QImage &canvas,
               const QList<CoverThumbs::Row> &rows) {
  store.setVisibleRows(rows);
  QPainter painter(&canvas);
  for (const CoverThumbs::Row &row : rows) {
    store.draw(&painter, row.cell, row.key);
  }
}

} // namespace

/// The store is the whole of the album-art column's budget: what it reads, when
/// it stops asking, and how much RAM it keeps afterwards.
class CoverThumbTest : public QObject {
  Q_OBJECT

private:
  QTemporaryDir m_root;
  QDir m_songs;
  QImage m_canvas{60, 200, QImage::Format_ARGB32};

private slots:
  void initTestCase();
  void asksForTheRowsOnScreenAndNotForOthers();
  void aRepaintOfOneRowKeepsTheRestQueued();
  void aFileWithNoArtIsAskedForOnce();
  void theCapHoldsWhatItWasGivenRoomFor();
  void invalidateMakesASongAskForItsCoverAgain();
  void aScrollDropsTheRowsThatLeftTheView();
  void thumbnailIsASquareOfTheCellSize();
  void coverArtFillsTheFrameAtBothPixelRatios();
  void artistAvatarsAreDecodedAtTheCacheSize();
  void artistAvatarFitsTheWholeImageInsideTheCircle();
  void thePreloadMarginGoesOnceTheViewStopsScrolling();
  void anIdleViewKeepsWhatItsFirstPaintLoaded();
  void scrollingThroughArtistsStaysUnderTheBudget();
  void parallelReadsOfMissingFilesDoNotCorruptTheHeap();
};

void CoverThumbTest::coverArtFillsTheFrameAtBothPixelRatios() {
  QImage source(90, 60, QImage::Format_RGB32);
  source.fill(Qt::red);
  QPainter sourcePainter(&source);
  sourcePainter.fillRect(QRect(15, 0, 30, 60), Qt::green);
  sourcePainter.fillRect(QRect(45, 0, 30, 60), Qt::blue);
  sourcePainter.end();

  for (qreal dpr : {1.0, 2.0}) {
    const QPixmap result = CoverArt::render(source, 40, dpr);
    QCOMPARE(result.devicePixelRatio(), dpr);
    const QImage image = result.toImage();
    QCOMPARE(image.size(), QSize(qRound(40 * dpr), qRound(40 * dpr)));
    const int y = qRound(20 * dpr);
    const QColor left = image.pixelColor(qRound(10 * dpr), y);
    const QColor right = image.pixelColor(qRound(30 * dpr), y);
    QVERIFY(left.green() > 200 && left.red() < 30);
    QVERIFY(right.blue() > 200 && right.red() < 30);
    QCOMPARE(image.pixelColor(qRound(39 * dpr), y).alpha(), 255);
    QCOMPARE(image.pixelColor(0, 0).alpha(), 0);

    // A null cover renders the elevated CD placeholder: the spindle hole keeps
    // the frame colour while the ring carries the muted-text ink.
    const QImage noArt = CoverArt::render(QImage(), 40, dpr).toImage();
    QCOMPARE(noArt.size(), QSize(qRound(40 * dpr), qRound(40 * dpr)));
    QCOMPARE(noArt.pixelColor(0, 0).alpha(), 0);
    const QPoint hole(qRound(20 * dpr), qRound(20 * dpr));
    const QPoint ring(qRound(20 * dpr), qRound((20 - 19.0 * 40.0 / 48.0) * dpr));
    QCOMPARE(noArt.pixelColor(hole).alpha(), 255);
    QCOMPARE(noArt.pixelColor(ring).alpha(), 255);
    QVERIFY(noArt.pixelColor(hole) != noArt.pixelColor(ring));
  }
}

void CoverThumbTest::initTestCase() {
  QVERIFY(m_root.isValid());
  m_songs = QDir(m_root.path());
}

void CoverThumbTest::asksForTheRowsOnScreenAndNotForOthers() {
  const QString shown = makeSong(m_songs, QStringLiteral("shown"), QColor(Qt::red));
  const QString offScreen = makeSong(m_songs, QStringLiteral("offscreen"), QColor(Qt::blue));
  QVERIFY(!shown.isEmpty());
  QVERIFY(!offScreen.isEmpty());

  CoverThumbs::Store store;
  paintRows(store, m_canvas, {rowFor(shown, 0)});

  QSignalSpy ready(&store, &CoverThumbs::Store::thumbnailReady);
  QVERIFY(ready.wait(5000));
  QCOMPARE(store.entryCount(), 1);
  QVERIFY(store.hasCover(keyFor(shown)));
  // A cover is never read for a row that is not on screen.
  QVERIFY(!store.isKnown(keyFor(offScreen)));
}

void CoverThumbTest::aRepaintOfOneRowKeepsTheRestQueued() {
  QStringList songs;
  for (int row = 0; row < 4; ++row) {
    const QString song = makeSong(m_songs, QStringLiteral("queued%1").arg(row), QColor(Qt::red));
    QVERIFY(!song.isEmpty());
    songs.append(song);
  }

  CoverThumbs::Store store;
  QList<CoverThumbs::Row> rows;
  for (int row = 0; row < songs.size(); ++row) {
    rows.append(rowFor(songs.at(row), row));
  }
  store.setVisibleRows(rows);

  // A cover arriving repaints its own cell and nothing else. That single draw is
  // not a new screen, and treating it as one would drop the three reads still
  // queued behind it.
  QPainter painter(&m_canvas);
  store.draw(&painter, rows.at(0).cell, rows.at(0).key);

  QTRY_VERIFY_WITH_TIMEOUT(store.isKnown(keyFor(songs.at(3))), 10000);
  QCOMPARE(store.entryCount(), 4);
}

void CoverThumbTest::aFileWithNoArtIsAskedForOnce() {
  const QString song = makeSong(m_songs, QStringLiteral("bare"), QColor());
  QVERIFY(!song.isEmpty());

  CoverThumbs::Store store;
  paintRows(store, m_canvas, {rowFor(song, 1)});

  // "Nothing to draw" is the answer that has to be remembered, or every repaint
  // of the row would open the file again.
  QTRY_VERIFY_WITH_TIMEOUT(store.isKnown(keyFor(song)), 5000);
  QVERIFY(!store.hasCover(keyFor(song)));

  QSignalSpy ready(&store, &CoverThumbs::Store::thumbnailReady);
  paintRows(store, m_canvas, {rowFor(song, 1)});
  QCOMPARE(store.entryCount(), 1);
  QCOMPARE(ready.count(), 0);

  // The no-art row still draws the CD placeholder: a ring with a see-through
  // spindle hole, not a filled square, and its cache is keyed by the tint.
  const QPixmap pixmap = CoverArt::nocoverPixmap(48, 1.0, QColor(Qt::red));
  QVERIFY(!pixmap.isNull());
  const QImage icon = pixmap.toImage();
  QCOMPARE(icon.size(), QSize(48, 48));
  QCOMPARE(icon.pixelColor(0, 0).alpha(), 0);
  QCOMPARE(icon.pixelColor(24, 24).alpha(), 0);
  QCOMPARE(icon.pixelColor(24, 5).alpha(), 255);
  QCOMPARE(icon.pixelColor(24, 5).red(), 255);
  QVERIFY(icon.pixelColor(24, 5).green() < 30);
  const QImage blueIcon =
      CoverArt::nocoverPixmap(48, 1.0, QColor(Qt::blue)).toImage();
  QVERIFY(blueIcon.pixelColor(24, 5).blue() > 200);
  QVERIFY(blueIcon.pixelColor(24, 5).red() < 30);

  QImage canvas(48, 48, QImage::Format_ARGB32);
  canvas.fill(Qt::black);
  {
    QPainter painter(&canvas);
    store.draw(&painter, QRect(0, 0, 48, 48), keyFor(song));
  }
  // The table cell has the elevated frame behind the CD glyph, so the hole
  // shows the frame while the ring carries the placeholder ink.
  QVERIFY(canvas.pixelColor(24, 24) != canvas.pixelColor(24, 5));
  QVERIFY(canvas.pixelColor(0, 0) == QColor(Qt::black));
}

void CoverThumbTest::theCapHoldsWhatItWasGivenRoomFor() {
  QStringList songs;
  for (int i = 0; i < 4; ++i) {
    const QString song = makeSong(m_songs, QString::number(i), QColor(Qt::green));
    QVERIFY(!song.isEmpty());
    songs.append(song);
  }

  CoverThumbs::Store store;
  paintRows(store, m_canvas, {rowFor(songs.first(), 0)});
  QSignalSpy first(&store, &CoverThumbs::Store::thumbnailReady);
  QVERIFY(first.wait(5000));

  // Room for exactly one cover, and then a screenful of them.
  store.setByteBudget(store.bytesUsed());
  QCOMPARE(store.entryCount(), 1);

  QSignalSpy ready(&store, &CoverThumbs::Store::thumbnailReady);
  QList<CoverThumbs::Row> rows;
  for (int row = 0; row < songs.size(); ++row) {
    rows.append(rowFor(songs.at(row), row));
  }
  paintRows(store, m_canvas, rows);

  QTRY_VERIFY_WITH_TIMEOUT(store.entryCount() == 1 && ready.count() >= 1, 10000);
  QVERIFY(store.bytesUsed() <= store.byteBudget());
}

void CoverThumbTest::invalidateMakesASongAskForItsCoverAgain() {
  const QString song = makeSong(m_songs, QStringLiteral("rewritten"), QColor(Qt::red));
  QVERIFY(!song.isEmpty());

  CoverThumbs::Store store;
  paintRows(store, m_canvas, {rowFor(song, 0)});
  QSignalSpy ready(&store, &CoverThumbs::Store::thumbnailReady);
  QVERIFY(ready.wait(5000));

  store.invalidate(song);
  QVERIFY(!store.isKnown(keyFor(song)));
  QCOMPARE(store.bytesUsed(), 0);

  paintRows(store, m_canvas, {rowFor(song, 0)});
  QVERIFY(ready.wait(5000));
  QVERIFY(store.hasCover(keyFor(song)));
}

void CoverThumbTest::aScrollDropsTheRowsThatLeftTheView() {
  const QString above = makeSong(m_songs, QStringLiteral("scroll-above"), QColor(Qt::red));
  const QString below = makeSong(m_songs, QStringLiteral("scroll-below"), QColor(Qt::blue));
  QVERIFY(!above.isEmpty());
  QVERIFY(!below.isEmpty());

  CoverThumbs::Store store;
  store.setVisibleRows({rowFor(above, 0), rowFor(below, 1)});
  QTRY_VERIFY_WITH_TIMEOUT(store.isKnown(keyFor(below)), 5000);
  QVERIFY(store.isKnown(keyFor(above)));

  // A row that scrolled away is gone at once, not at the next eviction pass.
  store.setVisibleRows({rowFor(below, 1)});
  QVERIFY(!store.isKnown(keyFor(above)));
  QVERIFY(store.hasCover(keyFor(below)));
  QCOMPARE(store.entryCount(), 1);
}

void CoverThumbTest::thumbnailIsASquareOfTheCellSize() {
  const QString song =
      makeSong(m_songs, QStringLiteral("square"), QColor(QStringLiteral("#ff0000")));

  QVERIFY(!song.isEmpty());

  const QImage thumb = TagReader::albumArtThumbnail(song, CoverThumbs::kThumbLogicalSize);
  QCOMPARE(thumb.size(), QSize(CoverThumbs::kThumbLogicalSize, CoverThumbs::kThumbLogicalSize));
  QCOMPARE(thumb.format(), QImage::Format_RGB16);
  // A 200x260 cover: the crop takes the middle square, so the centre is still the
  // colour it was painted with.
  QCOMPARE(thumb.pixelColor(9, 9).red(), 255);

  const QString bare = makeSong(m_songs, QStringLiteral("nothing"), QColor());
  QVERIFY(!bare.isEmpty());
  QVERIFY(TagReader::albumArtThumbnail(bare, CoverThumbs::kThumbLogicalSize).isNull());
}

void CoverThumbTest::artistAvatarsAreDecodedAtTheCacheSize() {
  const QString shown = makeAvatar(m_songs, QStringLiteral("shown"), Qt::red);
  const QString hidden = makeAvatar(m_songs, QStringLiteral("hidden"), Qt::blue);
  QVERIFY(!shown.isEmpty());
  QVERIFY(!hidden.isEmpty());

  CoverThumbs::ArtistStore store;
  QSignalSpy ready(&store, &CoverThumbs::Cache::thumbnailReady);
  store.setVisible({{shown, shown, true}});
  QVERIFY(ready.wait(5000));

  const QImage avatar = store.image(shown);
  QCOMPARE(avatar.size(),
           QSize(CoverThumbs::kThumbLogicalSize, CoverThumbs::kThumbLogicalSize));
  QCOMPARE(avatar.format(), QImage::Format_RGB16);
  // An avatar is never read for a row that is not on screen.
  QVERIFY(!store.isKnown(hidden));
  QVERIFY(store.image(hidden).isNull());
}

void CoverThumbTest::artistAvatarFitsTheWholeImageInsideTheCircle() {
  QImage source(80, 40, QImage::Format_RGB32);
  source.fill(Qt::green);
  QPainter sourcePainter(&source);
  sourcePainter.fillRect(QRect(0, 0, 15, 40), Qt::yellow);
  sourcePainter.fillRect(QRect(65, 0, 15, 40), Qt::magenta);
  sourcePainter.end();

  const QString avatarPath = m_songs.filePath(QStringLiteral("wide-avatar.png"));
  QVERIFY(source.save(avatarPath, "PNG"));

  CoverThumbs::ArtistStore store;
  QSignalSpy ready(&store, &CoverThumbs::Cache::thumbnailReady);
  store.setVisible({{avatarPath, avatarPath, true}});
  QVERIFY(ready.wait(5000));

  const QImage avatar = store.image(avatarPath);
  QCOMPARE(avatar.size(), QSize(CoverThumbs::kThumbLogicalSize, CoverThumbs::kThumbLogicalSize));

  QImage canvas(29, 29, QImage::Format_ARGB32);
  const QColor background(30, 40, 50);
  canvas.fill(background);
  {
    QPainter painter(&canvas);
    CoverThumbs::drawRoundedImage(&painter, QRect(2, 2, 25, 25), avatar, 12.5);
  }

  // The source's side markers remain visible at the corresponding edges, and
  // the fitted image leaves its unused top/bottom area transparent.
  QCOMPARE(canvas.pixelColor(5, 14), QColor(Qt::yellow));
  QCOMPARE(canvas.pixelColor(23, 14), QColor(Qt::magenta));
  QCOMPARE(canvas.pixelColor(14, 7), background);
}

void CoverThumbTest::thePreloadMarginGoesOnceTheViewStopsScrolling() {
  QStringList avatars;
  for (int row = 0; row < 5; ++row) {
    const QString avatar = makeAvatar(m_songs, QStringLiteral("margin%1").arg(row), Qt::green);
    QVERIFY(!avatar.isEmpty());
    avatars.append(avatar);
  }
  const auto window = [&avatars](int firstOnScreen, int lastOnScreen) {
    QList<CoverThumbs::Item> items;
    for (int row = 0; row < avatars.size(); ++row) {
      items.append({avatars.at(row), avatars.at(row),
                    row >= firstOnScreen && row <= lastOnScreen});
    }
    return items;
  };

  CoverThumbs::ArtistStore store;
  store.setIdleEvictionMs(60);
  // The first paint is not a scroll, so everything it asked for stays.
  store.setVisible(window(0, 1));
  QTRY_COMPARE_WITH_TIMEOUT(store.entryCount(), 5, 10000);

  // Scrolling one row down arms the eviction; once the view stands still, the
  // rows outside it are not worth the RAM.
  store.setVisible(window(1, 2));
  QTRY_COMPARE_WITH_TIMEOUT(store.entryCount(), 2, 10000);
  QVERIFY(store.hasImage(avatars.at(1)));
  QVERIFY(store.hasImage(avatars.at(2)));
  QVERIFY(!store.isKnown(avatars.at(0)));
  QVERIFY(!store.isKnown(avatars.at(3)));

  // Scrolling back reads the dropped row again rather than drawing a blank.
  store.setVisible(window(0, 1));
  QTRY_VERIFY_WITH_TIMEOUT(store.hasImage(avatars.at(0)), 10000);
}

void CoverThumbTest::anIdleViewKeepsWhatItsFirstPaintLoaded() {
  QStringList avatars;
  for (int row = 0; row < 4; ++row) {
    const QString avatar = makeAvatar(m_songs, QStringLiteral("idle%1").arg(row), Qt::green);
    QVERIFY(!avatar.isEmpty());
    avatars.append(avatar);
  }
  QList<CoverThumbs::Item> items;
  for (int row = 0; row < avatars.size(); ++row) {
    items.append({avatars.at(row), avatars.at(row), row < 2});
  }

  CoverThumbs::ArtistStore store;
  store.setIdleEvictionMs(40);
  store.setVisible(items);
  QTRY_COMPARE_WITH_TIMEOUT(store.entryCount(), 4, 10000);

  // No scroll happened, so nothing runs a timer over the cache: repainting the
  // same rows leaves every entry where it is.
  QTest::qWait(200);
  store.setVisible(items);
  QTest::qWait(200);
  QCOMPARE(store.entryCount(), 4);
}

void CoverThumbTest::scrollingThroughArtistsStaysUnderTheBudget() {
  QStringList avatars;
  for (int row = 0; row < 12; ++row) {
    const QString avatar = makeAvatar(m_songs, QStringLiteral("budget%1").arg(row), Qt::green);
    QVERIFY(!avatar.isEmpty());
    avatars.append(avatar);
  }

  CoverThumbs::ArtistStore store;
  store.setByteBudget(3 * 1024);
  for (int step = 0; step < 10; ++step) {
    // Three rows on screen and two of preload, the way the table hands them over.
    QList<CoverThumbs::Item> items;
    for (int row = step; row < step + 5 && row < avatars.size(); ++row) {
      items.append({avatars.at(row), avatars.at(row), row < step + 3});
    }
    store.setVisible(items);
    QTest::qWait(20);

    // However far the view scrolls, it holds at most its own window, and never
    // more pixels than it was given room for.
    QVERIFY(store.entryCount() <= 5);
    QVERIFY(store.bytesUsed() <= store.byteBudget());
  }
}

void CoverThumbTest::parallelReadsOfMissingFilesDoNotCorruptTheHeap() {
  const QString missing = m_songs.filePath(QStringLiteral("no-such-file.mp3"));
  QVERIFY(!QFileInfo::exists(missing));

  std::atomic<bool> readSomething{false};
  const auto readMissing = [&] {
    for (int i = 0; i < 10000; ++i) {
      if (!TagReader::albumArtThumbnail(missing, CoverThumbs::kThumbLogicalSize).isNull()) {
        readSomething = true;
      }
    }
  };

  std::thread first(readMissing);
  std::thread second(readMissing);
  first.join();
  second.join();

  QVERIFY(!readSomething.load());
}


QTEST_MAIN(CoverThumbTest)
#include "cover_thumb_test.moc"
