#include "track_table.h"
#include <QDrag>
#include <common-qt/ui.h>
#include "track_table_internal.h"
#include "track_table_popovers.h"
#include "config.h"


#include "../models/track_model.h"
#include <common-qt/text_utils.h>
#include "cover_art.h"
#include "cover_thumbs.h"
#include "track_icons.h"
#include <common-qt/widgets.h>

namespace {

constexpr int kCoverPreloadOffset = 10;


} // namespace

TrackTable::TrackTable(QWidget *parent) : QTableView(parent) {
  setShowGrid(false);
  setDragEnabled(true);
  setAcceptDrops(true);
  // InternalMove strips CopyAction from the drag, leaving external targets
  // (Audacity, file managers) with nothing but a move. DragDrop keeps the
  // model's copy-only action; the handlers below recognize a row reorder from
  // its own MIME payload, so the table does not need InternalMove's drop rules.
  setDragDropMode(QAbstractItemView::DragDrop);
  setDefaultDropAction(Qt::CopyAction);
  setDropIndicatorShown(false);
  setMouseTracking(true);
  viewport()->setMouseTracking(true);
  setShowGrid(false);
  CommonUi::enableRowHoverTextExpansion(this);

  m_coverThumbs = new CoverThumbs::Store(this);
  m_artistStore = new CoverThumbs::ArtistStore(this);
  m_artistHoverStore = new CoverThumbs::ArtistStore(this);
  m_artistHoverStore->setSidePx(kSpotifyArtistImageMaxPx);
  m_cellDelegate = new TrackCellDelegate(m_coverThumbs, m_artistStore, this);
  setItemDelegate(m_cellDelegate);

  connect(m_coverThumbs, &CoverThumbs::Store::thumbnailReady, this, [this](const QString &key) {
    const QRect cell = m_coverThumbs->lastCellFor(key);
    if (cell.isValid()) {
      viewport()->update(cell);
    }
  });
  connect(m_artistStore, &CoverThumbs::Cache::thumbnailReady, this,
          [this](const QString &) { viewport()->update(); });
  connect(m_artistHoverStore, &CoverThumbs::Cache::thumbnailReady, this,
          [this](const QString &key) {
            if (m_artistHint && m_artistHint->isVisible() && m_pendingArtistTarget &&
                m_pendingArtistTarget->avatarKey == key) {
              m_artistHint->setAvatar(m_artistHoverStore->image(key));
            }
          });

  connect(verticalScrollBar(), &QScrollBar::valueChanged, this, [this](int) { emitVisibleRows(); });

  connect(this, &TrackTable::visibleRowsChanged, this, [this](int first, int last) {
    if (!model()) {
      m_coverThumbs->setVisibleRows({});
      m_artistStore->setVisible({});
      return;
    }
    const int rowCount = model()->rowCount();
    if (first < 0 || rowCount <= 0) {
      m_coverThumbs->setVisibleRows({});
      m_artistStore->setVisible({});
      return;
    }
    first = std::clamp(first, 0, rowCount - 1);
    last = (last < first) ? (rowCount - 1) : std::min(last, rowCount - 1);

    const int startRow = std::max(0, first - kCoverPreloadOffset);
    const int endRow = std::min(rowCount - 1, last + kCoverPreloadOffset);

    if (!isColumnHidden(TrackModel::ColAlbumArt)) {
      QList<CoverThumbs::Row> rows;
      rows.reserve(endRow - startRow + 1);
      for (int row = first; row <= last; ++row) {
        const QModelIndex index = model()->index(row, TrackModel::ColAlbumArt);
        rows.append(coverRowFor(
            index, centeredSquare(visualRect(index), CoverThumbs::kThumbCellLogicalSize), true));
      }
      for (int row = first - 1; row >= startRow; --row) {
        const QModelIndex index = model()->index(row, TrackModel::ColAlbumArt);
        rows.append(coverRowFor(
            index, centeredSquare(visualRect(index), CoverThumbs::kThumbCellLogicalSize), false));
      }
      for (int row = last + 1; row <= endRow; ++row) {
        const QModelIndex index = model()->index(row, TrackModel::ColAlbumArt);
        rows.append(coverRowFor(
            index, centeredSquare(visualRect(index), CoverThumbs::kThumbCellLogicalSize), false));
      }
      m_coverThumbs->setVisibleRows(rows);
    } else {
      if (m_coverThumbs->entryCount() > 0) {
        m_coverThumbs->clear();
      } else {
        m_coverThumbs->setVisibleRows({});
      }
    }

    m_artistStore->setSidePx(
        std::max(1, qRound(CoverThumbs::kThumbLogicalSize * devicePixelRatioF())));
    if (!isColumnHidden(TrackModel::ColArtistCircles) && m_artistPathLookup) {
      QList<CoverThumbs::Item> avatars;
      QSet<QString> seenKeys;
      const auto collectArtists = [&](int row, bool onScreen) {
        const QString artistField =
            model()->index(row, TrackModel::ColArtist).data(Qt::DisplayRole).toString();
        for (const QString &author : spotifyArtistNames(artistField)) {
          const QString key = spotifyArtistKey(author);
          if (key.isEmpty() || seenKeys.contains(key)) {
            continue;
          }
          seenKeys.insert(key);
          const QString path = m_artistPathLookup(author);
          if (!path.isEmpty()) {
            avatars.append({key, path, onScreen});
          }
        }
      };
      for (int row = first; row <= last; ++row) {
        collectArtists(row, true);
      }
      for (int row = first - 1; row >= startRow; --row) {
        collectArtists(row, false);
      }
      for (int row = last + 1; row <= endRow; ++row) {
        collectArtists(row, false);
      }
      m_artistStore->setVisible(avatars);
    } else {
      m_artistStore->setVisible({});
    }
  });
}

TrackTable::~TrackTable() {
  cancelPlaylistHover();
  cancelArtistHover();
  if (m_ownsCoverPreview) {
    delete m_coverPreview;
  }
}

void TrackTable::setPlaylistLookup(PlaylistLookup lookup) {
  m_playlistLookup = std::move(lookup);
}

void TrackTable::setArtistLookup(ArtistLookup lookup) {
  m_artistLookup = lookup;
  if (m_cellDelegate) {
    m_cellDelegate->setArtistLookup(std::move(lookup));
  }
}

void TrackTable::setArtistPathLookup(ArtistPathLookup lookup) {
  m_artistPathLookup = std::move(lookup);
}

void TrackTable::setArtistPreviewPathLookup(ArtistPathLookup lookup) {
  m_artistPreviewPathLookup = std::move(lookup);
}

void TrackTable::invalidateArtistAvatar(const QString &key) {
  m_artistStore->invalidate(key);
  m_artistHoverStore->invalidate(key);
  viewport()->update();
}

QList<TrackTable::ArtistCircleTarget> TrackTable::artistTargetsForCell(
    const QRect &cellRect, const QString &artistField, const ArtistLookup &lookup, int maxSide) {
  QStringList authors = spotifyArtistNames(artistField);
  if (authors.isEmpty() || !cellRect.isValid() || cellRect.height() <= 4) {
    return {};
  }
  // Credits are a set, not a sequence: sorting them keeps every artist's circle
  // in the same place when the tag text is reordered.
  std::sort(authors.begin(), authors.end(), [](const QString &lhs, const QString &rhs) {
    return QString::compare(lhs, rhs, Qt::CaseInsensitive) < 0;
  });

  QList<QPair<QString, ArtistLinkInfo>> linked;
  QStringList missing;
  for (const QString &author : authors) {
    const ArtistLinkInfo info = lookup ? lookup(author) : ArtistLinkInfo{};
    if (!info.url.isEmpty()) {
      linked.append({author, info});
    } else {
      missing.append(author);
    }
  }

  const int sideCap = maxSide > 0 ? maxSide : CoverThumbs::kThumbLogicalSize;
  const int sideMargin = cellRect.height() > 24 ? 2 : 4;
  const int side = std::clamp(cellRect.height() - sideMargin, 14, sideCap);
  constexpr int kGap = 4;
  constexpr int kLeftPad = 4;
  const int y = cellRect.top() + (cellRect.height() - side) / 2;
  int x = cellRect.left() + kLeftPad;
  const int reservedRight = missing.isEmpty() ? 2 : (side + kGap + 2);

  QList<ArtistCircleTarget> targets;
  for (const auto &[author, info] : linked) {
    if (x + side > cellRect.right() - reservedRight + 1 &&
        (!targets.isEmpty() || !missing.isEmpty())) {
      break;
    }
    if (x + side > cellRect.right() + 1) {
      break;
    }
    targets.append(ArtistCircleTarget{QRect(x, y, side, side), false, author, info.url, {},
                                      spotifyArtistKey(author), info.isFollowing});
    x += side + kGap;
  }

  if (!missing.isEmpty() && (x + side <= cellRect.right() + 1 || targets.isEmpty())) {
    if (x + side <= cellRect.right() + 1 || cellRect.width() >= side) {
      const int addX = std::min(x, std::max(cellRect.left() + 1, cellRect.right() - side));
      targets.append(
          ArtistCircleTarget{QRect(addX, y, side, side), true, QString(), QString(), missing, {}});
    }
  }
  return targets;
}

std::optional<TrackTable::ArtistCircleTarget> TrackTable::artistTargetAt(
    const QPoint &viewportPos) const {
  const QModelIndex index = indexAt(viewportPos);
  if (!index.isValid() || index.column() != TrackModel::ColArtistCircles ||
      index.data(TrackModel::IsPendingTrashRole).toBool()) {
    return std::nullopt;
  }
  const QString artistField =
      index.siblingAtColumn(TrackModel::ColArtist).data(Qt::DisplayRole).toString();
  const QList<ArtistCircleTarget> targets =
      artistTargetsForCell(visualRect(index), artistField, m_artistLookup);
  for (const ArtistCircleTarget &target : targets) {
    if (target.rect.contains(viewportPos)) {
      return target;
    }
  }
  return std::nullopt;
}

void TrackTable::emitVisibleRows() {
  int first = rowAt(0);
  int last = rowAt(viewport()->height() - 1);
  if (first < 0) {
    first = last = -1;
  } else if (last < first) {
    last = model() ? model()->rowCount() - 1 : first;
  }
  emit visibleRowsChanged(first, last);
}

void TrackTable::dragEnterEvent(QDragEnterEvent *event) {
  cancelPlaylistHover();
  if (m_coverPreview) {
    m_coverPreview->cancelHover();
  }
  const QStringList paths = TrackModel::reorderPaths(event->mimeData());
  if (!paths.isEmpty()) {
    event->acceptProposedAction();
    updateDropIndicator(event->position().toPoint());
    return;
  }
  if (!CommonUi::localFilePathsFromMime(event->mimeData()).isEmpty()) {
    if (event->source() == this) {
      event->ignore();
      return;
    }
    event->acceptProposedAction();
    return;
  }
  QTableView::dragEnterEvent(event);
}

void TrackTable::dragMoveEvent(QDragMoveEvent *event) {
  cancelPlaylistHover();
  if (m_coverPreview) {
    m_coverPreview->cancelHover();
  }
  const QStringList paths = TrackModel::reorderPaths(event->mimeData());
  if (!paths.isEmpty()) {
    event->acceptProposedAction();
    updateDropIndicator(event->position().toPoint());
    return;
  }
  clearDropIndicator();
  if (!CommonUi::localFilePathsFromMime(event->mimeData()).isEmpty()) {
    if (event->source() == this) {
      event->ignore();
      return;
    }
    event->acceptProposedAction();
    return;
  }
  QTableView::dragMoveEvent(event);
}

void TrackTable::dragLeaveEvent(QDragLeaveEvent *event) {
  clearDropIndicator();
  QTableView::dragLeaveEvent(event);
}

void TrackTable::startDrag(Qt::DropActions supportedActions) {
  cancelPlaylistHover();
  if (m_coverPreview) {
    m_coverPreview->cancelHover();
  }
  const QAbstractItemModel *trackModel = model();
  if (!trackModel) {
    return;
  }
  QMimeData *mime = trackModel->mimeData(selectedIndexes());
  if (!mime) {
    return;
  }
  if (!TrackModel::reorderPaths(mime).isEmpty()) {
    delete mime;
    emit reorderDragStarted();
    mime = trackModel->mimeData(selectedIndexes());
    if (!mime) {
      return;
    }
  }

  auto *drag = new QDrag(this);
  drag->setMimeData(mime);
  // Omit QTableView's full-row drag pixmap so the destination playlist name
  // stays visible when dragging songs over the sidebar.
  drag->exec(supportedActions | Qt::CopyAction, defaultDropAction());
  clearDropIndicator();
}

QString TrackTable::trackPathAt(int row) const {
  const QAbstractItemModel *trackModel = model();
  if (!trackModel || row < 0 || row >= trackModel->rowCount()) {
    return {};
  }
  const QModelIndex path = trackModel->index(row, TrackModel::ColPath);
  const QString canonical = path.data(TrackModel::CanonicalPathRole).toString();
  return canonical.isEmpty() ? path.data(TrackModel::FilePathRole).toString() : canonical;
}

void TrackTable::mouseMoveEvent(QMouseEvent *event) {
  QTableView::mouseMoveEvent(event);
  const QModelIndex index = indexAt(event->position().toPoint());
  const int row = index.isValid() ? index.row() : -1;
  const int col = index.isValid() ? index.column() : -1;
  setHoveredRow(row);

  if (row >= 0 && col == TrackModel::ColAlbumArt) {
    cancelPlaylistHover();
    const QString path = trackPathAt(row);
    if (!path.isEmpty()) {
      coverPreviewHelper()->startHover(path);
      return;
    }
  }
  if (m_coverPreview) {
    m_coverPreview->cancelHover();
  }

  if (row >= 0 && col == TrackModel::ColArtistCircles) {
    cancelPlaylistHover();
    const std::optional<ArtistCircleTarget> target = artistTargetAt(event->position().toPoint());
    if (target) {
      viewport()->setCursor(Qt::PointingHandCursor);
      startArtistHover(*target, event->globalPosition().toPoint());
    } else {
      viewport()->unsetCursor();
      cancelArtistHover();
    }
    return;
  }
  cancelArtistHover();
  viewport()->unsetCursor();

  if (row >= 0 && col == TrackModel::ColPlaylistCheck && m_playlistLookup &&
      !index.data(TrackModel::IsPendingTrashRole).toBool() &&
      index.data(TrackModel::IsInPlaylistRole).toBool()) {
    const QModelIndex pathIdx = model()->index(row, TrackModel::ColPath);
    const QString filePath = pathIdx.data(TrackModel::FilePathRole).toString();
    const QString canonical = pathIdx.data(TrackModel::CanonicalPathRole).toString();
    startPlaylistHover(row, filePath, canonical, event->globalPosition().toPoint());
    return;
  }
  cancelPlaylistHover();
}

void TrackTable::mousePressEvent(QMouseEvent *event) {
  cancelPlaylistHover();
  cancelArtistHover();
  if (m_coverPreview) {
    m_coverPreview->cancelHover();
  }
  m_pressedArtistPos = QPoint(-1, -1);
  if (event->button() == Qt::LeftButton && artistTargetAt(event->position().toPoint())) {
    m_pressedArtistPos = event->position().toPoint();
    event->accept();
    return;
  }
  if (event->button() == Qt::MiddleButton) {
    const std::optional<ArtistCircleTarget> artist =
        artistTargetAt(event->position().toPoint());
    if (artist && !artist->isAddButton && !artist->spotifyUrl.isEmpty()) {
      emit artistLinkMiddleClicked(artist->authorName, artist->spotifyUrl);
      event->accept();
      return;
    }
    const QModelIndex index = indexAt(event->position().toPoint());
    if (index.isValid()) {
      const QString path = trackPathAt(index.row());
      if (!path.isEmpty()) {
        CommonUi::ShellActions::revealInFileManager(path);
      }
    }
    event->accept();
    return;
  }
  QTableView::mousePressEvent(event);
}

void TrackTable::mouseReleaseEvent(QMouseEvent *event) {
  if (event->button() == Qt::LeftButton && m_pressedArtistPos.x() >= 0) {
    const std::optional<ArtistCircleTarget> pressed = artistTargetAt(m_pressedArtistPos);
    const std::optional<ArtistCircleTarget> released = artistTargetAt(event->position().toPoint());
    m_pressedArtistPos = QPoint(-1, -1);
    if (pressed && released && pressed->rect == released->rect) {
      if (released->isAddButton) {
        const QModelIndex row = indexAt(m_pressedArtistPos);
        const QString songTitle =
            row.isValid()
                ? row.siblingAtColumn(TrackModel::ColTitle).data(Qt::DisplayRole).toString()
                : QString();
        emit addArtistLinkRequested(released->missingAuthors, songTitle,
                                    event->globalPosition().toPoint());
      } else {
        emit artistLinkClicked(released->authorName, released->spotifyUrl);
      }
      event->accept();
      return;
    }
  }
  if (event->button() == Qt::MiddleButton) {
    event->accept();
    return;
  }
  QTableView::mouseReleaseEvent(event);
}

void TrackTable::wheelEvent(QWheelEvent *event) {
  cancelPlaylistHover();
  cancelArtistHover();
  if (m_coverPreview) {
    m_coverPreview->cancelHover();
  }
  QTableView::wheelEvent(event);
}

void TrackTable::keyPressEvent(QKeyEvent *event) {
  cancelPlaylistHover();
  if (event->key() == Qt::Key_Delete) {
    emit deleteRequested();
    return;
  }
  if (event->key() == Qt::Key_Escape) {
    emit escapeRequested();
    return;
  }
  if (event->key() == Qt::Key_Space) {
    event->ignore();
    return;
  }
  QTableView::keyPressEvent(event);
}

bool TrackTable::viewportEvent(QEvent *event) {
  if (event->type() == QEvent::Leave) {
    viewport()->unsetCursor();
    setHoveredRow(-1);
    cancelPlaylistHover();
    cancelArtistHover();
    if (m_coverPreview) {
      m_coverPreview->cancelHover();
    }
  }
  return QTableView::viewportEvent(event);
}

void TrackTable::setHoveredRow(int row) {
  if (row == m_hoveredRow) {
    return;
  }

  const int previous = m_hoveredRow;
  m_hoveredRow = row;

  const auto updateRow = [this](int targetRow) {
    if (!model() || targetRow < 0 || targetRow >= model()->rowCount()) {
      return;
    }
    const QRect rect = visualRect(model()->index(targetRow, 0));
    viewport()->update(QRect(0, rect.top(), viewport()->width(), rect.height()));
  };
  updateRow(previous);
  updateRow(m_hoveredRow);
}

void TrackTable::invalidateCoverThumb(const QString &filePath) {
  m_coverThumbs->invalidate(filePath);
  viewport()->update();
}

void TrackTable::setSearchHighlighter(const CommonUi::SearchHighlighter *highlighter) {
  if (m_cellDelegate) {
    m_cellDelegate->setSearchHighlighter(highlighter);
  }
}


void TrackTable::paintEvent(QPaintEvent *event) {
  QTableView::paintEvent(event);
  emitVisibleRows();

  if (m_showDropPhantom) {
    QPainter painter(viewport());
    painter.fillRect(m_dropPhantomRect, CommonUi::themeColor(CommonUi::ColorRole::Accent));
  } else if (m_hoveredRow >= 0 && model() && selectionModel() &&
             !selectionModel()->isSelected(model()->index(m_hoveredRow, 0))) {
    CommonUi::paintRowHoverOverlay(this, m_hoveredRow);
  }

  if (!model() || model()->rowCount() == 0) {
    return;
  }

  const int firstRow = rowAt(event->rect().top());
  if (firstRow < 0) {
    return;
  }

  QPainter painter(viewport());
  painter.setClipRegion(event->region());
  painter.setPen(QPen(CommonUi::themeColor(CommonUi::ColorRole::DimText), 1));
  for (int row = firstRow; row < model()->rowCount(); ++row) {
    const int top = rowViewportPosition(row);
    if (top > event->rect().bottom()) {
      break;
    }
    if (!model()->index(row, 0).data(TrackModel::IsTrashedRole).toBool()) {
      continue;
    }
    const int y = top + rowHeight(row) / 2;
    painter.drawLine(0, y, viewport()->width() - 1, y);
  }
}

void TrackTable::updateDropIndicator(const QPoint &position) {
  const int rows = model() ? model()->rowCount() : 0;
  const int gap = CommonUi::tableDropGapAt(this, position);
  int targetY = 0;
  if (gap < rows) {
    targetY = rowViewportPosition(gap);
  } else if (rows > 0) {
    targetY = rowViewportPosition(rows - 1) + rowHeight(rows - 1);
  }
  const int lineThickness = std::max(2, CommonUi::scalePx(3));
  const int maxY = std::max(0, viewport()->height() - lineThickness);
  const int lineY = std::clamp(targetY - lineThickness / 2, 0, maxY);
  const QRect newRect(1, lineY, std::max(0, viewport()->width() - 2), lineThickness);
  if (!m_showDropPhantom || m_dropPhantomRect != newRect) {
    m_showDropPhantom = true;
    m_dropPhantomRect = newRect;
    viewport()->update();
  }
}

void TrackTable::clearDropIndicator() {
  if (m_showDropPhantom) {
    m_showDropPhantom = false;
    m_dropPhantomRect = QRect();
    viewport()->update();
  }
}

void TrackTable::dropEvent(QDropEvent *event) {
  clearDropIndicator();
  const QStringList paths = TrackModel::reorderPaths(event->mimeData());
  if (!paths.isEmpty()) {
    const QPoint position = event->position().toPoint();
    const int rows = model() ? model()->rowCount() : 0;

    const int gap = CommonUi::tableDropGapAt(this, position);
    const QModelIndex target = indexAt(position);
    const bool beforeDestination =
        !target.isValid() || position.y() <= visualRect(target).center().y();

    QString destinationPath;
    for (int row = beforeDestination ? gap : gap - 1; row >= 0 && row < rows;
         row += beforeDestination ? 1 : -1) {
      const QString path = trackPathAt(row);
      if (!path.isEmpty() && !paths.contains(path)) {
        destinationPath = path;
        break;
      }
    }

    event->acceptProposedAction();
    emit reorderDropped(paths, destinationPath, beforeDestination);
    return;
  }

  if (event->source() == this) {
    event->ignore();
    return;
  }

  const QStringList files = CommonUi::localFilePathsFromMime(event->mimeData());
  if (!files.isEmpty()) {
    event->acceptProposedAction();
    emit filesDropped(files);
    return;
  }

  QTableView::dropEvent(event);
}
