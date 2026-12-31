#include "metadata/tag_reader.h"
#include "models/library_filter_proxy.h"
#include "models/track_model.h"
#include "ui/cover_thumbs.h"
#include "ui/track_icons.h"
#include "ui/track_table.h"
#include <common-qt/hover_popover.h>
#include <common-qt/theme.h>
#include <common-qt/proxy_style.h>
#include <common-qt/search_highlighter.h>
#include <common-qt/widgets.h>
#include <common-qt/text_utils.h>
#include <QCommonStyle>
#include <QFile>
#include <QImage>
#include <QLabel>
#include <QPainter>
#include <QProxyStyle>
#include <QSignalSpy>
#include <QStyledItemDelegate>
#include <QTemporaryDir>
#include <QtTest>

namespace {

TrackItem makeTrack(const QString &path, const QString &title, qint64 durationMs) {
  TrackItem track;
  track.filePath = path;
  track.canonicalPath = path;
  track.title = title;
  track.durationMs = durationMs;
  return track;
}

/// The stored order of the rows the proxy is showing, read from the title column.
QStringList displayedTitles(const LibraryFilterProxy &proxy) {
  QStringList titles;
  for (int row = 0; row < proxy.rowCount(); ++row) {
    titles.append(proxy.data(proxy.index(row, TrackModel::ColTitle)).toString());
  }
  return titles;
}

/// A table the test can hand a drop directly: Qt only delivers QDropEvents while a
/// real drag is running, so sendEvent() never reaches the handler.
class TestTrackTable : public TrackTable {
public:
  using TrackTable::TrackTable;
  void drop(QDropEvent *event) { dropEvent(event); }
  void dragMove(QDragMoveEvent *event) { dragMoveEvent(event); }
};

class CapturingItemTextStyle final : public QProxyStyle {
public:
  CapturingItemTextStyle() : QProxyStyle(new QCommonStyle) {}

  mutable QString capturedText;
  mutable Qt::TextElideMode capturedElideMode = Qt::ElideRight;

  void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                   const QWidget *widget = nullptr) const override {
    if (element == CE_ItemViewItem) {
      const auto *itemOption = qstyleoption_cast<const QStyleOptionViewItem *>(option);
      if (itemOption && itemOption->text.startsWith(QStringLiteral("string"))) {
        capturedText = itemOption->text;
        capturedElideMode = itemOption->textElideMode;
      }
    }
    QProxyStyle::drawControl(element, option, painter, widget);
  }
};

class RecordingRectDelegate final : public QStyledItemDelegate {
public:
  using QStyledItemDelegate::QStyledItemDelegate;

  mutable QList<QRect> rects;

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override {
    if (index.row() == 0) {
      rects.append(option.rect);
    }
    QStyledItemDelegate::paint(painter, option, index);
  }
};

/// Three songs stored in neither title nor length order, so any sort shows as a change.
struct TableViewFixture {
  TrackModel model;
  LibraryFilterProxy proxy;
  TestTrackTable table;

  TableViewFixture() {
    model.setTracks({makeTrack(QStringLiteral("/music/c.mp3"), QStringLiteral("C"), 180000),
                     makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"), 60000),
                     makeTrack(QStringLiteral("/music/b.mp3"), QStringLiteral("B"), 120000)});
    model.setReorderable(true);
    proxy.setSourceModel(&model);
    proxy.setViewMode(LibraryFilterProxy::PlaylistView);
    table.setModel(&proxy);
    table.setSelectionBehavior(QAbstractItemView::SelectRows);
    table.setSortingEnabled(true);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
  }

  QHeaderView *header() const { return table.horizontalHeader(); }

  /// What the app does when it opens a playlist: indicator off, rows in stored order.
  void showStoredOrder() {
    header()->setSortIndicator(-1, Qt::AscendingOrder);
    proxy.clearSort();
  }
};

} // namespace

class TrackViewTest : public QObject {
  Q_OBJECT

private slots:
  void unsortedTableShowsTheStoredOrderWithNoIndicator();
  void headerClickSortsThroughTheProxy();
  void clearingTheIndicatorRestoresTheStoredOrder();
  void droppingRowsReportsTheStoredBlockAndItsNeighbour();
  void droppingFilesFromADesktopReportsTheirPaths();
  void aDragCarriesTheSameSongsHoweverTheViewIsSorted();
  void theTableOffersOnlyCopiesToDropTargets();
  void playlistDragAdvertisesExternalFileUrls();
  void theGlyphColumnsCarryNoTextForTheStyleToDraw();
  void playlistIconUsesThePackagedFluentAsset();
  void theArtColumnComesLastSoStoredNumbersStillMatch();
  void theCheckColumnSortsByMembership();
  void hoveringAlbumArtCellShowsPopoverAndUnhoverClearsIt();
  void playlistPopoverShrinksOnFirstHoverOverShorterList();
  void draggingRowsShowsPhantomIndicator();
  void deleteInASearchedListShowsTheTrashPrompt();
  void searchHighlightsVisibleTextCells();
  void artistCirclesRenderAndDispatchClicks();
  void artistAvatarsDoNotChangeChromeWithFollowState();
  void hoverBandTracksTheRowAcrossColumnsAndClearsOnLeave();
  void hoveringCutOffTextShowsExpandedRowPreviewAndHidesInstantly();
  void selectedRowKeepsOneHighlightWhenHovered();
  void selectedRowHoverPreviewKeepsOneBackgroundUnderExpandedCell();
  void artistHintStaysWhileThePointerDoes();
  void artistHintShowsTheLinkedAvatar();
  void trackTableCellElidesAtTheLastFittingCharacter();
};

void TrackViewTest::unsortedTableShowsTheStoredOrderWithNoIndicator() {
  TableViewFixture fx;
  fx.showStoredOrder();

  QCOMPARE(displayedTitles(fx.proxy),
           QStringList({QStringLiteral("C"), QStringLiteral("A"), QStringLiteral("B")}));
  QCOMPARE(fx.header()->sortIndicatorSection(), -1);
}

void TrackViewTest::headerClickSortsThroughTheProxy() {
  TableViewFixture fx;

  fx.header()->setSortIndicator(TrackModel::ColTitle, Qt::AscendingOrder);
  QCOMPARE(displayedTitles(fx.proxy),
           QStringList({QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}));

  // The displayed length ("3:00") is not what sorts; this is the proxy's lessThan().
  fx.header()->setSortIndicator(TrackModel::ColDuration, Qt::AscendingOrder);
  QCOMPARE(displayedTitles(fx.proxy),
           QStringList({QStringLiteral("A"), QStringLiteral("B"), QStringLiteral("C")}));
  fx.header()->setSortIndicator(TrackModel::ColDuration, Qt::DescendingOrder);
  QCOMPARE(displayedTitles(fx.proxy),
           QStringList({QStringLiteral("C"), QStringLiteral("B"), QStringLiteral("A")}));
}

void TrackViewTest::clearingTheIndicatorRestoresTheStoredOrder() {
  TableViewFixture fx;

  fx.header()->setSortIndicator(TrackModel::ColTitle, Qt::DescendingOrder);
  QCOMPARE(displayedTitles(fx.proxy),
           QStringList({QStringLiteral("C"), QStringLiteral("B"), QStringLiteral("A")}));

  // Leaving the playlist: transient sort gone, stored order back.
  fx.showStoredOrder();
  QCOMPARE(fx.header()->sortIndicatorSection(), -1);
  QCOMPARE(displayedTitles(fx.proxy),
           QStringList({QStringLiteral("C"), QStringLiteral("A"), QStringLiteral("B")}));
}

void TrackViewTest::droppingRowsReportsTheStoredBlockAndItsNeighbour() {
  TableViewFixture fx;
  fx.showStoredOrder();

  // The last two stored rows, through the proxy as the table sees them.
  QMimeData *dragged = fx.proxy.mimeData(
      {fx.proxy.index(1, TrackModel::ColTitle), fx.proxy.index(2, TrackModel::ColTitle)});
  QVERIFY(dragged);
  const QStringList draggedPaths = TrackModel::reorderPaths(dragged);
  QCOMPARE(draggedPaths,
           QStringList({QStringLiteral("/music/a.mp3"), QStringLiteral("/music/b.mp3")}));

  QSignalSpy spy(&fx.table, &TrackTable::reorderDropped);
  QVERIFY(spy.isValid());

  // The upper half of a row is the gap above it, so the block lands in front of it.
  const QRect firstRow = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  const QPoint dropPosition(firstRow.center().x(), firstRow.top() + 1);
  QDropEvent event(QPointF(dropPosition), Qt::CopyAction, dragged, Qt::MouseButtons(Qt::NoButton),
                   Qt::KeyboardModifiers(Qt::NoModifier));
  fx.table.drop(&event);

  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).value<QStringList>(), draggedPaths);
  QCOMPARE(spy.at(0).at(1).toString(), QStringLiteral("/music/c.mp3"));
  QCOMPARE(spy.at(0).at(2).toBool(), true);
  QVERIFY(event.isAccepted());
  // A playlist reorder is still recognized even though the drag advertises
  // copy only, so no file manager can act on it as a move.
  QCOMPARE(event.dropAction(), Qt::CopyAction);

  // Anything that is not a reorder of this table is left to the view itself.
  QMimeData unrelated;
  unrelated.setText(QStringLiteral("/music/a.mp3"));
  QDropEvent foreignDrop(QPointF(dropPosition), Qt::MoveAction, &unrelated,
                         Qt::MouseButtons(Qt::NoButton), Qt::KeyboardModifiers(Qt::NoModifier));
  fx.table.drop(&foreignDrop);
  QCOMPARE(spy.count(), 1);

  delete dragged;
}

void TrackViewTest::droppingFilesFromADesktopReportsTheirPaths() {
  TableViewFixture fx;
  const QStringList droppedFiles{QStringLiteral("/music/new one.mp3"),
                                 QStringLiteral("/music/new-two.flac")};

  QMimeData urls;
  urls.setUrls({QUrl::fromLocalFile(droppedFiles.at(0)),
                QUrl::fromLocalFile(droppedFiles.at(1))});

  QSignalSpy filesSpy(&fx.table, &TrackTable::filesDropped);
  QSignalSpy reorderSpy(&fx.table, &TrackTable::reorderDropped);
  QVERIFY(filesSpy.isValid());

  const QRect firstRow = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  QDropEvent event(QPointF(firstRow.center()), Qt::CopyAction, &urls,
                   Qt::MouseButtons(Qt::NoButton), Qt::KeyboardModifiers(Qt::NoModifier));
  fx.table.drop(&event);

  QCOMPARE(filesSpy.count(), 1);
  QCOMPARE(filesSpy.at(0).at(0).value<QStringList>(), droppedFiles);
  QCOMPARE(reorderSpy.count(), 0);
  QVERIFY(event.isAccepted());
}

void TrackViewTest::aDragCarriesTheSameSongsHoweverTheViewIsSorted() {
  TableViewFixture fx;
  const QStringList expected{QStringLiteral("/music/a.mp3"), QStringLiteral("/music/b.mp3")};

  // The same two songs at the rows a sort puts them on: a drag is read in stored
  // order, so the rows they sit at change nothing.
  fx.header()->setSortIndicator(TrackModel::ColTitle, Qt::AscendingOrder);
  QMimeData *fromSortedView = fx.proxy.mimeData(
      {fx.proxy.index(0, TrackModel::ColTitle), fx.proxy.index(1, TrackModel::ColTitle)});
  QVERIFY(fromSortedView);
  QCOMPARE(TrackModel::reorderPaths(fromSortedView), expected);

  fx.showStoredOrder();
  QMimeData *fromStoredOrder = fx.proxy.mimeData(
      {fx.proxy.index(1, TrackModel::ColTitle), fx.proxy.index(2, TrackModel::ColTitle)});
  QVERIFY(fromStoredOrder);
  QCOMPARE(TrackModel::reorderPaths(fromStoredOrder), expected);

  // Rows that are neighbours on screen but not in the file are not a reorder: moving
  // them would push a song nobody touched. Hence the view is laid back in stored
  // order before a drag carries anything.
  fx.header()->setSortIndicator(TrackModel::ColTitle, Qt::AscendingOrder);
  QVERIFY(!fx.proxy.mimeData(
      {fx.proxy.index(1, TrackModel::ColTitle), fx.proxy.index(2, TrackModel::ColTitle)}));

  delete fromSortedView;
  delete fromStoredOrder;
}

void TrackViewTest::theTableOffersOnlyCopiesToDropTargets() {
  TableViewFixture fx;

  // Whether a row may be dragged at all stays the model's call.
  QVERIFY(fx.table.dragEnabled());
  QVERIFY(fx.table.acceptDrops());

  // DragDrop, not InternalMove: the latter strips CopyAction from the drag, so
  // Audacity rejects the file and Dolphin can only offer a move. A copy-only
  // drag also keeps a file manager from moving the library file.
  QCOMPARE(fx.table.dragDropMode(), QAbstractItemView::DragDrop);
  QCOMPARE(fx.table.defaultDropAction(), Qt::CopyAction);
  QCOMPARE(fx.model.supportedDragActions(), Qt::CopyAction);
  // The table drags through the proxy, so it must keep the source's action set.
  QCOMPARE(fx.proxy.supportedDragActions(), Qt::CopyAction);

  const QModelIndex title = fx.model.index(0, TrackModel::ColTitle);
  QVERIFY(title.flags().testFlag(Qt::ItemIsDragEnabled));
  QVERIFY(title.flags().testFlag(Qt::ItemIsDropEnabled));
}

void TrackViewTest::playlistDragAdvertisesExternalFileUrls() {
  TrackModel model;
  TrackItem track = makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"), 60000);
  track.canonicalPath = QStringLiteral("/music/a.mp3");
  model.setTracks({track});
  model.setReorderable(true);

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setViewMode(LibraryFilterProxy::PlaylistView);
  const QStringList formats = proxy.mimeTypes();
  QVERIFY(formats.contains(TrackModel::reorderMimeType()));
  QVERIFY(formats.contains(QStringLiteral("text/uri-list")));

  std::unique_ptr<QMimeData> mime(proxy.mimeData({proxy.index(0, TrackModel::ColTitle)}));
  QVERIFY(mime);
  QVERIFY(mime->hasUrls());
  QCOMPARE(mime->urls(), QList<QUrl>{QUrl::fromLocalFile(QStringLiteral("/music/a.mp3"))});
  QCOMPARE(TrackModel::reorderPaths(mime.get()), QStringList{QStringLiteral("/music/a.mp3")});
}

void TrackViewTest::theGlyphColumnsCarryNoTextForTheStyleToDraw() {
  TrackModel model;
  TrackItem checked = makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"), 60000);
  checked.isInPlaylist = true;
  model.setTracks({checked});

  // The table's delegate paints the mark and the cover off their roles, so neither
  // column has anything left for the style to write.
  QVERIFY(model.data(model.index(0, TrackModel::ColPlaylistCheck), TrackModel::IsInPlaylistRole)
              .toBool());
  QCOMPARE(model.data(model.index(0, TrackModel::ColPlaylistCheck), Qt::DisplayRole).toString(),
           QString());
  QCOMPARE(model.data(model.index(0, TrackModel::ColAlbumArt), Qt::DisplayRole).toString(),
           QString());

  // The playlist header has a glyph, while its text is supplied accessibly.
  QVERIFY(!qvariant_cast<QIcon>(model.headerData(TrackModel::ColPlaylistCheck, Qt::Horizontal,
                                                Qt::DecorationRole)).isNull());
  QCOMPARE(model.headerData(TrackModel::ColPlaylistCheck, Qt::Horizontal, Qt::DisplayRole)
               .toString(),
           QString());
  QCOMPARE(model.headerData(TrackModel::ColAlbumArt, Qt::Horizontal, Qt::DisplayRole).toString(),
           QString());
  QCOMPARE(model.data(model.index(0, TrackModel::ColArtistCircles), Qt::DisplayRole).toString(),
           QString());
  QCOMPARE(model.headerData(TrackModel::ColPlaylistCheck, Qt::Horizontal, Qt::AccessibleTextRole).toString(),
           QStringLiteral("In Playlist"));
  QCOMPARE(model.headerData(TrackModel::ColAlbumArt, Qt::Horizontal, Qt::AccessibleTextRole).toString(),
           QStringLiteral("Album Art"));
  QCOMPARE(model.headerData(TrackModel::ColArtistCircles, Qt::Horizontal, Qt::DisplayRole).toString(),
           QStringLiteral("Links"));
  QVERIFY(!model
               .headerData(TrackModel::ColArtistCircles, Qt::Horizontal, Qt::DecorationRole)
               .isValid());
}

void TrackViewTest::playlistIconUsesThePackagedFluentAsset() {
  QVERIFY(QFile::exists(QStringLiteral(":/musicplayer/icons/fluent_playlist.svg")));
  const QIcon playlist = TrackIcons::playlistIcon();
  QVERIFY(!playlist.isNull());
  const QPixmap iconPixmap = playlist.pixmap(QSize(24, 24));
  QVERIFY(!iconPixmap.isNull());
  QCOMPARE(iconPixmap.size(), QSize(24, 24));

  const QPixmap helperPixmap = TrackIcons::playlistPixmap(24, 1.0);
  QVERIFY(!helperPixmap.isNull());
  QCOMPARE(helperPixmap.size(), QSize(24, 24));
  QCOMPARE(helperPixmap.devicePixelRatio(), 1.0);
}

void TrackViewTest::theArtColumnComesLastSoStoredNumbersStillMatch() {
  // A config remembers widths, visibility and the library's sort by column number, so
  // the numbers an older one was written with still mean the same column. Only the
  // new one is allowed to be a number that was not there before.
  QCOMPARE(TrackModel::ColPlaylistCheck, 0);
  QCOMPARE(TrackModel::ColTitle, 1);
  QCOMPARE(TrackModel::ColArtist, 2);
  QCOMPARE(TrackModel::ColAlbum, 3);
  QCOMPARE(TrackModel::ColDuration, 4);
  QCOMPARE(TrackModel::ColTrackNumber, 5);
  QCOMPARE(TrackModel::ColYear, 6);
  QCOMPARE(TrackModel::ColDate, 7);
  QCOMPARE(TrackModel::ColPath, 8);
  QCOMPARE(TrackModel::ColAlbumArt, 9);
  QCOMPARE(TrackModel::ColArtistCircles, 10);
  QCOMPARE(TrackModel::ColumnCount, 11);
}

void TrackViewTest::theCheckColumnSortsByMembership() {
  TableViewFixture fx;
  fx.model.trackAt(1)->isInPlaylist = true;
  fx.model.updatePlaylistMembership({QStringLiteral("/music/a.mp3")});

  // Ascending puts the songs no playlist holds first; before the mark was an icon this
  // sorted on "✔" against an empty string, which is the same grouping.
  fx.header()->setSortIndicator(TrackModel::ColPlaylistCheck, Qt::AscendingOrder);
  QCOMPARE(displayedTitles(fx.proxy),
           QStringList({QStringLiteral("C"), QStringLiteral("B"), QStringLiteral("A")}));
}

void TrackViewTest::playlistPopoverShrinksOnFirstHoverOverShorterList() {
  TableViewFixture fx;
  fx.showStoredOrder();
  const QString firstPath = fx.model.trackAt(0)->filePath;
  fx.model.updatePlaylistMembership({firstPath, fx.model.trackAt(1)->filePath});
  const QStringList many = {"First", "Second", "Third", "Fourth", "Fifth"};
  const QStringList one = {"First"};
  fx.table.setPlaylistLookup([&](const QString &path, const QString &) {
    return path == firstPath ? many : one;
  });
  const auto hover = [&](int row) {
    const QPoint pos = fx.table.visualRect(fx.proxy.index(row, TrackModel::ColPlaylistCheck)).center();
    QMouseEvent move(QEvent::MouseMove, pos, fx.table.viewport()->mapToGlobal(pos),
                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(fx.table.viewport(), &move);
  };

  hover(0);
  QTRY_COMPARE(fx.table.playlistPopoverPlaylists(), many);
  auto *popup = fx.table.findChild<CommonUi::HoverPopover *>();
  QVERIFY(popup && popup->isVisible());
  const int fiveLineHeight = popup->height();
  hover(1);
  QTRY_COMPARE(fx.table.playlistPopoverPlaylists(), one);
  QVERIFY(popup->isVisible());
  QVERIFY(popup->height() < fiveLineHeight);
  hover(0);
  QTRY_COMPARE(fx.table.playlistPopoverPlaylists(), many);
  QCOMPARE(popup->height(), fiveLineHeight);
}

void TrackViewTest::hoveringAlbumArtCellShowsPopoverAndUnhoverClearsIt() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString songPath = dir.filePath(QStringLiteral("hover-cover.mp3"));
  QByteArray frames;
  for (int frame = 0; frame < 4; ++frame) {
    frames += QByteArray::fromHex("fffb90c0") + QByteArray(413, '\0');
  }
  QFile song(songPath);
  QVERIFY(song.open(QIODevice::WriteOnly));
  QCOMPARE(song.write(frames), frames.size());
  song.close();

  QImage art(120, 120, QImage::Format_RGB32);
  art.fill(QColor(190, 70, 90));
  const QString artPath = dir.filePath(QStringLiteral("hover-cover.png"));
  QVERIFY(art.save(artPath));
  QVERIFY(TagReader::writeAlbumArt(songPath, artPath));

  TableViewFixture fx;
  fx.model.setTracks({makeTrack(songPath, QStringLiteral("Cover"), 60000)});
  fx.showStoredOrder();
  const QRect artCell = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColAlbumArt));
  QMouseEvent move(QEvent::MouseMove, artCell.center(),
                   fx.table.viewport()->mapToGlobal(artCell.center()), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &move);

  // The popover appears once the hover delay passes and the embedded cover is read.
  QTRY_VERIFY_WITH_TIMEOUT(fx.table.isCoverPopoverVisible(), 3000);

  // Moving out of the album art cell (to ColTitle) cancels the preview immediately.
  const QRect titleCell = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  QMouseEvent moveAway(QEvent::MouseMove, titleCell.center(),
                       fx.table.viewport()->mapToGlobal(titleCell.center()), Qt::NoButton,
                       Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &moveAway);
  QVERIFY(!fx.table.isCoverPopoverVisible());
}

void TrackViewTest::draggingRowsShowsPhantomIndicator() {
  TableViewFixture fx;
  fx.showStoredOrder();

  QMimeData *dragged = fx.proxy.mimeData({fx.proxy.index(1, TrackModel::ColTitle)});
  QVERIFY(dragged);

  const QRect targetRow = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  QDragMoveEvent moveEvent(QPointF(targetRow.center().x(), targetRow.top() + 2),
                           Qt::CopyAction, dragged, Qt::MouseButtons(Qt::LeftButton),
                           Qt::KeyboardModifiers(Qt::NoModifier));
  fx.table.dragMove(&moveEvent);
  QVERIFY(moveEvent.isAccepted());
  QCOMPARE(moveEvent.dropAction(), Qt::CopyAction);
  QVERIFY(fx.table.isDropPhantomVisible());
  const QRect topLine = fx.table.dropPhantomRect();
  QVERIFY(topLine.isValid());
  QVERIFY2(topLine.height() >= 2 && topLine.height() <= 6 && topLine.height() < targetRow.height(),
           qPrintable(QStringLiteral("expected thick insertion line, got height %1")
                          .arg(topLine.height())));
  QVERIFY(topLine.width() >= fx.table.viewport()->width() - 2);

  QDragMoveEvent lowerHalfEvent(QPointF(targetRow.center().x(), targetRow.bottom() - 1),
                                Qt::CopyAction, dragged, Qt::MouseButtons(Qt::LeftButton),
                                Qt::KeyboardModifiers(Qt::NoModifier));
  fx.table.dragMove(&lowerHalfEvent);
  const QRect betweenLine = fx.table.dropPhantomRect();
  QCOMPARE(betweenLine.height(), topLine.height());
  const int boundaryY = fx.table.rowViewportPosition(1);
  QVERIFY(betweenLine.top() <= boundaryY && betweenLine.bottom() >= boundaryY);

  delete dragged;
}

/// Delete in a searched list must still start the trash prompt: the prompt row
/// replaces the track, so the filter must not swallow it.
void TrackViewTest::deleteInASearchedListShowsTheTrashPrompt() {
  TableViewFixture fx;
  // Only the title carries the search word, so the prompt really stops matching.
  fx.model.setTracks({makeTrack(QStringLiteral("/music/t01.mp3"), QStringLiteral("Zebra"), 60000),
                      makeTrack(QStringLiteral("/music/t02.mp3"), QStringLiteral("Yak"), 120000)});
  fx.proxy.setSearchText(QStringLiteral("zebra"));
  fx.showStoredOrder();
  fx.table.resize(600, 300);
  QCOMPARE(displayedTitles(fx.proxy), QStringList({QStringLiteral("Zebra")}));

  // The key reaches the window even while the list is filtered (keyClick sends
  // the event straight to the widget, so no window activation is needed).
  fx.table.setCurrentIndex(fx.proxy.index(0, TrackModel::ColTitle));
  QSignalSpy deleteSpy(&fx.table, &TrackTable::deleteRequested);
  QTest::keyClick(&fx.table, Qt::Key_Delete);
  QCOMPARE(deleteSpy.count(), 1);

  // What the window does next: the selected track becomes the prompt row.
  fx.model.setPendingTrashRows({0});
  fx.proxy.setPendingTrashRows({0});
  QCOMPARE(fx.proxy.rowCount(), 1);
  QCOMPARE(fx.proxy.data(fx.proxy.index(0, TrackModel::ColTitle)).toString(),
           QStringLiteral("Move song to trash?"));
  QCOMPARE(fx.proxy.mapToSource(fx.proxy.index(0, TrackModel::ColTitle)).row(), 0);

  // Other selected tracks stay hidden behind the prompt.
  fx.model.setPendingTrashRows({0, 1});
  fx.proxy.setPendingTrashRows({0, 1});
  QCOMPARE(fx.proxy.rowCount(), 1);

  // Cancelling brings the reduced list back.
  fx.model.clearPendingTrashRows();
  fx.proxy.clearPendingTrashRows();
  QCOMPARE(displayedTitles(fx.proxy), QStringList({QStringLiteral("Zebra")}));
}

void TrackViewTest::searchHighlightsVisibleTextCells() {
  TrackModel model;
  TrackItem track = makeTrack(QStringLiteral("/music/alpha.mp3"), QStringLiteral("Alphabet"),
                              60000);
  track.artist = QStringLiteral("Alphabet Artist");
  model.setTracks({track});
  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  TestTrackTable table;
  table.setModel(&proxy);
  table.show();
  QVERIFY(QTest::qWaitForWindowExposed(&table));

  CommonUi::SearchHighlighter highlighter;
  table.setSearchHighlighter(&highlighter);

  const auto paintCellImage = [&table](int column) {
    const QModelIndex index = table.model()->index(0, column);
    QImage image(400, 30, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    QStyleOptionViewItem option;
    option.initFrom(table.viewport());
    option.rect = QRect(0, 0, 400, 30);
    option.widget = table.viewport();
    option.font = table.font();
    table.itemDelegate()->paint(&painter, option, index);
    painter.end();
    return image;
  };

  const QImage plainTitle = paintCellImage(TrackModel::ColTitle);
  const QImage plainArtist = paintCellImage(TrackModel::ColArtist);
  const QImage plainCheck = paintCellImage(TrackModel::ColPlaylistCheck);
  const QImage plainAlbumArt = paintCellImage(TrackModel::ColAlbumArt);
  const QImage plainCircles = paintCellImage(TrackModel::ColArtistCircles);

  highlighter.setQuery(QStringLiteral("alpha"));
  QVERIFY(paintCellImage(TrackModel::ColTitle) != plainTitle);
  QVERIFY(paintCellImage(TrackModel::ColArtist) != plainArtist);
  // The three glyph/art columns have no text to search.
  QVERIFY(paintCellImage(TrackModel::ColPlaylistCheck) == plainCheck);
  QVERIFY(paintCellImage(TrackModel::ColAlbumArt) == plainAlbumArt);
  QVERIFY(paintCellImage(TrackModel::ColArtistCircles) == plainCircles);

  highlighter.setQuery(QString());
  QVERIFY(paintCellImage(TrackModel::ColTitle) == plainTitle);
}

void TrackViewTest::hoverBandTracksTheRowAcrossColumnsAndClearsOnLeave() {
  TableViewFixture fx;
  TrackItem plain = makeTrack(QStringLiteral("/music/plain.mp3"), QStringLiteral("Plain"), 60000);
  TrackItem artist = makeTrack(QStringLiteral("/music/artist.mp3"), QStringLiteral("Artist"), 60000);
  artist.artist = QStringLiteral("Linked Author");
  fx.model.setTracks({plain, artist, plain});
  fx.showStoredOrder();
  fx.table.resize(700, 240);
  fx.table.setColumnWidth(TrackModel::ColArtistCircles, 80);
  fx.table.setArtistLookup([](const QString &name) -> TrackTable::ArtistLinkInfo {
    if (name == QLatin1String("Linked Author")) {
      return {QStringLiteral("https://open.spotify.com/artist/123")};
    }
    return {};
  });
  QApplication::processEvents();
  QCOMPARE(fx.table.hoveredRow(), -1);

  const auto moveAt = [&fx](const QModelIndex &index) {
    const QPoint pos = fx.table.visualRect(index).center();
    QMouseEvent move(QEvent::MouseMove, pos, fx.table.viewport()->mapToGlobal(pos), Qt::NoButton,
                     Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(fx.table.viewport(), &move);
  };

  moveAt(fx.proxy.index(2, TrackModel::ColTitle));
  QCOMPARE(fx.table.hoveredRow(), 2);

  // The avatar starts the artist hint timer; the band still follows it.
  const QModelIndex circles = fx.proxy.index(1, TrackModel::ColArtistCircles);
  const QList<TrackTable::ArtistCircleTarget> targets = TrackTable::artistTargetsForCell(
      fx.table.visualRect(circles), QStringLiteral("Linked Author"),
      [](const QString &name) -> TrackTable::ArtistLinkInfo {
        if (name == QLatin1String("Linked Author")) {
          return {QStringLiteral("https://open.spotify.com/artist/123")};
        }
        return {};
      });
  QCOMPARE(targets.size(), 1);
  const QPoint circle = targets.first().rect.center();
  QMouseEvent circleMove(QEvent::MouseMove, circle, fx.table.viewport()->mapToGlobal(circle),
                         Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &circleMove);
  QVERIFY(fx.table.artistTargetAt(circle).has_value());
  QCOMPARE(fx.table.hoveredRow(), 1);

  // The album art cell starts the cover preview on the same move.
  moveAt(fx.proxy.index(0, TrackModel::ColAlbumArt));
  QCOMPARE(fx.table.hoveredRow(), 0);

  // Painted on that row, and repainted away when the pointer leaves the table.
  const QRect band = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  const QImage hoveredRow = fx.table.viewport()->grab().toImage().copy(band);

  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(fx.table.viewport(), &leave);
  QCOMPARE(fx.table.hoveredRow(), -1);
  const QImage clearedRow = fx.table.viewport()->grab().toImage().copy(band);
  QVERIFY2(clearedRow != hoveredRow, "the hover band was not repainted away");

  // And it comes back on the next move rather than staying cleared.
  moveAt(fx.proxy.index(2, TrackModel::ColTitle));
  QCOMPARE(fx.table.hoveredRow(), 2);
}

void TrackViewTest::hoveringCutOffTextShowsExpandedRowPreviewAndHidesInstantly() {
  TableViewFixture fx;
  const QString longTitle = QStringLiteral("A very long title that is cut off in the column");
  fx.model.setTracks({makeTrack(QStringLiteral("/music/long.mp3"), longTitle, 60000),
                      makeTrack(QStringLiteral("/music/short.mp3"), QStringLiteral("Short"),
                                60000)});
  fx.showStoredOrder();
  fx.table.resize(520, 220);
  fx.table.horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);
  fx.table.setColumnWidth(TrackModel::ColTitle, 70);
  fx.table.setColumnWidth(TrackModel::ColArtist, 60);
  QApplication::processEvents();

  auto *preview = fx.table.findChild<QWidget *>(QStringLiteral("commonUiRowHoverPreview"));
  QVERIFY(preview);
  QVERIFY(!preview->isVisible());

  const auto moveAt = [&fx](int row, int column) {
    const QPoint pos = fx.table.visualRect(fx.proxy.index(row, column)).center();
    QMouseEvent move(QEvent::MouseMove, pos, fx.table.viewport()->mapToGlobal(pos),
                     Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &move);
    QApplication::processEvents();
  };

  moveAt(0, TrackModel::ColTitle);
  QVERIFY(preview->isVisible());
  QCOMPARE(fx.table.viewport()->mapFromParent(preview->pos()).x(),
           fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle)).left());
  QVERIFY(preview->width() > fx.table.columnWidth(TrackModel::ColTitle));
  QCOMPARE(preview->height(), fx.table.rowHeight(0));
  QCOMPARE(fx.table.hoveredRow(), 0);

  // A top-level preview window under the pointer makes the viewport emit
  // Leave and immediately clears both the preview and the hovered row.
  QVERIFY(!preview->isWindow());
  QImage expected(1, 1, QImage::Format_ARGB32_Premultiplied);
  expected.fill(Qt::transparent);
  {
    QPainter painter(&expected);
    painter.fillRect(expected.rect(), CommonUi::themeColor(CommonUi::ColorRole::Surface));
    painter.fillRect(expected.rect(), CommonUi::rowHoverColor());
  }
  const QColor hoveredBackground = expected.pixelColor(0, 0);
  const QImage previewImage = preview->grab().toImage();
  int hoveredPixels = 0;
  for (int y = 0; y < previewImage.height(); ++y) {
    for (int x = 0; x < previewImage.width(); ++x) {
      if (previewImage.pixelColor(x, y) == hoveredBackground) {
        ++hoveredPixels;
      }
    }
  }
  QVERIFY2(hoveredPixels > previewImage.width() * 4,
           "the expanded track row lost the hovered row background");

  // Hovering other cells in the same row hides the title preview so buttons
  // and neighboring columns stay visible and clickable.
  moveAt(0, TrackModel::ColArtistCircles);
  QVERIFY(!preview->isVisible());
  moveAt(0, TrackModel::ColDuration);
  QVERIFY(!preview->isVisible());
  moveAt(0, TrackModel::ColArtist);
  QVERIFY(!preview->isVisible());

  moveAt(0, TrackModel::ColTitle);
  QVERIFY(preview->isVisible());
  moveAt(1, TrackModel::ColTitle);
  QVERIFY(!preview->isVisible());

  moveAt(0, TrackModel::ColTitle);
  QVERIFY(preview->isVisible());
  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(fx.table.viewport(), &leave);
  QVERIFY(!preview->isVisible());
}

void TrackViewTest::selectedRowKeepsOneHighlightWhenHovered() {
  TableViewFixture fx;
  fx.showStoredOrder();
  fx.table.resize(900, 220);
  QApplication::processEvents();
  fx.table.selectRow(0);
  fx.table.setFocus();
  QApplication::processEvents();

  const QImage image = fx.table.viewport()->grab().toImage();
  const QRect rowRect = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  const int scanY = rowRect.top() + 2;
  QVERIFY(scanY >= 0 && scanY < image.height());
  const QColor highlight = image.pixelColor(5, scanY);
  QVERIFY(highlight.isValid());
  for (int x = 5; x < image.width() - 5; ++x) {
    QVERIFY2(image.pixelColor(x, scanY) == highlight,
             qPrintable(QStringLiteral("selected row highlight changed at x=%1").arg(x)));
  }

  // Hover the selected row: the hover overlay must not paint a second tint over it.
  const QRect titleCell = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  const QPoint hoverPosition = titleCell.center();
  QMouseEvent move(QEvent::MouseMove, hoverPosition,
                   fx.table.viewport()->mapToGlobal(hoverPosition), Qt::NoButton, Qt::NoButton,
                   Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &move);
  QCOMPARE(fx.table.hoveredRow(), 0);
  QVERIFY(fx.table.viewport()->grab().toImage() == image);
}

void TrackViewTest::selectedRowHoverPreviewKeepsOneBackgroundUnderExpandedCell() {
  TableViewFixture fx;
  const QString longTitle = QStringLiteral("A very long title that is cut off in the column");
  TrackItem track = makeTrack(QStringLiteral("/music/long.mp3"), longTitle, 60000);
  track.artist = QStringLiteral("Linked Author");
  fx.model.setTracks({track});
  fx.showStoredOrder();
  fx.table.resize(520, 220);
  fx.table.setColumnWidth(TrackModel::ColTitle, 70);
  fx.table.setColumnWidth(TrackModel::ColArtist, 60);
  fx.table.setColumnWidth(TrackModel::ColArtistCircles, 80);
  fx.table.setArtistLookup([](const QString &name) -> TrackTable::ArtistLinkInfo {
    if (name == QLatin1String("Linked Author")) {
      return {QStringLiteral("https://open.spotify.com/artist/123")};
    }
    return {};
  });
  QApplication::processEvents();
  fx.table.selectRow(0);
  fx.table.setFocus();
  QApplication::processEvents();

  const QRect titleCell = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  const QPoint hoverPosition = titleCell.center();
  QMouseEvent move(QEvent::MouseMove, hoverPosition,
                   fx.table.viewport()->mapToGlobal(hoverPosition), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &move);
  QApplication::processEvents();

  auto *preview = fx.table.findChild<QWidget *>(QStringLiteral("commonUiRowHoverPreview"));
  QVERIFY(preview);
  QVERIFY(preview->isVisible());
  QCOMPARE(fx.table.viewport()->mapFromParent(preview->pos()).x(), titleCell.left());
  QVERIFY(preview->width() > fx.table.columnWidth(TrackModel::ColTitle));
  auto *artistDelegate = new RecordingRectDelegate(&fx.table);
  fx.table.setItemDelegateForColumn(TrackModel::ColArtist, artistDelegate);
  QApplication::processEvents();
  artistDelegate->rects.clear();
  const QImage image = preview->grab().toImage();
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  // Only the hovered title cell is in the preview; the artist cell must not be
  // painted inside the title's expanded overlay.
  QVERIFY(artistDelegate->rects.isEmpty());
  const QColor selectionPixel = image.pixelColor(5, 2);
  QVERIFY2(selectionPixel == selection,
           qPrintable(QStringLiteral("preview background at left is %1, expected selection %2")
                          .arg(selectionPixel.name(), selection.name())));
  for (int x = 5; x < image.width() - 5; ++x) {
    QVERIFY2(image.pixelColor(x, 2) == selectionPixel,
             qPrintable(QStringLiteral("selected preview background changed at x=%1: %2")
                            .arg(x)
                            .arg(image.pixelColor(x, 2).name())));
  }

  // Moving onto the truncated artist cell switches the preview to that cell.
  const QRect artistCell = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColArtist));
  const QPoint artistPos = artistCell.center();
  QMouseEvent moveArtist(QEvent::MouseMove, artistPos,
                         fx.table.viewport()->mapToGlobal(artistPos), Qt::NoButton,
                         Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &moveArtist);
  QApplication::processEvents();
  QVERIFY(preview->isVisible());
  QCOMPARE(fx.table.viewport()->mapFromParent(preview->pos()).x(), artistCell.left());
  artistDelegate->rects.clear();
  preview->grab();
  QVERIFY(!artistDelegate->rects.isEmpty());
  QCOMPARE(artistDelegate->rects.last().width(), preview->width());
}

void TrackViewTest::artistHintStaysWhileThePointerDoes() {
  TableViewFixture fx;
  TrackItem artist = makeTrack(QStringLiteral("/music/artist.mp3"), QStringLiteral("Artist"), 60000);
  artist.artist = QStringLiteral("Linked Author");
  fx.model.setTracks({artist});
  fx.showStoredOrder();
  fx.table.resize(700, 200);
  fx.table.setColumnWidth(TrackModel::ColArtistCircles, 80);
  const auto lookup = [](const QString &name) -> TrackTable::ArtistLinkInfo {
    if (name == QLatin1String("Linked Author")) {
      return {QStringLiteral("https://open.spotify.com/artist/123")};
    }
    return {};
  };
  fx.table.setArtistLookup(lookup);
  QApplication::processEvents();

  const QModelIndex circles = fx.proxy.index(0, TrackModel::ColArtistCircles);
  const QList<TrackTable::ArtistCircleTarget> targets = TrackTable::artistTargetsForCell(
      fx.table.visualRect(circles), QStringLiteral("Linked Author"), lookup);
  QCOMPARE(targets.size(), 1);
  const QPoint circle = targets.first().rect.center();
  QMouseEvent move(QEvent::MouseMove, circle, fx.table.viewport()->mapToGlobal(circle),
                   Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &move);
  QTest::qWait(500);
  QVERIFY(fx.table.isArtistHintVisible());

  // It stays while the pointer does: the QToolTip this replaced was hidden by
  // Qt on the Leave its own window caused, so it vanished under the pointer.
  QTest::qWait(500);
  QVERIFY(fx.table.isArtistHintVisible());

  // Moving off the avatar, still inside the table, hides it.
  const QRect titleCell = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColTitle));
  QMouseEvent away(QEvent::MouseMove, titleCell.center(),
                   fx.table.viewport()->mapToGlobal(titleCell.center()), Qt::NoButton,
                   Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &away);
  QVERIFY(!fx.table.isArtistHintVisible());

  // So does leaving the viewport, e.g. for the header.
  QApplication::sendEvent(fx.table.viewport(), &move);
  QTest::qWait(500);
  QVERIFY(fx.table.isArtistHintVisible());
  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(fx.table.viewport(), &leave);
  QVERIFY(!fx.table.isArtistHintVisible());
}

void TrackViewTest::artistHintShowsTheLinkedAvatar() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString avatarPath = dir.filePath(QStringLiteral("avatar.png"));
  QImage avatar(64, 64, QImage::Format_RGB32);
  avatar.fill(QColor(210, 120, 60));
  QVERIFY(avatar.save(avatarPath));

  TableViewFixture fx;
  TrackItem artist = makeTrack(QStringLiteral("/music/artist.mp3"), QStringLiteral("Artist"), 60000);
  artist.artist = QStringLiteral("Linked Author");
  fx.table.resize(700, 200);
  fx.table.setColumnWidth(TrackModel::ColArtistCircles, 80);
  fx.table.setArtistLookup([](const QString &name) -> TrackTable::ArtistLinkInfo {
    if (name == QLatin1String("Linked Author")) {
      return {QStringLiteral("https://open.spotify.com/artist/123")};
    }
    return {};
  });
  fx.table.setArtistPathLookup([avatarPath](const QString &name) {
    return name == QLatin1String("Linked Author") ? avatarPath : QString();
  });
  fx.table.setArtistPreviewPathLookup([avatarPath](const QString &name) {
    return name == QLatin1String("Linked Author") ? avatarPath : QString();
  });
  fx.model.setTracks({artist});
  fx.showStoredOrder();
  QApplication::processEvents();

  const QModelIndex circles = fx.proxy.index(0, TrackModel::ColArtistCircles);
  const QList<TrackTable::ArtistCircleTarget> targets = TrackTable::artistTargetsForCell(
      fx.table.visualRect(circles), QStringLiteral("Linked Author"),
      [](const QString &name) -> TrackTable::ArtistLinkInfo {
        if (name == QLatin1String("Linked Author")) {
          return {QStringLiteral("https://open.spotify.com/artist/123")};
        }
        return {};
      });
  QCOMPARE(targets.size(), 1);
  const QPoint circle = targets.first().rect.center();
  QMouseEvent move(QEvent::MouseMove, circle, fx.table.viewport()->mapToGlobal(circle),
                   Qt::NoButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(fx.table.viewport(), &move);
  QTRY_VERIFY_WITH_TIMEOUT(fx.table.isArtistHintVisible(), 2000);

  auto *avatarLabel = fx.table.findChild<QLabel *>(QStringLiteral("artistHintAvatar"));
  QVERIFY(avatarLabel);
  QTRY_VERIFY(!avatarLabel->pixmap().isNull());
  QVERIFY(avatarLabel->isVisible());
  QCOMPARE(avatarLabel->width(), avatarLabel->height());
  // Three text rows tall, and never smaller than a usable thumbnail.
  QVERIFY(avatarLabel->width() >= 24);
}

void TrackViewTest::artistCirclesRenderAndDispatchClicks() {
  TableViewFixture fx;
  TrackItem partial = makeTrack(QStringLiteral("/music/partial.mp3"), QStringLiteral("P"), 60000);
  partial.artist = QStringLiteral("Linked Author; Missing Author");
  TrackItem complete = makeTrack(QStringLiteral("/music/complete.mp3"), QStringLiteral("C"), 60000);
  complete.artist = QStringLiteral("Linked Author");
  fx.model.setTracks({partial, complete});
  fx.showStoredOrder();
  fx.table.resize(700, 200);
  fx.table.setColumnWidth(TrackModel::ColArtistCircles, 80);

  fx.table.setArtistLookup([](const QString &name) -> TrackTable::ArtistLinkInfo {
    if (name == QLatin1String("Linked Author")) {
      return {QStringLiteral("https://open.spotify.com/artist/123")};
    }
    return {};
  });

  const QRect partialRect = fx.table.visualRect(fx.proxy.index(0, TrackModel::ColArtistCircles));
  const QList<TrackTable::ArtistCircleTarget> partialTargets = TrackTable::artistTargetsForCell(
      partialRect, QStringLiteral("Linked Author; Missing Author"),
      [](const QString &name) -> TrackTable::ArtistLinkInfo {
        if (name == QLatin1String("Linked Author")) {
          return {QStringLiteral("https://open.spotify.com/artist/123")};
        }
        return {};
      });
  QCOMPARE(partialTargets.size(), 2);
  QVERIFY(!partialTargets.at(0).isAddButton);
  QCOMPARE(partialTargets.at(0).authorName, QStringLiteral("Linked Author"));
  QVERIFY(partialTargets.at(1).isAddButton);
  QCOMPARE(partialTargets.at(1).missingAuthors, QStringList{QStringLiteral("Missing Author")});

  const QRect completeRect = fx.table.visualRect(fx.proxy.index(1, TrackModel::ColArtistCircles));
  const QList<TrackTable::ArtistCircleTarget> completeTargets = TrackTable::artistTargetsForCell(
      completeRect, QStringLiteral("Linked Author"),
      [](const QString &name) -> TrackTable::ArtistLinkInfo {
        if (name == QLatin1String("Linked Author")) {
          return {QStringLiteral("https://open.spotify.com/artist/123")};
        }
        return {};
      });
  QCOMPARE(completeTargets.size(), 1);
  QVERIFY(!completeTargets.at(0).isAddButton);

  QSignalSpy openSpy(&fx.table, &TrackTable::artistLinkClicked);
  QSignalSpy addSpy(&fx.table, &TrackTable::addArtistLinkRequested);
  QTest::mouseClick(fx.table.viewport(), Qt::LeftButton, Qt::NoModifier,
                    partialTargets.at(0).rect.center());
  QCOMPARE(openSpy.count(), 1);
  QCOMPARE(openSpy.first().at(0).toString(), QStringLiteral("Linked Author"));
  QCOMPARE(openSpy.first().at(1).toString(), QStringLiteral("https://open.spotify.com/artist/123"));

  QTest::mouseClick(fx.table.viewport(), Qt::LeftButton, Qt::NoModifier,
                    partialTargets.at(1).rect.center());
  QCOMPARE(addSpy.count(), 1);
  QCOMPARE(addSpy.first().at(0).toStringList(), QStringList{QStringLiteral("Missing Author")});
}

void TrackViewTest::artistAvatarsDoNotChangeChromeWithFollowState() {
  const auto paintAvatar = [](std::optional<bool> isFollowing) {
    QImage image(36, 36, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    const QList<TrackTable::ArtistCircleTarget> targets = {
        {QRect(4, 4, 28, 28), false, QString(), QString(), {}, QString(), isFollowing}};
    paintArtistTargets(&painter, targets, nullptr, QFont(), false);
    painter.end();
    return image;
  };

  const QImage plain = paintAvatar(std::nullopt);
  QImage blank(plain.size(), plain.format());
  blank.fill(Qt::transparent);
  QVERIFY(plain != blank);
  QVERIFY(paintAvatar(false) == plain);
  QVERIFY(paintAvatar(true) == plain);
}

void TrackViewTest::trackTableCellElidesAtTheLastFittingCharacter() {
  CommonUi::installProxyStyle(qApp);
  CapturingItemTextStyle captureStyle;
  TrackModel model;
  TrackItem track = makeTrack(QStringLiteral("/music/long.mp3"),
                              QStringLiteral("string loooongstring"), 180000);
  model.setTracks({track});

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setViewMode(LibraryFilterProxy::PlaylistView);

  TestTrackTable table;
  table.setModel(&proxy);
  table.resize(500, 200);
  CommonUi::applyTableStyle(&table);
  table.setStyle(&captureStyle);
  table.horizontalHeader()->setSectionResizeMode(QHeaderView::Fixed);

  // Title and artist both go through the delegate's text painter; either one
  // could regress to Qt's word-boundary elision on its own.
  const auto sweep = [&](int column) {
    const QString expected = QStringLiteral("string lo…");
    int widthForExpected = -1;
    for (int width = 40; width <= 280; ++width) {
      table.setColumnWidth(column, width);
      captureStyle.capturedText.clear();
      table.viewport()->grab();
      QCoreApplication::processEvents();
      if (captureStyle.capturedText == expected) {
        widthForExpected = width;
        break;
      }
    }
    QVERIFY2(widthForExpected >= 0,
             column == TrackModel::ColTitle ? "the title never displayed the last fitting prefix"
                                            : "the artist never displayed the last fitting prefix");
    QCOMPARE(captureStyle.capturedElideMode, Qt::ElideNone);

    // One pixel narrower: the next word loses its last fitting character.
    table.setColumnWidth(column, widthForExpected - 1);
    captureStyle.capturedText.clear();
    table.viewport()->grab();
    QCoreApplication::processEvents();
    QCOMPARE(captureStyle.capturedText, QStringLiteral("string l…"));
    QCOMPARE(captureStyle.capturedElideMode, Qt::ElideNone);
  };

  sweep(TrackModel::ColTitle);

  // Move the long value to the artist column so only one cell can be captured.
  track.artist = QStringLiteral("string loooongstring");
  track.title = QStringLiteral("Short");
  model.setTracks({track});
  sweep(TrackModel::ColArtist);

  table.setStyle(nullptr);
}

QTEST_MAIN(TrackViewTest)
#include "track_view_test.moc"
