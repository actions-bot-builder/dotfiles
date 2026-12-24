#include "watchlist/view/watchlistwidget.h"
#include "catalogue/addshowdialog.h"
#include "catalogue/cataloguecontroller.h"
#include "bookmarks/import/bookmarkimportdialog.h"
#include "watchlist/view/itemdetailswidget.h"
#include "api/watchlistclient.h"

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
  AddShowDialog dlg(m_catalogue, m_config.availableTags, this);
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
  m_client->addCatalogueItem(item, dlg.isAlreadyWatched());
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
                                guard->m_config.availableTags, guard->m_catalogue, guard,
                                ignoredIds, guard->m_client,
                                guard->m_bookmarkService);
    connect(&dialog, &BookmarkImportDialog::ignoredIdsChanged, guard->m_client,
            &WatchlistClient::setIgnoredIds);
    connect(&dialog, &BookmarkImportDialog::importShow, guard,
            [guard](const QString &id, const QString &title, std::optional<quint32> season,
                    bool isMovie, bool watched, const QString &notes, const QStringList &tags,
                    bool isIgnored) {
              if (guard) {
                guard->m_client->addShow(id, title, season, isMovie, watched, notes, tags,
                                          false, isIgnored);
              }
            });
    dialog.exec();
  });
}
