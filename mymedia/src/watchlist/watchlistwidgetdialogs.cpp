#include "watchlist/watchlistwidget.h"
#include "catalogue/addshowdialog.h"
#include "library/bookmarkimportdialog.h"
#include "watchlist/itemdetailswidget.h"

#include <QDialog>
#include <common-qt/prelude.h>

void WatchlistWidget::openAddDialogForImdb(const QString &imdbId, const QString &title) {
  showAddDialog(title, imdbId);
}

void WatchlistWidget::openAddDialog() {
  showAddDialog();
}

bool WatchlistWidget::showAddDialog(const QString &query, const QString &preferredImdbId,
                                    const QString &format) {
  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }
  AddShowDialog dlg(m_imdbApi, m_config.availableTags, this, m_client);
  if (!query.isEmpty() || !preferredImdbId.isEmpty() || !format.isEmpty()) {
    dlg.setPredefinedQuery(query.isEmpty() ? preferredImdbId : query, preferredImdbId, format);
  }
  if (dlg.exec() != QDialog::Accepted) {
    return false;
  }

  m_pendingAddedImdbId = dlg.selectedImdbId();
  m_search->clear();
  applyFilter();

  const MediaItem item = dlg.selectedItem();
  if (!WatchlistModel::matchesCategory(item, m_model->categoryFilter())) {
    const int targetCategory =
        (item.isTV() || item.isMovie()) ? 1 : (item.isReading() ? 2 : 3);
    setCategoryFilter(targetCategory);
  }
  if (item.isTV() || item.isMovie()) {
    m_client->addShow(item.id, item.title, item.progress, item.isMovie(), dlg.isAlreadyWatched(),
                      item.notes, item.tags, item.isBacklog, item.isIgnored, item.type,
                      item.creator, item.completedAt);
  } else {
    m_client->addItem(item);
  }
  return true;
}

void WatchlistWidget::openBookmarkImportDialog() {
  if (m_detailsWidget) {
    m_detailsWidget->flushPendingSaves();
  }

  QSet<QString> trackedIds = m_model->allImdbIds();
  QPointer<WatchlistWidget> guard(this);
  m_client->fetchIgnoredIds([guard, trackedIds](const QSet<QString> &ignoredIds) {
    if (!guard) {
      return;
    }
    BookmarkImportDialog dialog(guard->m_config.resolvedBookmarksPath(),
                                guard->m_config.bookmarkScanFolders, trackedIds,
                                guard->m_config.availableTags, guard->m_imdbApi, guard,
                                &guard->m_config, ignoredIds, guard->m_client,
                                guard->m_bookmarkService);
    connect(&dialog, &BookmarkImportDialog::ignoredIdsChanged, guard->m_client,
            &WatchlistClient::setIgnoredIds);
    connect(&dialog, &BookmarkImportDialog::importShow, guard,
            [guard](const QString &id, const QString &title, std::optional<quint32> season,
                    bool isMovie, bool watched, const QString &notes, const QStringList &tags,
                    bool isIgnored) {
              if (guard) {
                guard->m_client->addShow(id, title, season, isMovie, watched, notes, tags, false,
                                         isIgnored);
              }
            });
    dialog.exec();
  });
}
