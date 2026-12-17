#pragma once

#include "cover_art.h"
#include <QStyledItemDelegate>
#include <QStringList>
#include <QTableView>
#include <QWidget>
#include <functional>
#include <optional>

namespace CoverThumbs {
class Store;
class ArtistStore;
}

namespace CommonUi {
class HoverActionController;
class SearchHighlighter;
}

class ArtistHintPopover;
class PlaylistPopover;

class QAbstractItemModel;
class QDragEnterEvent;
class QFont;
class QPainter;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QEvent;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QWheelEvent;

/// The two columns a style cannot draw: the playlist icon and album art.
struct ArtistLinkInfo {
  QString url;
  std::optional<bool> isFollowing = std::nullopt;
};

using TrackArtistLookup = std::function<ArtistLinkInfo(const QString &artistName)>;

struct ArtistCircleTarget {
  QRect rect;
  bool isAddButton = false;
  QString authorName;
  QString spotifyUrl;
  QStringList missingAuthors;
  /// The cache key of the artist's avatar, empty when it has none.
  QString avatarKey;
  std::optional<bool> isFollowing = std::nullopt;
};

/// Paints artist circles: a ringed avatar per linked artist, "+" for the rest.
void paintArtistTargets(QPainter *painter, const QList<ArtistCircleTarget> &targets,
                        CoverThumbs::ArtistStore *avatars, const QFont &font, bool grayscale);

class TrackCellDelegate : public QStyledItemDelegate {
  Q_OBJECT

public:
  TrackCellDelegate(CoverThumbs::Store *coverThumbs, CoverThumbs::ArtistStore *artistArt,
                    QObject *parent = nullptr);

  void paint(QPainter *painter, const QStyleOptionViewItem &option,
             const QModelIndex &index) const override;
  void initStyleOption(QStyleOptionViewItem *option,
                       const QModelIndex &index) const override;

  /// Text cells paint the search terms; the check, art and artist cells are untouched.
  void setSearchHighlighter(const CommonUi::SearchHighlighter *highlighter) {
    m_highlighter = highlighter;
  }
  void setArtistLookup(TrackArtistLookup lookup) { m_artistLookup = std::move(lookup); }

private:
  CoverThumbs::Store *m_coverThumbs = nullptr;
  CoverThumbs::ArtistStore *m_artistArt = nullptr;
  const CommonUi::SearchHighlighter *m_highlighter = nullptr;
  TrackArtistLookup m_artistLookup;
};

/// The track table. A reorder is reported instead of applied here because the order
/// that has to change is the one stored on disk.
///
/// A reorder never starts from a sorted view: `reorderDragStarted` makes the window
/// restore the stored order first, so dragged rows and drop gap are read in it.
///
/// The table owns the album art and artist avatars it shows: it is the only thing
/// that knows which rows are on screen, and a picture is only read for a row that
/// is being painted.
class TrackTable : public QTableView {
  Q_OBJECT

public:
  explicit TrackTable(QWidget *parent = nullptr);
  ~TrackTable() override;

  /// Forgets a song's cover, so a picture just written into the file is read again.
  void invalidateCoverThumb(const QString &filePath);

  void setSearchHighlighter(const CommonUi::SearchHighlighter *highlighter);

  using PlaylistLookup =
      std::function<QStringList(const QString &filePath, const QString &canonicalPath)>;
  void setPlaylistLookup(PlaylistLookup lookup);

  using ArtistLinkInfo = ::ArtistLinkInfo;
  using ArtistLookup = TrackArtistLookup;
  using ArtistCircleTarget = ::ArtistCircleTarget;
  void setArtistLookup(ArtistLookup lookup);

  /// Where the small avatar file for an artist lives, or empty when it has none.
  using ArtistPathLookup = std::function<QString(const QString &artistName)>;
  void setArtistPathLookup(ArtistPathLookup lookup);
  /// Where the high-resolution artist image for the hover hint lives.
  void setArtistPreviewPathLookup(ArtistPathLookup lookup);

  /// Forgets an artist's avatar, so a picture just downloaded is read again.
  void invalidateArtistAvatar(const QString &key);

  static QList<ArtistCircleTarget> artistTargetsForCell(const QRect &cellRect,
                                                        const QString &artistField,
                                                        const ArtistLookup &lookup,
                                                        int maxSide = 0);
  std::optional<ArtistCircleTarget> artistTargetAt(const QPoint &viewportPos) const;

  void setCoverPreviewHelper(CoverPreviewHelper *helper);
  CoverPreviewHelper *coverPreviewHelper();
  bool isCoverPopoverVisible() const;
  bool isPlaylistPopoverVisible() const;
  QStringList playlistPopoverPlaylists() const;
  bool isDropPhantomVisible() const { return m_showDropPhantom; }
  QRect dropPhantomRect() const { return m_dropPhantomRect; }
  /// Row the hover band is painted on, or -1.
  int hoveredRow() const { return m_hoveredRow; }
  bool isArtistHintVisible() const;

signals:
  /// Emitted when files are dragged in from outside the application (e.g. Dolphin).
  void filesDropped(const QStringList &filePaths);

  /// Emitted before the view reads the dragged rows.
  void reorderDragStarted();

  /// The dragged paths, in stored order, the path they land beside (empty for the end
  /// of the list) and whether they go in front of it.
  void reorderDropped(const QStringList &sourcePaths, const QString &destinationPath,
                      bool beforeDestination);

  /// Inclusive row range on screen, or (-1, -1) when the table is empty.
  void visibleRowsChanged(int firstRow, int lastRow);

  void deleteRequested();
  void escapeRequested();
  void artistLinkClicked(const QString &authorName, const QString &spotifyUrl);
  void artistLinkMiddleClicked(const QString &authorName, const QString &spotifyUrl);
  /// The authors still missing a link and the song whose row was clicked, so the
  /// link dialog can look for a matching track.
  void addArtistLinkRequested(const QStringList &missingAuthors, const QString &songTitle,
                              const QPoint &globalPos);

protected:
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dragMoveEvent(QDragMoveEvent *event) override;
  void dragLeaveEvent(QDragLeaveEvent *event) override;
  void startDrag(Qt::DropActions supportedActions) override;
  void dropEvent(QDropEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  bool viewportEvent(QEvent *event) override;
  void paintEvent(QPaintEvent *event) override;

private:
  /// A row's path, spelled the way a drag carries it.
  QString trackPathAt(int row) const;
  void setHoveredRow(int row);
  /// Hands the store the rows on screen, so only those covers are read.
  void emitVisibleRows();

  void startPlaylistHover(int row, const QString &filePath, const QString &canonicalPath,
                          const QPoint &globalPos);
  void cancelPlaylistHover();
  void onPlaylistHoverTimeout(const QPoint &globalPos);

  void startArtistHover(const ArtistCircleTarget &target, const QPoint &globalPos);
  void cancelArtistHover();
  void showArtistHint(const QPoint &globalPos);
  void updateDropIndicator(const QPoint &position, const QStringList &paths);
  void clearDropIndicator();

  CoverThumbs::Store *m_coverThumbs = nullptr;
  CoverThumbs::ArtistStore *m_artistStore = nullptr;
  CoverThumbs::ArtistStore *m_artistHoverStore = nullptr;
  TrackCellDelegate *m_cellDelegate = nullptr;
  ArtistPathLookup m_artistPathLookup;
  ArtistPathLookup m_artistPreviewPathLookup;
  int m_hoveredRow = -1;
  bool m_showDropPhantom = false;
  QRect m_dropPhantomRect;
  QString m_dropPhantomText;

  CoverPreviewHelper *m_coverPreview = nullptr;
  bool m_ownsCoverPreview = false;

  PlaylistLookup m_playlistLookup;
  ArtistLookup m_artistLookup;
  QPoint m_pressedArtistPos{-1, -1};
  CommonUi::HoverActionController *m_playlistHover = nullptr;
  CommonUi::HoverActionController *m_artistHover = nullptr;
  ArtistHintPopover *m_artistHint = nullptr;
  std::optional<ArtistCircleTarget> m_pendingArtistTarget;
  PlaylistPopover *m_playlistPopover = nullptr;
  int m_pendingPlaylistRow = -1;
  QString m_pendingPlaylistFilePath;
  QString m_pendingPlaylistCanonicalPath;
};
