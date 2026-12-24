#include "watchlist/view/watchlistwidget.h"
#include "watchlist/view/itemdetailswidget.h"
#include "api/watchlistclient.h"

#include <common-qt/filter_pill_bar.h>

#include <QScrollBar>
#include <QTimer>

void WatchlistWidget::selectListIndex(const QModelIndex &index, bool scrollTo) {
  m_listView->setCurrentIndex(index);
  if (m_listView->selectionModel()) {
    m_listView->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect |
                                                    QItemSelectionModel::Rows);
  }
  if (scrollTo) {
    m_listView->scrollTo(index, QAbstractItemView::EnsureVisible);
  }
}

void WatchlistWidget::reselectImdbId(const QString &imdbId, bool scrollTo) {
  if (imdbId.isEmpty())
    return;
  for (int row = 0; row < m_model->rowCount(); ++row) {
    const QModelIndex idx = m_model->index(row, 0);
    if (idx.data(WatchlistModel::ImdbIdRole).toString().compare(imdbId, Qt::CaseInsensitive) == 0) {
      selectListIndex(idx, scrollTo);
      return;
    }
  }
}

bool WatchlistWidget::navigateBack() {
  while (m_navigationHistory.canGoBack()) {
    const auto prevId = m_navigationHistory.goBack();
    if (prevId && m_model && m_model->showById(*prevId)) {
      m_navigatingHistory = true;
      selectAndRevealItem(*prevId);
      m_navigatingHistory = false;
      return true;
    }
  }
  return false;
}

bool WatchlistWidget::navigateForward() {
  while (m_navigationHistory.canGoForward()) {
    const auto nextId = m_navigationHistory.goForward();
    if (nextId && m_model && m_model->showById(*nextId)) {
      m_navigatingHistory = true;
      selectAndRevealItem(*nextId);
      m_navigatingHistory = false;
      return true;
    }
  }
  return false;
}

void WatchlistWidget::selectAndRevealItem(const QString &imdbId) {
  if (imdbId.isEmpty()) {
    return;
  }
  const MediaItem *target = m_model->showById(imdbId);
  if (!target) {
    return;
  }

  const QModelIndex current = m_listView->currentIndex();
  if (current.isValid() &&
      current.data(WatchlistModel::ImdbIdRole).toString().compare(imdbId, Qt::CaseInsensitive) ==
          0) {
    return;
  }

  reselectImdbId(imdbId, true);
  const QModelIndex nowSelected = m_listView->currentIndex();
  if (nowSelected.isValid() && nowSelected.data(WatchlistModel::ImdbIdRole)
                                       .toString()
                                       .compare(imdbId, Qt::CaseInsensitive) == 0) {
    updateDetails();
    return;
  }

  if (m_search && !m_model->matchesSearchQuery(*target)) {
    m_search->clear();
  }

  if (m_categoryBar && !WatchlistModel::matchesCategory(*target, m_model->categoryFilter())) {
    const int targetCat = (target->isTV() || target->isMovie()) ? 1 : (target->isReading() ? 2 : 3);
    m_categoryBar->setCheckedId(targetCat);
    m_model->setCategoryFilter(targetCat);
    refreshLatestPanel();
  }

  // The recently-watched view hides titles without playback history, so a
  // title opened from elsewhere (a watch-order row, a related title) would
  // otherwise stay unreachable.
  if (m_model->sortByRecentlyWatched() && !m_model->isRecentlyWatched(*target)) {
    m_model->setSortByRecentlyWatched(false);
  }

  if (m_showLocalOnlyCheck && m_showLocalOnlyCheck->isChecked() &&
      m_model->localFolderFor(*target).isEmpty()) {
    m_showLocalOnlyCheck->setChecked(false);
  }

  if (m_showAvailableAnywhereCheck && m_showAvailableAnywhereCheck->isChecked() &&
      !m_model->isAvailableAnywhere(*target)) {
    m_showAvailableAnywhereCheck->setChecked(false);
  }

  if (!m_activeTagFilters.isEmpty()) {
    bool hasMatchingTag = false;
    for (const QString &tf : m_activeTagFilters) {
      if (std::any_of(target->tags.cbegin(), target->tags.cend(),
                      [&tf](const QString &t) { return t.contains(tf, Qt::CaseInsensitive); })) {
        hasMatchingTag = true;
        break;
      }
    }
    if (!hasMatchingTag) {
      m_activeTagFilters.clear();
      refreshTagFilterOptions();
    }
  }

  if (!m_activePlaylistFilters.isEmpty()) {
    bool belongsToSelectedPlaylist = false;
    if (m_client) {
      for (const PlaylistEntry &playlist : m_client->cachedPlaylists()) {
        if (m_activePlaylistFilters.contains(playlist.name, Qt::CaseInsensitive) &&
            playlist.contains(target->id)) {
          belongsToSelectedPlaylist = true;
          break;
        }
      }
    }
    if (!belongsToSelectedPlaylist) {
      m_activePlaylistFilters.clear();
      refreshPlaylistFilterOptions();
    }
  }

  applyFilter(imdbId);
  updateDetails();
}

void WatchlistWidget::scheduleSelectionResync() {
  if (m_selectionResyncPending) {
    return;
  }
  m_selectionResyncPending = true;
  QTimer::singleShot(0, this, [this]() {
    m_selectionResyncPending = false;
    if (!m_model || !m_listView || m_listView->currentIndex().isValid() ||
        !m_latestWatchedDetailsId.isEmpty()) {
      return;
    }
    const QString targetId = m_detailsWidget ? m_detailsWidget->currentImdbId() : QString();
    if (!targetId.isEmpty()) {
      reselectImdbId(targetId, /*scrollTo=*/false);
    }
  });
}

void WatchlistWidget::applyFilter(const QString &forceTargetId) {
  QString targetId = forceTargetId;
  if (targetId.isEmpty() && m_listView->currentIndex().isValid()) {
    targetId = m_listView->currentIndex().data(WatchlistModel::ImdbIdRole).toString();
  }

  m_model->setFilter(m_search->text(), m_activeTagFilters);
  m_highlighter->setQuery(m_search->text());

  reselectImdbId(targetId);

  // The latest-watched pane owns the details while the filtered list has no
  // current row; a refresh must not silently pick the first row for it.
  if (m_latestWatchedDetailsId.isEmpty() && !m_listView->currentIndex().isValid() &&
      m_model->rowCount() > 0) {
    selectListIndex(m_model->index(0, 0), false);
  }

  updateDetails();
  if (m_lazyReloader) {
    m_lazyReloader->trigger();
  }
}

void WatchlistWidget::onSelectionChanged() {
  if (m_listView && m_listView->currentIndex().isValid()) {
    // Arrow-key navigation moves the current row but Qt leaves it off-screen;
    // reveal it the same way back/forward and reselectImdbId() do.
    m_listView->scrollTo(m_listView->currentIndex(), QAbstractItemView::EnsureVisible);
    m_latestWatchedDetailsId.clear();
    if (m_latestWatchedDelegate) {
      m_latestWatchedDelegate->setOpenedImdbId(QString());
      if (m_latestWatchedView && m_latestWatchedView->viewport()) {
        m_latestWatchedView->viewport()->update();
      }
    }
  }
  m_confirmDeleteImdbId.clear();
  if (m_deleteConfirmTimer) {
    m_deleteConfirmTimer->stop();
  }
  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }
  if (m_delegate) {
    m_delegate->setButtonFocused(false);
    m_delegate->hideNotesPopover();
  }
  hideSynopsisPopover();
  updateDetails();
  updateLazyLoadedItems();

  if (!m_navigatingHistory) {
    const MediaItem *s = currentItem();
    if (s && !s->id.isEmpty()) {
      m_navigationHistory.record(s->id);
    }
  }
}
