#include "watchlist/model/watchlistmodel.h"

#include <common-qt/reorder_mime.h>
#include <common-qt/widgets.h>



Qt::ItemFlags WatchlistModel::flags(const QModelIndex &index) const {
  Qt::ItemFlags defaultFlags = CommonUi::MultiTokenFilterProxyModel::flags(index);
  if (!index.isValid()) {
    return defaultFlags | Qt::ItemIsDropEnabled;
  }
  if (isCustomOrderEditable()) {
    return defaultFlags | Qt::ItemIsDragEnabled | Qt::ItemIsDropEnabled;
  }
  return defaultFlags;
}

static CommonUi::ReorderMime showReorderMime() {
  return CommonUi::ReorderMime(QStringLiteral("application/x-watchlist-show"));
}

Qt::DropActions WatchlistModel::supportedDropActions() const {
  return Qt::MoveAction;
}

QStringList WatchlistModel::mimeTypes() const {
  return {showReorderMime().mimeType()};
}

QMimeData *WatchlistModel::mimeData(const QModelIndexList &indexes) const {
  if (indexes.isEmpty()) {
    return nullptr;
  }
  const QString imdbId = indexes.first().data(ImdbIdRole).toString();
  return showReorderMime().create({imdbId});
}

bool WatchlistModel::canDropMimeData(const QMimeData *data, Qt::DropAction action, int row,
                                     int column, const QModelIndex &parent) const {
  Q_UNUSED(action);
  Q_UNUSED(column);
  const CommonUi::ReorderMime mime = showReorderMime();
  if (!mime.matches(data) || !isCustomOrderEditable()) {
    return false;
  }

  const QStringList keys = mime.keys(data);
  if (keys.isEmpty()) {
    return false;
  }
  const QString draggedId = keys.first();

  const MediaItem *sourceShow = nullptr;
  for (const auto &s : m_allShows) {
    if (s.id == draggedId) {
      sourceShow = &s;
      break;
    }
  }
  if (!sourceShow) {
    return false;
  }

  const int sourceCategory = categoryFor(*sourceShow);
  const int targetRow = CommonUi::ReorderMime::targetRow(row, parent, rowCount());
  return sameCategoryAt(targetRow, sourceCategory) != nullptr ||
         sameCategoryAt(targetRow - 1, sourceCategory) != nullptr;
}

bool WatchlistModel::dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
                                  const QModelIndex &parent) {
  if (!canDropMimeData(data, action, row, column, parent)) {
    return false;
  }

  const QStringList keys = showReorderMime().keys(data);
  if (keys.isEmpty() || keys.first().isEmpty()) {
    return false;
  }
  const int targetRow = CommonUi::ReorderMime::targetRow(row, parent, rowCount());
  return reorderShow(keys.first(), targetRow);
}

bool WatchlistModel::removeRows(int row, int count, const QModelIndex &parent) {
  Q_UNUSED(row);
  Q_UNUSED(count);
  Q_UNUSED(parent);
  return true;
}

bool WatchlistModel::moveRows(const QModelIndex &sourceParent, int sourceRow, int count,
                              const QModelIndex &destinationParent, int destinationChild) {
  if (count != 1 || sourceParent.isValid() || destinationParent.isValid()) {
    return false;
  }
  if (sourceRow < 0 || sourceRow >= rowCount()) {
    return false;
  }
  const MediaItem *s = showAt(sourceRow);
  if (!s) {
    return false;
  }
  return reorderShow(s->id, destinationChild);
}

const MediaItem *WatchlistModel::sameCategoryAt(int row, int category) const {
  if (row < 0 || row >= rowCount()) {
    return nullptr;
  }
  const MediaItem *candidate = showAt(row);
  return (candidate && categoryFor(*candidate) == category) ? candidate : nullptr;
}

bool WatchlistModel::reorderShow(const QString &draggedId, int targetRow) {
  const int sourceAllIdx = indexOfShow(draggedId);
  if (sourceAllIdx == -1) {
    return false;
  }

  const MediaItem draggedShow = m_allShows[sourceAllIdx];
  const int sourceCategory = categoryFor(draggedShow);
  const MediaItem *targetShow = sameCategoryAt(targetRow, sourceCategory);
  const MediaItem *prevShow = targetShow ? nullptr : sameCategoryAt(targetRow - 1, sourceCategory);

  if (!targetShow && !prevShow) {
    return false;
  }

  if (targetShow && targetShow->id.compare(draggedId, Qt::CaseInsensitive) == 0) {
    return true;
  }

  m_allShows.removeAt(sourceAllIdx);

  int destAllIdx = -1;
  if (targetShow) {
    destAllIdx = indexOfShow(targetShow->id);
  } else if (prevShow) {
    const int previousIndex = indexOfShow(prevShow->id);
    if (previousIndex >= 0) {
      destAllIdx = previousIndex + 1;
    }
  }

  if (destAllIdx == -1) {
    destAllIdx = m_allShows.size();
  }

  m_allShows.insert(destAllIdx, draggedShow);

  rebuildCustomOrderFromShows();
  rebuildCustomOrderMap();

  emit customOrderChanged(m_customOrder);

  applyFilter();
  return true;
}

bool WatchlistModel::reorderShowToFirst(const QString &imdbId) {
  if (!isCustomOrderEditable()) {
    return false;
  }
  const int sourceIndex = indexOfShow(imdbId);
  if (sourceIndex < 0) {
    return false;
  }

  const MediaItem show = m_allShows[sourceIndex];
  const int category = categoryFor(show);
  int firstIndex = -1;
  for (int index = 0; index < m_allShows.size(); ++index) {
    if (categoryFor(m_allShows[index]) == category) {
      firstIndex = index;
      break;
    }
  }
  if (firstIndex < 0) {
    return false;
  }
  if (sourceIndex == firstIndex) {
    return true;
  }

  m_allShows.removeAt(sourceIndex);
  firstIndex = 0;
  while (firstIndex < m_allShows.size() && categoryFor(m_allShows[firstIndex]) != category) {
    ++firstIndex;
  }
  m_allShows.insert(firstIndex, show);
  rebuildCustomOrderFromShows();
  rebuildCustomOrderMap();
  emit customOrderChanged(m_customOrder);
  applyFilter();
  return true;
}
